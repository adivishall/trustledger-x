# C++ and OOP Academic Audit

Audit date: 7 Nov 2026 · Commit `0401819` · Paths relative to `backend/`. Every location below was opened and checked during the audit. The 47 `file:line` references in `docs/CPP_CONCEPTS_GUIDE.md` were resolved programmatically and **all point at the declared code**.

Legend for "Readiness": **Strong** (real production use, easy to show), **Adequate** (real but small, or needs careful explanation), **Weak** (exists mainly for demonstration, or only in tests).

## 1. Traceability matrix — core OOP

| Concept | Implementation location | Actual usage (production path?) | Test evidence | Readiness |
|---|---|---|---|---|
| Classes and objects | `Account` (`include/tlx/domain/Account.h:36`), `FinancialTransaction` (`include/tlx/domain/Transactions.h:92`), `TransactionEngine`, `Platform` | Yes: every request creates and loads objects | all suites | Strong |
| Encapsulation | `Account::m_balance` private (`Account.h:75`), only `friend class PostingEngine` (`Account.h:67`) can change it via `PostingEngine::apply` (`src/tlx/domain/Account.cpp:114`); state changes only through `transitionTo` + `TransactionStateMachine` (`Transactions.h:85`) | Yes: enforces the accounting invariant | `posting_engine_is_all_or_nothing`, `state_machine_allows_only_documented_transitions` | Strong (be ready to defend `friend`) |
| Abstraction | `LedgerView` interface (`Transactions.h:58–60`), `VerificationStrategy` (`include/tlx/services/Integrity.h:79`), `CheckpointWitness` (`include/tlx/services/Witness.h:53`), `Clock` (`include/tlx/core/Clock.h:19`) | Yes: the engine sees `FinancialTransaction&` and `LedgerView&` only | engine tests use `ManualClock` | Strong |
| Inheritance (incl. multi-level) | `FinancialTransaction` → `Credit/Debit/Transfer` (`Transactions.h:191,204,217`), → `CompensatingTransaction` (`:232`) → `Refund/Reversal` (`:244,257`); `TlxException` → 14 types (`include/tlx/core/Errors.h:30`) | Yes: each subclass has its own `validate()` and `postings()` | `factory_builds_polymorphic_hierarchy_without_type_switches` | Strong: meaningful specialisation (different legs and rules) |
| Runtime polymorphism | `txn->validate(view)`, `txn->postings(view)`, `txn->applyToOriginal(...)` in `TransactionEngine::submit/executeLoaded` (`src/tlx/services/TransactionEngine.cpp:178–179, 264–265, 303`); `CompensatingTransaction::postings` calls `orig.postings()` polymorphically; `e.httpStatus()/code()` in `TlxApi::handle` (`src/tlx/api/TlxApi.cpp:263`) | **Yes, and it matters**: during the audit, a forged device event of type `credit` was rejected by `CreditTransaction::validate` (`src/tlx/domain/Transactions.cpp:195`), i.e. polymorphic validation acted as a security control | probe `evidence/probe_sync.cpp` | Strong (good viva story) |
| Compile-time polymorphism / overloading | `Money::parse` ×3 (`include/tlx/core/Money.h:60`), `TransactionFactory::create` overloads (`include/tlx/domain/TransactionFactory.h:47`), `parse(text, Enum&)` / `toString(Enum)` overloads (`include/tlx/domain/Enums.h:70`) | Yes | `money_parsing_overloads_and_precision` | Strong |
| Operator overloading | `Money` `+ - unary- * += -= == != < > <= >=` (`Money.h:80`), `operator<<` (`Money.h:98`) | Yes: all balance arithmetic, with overflow and currency checks | `money_operators_are_exact_and_checked` | Strong |
| Constructors | Parameterised and validating `Account(...)`, `User(...)` (`src/tlx/domain/Security.cpp:34`); defaulted `Money() noexcept` (`Money.h:52`) | Yes | — | Strong |
| Destructors doing real work | `~Platform` stops and joins the scheduler (`src/tlx/services/Platform.cpp:133`); `~SecureBytes` wipes memory; `~UnitOfWork` rolls back; `~Subscription` unsubscribes; `~ThreadPool` joins | Yes | `fault_injection_crash_mid_transfer_rolls_back_completely`, `eventbus_observer_raii_and_failure_isolation` | Strong |
| Copy constructor | `FinancialTransaction(const FinancialTransaction&) = default` (protected, `Transactions.h:158`), used by `clone()` in every subclass (`Transactions.h:200…266`) | Yes (Prototype) | factory test | **Adequate**: defaulted, not hand-written. Explain the "rule of zero" choice; do not claim a custom deep copy |
| Move constructor | `SecureBytes(SecureBytes&&)` wipes the source (`include/tlx/crypto/Crypto.h:44`); `Ed25519KeyPair(Ed25519KeyPair&&)` (`Crypto.h:67`); `Subscription(Subscription&&)` (`include/tlx/core/EventBus.h:57`); `Database(Database&&)` (`include/repositories/Database.h:30`) | Yes | crypto, eventbus tests | Strong |
| Copy assignment | Deliberately **deleted** in `FinancialTransaction` (anti-slicing, `Transactions.h:159`), `SecureBytes`, `Ed25519KeyPair`, `Store`, `UnitOfWork`, `EventBus`, `ThreadPool`; implicitly defaulted in value types (`Money`, `Account`) | Yes | — | **Adequate**: there is no hand-written copy assignment operator. Say so and explain why deleting it is the right design |
| Move assignment | `SecureBytes::operator=(SecureBytes&&)` (`Crypto.h:45`), `Ed25519KeyPair` (`Crypto.h:68`), `Subscription` (`EventBus.h:59`) | Yes | — | Strong |
| Composition | `Platform` owns its services through `std::unique_ptr` members (`include/tlx/services/Platform.h` private section); `Account` contains `Money m_balance`; scheduling and approvals are attributes, not subclasses | Yes | — | Strong |
| Aggregation / association | Services hold non-owning references `Store& m_store`, `const Clock& m_clock` (`include/tlx/services/TransactionEngine.h:122–123`); repositories borrow `Store&`; `LedgerView` hands out non-owning `const Account*` | Yes | — | Adequate: present but **not named** in `CPP_CONCEPTS_GUIDE.md`. Add a sentence |

## 2. Traceability matrix — advanced C++

| Concept | Location | Usage | Tests | Readiness |
|---|---|---|---|---|
| Abstract classes / pure virtual | `virtual … postings(...) const = 0` (`Transactions.h:99`); `LedgerView`, `VerificationStrategy`, `CheckpointWitness`, `Clock` | Production | yes | Strong |
| Virtual functions + `override` / `final` | 57 `override`/`final`/`noexcept` annotations in `Transactions.h`; leaf classes `final` | Production | yes | Strong |
| Virtual destructors | `Clock.h:21`, `Transactions.h:60`, `Transactions.h:94`, `Witness.h:55`, `Integrity.h:81`; `TlxException` inherits `std::runtime_error`'s virtual destructor | Objects deleted via `unique_ptr<Base>` | — | Strong |
| Function templates | `paginate()` (`include/tlx/core/Paged.h:82`), `parseOrThrow<Enum>` (`Enums.h:79`), `creatorFor<T>()` with `static_assert(is_base_of)` (`src/tlx/domain/TransactionFactory.cpp:15`), `median(It,It)` (`src/tlx/services/Analytics.cpp:44`), `docJson<T>` (`TlxApi.cpp:167`), `ThreadPool::submit(F&&)` (`include/tlx/core/Concurrency.h:118`) | Production | yes | Strong |
| Class templates | `Result<T,E>` (`include/tlx/core/Result.h:47`), `EventBus<T>` (`EventBus.h:41`), `PagedResult<T>` (`Paged.h:46`), `BlockingQueue<T>` (`Concurrency.h:43`), `DocumentRepository<T>` (`include/tlx/storage/Documents.h:33`), `TlxError<int Status>` (`Errors.h:45`) | Production | yes | Strong |
| Template specialisation | `Result<void,E>` full specialisation (`Result.h:100`); `DocumentTraits<T>` specialisations (primary undefined, `Documents.h:30`) in `src/tlx/services/Records.cpp`; `is_random_access_container` trait (`Paged.h:72`) | Production (8 record types) | `result_template_and_void_specialization`, `paged_result_and_constrained_paginate` | Strong |
| SFINAE constraint | `json::Value(I)` with `enable_if_t<is_integral_v<I> && !is_same_v<I,bool>>` (`include/util/Json.h:36`) | Fixed the audited `stoll` ambiguity | builds on all paths | Strong |
| `Result::map` / `andThen` member templates | `Result.h` | **Only used in tests**; production uses `Result` in `Money::tryParse` (`src/tlx/core/Money.cpp:165`) and CSV import (`src/tlx/services/BackupService.cpp:218–225`) | `result_template_and_void_specialization` | Weak (for `map`/`andThen`): present mainly for demonstration |
| STL containers | `vector`, `map` (state table, balances), `unordered_map` (factory registry), `set` (distinct approvers, `TransactionEngine.cpp:339`), `queue`/`deque`, `optional`, `variant`, `array` (`Money.cpp:15`) | Production | yes | Strong |
| Iterators | reverse iterators in `Money::format` (`Money.cpp:202`), generic `median(It,It)`, `back_inserter` | Production | money tests | Adequate |
| Algorithms | `sort`, `stable_sort`, `any_of`, `count_if`, `transform`, `min/max/clamp` (13 call sites in `src/tlx`) | Production | yes | Strong |
| Lambdas | 87 capture lambdas in `src/tlx`: route handlers, observers, approval signer (`TlxApi.cpp` `decide`), comparators | Production | yes | Strong |
| Smart pointers | `unique_ptr` everywhere for ownership; `shared_ptr` + `weak_ptr` only for `EventBus` core vs subscription and the shared `Clock`; custom deleters for OpenSSL handles (`Crypto.h:83`) | Production, each with a reason | eventbus test | Strong |
| Raw pointers | Non-owning only: `std::map<std::string, Account*>` in posting (`TransactionEngine.cpp:279`), `LedgerView::findAccount` returns `const Account*`; owning `new` only inside `clone()` immediately wrapped in `unique_ptr` (`Transactions.h:200–266`) | Production | — | Strong (good "owning vs observing" explanation) |
| References | Services hold `Store&`; const references in all signatures | Production | — | Strong |
| RAII | `UnitOfWork` (`include/tlx/services/UnitOfWork.h:49`), `Database`/`Statement`/`TransactionGuard`, `SecureBytes`, `Subscription`, `ThreadPool`, `unique_ptr<EVP_PKEY,…>` | Production | `fault_injection_crash_mid_transfer_rolls_back_completely` | Strong |
| Exception handling + custom hierarchy | `Errors.h:30`; engine classifies business vs infrastructure failures (`isBusinessFailure`, `TransactionEngine.cpp:56`); API maps by virtual `httpStatus()` | Production | `api_authentication_authorization_and_errors` | Strong. Note: `isBusinessFailure` uses `dynamic_cast`; be ready to explain why that is acceptable for exception classification |
| File handling | Evidence export with atomic rename (`src/tlx/services/EvidenceService.cpp:164`), encrypted backups (`BackupService.cpp:93`), CSV import (`BackupService.cpp:208`), key files, witness JSONL log | Production | backup/CSV test | Strong |
| Multithreading | `ThreadPool` (`Concurrency.h:95`), parallel chain verification (`src/tlx/services/Integrity.cpp:82`), scheduler thread (`Platform.cpp:209`) | Production | `threadpool_futures_and_exception_propagation`, `parallel_chain_verification_matches_sequential`, `concurrent_requests_preserve_financial_invariants` | Strong (measured 2.4× on 8 threads) |
| Mutexes | `Platform::m_mutex` single-writer (`Platform.h:129`), `m_statusMutex`, `AuthService::m_sessionsMutex`, `BlockingQueue` | Production | concurrency test | Strong |
| Condition variables | `BlockingQueue::pop` (`Concurrency.h:51`), scheduler wake (`Platform.h:158`) | Production | thread pool test | Strong |
| Atomics | `m_stop`, `m_eventsSinceCheckpoint` (`Platform.h:150,156`), `LiveMetrics` counters (`include/tlx/services/Analytics.h:70`) | Production | — | Strong |
| Static members | `static constexpr kIterations` (`Crypto.h:90`), `kMaxPageSize` (`Paged.h:31`), `kSchema` (`include/tlx/crypto/Evidence.h:55`); static factory functions `Ed25519KeyPair::generate`, `Money::fromMinor`, `MerkleTree::verifyConsistency`, `TransactionStateMachine::nextStates` (`Transactions.h:89`) | Production | yes | Strong |
| Const correctness | 340 `const` member-function declarations in `include/tlx`; `mutable` caches in `DbLedgerView` (`TransactionEngine.cpp:50–51`) | Production | — | Strong (the `mutable` cache is a good question to prepare) |
| Namespaces | `tlx`, `tlx::crypto`, `tlx::docjson`, legacy `tetl`, anonymous namespaces in `.cpp` files | Production | — | Strong |
| Enums | 11 `enum class` types (`include/tlx/domain/Enums.h`, `Money.h`) with `toString`/`parse` | Production | state machine test | Strong |
| Move semantics | `std::move` of keys, vectors and `unique_ptr` (`executeLoaded(std::move(txn), …)`) | Production | — | Strong |

## 3. Design patterns

| Pattern | Location | Real architectural reason? | Readiness |
|---|---|---|---|
| Factory | `TransactionFactory` registry (`src/tlx/domain/TransactionFactory.cpp`) | Yes: the only place that knows concrete types; used by the API, rehydration from SQLite, sync and disputes | Strong |
| Strategy | `VerificationStrategy` Full / Incremental / EvidencePackage, chosen by name (`POST /integrity/verify {strategy}`) | Yes: different cost and coverage trade-offs | Strong |
| Observer | `EventBus<DomainEvent>` with four subscribers wired in `Platform::wireObservers` (`Platform.cpp:143`) | Yes: audit log, notifications, metrics and checkpoint trigger, all decoupled from the engine | Strong |
| Repository | `include/tlx/storage/Repositories.h`, `DocumentRepository<T>` | Yes: SQL isolated from domain | Strong |
| Service layer | `TransactionEngine`, `AccountService`, `SyncService`, `IntegrityEngine`, `EvidenceService` | Yes | Strong |
| Dependency injection (composition root) | `Platform` constructs and wires services; `PlatformConfig::clock` lets tests inject `ManualClock` | Yes: used by tests and benchmarks | Strong |
| Unit of Work | `UnitOfWork` | Yes: business rows + chain event in one SQLite transaction | Strong |
| Template Method, Prototype, State machine | `canonicalJson`/`writeTypeFields`, `clone()`, `TransactionStateMachine` | Yes | Adequate |

## 4. Critical observations

1. **No "decorative" inheritance found.** Every subclass overrides behaviour that changes money movement or validation. The CPP guide's explicit refusal to add `std::stack`/`std::unordered_set` for coverage is defensible.
2. **Virtual methods are called polymorphically on the production path**, not only in tests. The audit even observed polymorphic `validate()` stopping a forged offline credit.
3. **Weak spots a professor may probe:**
   * No hand-written copy constructor or copy assignment (defaulted or deleted). Be ready to explain rule-of-zero and anti-slicing.
   * `Result::map`/`andThen` are exercised only in tests.
   * `friend` breaks encapsulation in a controlled way; have the answer ready (VIVA Q3).
   * `dynamic_cast` in `isBusinessFailure` (3 uses).
   * Aggregation/association are present but not named in the guide.
4. **Most of the code is the legacy TETL plus TLX.** About 14,500 lines are TLX (`include/tlx`, `src/tlx`, `tools`, `tests/tlx`). The professor may ask which parts were written for this course. Be explicit that legacy TETL is preserved under `src/services`, `src/models`, `src/repositories`.

## 5. Genuinely demonstrated vs needs work

**Genuinely demonstrated (real code, real use, testable):** classes and objects, encapsulation, abstraction, multi-level inheritance, runtime polymorphism, overloading, operator overloading, constructors and destructors, move constructor and move assignment, deleted copy operations, composition, abstract classes, virtual destructors, function and class templates, full and partial-style specialisation via traits, SFINAE, STL containers, algorithms, lambdas, smart pointers, RAII, custom exception hierarchy, file handling, threads, mutexes, condition variables, atomics, static members, const correctness, namespaces, enum classes, move semantics; Factory, Strategy, Observer, Repository, Service Layer, DI.

**Needs work or careful wording:**
* Hand-written copy constructor / copy assignment: none. Explain the choice; do **not** add one only for coverage.
* Aggregation/association: present but undocumented; add a short paragraph to the guide.
* `Result::map/andThen`: demonstration-only.

## 6. Suggested live demonstrations (each under a minute)

| Concept | Command / action |
|---|---|
| Operator overloading, exact money | `./build/tlx-tests money` |
| Runtime polymorphism / factory | Show `Transactions.h:92–270`, then `./build/tlx-tests factory` |
| RAII rollback | `./build/tlx-tests fault_injection` |
| Templates + specialisation | Show `Documents.h:30` (undefined primary) and one `DocumentTraits<…>` in `Records.cpp` |
| Multithreading | `./build-release/tlx-bench --quick`, section 2 |
| Exceptions → HTTP | In the UI, try to approve as operator → 403 message from `AuthorizationException` |
| Strategy | Integrity center: switch Full ↔ Incremental |
| Observer | Execute a transaction, then show the Audit trail entry and notification bell |
