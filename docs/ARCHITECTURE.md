# TrustLedger X — Architecture

## 1. System context

```mermaid
flowchart LR
  subgraph Browser
    UI[React + TypeScript dashboard]
  end
  subgraph Host["Ledger host (untrusted for integrity)"]
    S[tetl-server<br/>C++17] --> DB[(trustledger.sqlite<br/>WAL)]
    S --> K[keys/: pii.key, org.key, backup.key]
    S --> DEV[(devices/*.sqlite<br/>simulated field devices)]
    S --> L[(financial_log.sqlite<br/>legacy TETL)]
  end
  subgraph Witness["Witness (separate trust domain)"]
    W[witness.key + witness-log.jsonl]
  end
  A[Auditor laptop<br/>tlx-verify] -. evidence package .-> A
  UI -- "/api/v2 (Bearer token)" --> S
  S -- "checkpoint request + consistency proof" --> W
  W -- "Ed25519 cosignature" --> S
  S -- "evidence JSON" --> A
```

In the demo the witness directory lives under the data directory for convenience. **In a real deployment it must live on another machine, volume or HSM-backed service** (`TLX_WITNESS_DIRS`); otherwise the host controls the witness too and rollback detection is lost.

## 2. Layers and libraries

| Library (CMake target) | Contents | Depends on |
|---|---|---|
| `tetl_util` | JSON, hex, time, SHA-256 helper, AES-256-GCM (`EncryptionManager`) — original code | OpenSSL |
| `tlx_foundation` | `core/` (Money, Result, EventBus, Paged, Concurrency, Clock, Errors), `crypto/` (Ed25519, PBKDF2, SecretBox, Merkle, ChainModel, EvidenceVerifier), `domain/` (Account, Ledger, transaction hierarchy, factory, security) | `tetl_util` — **no SQLite, no HTTP** |
| `tetl_core` | Original TETL logger (models, repositories, services, HTTP server, legacy routes) | `tetl_util`, SQLite |
| `tlx_platform` | `storage/` (Store, repositories, DocumentRepository<T>), `services/` (engine, auth, integrity, witness, evidence, forensics, sync, analytics, backup, platform), `api/` (Router, TlxApi) | foundation + core |

Executables: `tetl-server` (both APIs + static UI), `tlx` (CLI), `tlx-verify` (auditor tool — links **only** `tlx_foundation`; `otool -L` shows libcrypto as its only external library), `tlx-bench`, `tetl` (legacy CLI), `tlx-tests`, `tetl-tests`.

## 3. Domain model (class diagram)

```mermaid
classDiagram
  class FinancialTransaction {
    <<abstract>>
    +validate(LedgerView) virtual
    +postings(LedgerView)* vector~Posting~
    +applyToOriginal(orig, at) virtual
    +describe()* string
    +clone()* unique_ptr
    +subjectToLimits() bool virtual
    +canonicalJson() string
    +digest() string
    +transitionTo(state)
    +amend(amount, memo)
  }
  FinancialTransaction <|-- CreditTransaction
  FinancialTransaction <|-- DebitTransaction
  FinancialTransaction <|-- TransferTransaction
  FinancialTransaction <|-- CompensatingTransaction
  CompensatingTransaction <|-- RefundTransaction
  CompensatingTransaction <|-- ReversalTransaction
  class LedgerView { <<interface>> }
  LedgerView <|.. DbLedgerView
  class TransactionFactory { +create(spec) +create(json, actor) +create(kind, money, from, to, actor) +rehydrate(...) }
  TransactionFactory ..> FinancialTransaction : creates
  class Account { -Money balance -applyPosting() }
  class PostingEngine { +apply(JournalEntry, accounts)$ }
  PostingEngine ..> Account : friend
  class Money { -int64 minor -Currency c +operator+ - * == < }
  class VerificationStrategy { <<interface>> +run(ctx)* }
  VerificationStrategy <|-- FullVerification
  VerificationStrategy <|-- IncrementalVerification
  VerificationStrategy <|-- EvidencePackageVerification
  class CheckpointWitness { <<interface>> +cosign(req)* }
  CheckpointWitness <|-- DirectoryWitness
  class TlxException { <<abstract>> +code()* +httpStatus()* }
```

## 4. Key sequence — maker/checker transfer

```mermaid
sequenceDiagram
  participant O as Operator (UI)
  participant API as TlxApi/Router
  participant E as TransactionEngine
  participant DB as SQLite (one UnitOfWork)
  participant B as EventBus observers
  O->>API: POST /transactions (Idempotency-Key)
  API->>E: submit(spec, actor)
  E->>E: factory.create → validate() [virtual] → postings() [virtual] → limits
  E->>DB: insert txn (pending_approval) + chain "txn.submitted"
  DB-->>E: COMMIT
  E-->>B: publish (audit, notifications, metrics, integrity monitor)
  Note over O,E: Approver 1 and 2 sign digest with their Ed25519 keys (server-side, unlocked at login)
  O->>API: POST /transactions/{id}/execute
  API->>E: execute → re-validate → PostingEngine.apply (all-or-nothing)
  E->>DB: journal lines + account updates (optimistic version) + state + chain "txn.completed"
  DB-->>E: COMMIT (or ROLLBACK on any failure)
```

## 5. Data model (SQLite, migrations v1–v3)

| Table | Purpose | Protection |
|---|---|---|
| `tlx_accounts` | Balance, limits, status; holder name sealed with AES-GCM | `CHECK (kind='external' OR balance>=0)`; optimistic `version` |
| `tlx_transactions` | Lifecycle state, digest, version, idempotency key, sealed memo | Unique `(created_by, idempotency_key)` |
| `tlx_journal` | Double-entry lines | Append-only triggers |
| `tlx_chain` | Hash-chained events (seq included in hash) | Append-only triggers |
| `tlx_approvals` | Signed approval records | Immutable triggers; unique per (txn, version, approver) |
| `tlx_checkpoints` | Local copy of witness checkpoints | Signatures verified against pinned witness keys |
| `tlx_users`, `tlx_sessions` | PBKDF2 hashes, sealed signing seeds, SHA-256 of tokens | No plaintext secrets |
| `tlx_documents` | Incidents, verification runs, devices, envelopes, conflicts, sessions, disputes, notifications (JSON via `DocumentTraits<T>`) | — |
| `tlx_audit` | Observer-written audit trail with chain seq | — |
| `tlx_offline_events` | Merge result for every device event | Unique `(device, seq, hash)` |
| `tlx_policy_rules`, `tlx_settings` | Approval thresholds, durations | Changes recorded as `policy.updated` chain events |

Triggers stop accidental edits by application code; they are **not** a security boundary (an attacker with file access drops them — the forensic lab does exactly that).

## 6. Concurrency model
* One SQLite connection, one writer: the HTTP layer and the scheduler hold `Platform::mutex()` around each service call.
* `UnitOfWork` = one `BEGIN IMMEDIATE … COMMIT`; every business change and its chain event commit together.
* CPU-heavy work (chain re-hashing, batch evidence verification) runs on `ThreadPool` over **copies** of data; workers never touch SQLite.
* Background `std::thread` scheduler (condition variable, 1 s tick): due scheduled transactions, approval expiry, automatic witness checkpoint every 25 events, reconciliation every 60 s. Joined in `~Platform` before members are destroyed.
* Measured: 8 concurrent clients sustain ~2,770 transfers/s serialised; parallel chain verification is 2.4× faster on 8 threads (see `docs/benchmarks/RESULTS.md`).

## 7. Why C++17 and not C++20
All features used (`std::variant`, `std::optional`, `if constexpr`, structured bindings, SFINAE constraints, `std::invoke_result_t`) exist in C++17; lab machines and older Linux distributions ship C++17 compilers; concepts are emulated with traits + `static_assert` where they add value (`paginate`, `TransactionFactory::creatorFor`).

## 8. Backward compatibility
`/api/*` is the unchanged legacy contract; `/api/v2/*` is new. Existing databases open unchanged; the TrustLedger X database is separate (`data/tlx/trustledger.sqlite`) and versioned by `tlx_schema_migrations`.
