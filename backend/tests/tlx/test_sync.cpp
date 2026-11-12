// TrustLedger X — M4 tests: offline devices, envelopes, conflicts, recovery.
#include "TestHarness.h"

#include "repositories/Database.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/storage/Repositories.h"

using namespace tlx;

namespace {
struct SyncEnv {
    std::unique_ptr<Platform> p;
    std::string op;
    std::string shop, alice, bob;
    SyncEnv(const std::string& tag) {
        PlatformConfig c;
        c.dataDir = tlxtest::tempDir(tag).string();
        c.startScheduler = false;
        c.autoCheckpointEvery = 0;
        p = std::make_unique<Platform>(c);
        op = p->auth().createUser("fieldop", "Field Operator", {Role::Operator}, "test-password-123").id();
        alice = p->accounts().open("Alice", Currency::INR, AccountKind::Customer, op).id();
        bob = p->accounts().open("Bob", Currency::INR, AccountKind::Customer, op).id();
        shop = p->accounts().open("Village Shop", Currency::INR, AccountKind::Customer, op).id();
        credit(alice, "10000");
    }
    void credit(const std::string& acc, const char* amt) {
        TransactionSpec s;
        s.kind = "credit";
        s.amount = Money::parse(amt, Currency::INR);
        s.destinationAccountId = acc;
        p->engine().submit(s, op);
    }
    DeviceNode::Spend spend(const char* amt, const std::string& from, const std::string& to) {
        return DeviceNode::Spend{"transfer", Money::parse(amt, Currency::INR), from, to, op, ""};
    }
    std::int64_t bal(const std::string& a) { return AccountRepository(p->store()).find(a)->balance().minorUnits(); }
};
} // namespace

TLX_TEST(offline_envelope_spends_are_locally_final_and_merge_safely) {
    SyncEnv env("sync-envelope");
    auto& sync = env.p->sync();
    const auto dev = sync.provisionDevice("Field tablet A", env.op);
    const auto envlp = sync.allocateEnvelope(dev.id, env.alice, Money::parse("3000", Currency::INR), env.op, kMillisPerDay);
    CHECK_EQ(env.bal(env.alice), 700000);                       // funds reserved up front
    CHECK_EQ(env.bal(envlp.holdAccountId), 300000);
    sync.setOnline(dev.id, false, env.op);
    const auto e1 = sync.recordOffline(dev.id, env.spend("1200", env.alice, env.shop));
    const auto e2 = sync.recordOffline(dev.id, env.spend("1500", env.alice, env.shop));
    const auto e3 = sync.recordOffline(dev.id, env.spend("400", env.alice, env.bob));   // exceeds remaining 300 -> provisional
    CHECK_EQ(e1.outcome, std::string("pending_final"));
    CHECK_EQ(e3.outcome, std::string("pending_provisional"));
    CHECK_THROWS_AS(sync.synchronize(dev.id, env.op, {}), StateTransitionException);   // offline
    sync.setOnline(dev.id, true, env.op);
    const auto s = sync.synchronize(dev.id, env.op, {});
    CHECK_EQ(s.applied, 3);
    CHECK_EQ(s.conflicts, 0);
    CHECK_EQ(env.bal(env.shop), 270000);
    CHECK_EQ(env.bal(env.bob), 40000);
    CHECK_EQ(env.bal(env.alice), 700000 - 40000);
    // Device holds a signed finality receipt for every event.
    for (const auto& e : sync.node(dev.id).all()) CHECK(e.outcome.rfind("applied_", 0) == 0);
    const auto released = sync.releaseEnvelope(envlp.id, env.op);
    CHECK_EQ(released.status, std::string("released"));
    CHECK_EQ(env.bal(envlp.holdAccountId), 0);
    CHECK_EQ(env.bal(env.alice), 660000 + 30000);               // unused 300 returned
    CHECK_EQ(env.p->reconciliation().reconcile(0).status, std::string("balanced"));
    CHECK_EQ(env.p->integrity().run("full", "test").status, std::string("valid"));
}

TLX_TEST(concurrent_offline_overspend_becomes_explicit_conflict) {
    SyncEnv env("sync-conflict");
    auto& sync = env.p->sync();
    const auto a = sync.provisionDevice("Device A", env.op);
    const auto b = sync.provisionDevice("Device B", env.op);
    sync.setOnline(a.id, false, env.op);
    sync.setOnline(b.id, false, env.op);
    // Both devices believe Alice has Rs 10,000 and each spends 7,000.
    sync.recordOffline(a.id, env.spend("7000", env.alice, env.shop));
    sync.recordOffline(b.id, env.spend("7000", env.alice, env.bob));
    sync.setOnline(a.id, true, env.op);
    sync.setOnline(b.id, true, env.op);
    const auto sa = sync.synchronize(a.id, env.op, {});
    CHECK_EQ(sa.applied, 1);
    const auto sb = sync.synchronize(b.id, env.op, {});
    CHECK_EQ(sb.conflicts, 1);
    CHECK_EQ(env.bal(env.alice), 300000);                       // never overdrawn
    CHECK_EQ(env.bal(env.bob), 0);                              // nothing silently applied
    auto open = sync.conflicts(PageRequest{1, 10}, "open");
    CHECK_EQ(open.total, 1);
    const SyncConflict c = open.items.front();
    CHECK_EQ(c.type, std::string("overdraft"));
    CHECK_EQ(c.eventIds.size(), std::size_t{2});                // includes the concurrent spend
    CHECK_THROWS_AS(sync.resolveConflict(c.id, {}, "Need a decision", env.op), ValidationException);
    env.credit(env.alice, "5000");                              // customer tops up
    const auto resolved = sync.resolveConflict(c.id, {{c.eventIds[0], true}}, "Customer topped up; accept", env.op);
    CHECK_EQ(resolved.status, std::string("resolved"));
    CHECK(resolved.decisions[0].find("resolved_applied") != std::string::npos);
    CHECK_EQ(env.bal(env.bob), 700000);
    CHECK_EQ(env.p->reconciliation().reconcile(0).status, std::string("balanced"));
}

TLX_TEST(lost_receipts_and_interrupted_sync_never_duplicate) {
    SyncEnv env("sync-recovery");
    auto& sync = env.p->sync();
    const auto dev = sync.provisionDevice("Kiosk", env.op);
    sync.setOnline(dev.id, false, env.op);
    for (int i = 0; i < 5; ++i) sync.recordOffline(dev.id, env.spend("100", env.alice, env.shop));
    sync.setOnline(dev.id, true, env.op);
    // Interrupted after 2 events: no receipt, nothing acknowledged.
    SyncService::SyncOptions interrupt;
    interrupt.interruptAfter = 2;
    const auto s1 = sync.synchronize(dev.id, env.op, interrupt);
    CHECK_EQ(s1.status, std::string("interrupted"));
    CHECK_EQ(env.bal(env.shop), 20000);
    // Resume, but the receipt is lost on the way back to the device.
    SyncService::SyncOptions lost;
    lost.dropReceipt = true;
    const auto s2 = sync.synchronize(dev.id, env.op, lost);
    CHECK_EQ(s2.status, std::string("completed"));
    CHECK_EQ(s2.duplicates, 2);                                 // first two recognised, not re-applied
    CHECK_EQ(s2.applied, 3);
    CHECK_EQ(env.bal(env.shop), 50000);
    CHECK_EQ(sync.node(dev.id).manifest().unacknowledged, 5);   // device never got the receipt
    // Device retries: every event is a duplicate; it finally receives finality.
    const auto s3 = sync.synchronize(dev.id, env.op, {});
    CHECK_EQ(s3.duplicates, 5);
    CHECK_EQ(s3.applied, 0);
    CHECK_EQ(env.bal(env.shop), 50000);
    CHECK_EQ(sync.node(dev.id).manifest().unacknowledged, 0);
}

TLX_TEST(device_equivocation_is_proven_and_device_suspended) {
    SyncEnv env("sync-equivocation");
    auto& sync = env.p->sync();
    const auto dev = sync.provisionDevice("Cloned handset", env.op);
    sync.setOnline(dev.id, false, env.op);
    sync.recordOffline(dev.id, env.spend("100", env.alice, env.shop));
    sync.setOnline(dev.id, true, env.op);
    sync.synchronize(dev.id, env.op, {});
    // The device (or a clone with its key) now signs a different event #1.
    sync.node(dev.id).forgeEquivocation(1, env.spend("9000", env.alice, env.bob), 0);
    const auto s = sync.synchronize(dev.id, env.op, {});
    CHECK_EQ(s.conflicts, 1);
    CHECK_EQ(env.bal(env.bob), 0);
    const auto devices = sync.devices();
    CHECK_EQ(devices.front().status, std::string("suspended"));
    CHECK_THROWS_AS(sync.synchronize(dev.id, env.op, {}), StateTransitionException);
    const auto c = sync.conflicts(PageRequest{1, 5}, "open").items.front();
    CHECK_EQ(c.type, std::string("equivocation"));
    CHECK(c.evidence.find("secondSignature") != std::string::npos);
    // Regression: the held second event is listed with its amount and a readable detail.
    bool listed = false;
    for (const auto& ev : sync.serverEvents(dev.id)) {
        if (ev.getOptionalString("status") == "equivocation") {
            listed = ev.find("amountMinor")->asInt() == 900000 &&
                     ev.getOptionalString("detail").find("held as proof") != std::string::npos;
        }
    }
    CHECK(listed);
    sync.resolveConflict(c.id, {}, "Device wiped and re-keyed", env.op);
    CHECK_EQ(sync.reinstate(dev.id, env.op).status, std::string("offline"));
}

TLX_TEST(tampered_offline_events_are_rejected) {
    SyncEnv env("sync-tamper");
    auto& sync = env.p->sync();
    const auto dev = sync.provisionDevice("Tablet", env.op);
    sync.recordOffline(dev.id, env.spend("100", env.alice, env.shop));
    // Edit the stored offline payload (e.g. malware raising the amount).
    auto& node = sync.node(dev.id);
    (void)node;
    const std::string devDb = env.p->config().dataDir + "/devices/" + dev.id + ".sqlite";
    tetl::Database raw(devDb);
    raw.exec("UPDATE device_log SET payload = replace(payload, '\"amountMinor\":10000', '\"amountMinor\":990000')");
    const auto s = sync.synchronize(dev.id, env.op, {});
    CHECK_EQ(s.rejected, 1);
    CHECK_EQ(env.bal(env.shop), 0);
}
