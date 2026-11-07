// Audit probe: does the server-side merge trust the "kind" field of a
// device-signed offline event? Runs in a disposable temp directory only.
#include "repositories/Database.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/storage/Repositories.h"
#include "util/Json.h"

#include <filesystem>
#include <iostream>

using namespace tlx;
using tetl::json::Value;

static std::int64_t bal(Platform& p, const std::string& a) {
    return AccountRepository(p.store()).find(a)->balance().minorUnits();
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "/tmp/tlx-probe";
    std::filesystem::remove_all(dir);
    PlatformConfig c;
    c.dataDir = dir;
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    Platform p(c);
    const std::string op = p.auth().createUser("fieldop", "Field Operator", {Role::Operator}, "test-password-123").id();
    const std::string alice = p.accounts().open("Alice", Currency::INR, AccountKind::Customer, op).id();
    const std::string shop = p.accounts().open("Shop", Currency::INR, AccountKind::Customer, op).id();
    TransactionSpec s;
    s.kind = "credit";
    s.amount = Money::parse("10000", Currency::INR);
    s.destinationAccountId = alice;
    p.engine().submit(s, op);

    auto& sync = p.sync();
    const auto dev = sync.provisionDevice("Tablet", op);
    const auto env = sync.allocateEnvelope(dev.id, alice, Money::parse("3000", Currency::INR), op, kMillisPerDay);
    std::cout << "after envelope: alice=" << bal(p, alice) << " hold=" << bal(p, env.holdAccountId)
              << " shop=" << bal(p, shop) << "\n";

    // Craft seq 1 directly in the device log, signed with the device's real key,
    // but with kind = "credit" (the simulated client would refuse this kind).
    const std::string devDir = dir + "/devices";
    auto key = crypto::Ed25519KeyPair::loadFromFile(devDir + "/" + dev.id + ".key");
    Value pl = Value::object();
    pl.set("schema", Value("tlx-offline/1"));
    pl.set("deviceId", Value(dev.id));
    pl.set("deviceSeq", Value(static_cast<std::int64_t>(1)));
    pl.set("eventId", Value("OFE-probe0001"));
    pl.set("kind", Value(argc > 2 ? argv[2] : "credit"));
    pl.set("amountMinor", Value(static_cast<std::int64_t>(250000)));
    pl.set("currency", Value("INR"));
    pl.set("source", Value(alice));
    pl.set("destination", Value(shop));
    pl.set("idempotencyKey", Value("OFE-probe0001"));
    pl.set("envelopeId", Value(env.id));
    pl.set("baseServerSeq", Value(static_cast<std::int64_t>(0)));
    pl.set("lamport", Value(static_cast<std::int64_t>(1)));
    pl.set("recordedBy", Value(op));
    pl.set("recordedAtMs", Value(static_cast<std::int64_t>(1)));
    const std::string payload = pl.serialize();
    const std::string prev(64, '0');
    const std::string hash = OfflineEvent::computeHash(prev, payload);
    {
        tetl::Database ddb(devDir + "/" + dev.id + ".sqlite");
        auto ins = ddb.statement(
            "INSERT INTO device_log (seq, event_id, prev_hash, hash, payload, signature, recorded_at) "
            "VALUES (1,'OFE-probe0001',?1,?2,?3,?4,1)");
        ins.bind(1, prev);
        ins.bind(2, hash);
        ins.bind(3, payload);
        ins.bind(4, key.signHex(hash));
        ins.step();
    }
    const auto session = sync.synchronize(dev.id, op, {});
    std::cout << "sync: applied=" << session.applied << " conflicts=" << session.conflicts
              << " rejected=" << session.rejected << "\n";
    std::cout << "after sync: alice=" << bal(p, alice) << " hold=" << bal(p, env.holdAccountId)
              << " shop=" << bal(p, shop) << " EXT-INR=" << bal(p, "EXT-INR") << "\n";
    for (const auto& e : sync.envelopes(dev.id)) std::cout << "envelope settled=" << e.settledMinor << " of " << e.amountMinor << "\n";
    const auto rec = p.reconciliation().reconcile(0);
    std::cout << "reconciliation: " << rec.status << "\n";
    std::cout << "integrity(full): " << p.integrity().run("full", "probe").status << "\n";
    return 0;
}
