// TrustLedger X — unit tests for core building blocks (M1).
#include "TestHarness.h"

#include "tlx/core/Concurrency.h"
#include "tlx/core/Errors.h"
#include "tlx/core/EventBus.h"
#include "tlx/core/Money.h"
#include "tlx/core/Paged.h"
#include "tlx/core/Result.h"
#include "tlx/core/Clock.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/crypto/Merkle.h"

#include <atomic>
#include <limits>
#include <list>
#include <thread>

using namespace tlx;

TLX_TEST(money_parsing_overloads_and_precision) {
    CHECK_EQ(Money::parse("1250.50", Currency::INR).minorUnits(), 125050);
    CHECK_EQ(Money::parse("1250.5", Currency::INR).minorUnits(), 125050);
    CHECK_EQ(Money::parse("7", Currency::INR).minorUnits(), 700);
    CHECK_EQ(Money::parse("USD 12.34").minorUnits(), 1234);
    CHECK(Money::parse("12.34 EUR").currency() == Currency::EUR);
    CHECK_EQ(Money::parse(1250, 50, Currency::INR).minorUnits(), 125050);
    CHECK_EQ(Money::parse("500", Currency::JPY).minorUnits(), 500);
    CHECK_EQ(Money::parse("1.234", Currency::KWD).minorUnits(), 1234);
    // Precision rules: refuse instead of rounding.
    CHECK_THROWS_AS(Money::parse("1.005", Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("1.5", Currency::JPY), ValidationException);
    CHECK_THROWS_AS(Money::parse("1e5", Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("1,000", Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("12.", Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("abc", Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("12.34"), ValidationException);         // no currency
    CHECK_THROWS_AS(Money::parse("XYZ 12.34"), ValidationException);
    CHECK_THROWS_AS(Money::parse(5, 100, Currency::INR), ValidationException);
    CHECK_THROWS_AS(Money::parse("99999999999999999999", Currency::INR), ValidationException);
    // tryParse: Result<Money> instead of exceptions.
    const auto ok = Money::tryParse("10.00", Currency::USD);
    CHECK(ok.ok());
    CHECK_EQ(ok.value().minorUnits(), 1000);
    const auto bad = Money::tryParse("10.001", Currency::USD);
    CHECK(!bad.ok());
    CHECK_EQ(bad.error().code, std::string("invalid_amount"));
}

TLX_TEST(money_operators_are_exact_and_checked) {
    const Money a = Money::parse("0.10", Currency::INR);
    const Money b = Money::parse("0.20", Currency::INR);
    CHECK((a + b) == Money::parse("0.30", Currency::INR));   // the classic float bug cannot happen
    CHECK((b - a) == a);
    CHECK((-a).isNegative());
    CHECK((a * 3) == Money::parse("0.30", Currency::INR));
    CHECK((3 * a) == (a * 3));
    Money c = a;
    c += b;
    c -= a;
    CHECK(c == b);
    CHECK(a < b);
    CHECK(b > a);
    CHECK(a <= a);
    CHECK(a >= a);
    CHECK(a != b);
    const Money usd = Money::parse("0.10", Currency::USD);
    CHECK(a != usd);                                        // different currency => not equal
    CHECK_THROWS_AS(a + usd, CurrencyMismatchException);
    CHECK_THROWS_AS((void)(a < usd), CurrencyMismatchException);
    const Money big = Money::fromMinor(std::numeric_limits<std::int64_t>::max(), Currency::INR);
    CHECK_THROWS_AS(big + a, ValidationException);
    CHECK_THROWS_AS(big * 2, ValidationException);
    CHECK_EQ(Money::parse("1234567.89", Currency::INR).format(), std::string("INR 1,234,567.89"));
    CHECK_EQ(Money::parse("1.5", Currency::KWD).toDecimalString(), std::string("1.500"));
    CHECK_EQ((-Money::parse("3", Currency::JPY)).toDecimalString(), std::string("-3"));
}

TLX_TEST(result_template_and_void_specialization) {
    Result<int> r = 21;
    CHECK(r.ok());
    const auto doubled = r.map([](const int& v) { return v * 2; });
    CHECK_EQ(doubled.value(), 42);
    const auto chained = r.andThen([](const int& v) -> Result<std::string> {
        if (v > 100) return makeErr(Error{"too_big", "too big"});
        return std::to_string(v);
    });
    CHECK_EQ(chained.value(), std::string("21"));
    Result<int> e = makeErr(Error{"x", "failure"});
    CHECK(!e.ok());
    CHECK_EQ(e.valueOr(7), 7);
    // Keep the mapped Result alive: CHECK_EQ binds a reference to its argument,
    // and error() returns a reference into the Result (ASan: stack-use-after-scope).
    const auto mappedErr = e.map([](const int& v) { return v + 1; });
    CHECK_EQ(mappedErr.error().message, std::string("failure"));
    CHECK_THROWS_AS(e.value(), std::logic_error);
    Result<void> v;
    CHECK(v.ok());
    Result<void> ve = makeErr(Error{"y", "void failure"});
    CHECK(!ve.ok());
    CHECK_EQ(ve.error().code, std::string("y"));
}

TLX_TEST(eventbus_observer_raii_and_failure_isolation) {
    EventBus<int> bus;
    std::vector<std::string> log;
    {
        auto s1 = bus.subscribe("audit", [&](const int& v) { log.push_back("audit:" + std::to_string(v)); });
        auto s2 = bus.subscribe("broken", [](const int&) { throw std::runtime_error("boom"); });
        auto s3 = bus.subscribe("analytics", [&](const int& v) { log.push_back("analytics:" + std::to_string(v)); });
        CHECK_EQ(bus.subscriberCount(), std::size_t{3});
        const auto report = bus.publish(5);
        CHECK_EQ(report.delivered, std::size_t{2});
        CHECK_EQ(report.failures.size(), std::size_t{1});            // reported, not swallowed
        CHECK(report.failures[0].find("broken: boom") != std::string::npos);
        CHECK_EQ(log.size(), std::size_t{2});
        auto moved = std::move(s1);                                    // move-only token
        CHECK(moved.active());
        CHECK(!s1.active());
    }
    CHECK_EQ(bus.subscriberCount(), std::size_t{0});                  // RAII unsubscribe
    // Token outliving its bus must be safe (weak_ptr).
    EventBus<int>::Subscription orphan;
    {
        EventBus<int> shortLived;
        orphan = shortLived.subscribe("x", [](const int&) {});
    }
    CHECK(!orphan.active());
    orphan.reset();
}

TLX_TEST(paged_result_and_constrained_paginate) {
    std::vector<int> data;
    for (int i = 1; i <= 45; ++i) data.push_back(i);
    const auto page2 = paginate(data, PageRequest{2, 20});
    CHECK_EQ(page2.items.size(), std::size_t{20});
    CHECK_EQ(page2.items.front(), 21);
    CHECK_EQ(page2.totalPages(), 3);
    CHECK(page2.hasNext());
    const auto page3 = paginate(data, PageRequest{3, 20});
    CHECK_EQ(page3.items.size(), std::size_t{5});
    CHECK(!page3.hasNext());
    const auto beyond = paginate(data, PageRequest{9, 20});
    CHECK(beyond.items.empty());
    const auto clamped = paginate(data, PageRequest{-4, 100000});
    CHECK_EQ(clamped.page, 1);
    CHECK_EQ(clamped.pageSize, PageRequest::kMaxPageSize);
    const auto strings = page3.map([](const int& v) { return "#" + std::to_string(v); });
    CHECK_EQ(strings.items.back(), std::string("#45"));
    static_assert(is_random_access_container<std::vector<int>>::value, "vector is random access");
    static_assert(!is_random_access_container<std::list<int>>::value, "list must be rejected");
}

TLX_TEST(threadpool_futures_and_exception_propagation) {
    ThreadPool pool(4);
    std::vector<std::future<int>> futures;
    for (int i = 0; i < 100; ++i) futures.push_back(pool.submit([i] { return i * i; }));
    long long sum = 0;
    for (auto& f : futures) sum += f.get();
    CHECK_EQ(sum, 328350LL);
    auto failing = pool.submit([]() -> int { throw std::runtime_error("worker failure"); });
    CHECK_THROWS_AS(failing.get(), std::runtime_error);
    std::atomic<int> counter{0};
    {
        ThreadPool small(3);
        for (int i = 0; i < 50; ++i) small.submit([&] { counter.fetch_add(1); });
    }   // destructor drains + joins
    CHECK_EQ(counter.load(), 50);
    BlockingQueue<int> q(2);
    std::thread producer([&] { for (int i = 0; i < 10; ++i) q.push(i); q.close(); });
    int received = 0;
    while (auto v = q.pop()) received += *v;
    producer.join();
    CHECK_EQ(received, 45);
    CHECK(!q.push(99));                      // closed queue rejects
}

TLX_TEST(clock_iso_roundtrip) {
    const std::int64_t ms = 1'793'000'123'456;
    CHECK_EQ(millisFromIso(isoFromMillis(ms)), ms);
    CHECK_EQ(millisFromIso("1970-01-01T00:00:00Z"), 0);
    CHECK_THROWS_AS(millisFromIso("2026-13-01T00:00:00Z"), ValidationException);
    CHECK_THROWS_AS(millisFromIso("yesterday"), ValidationException);
    ManualClock clock(1000);
    clock.advanceMillis(500);
    CHECK_EQ(clock.nowMillis(), 1500);
    CHECK(randomId("TXN").rfind("TXN-", 0) == 0);
    CHECK(randomId("TXN") != randomId("TXN"));
}

TLX_TEST(ed25519_signatures_passwords_and_secretbox) {
    const auto kp = crypto::Ed25519KeyPair::generate();
    const std::string sig = kp.signHex("approve TXN-1");
    CHECK(crypto::Ed25519KeyPair::verifyHex(kp.publicKeyHex(), "approve TXN-1", sig));
    CHECK(!crypto::Ed25519KeyPair::verifyHex(kp.publicKeyHex(), "approve TXN-2", sig));
    std::string badSig = sig;
    badSig[0] = badSig[0] == 'a' ? 'b' : 'a';
    CHECK(!crypto::Ed25519KeyPair::verifyHex(kp.publicKeyHex(), "approve TXN-1", badSig));
    CHECK(!crypto::Ed25519KeyPair::verifyHex("zz", "m", sig));
    const auto dir = tlxtest::tempDir("keys");
    kp.saveToFile((dir / "k.key").string());
    const auto loaded = crypto::Ed25519KeyPair::loadFromFile((dir / "k.key").string());
    CHECK_EQ(loaded.publicKeyHex(), kp.publicKeyHex());
    const std::string encoded = crypto::PasswordHasher::hash("correct horse battery");
    CHECK(crypto::PasswordHasher::verify("correct horse battery", encoded));
    CHECK(!crypto::PasswordHasher::verify("correct horse batterY", encoded));
    CHECK_THROWS_AS(crypto::PasswordHasher::hash("short"), ValidationException);
    const auto key1 = crypto::PasswordHasher::deriveKey("pw-one-1234", "00112233445566778899aabbccddeeff", 1000);
    const auto key2 = crypto::PasswordHasher::deriveKey("pw-two-1234", "00112233445566778899aabbccddeeff", 1000);
    const std::string sealed = crypto::SecretBox::seal(key1, "secret seed");
    const crypto::SecureBytes opened = crypto::SecretBox::open(key1, sealed);
    CHECK_EQ(opened.bytes(), std::string("secret seed"));
    CHECK_THROWS_AS(crypto::SecretBox::open(key2, sealed), CryptographicException);
}

TLX_TEST(merkle_inclusion_and_consistency_proofs_rfc9162) {
    std::vector<std::string> leaves;
    for (int i = 0; i < 33; ++i) leaves.push_back(crypto::sha256Hex("event-" + std::to_string(i)));
    const crypto::MerkleTree tree(leaves);
    int inclusionOk = 0, consistencyOk = 0, total = 0;
    for (std::size_t n = 1; n <= leaves.size(); ++n) {
        const std::string root = tree.rootHex(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto proof = tree.inclusionProof(i, n);
            if (crypto::MerkleTree::verifyInclusion(leaves[i], i, n, proof, root)) ++inclusionOk;
            ++total;
        }
        for (std::size_t m = 1; m <= n; ++m) {
            const auto proof = tree.consistencyProof(m, n);
            if (crypto::MerkleTree::verifyConsistency(m, n, tree.rootHex(m), root, proof)) ++consistencyOk;
        }
    }
    CHECK_EQ(inclusionOk, total);
    CHECK_EQ(consistencyOk, 33 * 34 / 2);
    // Negative cases: wrong leaf, wrong index, rewritten history.
    const auto proof = tree.inclusionProof(5, 20);
    CHECK(!crypto::MerkleTree::verifyInclusion(leaves[6], 5, 20, proof, tree.rootHex(20)));
    CHECK(!crypto::MerkleTree::verifyInclusion(leaves[5], 4, 20, proof, tree.rootHex(20)));
    auto forged = leaves;
    forged[3] = crypto::sha256Hex("rewritten");
    const crypto::MerkleTree forgedTree(forged);
    const auto cproof = forgedTree.consistencyProof(10, 20);
    CHECK(!crypto::MerkleTree::verifyConsistency(10, 20, tree.rootHex(10), forgedTree.rootHex(20), cproof));
    CHECK(!crypto::MerkleTree::verifyConsistency(20, 10, tree.rootHex(20), tree.rootHex(10), {}));
}
