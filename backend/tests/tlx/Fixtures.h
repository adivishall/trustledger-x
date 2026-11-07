#pragma once
// Shared fixture: a fresh TrustLedger X database with engine, accounts and
// users, driven by a ManualClock so time-dependent rules are reproducible.
#include "TestHarness.h"

#include "services/EncryptionManager.h"
#include "tlx/core/Clock.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <memory>

namespace tlxtest {

inline const char* kPiiKeyHex = "8f1d0c2b4a6e9f7d3c5b1a0e2d4f6a8c9b7e5d3f1a2c4e6b8d0f2a4c6e8b0d2f";
inline const char* kPassword = "test-password-123";

struct EngineEnv {
    std::filesystem::path dir;
    tlx::ManualClock clock{1'793'000'000'000};   // fixed start (2026-10-26)
    tetl::EncryptionManager pii{kPiiKeyHex};
    std::unique_ptr<tlx::Store> store;
    tlx::TransactionFactory factory{clock};
    tlx::DomainEventBus bus;
    std::unique_ptr<tlx::TransactionEngine> engine;
    std::unique_ptr<tlx::AccountService> accounts;
    std::unique_ptr<tlx::AuthService> auth;

    std::optional<tlx::User> op, ap1, ap2, admin;
    std::string tokOp, tokAp1, tokAp2;

    explicit EngineEnv(const std::string& tag, bool withUsers = true) : dir(tempDir(tag)) {
        store = std::make_unique<tlx::Store>((dir / "tlx.sqlite").string(), pii);
        engine = std::make_unique<tlx::TransactionEngine>(*store, clock, factory, bus);
        accounts = std::make_unique<tlx::AccountService>(*store, clock, bus);
        auth = std::make_unique<tlx::AuthService>(*store, clock);
        if (withUsers) {
            op = auth->createUser("operator1", "Olivia Operator", {tlx::Role::Operator}, kPassword);
            ap1 = auth->createUser("approver1", "Arjun Approver", {tlx::Role::Approver}, kPassword);
            ap2 = auth->createUser("approver2", "Bela Approver", {tlx::Role::Approver}, kPassword);
            admin = auth->createUser("admin1", "Ada Admin", {tlx::Role::Admin}, kPassword);
            tokOp = auth->login("operator1", kPassword).token;
            tokAp1 = auth->login("approver1", kPassword).token;
            tokAp2 = auth->login("approver2", kPassword).token;
        }
    }

    tlx::TransactionEngine::Signer signerFor(const std::string& token) {
        return [this, token](const std::string& msg, std::string& pub) { return auth->sign(token, msg, pub); };
    }

    tlx::Money inr(const std::string& s) { return tlx::Money::parse(s, tlx::Currency::INR); }

    std::string openAccount(const std::string& name, tlx::Currency c = tlx::Currency::INR) {
        return accounts->open(name, c, tlx::AccountKind::Customer, op->id()).id();
    }

    std::unique_ptr<tlx::FinancialTransaction> run(const std::string& kind, const std::string& amount,
                                                   const std::string& from, const std::string& to,
                                                   const std::string& original = "", const std::string& key = "") {
        tlx::TransactionSpec s;
        s.kind = kind;
        if (!amount.empty()) s.amount = inr(amount);
        s.sourceAccountId = from;
        s.destinationAccountId = to;
        s.originalTransactionId = original;
        s.idempotencyKey = key;
        return engine->submit(s, op->id()).txn;
    }

    std::int64_t balance(const std::string& id) {
        return tlx::AccountRepository(*store).find(id)->balance().minorUnits();
    }
};

} // namespace tlxtest
