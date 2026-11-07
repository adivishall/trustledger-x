# Viva Preparation — 62 Questions and Answers

## A. Basic OOP
**1. What is a class and an object in this project?** A class is a blueprint (`Account`, `FinancialTransaction`); an object is one instance, e.g. the account `ACC-1a2b…` loaded from the database for one request.

**2. What is encapsulation? Give an example.** Hiding state behind controlled operations. `Account::m_balance` is private with no setter; only the `PostingEngine` (a friend) changes it, and only while applying a balanced journal.

**3. Why is `friend` acceptable here when it "breaks" encapsulation?** It grants access to exactly one class whose only job is applying balanced journals. It narrows write access rather than widening it — the alternative, a public `setBalance`, would let any code change money.

**4. What is abstraction?** Exposing what an object does, not how. The engine sees `FinancialTransaction::postings()`; it does not know how a refund computes its legs.

**5. What is inheritance and where do you use it?** Deriving a class from another to reuse and specialise behaviour: `RefundTransaction` → `CompensatingTransaction` → `FinancialTransaction`; also exception, strategy, witness and clock hierarchies.

**6. Why is scheduling not a subclass?** Any transaction type can be scheduled; making it a subclass would multiply classes (ScheduledTransfer, ScheduledRefund…). It is an attribute plus a scheduler service — composition.

**7. What is the difference between composition and inheritance?** Composition = "has a" (Platform has a TransactionEngine); inheritance = "is a" (a Refund is a FinancialTransaction). Prefer composition when behaviour varies independently.

## B. Polymorphism
**8. Runtime vs compile-time polymorphism?** Runtime: virtual functions resolved through the vtable at runtime (`txn->postings(view)`). Compile-time: overloads/templates chosen by the compiler (`Money::parse` overloads, `Result<T>`).

**9. Show a place where runtime polymorphism replaced a switch.** In the original project, processing used an `enum TransactionType`. Now `TransactionEngine::executeLoaded` calls `validate`, `postings` and `applyToOriginal` virtually — there is no switch on the kind anywhere in the engine.

**10. What is a pure virtual function?** `virtual std::vector<Posting> postings(...) const = 0;` — makes the class abstract; every concrete subclass must implement it.

**11. Why must the base class destructor be virtual?** Objects are deleted through `unique_ptr<FinancialTransaction>`; without a virtual destructor the derived destructor would not run (undefined behaviour).

**12. What is object slicing and how do you avoid it?** Copying a derived object into a base object loses the derived part. The base copy constructor is protected and copy assignment deleted; copies are made with the virtual `clone()`.

**13. What does `override` and `final` do?** `override` makes the compiler check the signature matches a base virtual; `final` forbids further derivation (e.g. `CreditTransaction final`).

**14. What is the Template Method pattern in your code?** `canonicalJson()` is non-virtual and fixes the digest format; it calls the virtual hook `writeTypeFields()` so refunds/reversals add `originalTransactionId`.

## C. Operator overloading and Money
**15. Why not use `double` for money?** Binary floating point cannot represent 0.10 exactly; 0.1+0.2 ≠ 0.3. We store integer minor units (paise).

**16. Which operators does Money overload?** `+ - unary- * += -= == != < > <= >=` and `<<`.

**17. What happens when you add INR and USD?** `CurrencyMismatchException`. Equality across currencies returns false; ordering across currencies throws because it is meaningless without an FX rate.

**18. How is overflow handled?** `__builtin_add_overflow` / `__builtin_mul_overflow` (with a portable fallback) throw `ValidationException`.

**19. What does "1.005 INR" do?** Rejected — INR has two decimal places and the system refuses to round. JPY allows 0 decimals, KWD 3.

## D. Templates
**20. What is `Result<T,E>` and why use it?** A type holding either a value or a typed error (`std::variant`). Used where failure is expected, e.g. each CSV row, so a bad row is reported without exceptions.

**21. What is template specialization? Give your example.** Providing a specific implementation for a type. `Result<void,E>` is a full specialization (no value to store). `DocumentTraits<Incident>` etc. are specializations telling the generic repository how to store each type.

**22. What happens if you use `DocumentRepository<Foo>` without traits?** Compile error: the primary `DocumentTraits` template is declared but never defined.

**23. How do you constrain templates in C++17?** Type traits + `static_assert`/`enable_if` (`paginate` rejects non-random-access containers; `json::Value(I)` accepts only non-bool integral types).

**24. What bug did the constrained JSON constructor fix?** `Value(std::stoll(x))` was ambiguous on Linux because `int64_t` is `long` while `stoll` returns `long long`. One SFINAE-constrained integral constructor resolves it on all platforms.

**25. What is `EventBus<T>`?** A generic, thread-safe publish/subscribe channel (Observer pattern) used for `DomainEvent`.

## E. Constructors, RAII, memory
**26. Name the special member functions.** Default ctor, copy ctor, copy assignment, move ctor, move assignment, destructor.

**27. Why is `Ed25519KeyPair` move-only?** Copying a private key multiplies secrets in memory; moving transfers ownership.

**28. What is RAII? Example?** Resource lifetime bound to object lifetime: `UnitOfWork` rolls back the SQLite transaction in its destructor unless committed; `SecureBytes` wipes key bytes when destroyed.

**29. unique_ptr vs shared_ptr — where and why?** `unique_ptr` for single owners (services, transactions). `shared_ptr`/`weak_ptr` only in `EventBus`, because the bus and a subscription token have independent lifetimes.

**30. How do you avoid dangling observers?** The `Subscription` token unsubscribes in its destructor; it holds a `weak_ptr` to the bus, so even if the bus dies first nothing dangles.

**31. What is the strong exception guarantee and where is it?** If an operation fails, state is unchanged. `PostingEngine::apply` computes all new balances on copies first and only mutates accounts after every check passed.

## F. Exceptions
**32. Why an exception hierarchy instead of error strings?** Catch sites can be precise (engine catches `TransactionException` to mark a transaction Failed, but not `StorageException`), and the API gets the HTTP status with one virtual call.

**33. Do you ever swallow exceptions?** No. Observer failures are collected by `EventBus::publish` and logged; scheduler errors are stored and shown on the dashboard.

## G. STL and multithreading
**34. Name STL containers you used and why.** `map` (ordered state table, deterministic output), `unordered_map` (factory registry lookup), `set` (distinct approvers), `deque` (sliding window), `queue` (thread pool), `variant`, `optional`.

**35. How does parallel verification work?** Events are split into segments; each worker re-hashes its segment and checks internal links; after `future.get()` the main thread checks the segment boundaries. Measured 2.4× faster on 8 threads for 250,000 events.

**36. Why not 8× speed-up?** Memory bandwidth, thread start/join cost, and some of the work being sequential. We report the measured number.

**37. How do you prevent data races on SQLite?** Only one thread uses the connection at a time (`Platform::mutex()`); worker threads receive copies of data and never touch the database.

**38. What is a condition variable used for?** `BlockingQueue::pop` waits until an item exists; the scheduler waits for its interval or a stop signal.

**39. How is the scheduler thread shut down safely?** `~Platform` sets an atomic stop flag, notifies the condition variable and joins the thread before any member is destroyed.

## H. Design patterns
**40. Explain your Factory.** `TransactionFactory` maps kind names to creator functions; it is the only place that knows concrete classes. A new type is added by registering a creator — Open/Closed principle.

**41. Explain your Strategy.** `VerificationStrategy` with Full, Incremental and EvidencePackage implementations, selected at runtime by name.

**42. Explain your Observer.** After a commit, one `DomainEvent` reaches audit, notification, analytics and integrity-monitor subscribers; the engine does not know they exist.

**43. What is the Unit of Work?** One object that groups repository writes and the chain event into one SQLite transaction and publishes events only after commit.

## I. Cryptography
**44. What is a hash function and which one?** A function producing a fixed-size fingerprint where finding collisions is infeasible; SHA-256.

**45. How does the hash chain detect tampering?** Each event's hash covers its contents and the previous hash; changing any event changes its hash and breaks the next link.

**46. Can hashing prevent deleting the whole database or restoring an old copy?** No. An attacker can recompute every hash. Detection needs an anchor the attacker cannot rewrite — a witness checkpoint held somewhere the attacker cannot write. In our demo the witness directory is on the same machine, so an attacker with file access could truncate the witness log too and the rollback would go unnoticed (we reproduced this). That is why production needs the witness on another machine or account and its public key pinned out of band (printed, or held by the auditor).

**47. What is a Merkle tree and an inclusion proof?** A binary hash tree; an inclusion proof gives the O(log n) sibling hashes needed to recompute the root from one leaf — used in evidence packages.

**48. What is a consistency proof?** Proof that a tree of size m is a prefix of a tree of size n; witnesses check it before signing, so they refuse rollbacks and rewrites.

**49. What is a digital signature and why Ed25519?** Proof made with a private key that anyone can check with the public key. Ed25519 is fast, has small keys/signatures, and avoids nonce-misuse pitfalls.

**50. What exactly does an approver sign?** Transaction id, version, SHA-256 digest of the canonical transaction, approver id, decision, signing and expiry time, and hash of the comment.

**51. Why does amending a transaction void approvals?** The version and digest change; old signatures cover the old digest.

**52. HMAC vs digital signature?** HMAC uses one shared secret (anyone who can verify can also forge); signatures separate signing (private) from verifying (public), so auditors need no secret.

**53. How are passwords stored?** PBKDF2-HMAC-SHA256, 120,000 iterations, per-user salt; compared in constant time.

## J. SQLite and ledgers
**54. What is double-entry bookkeeping?** Every movement has equal debits and credits; we additionally keep External accounts so each currency's balances sum to zero.

**55. How is a transfer atomic?** All journal lines, account updates, state change and chain event are in one SQLite transaction; any failure rolls back all of it.

**56. Why WAL mode?** Readers do not block the writer and crashes are recoverable.

**57. How do idempotency keys work?** `(creator, key)` is unique; the same key with the same request returns the original transaction; the same key with a different request is a conflict.

## K. Distributed synchronisation
**58. Can timestamps order events across offline devices?** No — clocks drift and can be manipulated. We order per device with hash chains and use `baseServerSeq` for causality; the server assigns the final order.

**59. What is equivocation and how do you detect it?** A device signing two different events with the same sequence number. The two valid signatures are a self-contained proof; the device is suspended.

**60. What are spending envelopes and their trade-off?** Funds are moved to a per-device hold account before going offline, so spends within them are final. Zero refused promises follows by construction (envelopes never exceed the balance); our 60 trials verify that the implementation keeps this guarantee — they do not measure an improvement. Without any per-device limit, 29–427 promised spends (totals over 20 trials) could not be applied. The 6–13% lower value applied in our first experiment comes mostly from not returning unused envelope money before merging provisional spends. Reserving funds really pays off when online spending continues while devices are offline — a case our experiment does not yet model. This is the classic escrow/demarcation trade-off.

## L. Trade-offs
**61. Biggest limitation?** The default witness lives on the same machine for demo convenience, so rollback detection holds only against an attacker who cannot touch the witness directory; real deployments must place it elsewhere and pin its key out of band. Also: approver signing keys live in server memory during a session, devices are simulated (their keys are on the server), and there is no TLS, MFA or key rotation.

**62. Why C++17?** Every feature used exists in C++17, and it matches lab toolchains; concepts are emulated with traits.
