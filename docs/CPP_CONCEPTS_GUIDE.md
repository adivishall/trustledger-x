# C++ and OOP Concepts Guide

Every concept below is used by a real feature. Each entry gives the file and line (paths from `backend/`), what it is for, why it was chosen, where it is used, a short excerpt, and a one-paragraph explanation you can give in the viva. Line numbers are correct as of the final commit; if code moves, search for the quoted identifier.

---

## 1. Classes and objects
**Where:** `include/tlx/domain/Account.h:36` (`Account`), `include/tlx/domain/Transactions.h:92` (`FinancialTransaction`), `include/tlx/services/TransactionEngine.h` (`TransactionEngine`), `include/tlx/services/Platform.h` (`Platform`).
**Purpose:** each class owns one responsibility — `Account` holds a balance, `JournalEntry` a balanced set of legs, `TransactionEngine` the lifecycle, `IntegrityEngine` verification, `Platform` object wiring.
**Explain:** "A class bundles state with the only operations allowed on it. An `Account` object is one customer account; the engine creates and destroys transaction objects per request."

## 2. Encapsulation
**Where:** `Account` — `m_balance` is private with no setter; only `PostingEngine` is a `friend` (`Account.h:67`) and it changes balances only while applying a balanced journal (`src/tlx/domain/Account.cpp:114`). `Money` keeps `m_minor`/`m_currency` private (`Money.h`). Transaction state changes only through `transitionTo()`, which consults `TransactionStateMachine` (`Transactions.h:85`). Keys are wrapped in `SecureBytes` (`Crypto.h:37`) and never exposed by getters.
```cpp
class Account {
private:
    friend class PostingEngine;          // the ONLY writer of m_balance
    void applyPosting(const Posting& posting);
    Money m_balance;
};
```
**Explain:** "Nobody can write `account.balance = 1000000`. The only path to a new balance is a journal whose debits equal its credits, so encapsulation enforces the accounting invariant."

## 3. Inheritance
**Where:** `FinancialTransaction` → `Credit`/`Debit`/`Transfer`/`CompensatingTransaction` → `Refund`/`Reversal` (`Transactions.h:92`, `:232`) — multi-level inheritance; `TlxException` hierarchy (`Errors.h:30`); `VerificationStrategy` subclasses (`Integrity.h:79`); `CheckpointWitness` → `DirectoryWitness` (`Witness.h:53`); `Clock` → `SystemClock`/`ManualClock` (`Clock.h:19`); `LedgerView` → `DbLedgerView` (`src/tlx/services/TransactionEngine.cpp:26`).
**Why not more inheritance:** scheduling and approvals are **composition** (any transaction may carry `scheduledFor` or need approvals) — otherwise we would need `ScheduledApprovedRefund` and similar classes.
**Explain:** "Refund and reversal share 'mirror the original legs' logic, so it lives once in the intermediate `CompensatingTransaction` class."

## 4. Runtime polymorphism
**Where:** pure virtual `postings()` (`Transactions.h:99`), virtual `validate()`, `applyToOriginal()`, `describe()`, `clone()`, `subjectToLimits()`; the engine uses only `FinancialTransaction&` (`TransactionEngine.cpp`, `submit` and `executeLoaded`). `CompensatingTransaction::postings()` even calls `orig.postings(view)` polymorphically on the *original's* type. Exceptions: the API catches `const TlxException&` once and calls virtual `httpStatus()`/`code()` (`src/tlx/api/TlxApi.cpp:263`). Strategies: `IntegrityEngine` calls `strategy.run()` without knowing which strategy it is.
```cpp
txn->validate(view);                       // virtual: type-specific rules
const auto legs = txn->postings(view);     // virtual: double-entry legs
txn->applyToOriginal(*original, now);      // virtual: refund vs reversal
```
**Explain:** "This fixes the original project's weakness where the logic switched on an enum. Adding a new transaction type means writing one subclass and registering it — the engine does not change."

## 5. Virtual destructor
`virtual ~FinancialTransaction() = default;` and the same in `TlxException`, `VerificationStrategy`, `CheckpointWitness`, `Clock`, `LedgerView`. Objects are deleted through `std::unique_ptr<Base>`, so without a virtual destructor the derived part would not be destroyed (undefined behaviour).

## 6. Compile-time polymorphism — function overloading
* `Money::parse` — three overloads: `(text, Currency)`, `(textWithCode)`, `(major, minor, Currency)` (`Money.h:60`).
* `TransactionFactory::create` — four input shapes: spec, JSON body + actor, (kind, money, from, to, actor), and `rehydrate` (`TransactionFactory.h:47`).
* `parse(text, TransactionKind&)`, `parse(text, TransactionState&)`, … — the overload is selected by the output parameter type (`Enums.h:70`); `toString(...)` likewise.
* `Database::Statement::bind(int, std::string)` / `bind(int, int64_t)` / `bind(int, const void*, size)` (original code).
**Explain:** "The compiler chooses the overload from argument types at compile time; there is no runtime cost."

## 7. Operator overloading
`Money` (`Money.h:80`): `+ - unary- * += -= == != < > <= >=` and `operator<<` (`Money.h:98`). All arithmetic is checked for overflow and **currency mismatch** (`CurrencyMismatchException`); equality across currencies is false while ordering across currencies throws. Also `ChainRecord::operator==` (original).
```cpp
Money total = price * 3 + tax;        // INR + INR fine
total + Money::parse("1", Currency::USD); // throws CurrencyMismatchException
```
**Explain:** "Money looks like a number but cannot silently mix currencies or overflow, and it never uses floating point: 0.10 + 0.20 is exactly 0.30."

## 8. Templates
| Template | Location | Real use |
|---|---|---|
| `Result<T,E>` class template + `Result<void,E>` **full specialization** | `Result.h:47`, `:100` | CSV import rows, `Money::tryParse` |
| `Result::map` / `andThen` **member function templates** | `Result.h` | transform success values |
| `EventBus<T>` | `EventBus.h:41` | domain event fan-out to four observers |
| `PagedResult<T>` + `paginate()` function template with a **type-trait constraint** (`is_random_access_container`, `static_assert`) | `Paged.h:46`, `:72`, `:82` | every list endpoint |
| `DocumentRepository<T>` with **`DocumentTraits<T>` specializations** (primary template undefined) | `Documents.h:30`, `:33`; specializations in `src/tlx/services/Records.cpp` | 8 record types stored by one repository |
| `TlxError<int Status>` non-type template parameter | `Errors.h:45` | HTTP status per exception type |
| `creatorFor<Concrete>()` with `static_assert(is_base_of)` | `TransactionFactory.cpp:15` | factory registrations |
| `parseOrThrow<Enum>` | `Enums.h:79` | parse any enum or throw |
| `ThreadPool::submit(F&&)` returning `std::future<invoke_result_t<F>>` | `Concurrency.h:118` | parallel verification |
| `BlockingQueue<T>` | `Concurrency.h:43` | thread pool task queue |
| `median(It, It)` generic algorithm | `src/tlx/services/Analytics.cpp:44` | anomaly scores |
| SFINAE-constrained `json::Value(I)` | `include/util/Json.h:36` | fixed the audited `stoll` ambiguity |
| `docJson<T>`, `pageJson<T,F>` | `TlxApi.cpp:167` | API serialization |
**Explain:** "Templates let one tested implementation serve many types. Specialization lets each record type say how it is stored, and a missing specialization is a compile error, not a runtime bug."

## 9. Constructors and destructors
* Default: `Money()`, `Account` restore path, `SyncService::SyncOptions`.
* Parameterized: `Account(id, holder, currency, kind, createdAt)` validates its inputs in the constructor.
* Copy constructor: `FinancialTransaction(const FinancialTransaction&) = default` (protected, `Transactions.h:158`) used by `clone()`; copy **assignment deleted** to avoid slicing.
* Move constructor/assignment: `Ed25519KeyPair(Ed25519KeyPair&&)` (`Crypto.h:67`), `SecureBytes(SecureBytes&&)` (`Crypto.h:44`, wipes the source), `EventBus::Subscription(Subscription&&)` (`EventBus.h:57`), `Database(Database&&)` (`include/repositories/Database.h:30`).
* Deleted copies for things that must have identity or hold secrets: `Ed25519KeyPair(const&) = delete` (`Crypto.h:69`), `Store`, `Platform`, `EventBus`, `UnitOfWork`, `ThreadPool`.
* Destructors doing real work: `~SecureBytes` wipes memory with `OPENSSL_cleanse`; `~Subscription` unsubscribes; `~ThreadPool` closes the queue and joins workers; `~Platform` stops and joins the scheduler before members die (`Platform.cpp:133`); `~TransactionGuard` rolls back.

## 10. RAII
`Database` closes SQLite; `Statement` finalizes; `TransactionGuard` / `UnitOfWork` roll back unless committed (`UnitOfWork.h:49`); `unique_ptr<EVP_PKEY, PkeyDeleter>` frees OpenSSL keys (`Crypto.h:83`); `SecureBytes` wipes secrets; `Subscription` removes observers; `ThreadPool` joins threads.
**Explain:** "Clean-up is tied to object lifetime, so it happens on every path including exceptions. A transfer that throws halfway is rolled back by a destructor — the fault-injection test proves it."

## 11. Pointers and memory management
* `std::unique_ptr` for exclusive ownership: factory results, all services in `Platform`, device nodes, witnesses.
* `std::shared_ptr` only where two lifetimes are independent: `EventBus` core vs. subscriptions (with `std::weak_ptr` in the token so a subscription that outlives its bus is safe), and the `Clock` shared with tests.
* Non-owning references/pointers: services hold `Store&`; `LedgerView::findAccount` returns `const Account*` owned by the view; `std::map<std::string, Account*>` in posting.
* No raw owning `new`/`delete` except inside `clone()`, where the result is immediately wrapped in `unique_ptr`.
* Custom deleters for C resources (`EVP_PKEY_free`, `EVP_MD_CTX_free`).

## 12. Exception handling
Hierarchy in `Errors.h:30` (`TlxException` → `ValidationException`, `CurrencyMismatchException`, `AuthenticationException`, `AuthorizationException`, `NotFoundException`, `ConflictException`, `StateTransitionException`, `TransactionException`, `InsufficientFundsException`, `LimitExceededException`, `IntegrityException`, `CryptographicException`, `StorageException`, `ReconciliationException`).
* The engine catches **business** failures and records the transaction as Failed, but lets storage/crypto/concurrency errors propagate so the caller can retry (`isBusinessFailure` in `TransactionEngine.cpp`).
* The API maps any `TlxException` to its status with one virtual call.
* `EventBus::publish` catches observer exceptions and **reports** them; they are logged, never silently swallowed.
* Strong exception guarantee in `PostingEngine::apply`: validate on copies, then commit.

## 13. STL and modern C++
`vector` (everywhere), `map` (state machine table, balances), `unordered_map` (factory registry), `set` (roles, distinct approvers), `queue` (`BlockingQueue`), `deque` (velocity sliding window in analytics), `variant` (`Result`, SQL bind values in `SqlFilter` — `src/tlx/storage/Repositories.cpp:34`), `optional` (nullable columns, limits), `string`, `array` (constexpr enum tables), algorithms (`sort`, `stable_sort`, `any_of`, `count_if`, `transform`, `min/max/clamp`), iterators (`back_inserter`, `istreambuf_iterator`), lambdas (route handlers, observers, comparators), structured bindings, `std::visit`, `std::invoke_result_t`, `std::future`/`packaged_task`, move semantics (`std::move` of large vectors and keys).
**Not used, deliberately:** `std::stack` (no part of the design needs LIFO behaviour) and `std::unordered_set` (the sets used need deterministic ordering for canonical output, so `std::set` is used). Adding them artificially would contradict the project rule against decorative code.

## 14. File handling
* Evidence export with atomic rename (`src/tlx/services/EvidenceService.cpp:164`).
* Encrypted backups: SQLite online backup → AES-GCM → header + ciphertext; corruption detected on verify (`BackupService.cpp:93`).
* CSV import with quoted fields and per-row `Result` (`BackupService.cpp:208`).
* Markdown audit and forensic reports; witness append-only JSONL log; key files created with mode 0600; device SQLite logs.

## 15. Multithreading
* `ThreadPool` (`std::thread`, `std::mutex`, `std::condition_variable`, `std::atomic`, `std::packaged_task`) — `Concurrency.h:95`.
* Parallel chain verification splits events into segments and checks boundaries after joining (`Integrity.cpp:82`); measured 2.4× speed-up on 8 threads.
* Parallel evidence batch verification (`EvidenceService::verifyBatch`).
* Background scheduler thread with `wait_for` and an atomic stop flag (`Platform.cpp:209`).
* `std::atomic` counters in `LiveMetrics` (`include/tlx/services/Analytics.h:70`).
* Safety rule: SQLite is only used under `Platform::mutex()`; workers get immutable copies. Tested by `concurrent_requests_preserve_financial_invariants` (8 threads, 200 transfers, balances conserved).

## 16. Design patterns
| Pattern | Where | Why |
|---|---|---|
| **Factory** | `TransactionFactory` (registry of creators) | one place decides the concrete class; Open/Closed |
| **Strategy** | `VerificationStrategy`: full / incremental / evidence | swap verification algorithms at runtime |
| **Observer** | `EventBus<DomainEvent>`; audit, notifications, metrics, integrity monitor (`Platform.cpp:143`) | engine does not know its listeners |
| Repository | `storage/Repositories.h`, `DocumentRepository<T>` | SQL kept out of business logic |
| Unit of Work | `UnitOfWork` | business change + chain event atomically |
| Dependency Injection (composition root) | `Platform` | tests swap `ManualClock`, temp dirs |
| Template Method | `canonicalJson()` calls virtual `writeTypeFields()` | fixed digest algorithm with a type-specific hook |
| Prototype | `clone()` | polymorphic copies |
| State machine | `TransactionStateMachine` | only documented transitions |
| Router / table-driven dispatch | `include/tlx/api/Router.h:41` | declarative permissions per route |

---

### How to demonstrate concepts live
* Polymorphism: open `Transactions.h`, then show `factory_builds_polymorphic_hierarchy_without_type_switches` in `tests/tlx/test_engine.cpp` — one loop over `vector<unique_ptr<FinancialTransaction>>`.
* Operator overloading and precision: `./build/tlx-tests money`.
* RAII rollback: `./build/tlx-tests fault_injection`.
* Templates and specialization: `Documents.h` and `Records.cpp`.
* Multithreading: `./build-release/tlx-bench --quick`, section 2.
