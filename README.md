# TrustLedger X

**Multi-Party Financial Transaction Provenance and Integrity Platform**

TrustLedger X is a C++17 financial ledger with a React/TypeScript dashboard. It follows a financial event from creation through multi-party approval, double-entry execution, tamper-evident recording, verification, dispute, compensation and independent audit, and it supports devices that keep working offline.

It grew out of an OOP course project, the *Tamper-Evident Financial Transaction Logger* (TETL). The original logger is preserved and still runs on `/api/*`.

> **Academic and research prototype — not a production banking system.** See [Security guarantees](#security-guarantees) and [Known limitations](#known-limitations) before relying on any property described here.

---

## Contents

* [Problem statement](#problem-statement)
* [Objectives](#objectives)
* [Architecture](#architecture)
* [Technology stack](#technology-stack)
* [Verified features](#verified-features)
* [OOP concepts and design patterns](#oop-concepts-and-design-patterns)
* [Installation and setup](#installation-and-setup)
* [Running](#running)
* [Testing](#testing)
* [Demonstration](#demonstration)
* [Security guarantees](#security-guarantees)
* [Known limitations](#known-limitations)
* [Future scope](#future-scope)
* [Documentation](#documentation)

---

## Problem statement

Financial records must be **correct** (accounting invariants hold), **attributable** (who authorised what), and **provably unaltered**. A plain log records events but cannot show that a powerful insider did not edit, delete, reorder or roll back history.

The original TETL project kept a single-account log, dispatched on an enum instead of using polymorphism, and stored its integrity key on the same machine it was meant to protect (`docs/BASELINE_AUDIT.md`).

## Objectives

* **Academic:** use core C++ and OOP concepts where they enforce real rules, not as decoration.
* **Engineering:** a complete, tested system where money is never created or lost by software errors, high-value actions need several independently signed approvals, and every change is tamper-evident.
* **Research:** evaluate offline finality for disconnected devices experimentally and report the results honestly.

## Architecture

```mermaid
flowchart LR
  UI[React dashboard] -->|JSON over HTTP, /api/v2| API[Router + permission table]
  API --> ENG[TransactionEngine<br/>polymorphic transactions]
  API --> SYNC[SyncService<br/>offline devices]
  API --> INT[IntegrityEngine<br/>verification strategies]
  API --> FOR[ForensicLab<br/>sandboxed attacks]
  API --> EVD[EvidenceService]
  ENG --> UOW[UnitOfWork]
  SYNC --> ENG
  UOW --> DB[(SQLite WAL<br/>accounts, journal,<br/>hash chain)]
  UOW --> BUS[EventBus observers<br/>audit, notifications,<br/>metrics, checkpoints]
  INT --> WIT[Witness checkpoints<br/>RFC 9162 proofs]
  EVD -->|evidence package| VER[tlx-verify<br/>independent auditor tool]
```

* **Libraries:** `tlx_foundation` (core, crypto, domain model, evidence verifier; no SQLite), `tlx_platform` (storage, services, HTTP routes), `tetl_core` (original logger).
* **Request flow:** request → authentication and per-route permission → service under a single-writer mutex → one SQLite transaction containing the business rows **and** the hash-chain event → commit → observers.
* The `tlx-verify` auditor tool links only `tlx_foundation`, so it cannot read the organisation's database.

Details: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Technology stack

| Layer | Technology |
|---|---|
| Backend | C++17, CMake ≥ 3.16, OpenSSL 3 (SHA-256, Ed25519, AES-256-GCM, PBKDF2), SQLite 3 (WAL) |
| HTTP | Small built-in HTTP/1.1 server (inherited from TETL), JSON API under `/api/v2` |
| Frontend | React 19, TypeScript, Vite, Tailwind CSS |
| Tests | Self-contained C++ test harness, Node `node:test` |
| CI | GitHub Actions (Ubuntu): Debug + Release builds and tests, frontend tests/typecheck/build, doc link check |

## Verified features

"Verified" means the feature is implemented, covered by automated tests, and was exercised in an independent audit against a disposable instance. The full matrix with file paths, routes and test names is [docs/audit/FEATURE_VERIFICATION_MATRIX.md](docs/audit/FEATURE_VERIFICATION_MATRIX.md).

### Financial transaction engine
* Accounts in INR, USD, EUR, GBP, JPY and KWD with ISO precision.
* **Money** is an integer minor-unit type: no floating point, checked overflow, and amounts finer than the currency allows are refused rather than rounded.
* Credit, debit and transfer transactions. Refunds and reversals are **new compensating transactions**; completed records are never edited.
* Scheduled transactions, idempotency keys, per-transaction and daily limits, account freeze/close, disputes, search/filter/pagination, CSV import, encrypted backups.
* Audited under concurrency:
  * 20 parallel identical requests → 1 transaction.
  * 10 parallel spends of the same balance → 1 succeeds.
  * 10 parallel executions → exactly one.

### Double-entry bookkeeping
* Every posting is a balanced journal entry applied by `PostingEngine` with the strong exception guarantee.
* External accounts make every currency sum to zero.
* Reconciliation checks balances against the journal.

### Multi-party authorization
* Roles admin, operator, approver and auditor, with permissions declared per route and enforced by the API. The 7 Nov audit checked the 68 routes of that time × 4 roles (no wrong allows or denials); the current 70 routes are exercised per role by `scripts/qa/api-acceptance.mjs` and the dashboard shares one page-permission table with the router guard (`frontend/src/lib/access.ts`).
* Threshold policy (default ≥ ₹50,000 → 2 approvals, ≥ ₹10,00,000 → 3).
* Approvals are **Ed25519 signatures bound to the transaction version and digest**. Amending a transaction invalidates them.
* Separation of duties: the creator cannot approve; operators cannot approve.
* Rejection needs a reason; approvals and pending items expire.

### Cryptographic integrity
* Every business change is recorded as a SHA-256 hash-chained event.
* Verification strategies: full verification (parallel), incremental verification, and evidence verification.
* RFC 9162 Merkle trees with inclusion and consistency proofs.
* Witness checkpoints: a witness refuses to cosign a smaller tree, a fork, or a history that does not extend the one it saw.
* **Rollback detection depends on witness placement** (see [Security guarantees](#security-guarantees)).

### Forensic investigation
* Ten tampering attacks run in a **disposable sandbox**, through the real engine: amount change, encrypted payload, deletion, back-dating, reordering, previous-hash edit, consistent rewrite, snapshot rollback, checkpoint tampering, compromised host. All ten are detected.
* Each incident lists findings, expected vs actual hashes, affected records, a timeline and evidence strength, and a Markdown report can be generated.
* Live investigation is read-only.

### Evidence verification
* Per-transaction evidence packages, with no personal data: Merkle inclusion proof, approvals, checkpoint and a signed manifest.
* The independent `tlx-verify` tool returns exit 0 for VERIFIED, 2 for VERIFIED_UNPINNED and 1 for FAILED.
* The auditor should obtain the witness and organisation keys **out of band**, not from the server being audited.

### Offline synchronization
* Simulated field devices keep their own Ed25519-signed, hash-linked logs.
* On reconnection the server merges idempotently and detects:
  * duplicates,
  * discontinuities,
  * equivocation (two signed events with one sequence number, which suspends the device),
  * overspending conflicts.
* Conflicts are **never resolved silently**: operators can see them; approvers or admins decide them.
* Devices receive signed finality receipts; recovery from lost receipts and interrupted syncs is covered by tests.

### Spending envelopes
Before a device goes offline, an approved ledger transfer can reserve funds in a per-device hold account (an application of the classic escrow / demarcation idea). Offline spends covered by the reservation are marked final on the device; others are provisional and merged only if funds allow.

The benchmark experiment ([docs/benchmarks/RESULTS.md](docs/benchmarks/RESULTS.md), §4) should be read carefully:
* **Zero refused promises under envelopes holds by construction**, because reservations never exceed the balance. The 60 trials verify the implementation; they do not measure an improvement.
* The comparison baseline (every offline spend promised, no limit) is **weak**.
* Reserving funds creates a **utilisation trade-off**: less value was applied, much of it because unused reservations were not returned before provisional spends were merged.
* The experiment **does not establish novelty**.

See [docs/audit/BENCHMARK_VALIDATION.md](docs/audit/BENCHMARK_VALIDATION.md) §4.

### Analytics
* Daily volume and failures, counts by type and state, approval delays, most active accounts.
* Six explainable risk-indicator rules: amount outlier, velocity, repeated payment, just-below-threshold pattern, rapid pass-through, failed-attempt burst. Each comes with the numbers that triggered it and is labelled as an indicator, not a fraud verdict.

### Dashboard
* 11 sections plus login, with role-aware navigation.
* Loading, empty and permission-error states; responsive layout.
* The session token is kept in `sessionStorage`; no keys in the browser.

## OOP concepts and design patterns

Each concept is mapped to real code with file and line references in [docs/CPP_CONCEPTS_GUIDE.md](docs/CPP_CONCEPTS_GUIDE.md) and audited in [docs/audit/OOP_ACADEMIC_AUDIT.md](docs/audit/OOP_ACADEMIC_AUDIT.md). Highlights:

* **Classes, encapsulation:** `Account` balance is private; only `PostingEngine` (a `friend`) can change it, and only with a balanced journal.
* **Inheritance and runtime polymorphism:** `FinancialTransaction` → Credit / Debit / Transfer / `CompensatingTransaction` → Refund / Reversal. The engine calls `validate()`, `postings()` and `applyToOriginal()` virtually; there is no switch on type.
* **Compile-time polymorphism:** overloaded `Money::parse`, `TransactionFactory::create`, `parse`/`toString` per enum.
* **Operator overloading:** `Money` arithmetic and comparison with currency and overflow checks.
* **Templates:**
  * `Result<T,E>` with a `Result<void,E>` specialisation;
  * `EventBus<T>`, `PagedResult<T>`, `BlockingQueue<T>`;
  * `DocumentRepository<T>` with `DocumentTraits<T>` specialisations;
  * SFINAE-constrained JSON integers.
* **RAII and memory:** `UnitOfWork` rollback, `SecureBytes` wiping, OpenSSL handles in `unique_ptr`, `shared_ptr`/`weak_ptr` only for the event-bus subscription lifetime.
* **Exceptions:** a typed hierarchy mapped to HTTP status with one virtual call.
* **Multithreading:** thread pool, parallel chain verification (≈2.4× on 8 threads), scheduler thread with condition variable and atomic stop flag.
* **Patterns:** Factory, Strategy, Observer, Repository, Unit of Work, Service Layer, composition-root dependency injection, Template Method, Prototype, State Machine, table-driven router.

## Installation and setup

Requirements:
* CMake ≥ 3.16 and a C++17 compiler (Clang or GCC).
* OpenSSL 3 and SQLite 3 development files.
* Node.js 22 (the build needs ≥ 20.19 / 22.12; the frontend tests need ≥ 22.18 for built-in TypeScript type stripping).

**On another laptop** (teammate kit, macOS / Ubuntu / Windows via WSL2): `bash scripts/setup-macos.sh` or `bash scripts/setup-linux.sh`, then `bash scripts/initialize-demo.sh` and `bash scripts/start-local.sh` — see [docs/TEAMMATE_SETUP.md](docs/TEAMMATE_SETUP.md). Each installation generates its own database, keys and passwords.

**Online (optional):** a separate, fresh demo copy can be published over HTTPS on Render with the included `Dockerfile` and `render.yaml`. See [docs/DEPLOY_RENDER.md](docs/DEPLOY_RENDER.md). Vercel cannot run the C++ server.

```bash
# macOS
brew install cmake openssl@3 sqlite node
# Debian / Ubuntu
sudo apt install cmake g++ libssl-dev libsqlite3-dev
```

Build:

```bash
cd backend
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
cd ../frontend
npm ci
npm run build
cd ..
```

## Running

**Quick development run** (data in `backend/data/tlx`, port 8080):

```bash
bash scripts/dev-backend.sh
```

On first start it seeds demo data. Demo users get **random passwords** written to `backend/data/tlx/demo-credentials.txt` (mode 0600). `seed-demo` also prints them unless `--quiet` is given, so run it privately. `seed-demo --public-demo` creates the same flows without the payment scheduled for +24 h, and only into a new, empty data directory.

**Separate instance** (recommended for demonstrations; it never touches the development data):

```bash
export DEMO_DIR="$HOME/tlx-demo-$(date +%Y%m%d-%H%M)"
cd backend
TLX_DATA_DIR="$DEMO_DIR" ./build/tlx seed-demo --quiet
TLX_DATA_DIR="$DEMO_DIR" TETL_PORT=8090 TLX_STATIC_DIR="$PWD/../frontend/dist" ./build/tetl-server
```

Ctrl+C or SIGTERM stops the server immediately: in-flight requests may finish (5 s grace), every worker thread is joined, then the database is closed.

**Persistent local use on a Mac** (only at `http://127.0.0.1:18080`; data under `~/Library/Application Support/TrustLedgerX`; one-time `scripts/init-local-trustledger.sh`, then `scripts/start-local-trustledger.sh` / Ctrl+C or `scripts/stop-local-trustledger.sh`; full-directory backups): see [docs/LOCAL_MAC_SETUP.md](docs/LOCAL_MAC_SETUP.md) and [docs/BACKUP_AND_RESTORE.md](docs/BACKUP_AND_RESTORE.md). Nothing is published to the network.

For frontend development with hot reload: keep a backend running and run `npm --prefix frontend run dev` (port 5173).

| Variable | Default | Meaning |
|---|---|---|
| `TLX_DATA_DIR` | `data/tlx` | Database, keys, devices, sandbox |
| `TLX_WITNESS_DIRS` | `<data>/witnesses/witness-1` | Comma-separated witness directories — **put them outside the attacker's reach** |
| `TLX_WITNESS_QUORUM` | `1` | Witness cosignatures required per checkpoint |
| `TLX_PII_KEY` | generated `keys/pii.key` | 64-hex AES-256 key for names and memos |
| `TLX_STATIC_DIR` | – | Serve the built dashboard (contained: only regular files under this directory; must not overlap the data directory) |
| `TLX_REQUIRE_EXISTING_KEYS` | off | `1` = fail closed: never create the database, keys, witness keys or device keys; refuse to start if any is missing or malformed (use for hosted and restored instances) |
| `TLX_HTTP_WORKERS` / `TLX_HTTP_MAX_QUEUE` | `16` / `64` | Worker threads / connections waiting for a worker (beyond: `503`) |
| `TLX_HTTP_TIMEOUT_MS` / `TLX_SHUTDOWN_GRACE_MS` | `10000` / `5000` | Whole-request read deadline / time in-flight requests get at shutdown |
| `TLX_ALLOW_DEVICE_ATTACK_SIMULATION` | off | `1` enables the cloned-device simulation, which writes a forged event into this instance's device log — disposable demo data only |
| `TETL_PORT` / `TETL_CORS_ORIGIN` | `8080` / `http://localhost:5173` | Server port / allowed browser origin |
| `TETL_ENCRYPTION_KEY[_FILE]`, `TETL_DB_PATH` | – | Original TETL logger (disabled if no key) |

| Binary | Purpose |
|---|---|
| `tetl-server` | HTTP server: `/api/v2`, legacy `/api`, static dashboard |
| `tlx` | CLI: `seed-demo [--public-demo] [--quiet]`, `status`, `verify [--no-record]`, `checkpoint`, `forensic`, `evidence export`, `backup`, `import`, `report audit`, `user add` |
| `tlx-verify` | Independent evidence verifier (no database code) |
| `tlx-bench` | Benchmarks and the offline-finality experiment |
| `tetl` | Original TETL CLI |

## Testing

```bash
cd backend
./build/tlx-tests        # TrustLedger X: 78 cases / 5,887 checks (incl. HTTP lifecycle, static-file security, login limits, permissions, fail-closed keys, audit regressions)
./build/tetl-tests       # original TETL suite: 147 checks (separate binary, no overlap)
cd ..
bash scripts/tests/test-backup-restore.sh "$PWD/backend/build/tlx"   # 42 checks, synthetic data in a temp dir
bash scripts/tests/test-local-e2e.sh      # 77 checks: real start/stop/init scripts on 127.0.0.1:18180, temp data (refuses the real data dir)
cd frontend
npm test                 # 16 tests
npm run typecheck
cd ..
TLX_PLAYWRIGHT=/path/to/playwright/index.mjs bash scripts/qa/run-qa.sh   # disposable instance on :18180: API acceptance, browser journeys, page survey, restart + cloned device
```

* **Last verified (macOS 27, Apple clang 17, and Ubuntu 24.04, GCC 13):** all suites pass in Debug and Release; the full Release suite passed 10 consecutive runs on macOS. The legacy suite passed 200 consecutive runs after a previously flaky check was fixed.
* **Sanitizers (Ubuntu 24.04, GCC 13):** the full `tlx-tests` suite runs clean under AddressSanitizer + UndefinedBehaviorSanitizer (no errors, no leaks) and under ThreadSanitizer (no data races; the HTTP lifecycle tests 25 consecutive times). ASan found one stack-use-after-scope in a test (`test_core.cpp`), now fixed. On macOS 27 the ASan and TSan runtimes do not start with this toolchain.

Benchmarks: `./build/tlx-bench --quick` (or full mode from a Release build). Measured results, methodology and caveats: [docs/benchmarks/RESULTS.md](docs/benchmarks/RESULTS.md) and [docs/audit/BENCHMARK_VALIDATION.md](docs/audit/BENCHMARK_VALIDATION.md). These are single-laptop, synthetic, warm-cache measurements (≈2,600 transfers/s single writer, p50 ≈ 0.25 ms).

## Demonstration

**Demo runbook (use this):** [docs/MAAM_DEMO_RUNBOOK.md](docs/MAAM_DEMO_RUNBOOK.md). Presentation background: [docs/PRESENTATION_WALKTHROUGH.md](docs/PRESENTATION_WALKTHROUGH.md). Step-by-step script: [docs/DEMO_GUIDE.md](docs/DEMO_GUIDE.md). In short:
1. Sign in as operator; open an account; credit, debit, transfer; show the journal and hash chain.
2. Create a ₹60,000 transfer; approve it as approver1 and approver2 (signed, version-bound); execute it.
3. Show that operators cannot approve: the UI and the API both return 403/409.
4. As auditor, run full and incremental verification; run a sandboxed "consistent rewrite" attack; open the forensic report.
5. Export an evidence package and verify it with `tlx-verify` using keys obtained beforehand; edit one digit and watch it fail.
6. Register an offline device, issue a spending envelope, record a spend while disconnected, reconnect and sync; conflicts are resolved by an approver.
7. Show the analytics risk indicators.

Screenshots are not included in the repository.

## Security guarantees

What the implementation provides (details and threat model: [docs/SECURITY_ARCHITECTURE.md](docs/SECURITY_ARCHITECTURE.md), [docs/audit/SECURITY_AUDIT.md](docs/audit/SECURITY_AUDIT.md)):

* **Edits, deletions, reordering and back-dating** of recorded events are detected by the hash chain and the ledger↔chain cross-check.
* **Rollback, snapshot replacement and consistent rewrites are detected only against a trusted witness the attacker cannot write.**
  * Hashing alone cannot detect them: an attacker can recompute every hash.
  * In the default configuration the witness is a directory **on the same machine**. An attacker who can write the data directory can restore an old database **and** truncate the witness log, and verification then passes (reproduced: [docs/audit/evidence/probe_rollback.cpp](docs/audit/evidence/probe_rollback.cpp)).
  * A same-machine witness therefore **does not** provide independent rollback protection. Place witnesses on another machine or account and pin their public keys out of band.
* **Approvals:** Ed25519 signatures over the version and digest; separation of duties enforced by the server.
* **Secrets:**
  * Passwords hashed with PBKDF2-HMAC-SHA256.
  * Session tokens are 256-bit random values, stored hashed.
  * Names and memos sealed with AES-256-GCM.
  * Keys are generated at first run with mode 0600 (exclusive create, never overwritten); none are in the source or the browser.
  * New directories are 0700 and databases, backups, reports, logs of witnesses and credentials 0600, independent of the umask.
  * `TLX_REQUIRE_EXISTING_KEYS=1` refuses to start on a directory with missing or malformed keys, witness state or device state instead of generating replacements.
* **Public-facing hardening:** static files are contained to the dashboard directory (absolute, encoded, traversal and symlink paths are refused); logins are throttled per account name and globally (HTTP 429) with password hashing outside the global lock; the HTTP server has a bounded worker pool, read deadlines and a clean SIGINT/SIGTERM shutdown.
* **Evidence packages** verify offline with pinned keys.

## Known limitations

* **Witness:**
  * The default witness is co-located (see above).
  * There is no network witness service.
  * Witness "pinning" uses the key found in the witness directory.
* **Not implemented:** TLS (the server binds to 127.0.0.1 by default and is meant for use on this machine; the optional hosted container listens on 0.0.0.0 behind Render's HTTPS proxy), multi-factor authentication, key rotation for organisation, PII and backup keys.
* **Login throttling** is per account name and global, not per client IP (on a loopback-only server every client is 127.0.0.1). A flood can delay logins (signed-in users keep working).
* **Server-held keys:** approver signing keys are unsealed into server memory during a session.
* **Devices are simulated** in-process, with their keys on the server. There is no real device client.
* **Single SQLite writer** behind a global mutex (logins now hash passwords outside it).
* **HTTP server:** a small hand-written HTTP/1.1 subset (one request per connection, no chunked request bodies), bounded and loopback-only, but not a hardened production server.
* **Permissions:** only newly created state is made private; existing directories (e.g. older development data) keep their modes.
* **Smaller gaps:**
  * The scheduler does not re-check approval validity at execution time.
  * The server does not enforce envelope expiry.
  * Conflict-resolution status updates are not in the same unit of work.
  * `seed-demo` prints passwords unless `--quiet` is used.
* **Not implemented:** FX conversion, frontend component tests, ESLint configuration.
* The **offline experiment** has the limitations described under [Spending envelopes](#spending-envelopes).

## Future scope

* A network witness service with k-of-n witnesses across organisations, and out-of-band key pinning.
* TLS, MFA and per-client rate limiting at a front proxy; key rotation workflows.
* Client-side (WebCrypto) approval signing, and a real mobile device client.
* A multi-writer database backend.
* Sanitizer-clean CI (ASan/TSan) and frontend component tests.
* A fairer offline experiment: online spending during the offline window, staggered sync, and limit-without-reservation baselines.

## Documentation

| Document | Contents |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Layers, diagrams, data model, concurrency |
| [docs/API.md](docs/API.md) | All `/api/v2` endpoints and permissions |
| [docs/SECURITY_ARCHITECTURE.md](docs/SECURITY_ARCHITECTURE.md) | Trust model, guarantees and limits, tested attacks |
| [docs/SYNC_PROTOCOL.md](docs/SYNC_PROTOCOL.md) | Offline protocol and consistency model |
| [docs/CPP_CONCEPTS_GUIDE.md](docs/CPP_CONCEPTS_GUIDE.md) | C++/OOP concepts with file and line references |
| [docs/FEATURE_INVENTORY.md](docs/FEATURE_INVENTORY.md) | Features and how to demonstrate them |
| [docs/PROJECT_HANDBOOK.md](docs/PROJECT_HANDBOOK.md) | **Everything in one place:** architecture, every feature, roles, database, OOP design, tests, performance, every known flaw, glossary, likely questions |
| [docs/MAAM_DEMO_RUNBOOK.md](docs/MAAM_DEMO_RUNBOOK.md) | **Demo runbook:** 20 steps with page, role, action, expected result and what to explain |
| [docs/DEPLOY_RENDER.md](docs/DEPLOY_RENDER.md) | Publish a separate fresh demo online (Docker + Render): steps, free-plan behaviour, security differences, how it was verified |
| [docs/TEAMMATE_SETUP.md](docs/TEAMMATE_SETUP.md) | Build and run on another laptop (macOS, Ubuntu, Windows via WSL2) with freshly generated data |
| [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | Common setup and runtime problems |
| [docs/PRESENTATION_WALKTHROUGH.md](docs/PRESENTATION_WALKTHROUGH.md) | 15–20 minute presentation: architecture, OOP design with source references, live demo order, test results, limitations |
| [docs/DEMO_GUIDE.md](docs/DEMO_GUIDE.md) | Step-by-step demo script |
| [docs/LOCAL_MAC_SETUP.md](docs/LOCAL_MAC_SETUP.md) | Local-only use on a Mac at 127.0.0.1:18080: build, one-time initialisation, start/stop, backups, limitations |
| [docs/BACKUP_AND_RESTORE.md](docs/BACKUP_AND_RESTORE.md) | In-app DB-only backups vs. full cold backups; backup and restore scripts |
| [docs/PROJECT_REPORT.md](docs/PROJECT_REPORT.md) | Project report |
| [docs/VIVA_QA.md](docs/VIVA_QA.md) | Viva questions and answers |
| [docs/BASELINE_AUDIT.md](docs/BASELINE_AUDIT.md) | Audit of the original TETL project |
| [docs/benchmarks/RESULTS.md](docs/benchmarks/RESULTS.md) | Measured performance and experiment |
| [docs/audit/](docs/audit/FEATURE_VERIFICATION_MATRIX.md) | Independent audit: feature matrix, security audit, OOP audit, benchmark validation |
| [PROJECT_SUMMARY.md](PROJECT_SUMMARY.md) | Original TETL team documentation; the original single-file program is in `legacy/` |

## License

Proprietary — all rights reserved. See [LICENSE](LICENSE).
