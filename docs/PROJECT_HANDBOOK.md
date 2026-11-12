# TrustLedger X: Complete Project Handbook

A single document that explains every part of TrustLedger X: what it is, how it is built, every feature, how each is tested, and every known flaw and limitation. It describes the code as of 12 November 2026.

---

## Contents

1. [What TrustLedger X is](#1-what-trustledger-x-is)
2. [How to run it (summary)](#2-how-to-run-it-summary)
3. [Architecture](#3-architecture)
4. [Technology stack](#4-technology-stack)
5. [Users, roles and permissions](#5-users-roles-and-permissions)
6. [Money and accounts](#6-money-and-accounts)
7. [Transactions and their lifecycle](#7-transactions-and-their-lifecycle)
8. [Double-entry accounting](#8-double-entry-accounting)
9. [Multi-party approval](#9-multi-party-approval)
10. [Refunds, reversals and disputes](#10-refunds-reversals-and-disputes)
11. [Cryptographic integrity: hash chain, Merkle trees, witnesses](#11-cryptographic-integrity)
12. [Forensic laboratory](#12-forensic-laboratory)
13. [Evidence packages and independent verification](#13-evidence-packages)
14. [Offline synchronisation and spending envelopes](#14-offline-synchronisation)
15. [Analytics and risk indicators](#15-analytics-and-risk-indicators)
16. [Audit trail, notifications, reports](#16-audit-trail-notifications-reports)
17. [Backups, restore and CSV import](#17-backups-restore-and-csv-import)
18. [Security hardening](#18-security-hardening)
19. [The dashboard, page by page](#19-the-dashboard-page-by-page)
20. [Database design](#20-database-design)
21. [C++ object-oriented design](#21-c-object-oriented-design)
22. [The original TETL logger (v1)](#22-the-original-tetl-logger-v1)
23. [Testing](#23-testing)
24. [Performance](#24-performance)
25. [Every known flaw and limitation](#25-every-known-flaw-and-limitation)
26. [Glossary](#26-glossary)
27. [Likely questions and short answers](#27-likely-questions-and-short-answers)

---

## 1. What TrustLedger X is

TrustLedger X is a **financial ledger that can prove its own history**. It started as a single-account "tamper-evident transaction logger" (the original TETL project) and grew into a multi-account system that follows each payment through its whole life:

> request → validation → multi-person approval → balanced double-entry posting → hash-chained record → witness-signed checkpoint → verification and reconciliation → (dispute / refund / reversal) → independently verifiable evidence

**Problem it addresses:** in a financial system, three things must hold:

| Property | Meaning |
|---|---|
| **Correct** | Money is never created or lost; every movement balances |
| **Authorised** | No single person can move large sums alone |
| **Provable** | An outsider can check that history was not quietly altered |

**What it guarantees, honestly:** tamper **evidence**, not tamper **prevention**. If someone edits the database, verification detects it. Detecting a full rollback or a wholesale replacement also needs a witness that the attacker does not control. In this local setup the witness runs on the same laptop, so it demonstrates the mechanism without giving that independence (§25).

It is an **academic prototype**, not production banking software.

---

## 2. How to run it (summary)

* **Your own laptop:** unzip the teammate kit, then run, in order:
  1. `bash scripts/setup-macos.sh` (Linux/WSL2: `bash scripts/setup-linux.sh`)
  2. `bash scripts/initialize-demo.sh`
  3. `bash scripts/start-local.sh`

  Then open <http://127.0.0.1:18080>. Full steps: `docs/TEAMMATE_SETUP.md`. Problems: `docs/TROUBLESHOOTING.md`.
* **Stop:** Ctrl+C, or `bash scripts/stop-local.sh`.
* **Users:** `admin`, `operator`, `approver1`, `approver2`, `auditor`. The passwords are random per installation, written once to `demo-credentials.txt` in the data folder.
* **Demo script:** `docs/MAAM_DEMO_RUNBOOK.md`.

---

## 3. Architecture

```
Browser (React dashboard)
   │  HTTP + JSON, bearer token, same origin
   ▼
tetl-server (C++17)  — binds to 127.0.0.1 only
   ├─ static files: the built dashboard (frontend/dist), with path-traversal protection
   ├─ /api/v2/*  → TlxApi (70 routes)  → Platform (services)
   └─ /api/*     → original TETL logger (disabled unless it has its own key)

Platform (composition root, backend/src/tlx/services/Platform.cpp)
   ├─ AccountService, TransactionEngine     accounts, transactions, approvals, disputes, scheduler
   ├─ AuthService + LoginRateLimiter        users, passwords, sessions, signing keys
   ├─ IntegrityEngine, ReconciliationService hash chain verification, balances
   ├─ WitnessCoordinator                    Merkle checkpoints signed by witnesses
   ├─ ForensicLab                           tamper simulations in disposable sandboxes
   ├─ EvidenceService                       exportable proof packages
   ├─ SyncService + DeviceNode              simulated offline devices
   ├─ AnalyticsService + LiveMetrics        dashboards, risk indicators
   ├─ BackupService                         encrypted backup, CSV import, audit report
   └─ EventBus observers                    audit trail, notifications, metrics, checkpoint trigger
        │
        ▼
SQLite database (WAL, one writer) + key files + witness log + device logs
```

**One request, end to end (a transfer):**
1. The browser sends `POST /api/v2/transactions` with a bearer token.
2. `TlxApi` checks that the user's role has `create_transaction`.
3. `TransactionFactory` builds the right subclass, here `TransferTransaction`.
4. `TransactionEngine::submit` validates it, checks limits and asks the approval policy how many signatures are needed. Below the threshold it executes immediately; above, it waits in `pending_approval`.
5. Execution happens inside a `UnitOfWork` (one SQLite transaction). The `PostingEngine` applies a balanced journal entry to the accounts, and a hash-chained event is appended.
6. Observers react: an audit-trail line is written, notifications are created, live metrics update, and a witness checkpoint becomes due after enough events.

**Data on disk** (data directory, permissions 0700/0600):

| Path | Contents |
|---|---|
| `trustledger.sqlite` (+ `-wal`, `-shm`) | The database |
| `keys/pii.key` | AES-256 key that encrypts names and memos |
| `keys/org.key` | Organisation Ed25519 signing key (signs evidence) |
| `keys/backup.key` | Key for in-app encrypted backups |
| `witnesses/witness-1/` | Witness key, public key, checkpoint log |
| `devices/` | One key and one SQLite log per simulated device |
| `sandbox/`, `reports/`, `backups/`, `exports/` | Forensic sandboxes, audit reports, backups, evidence |
| `<data>.key-fingerprints.sha256` | SHA-256 of every key file, written at initialisation; the server refuses to start if a key changes |

---

## 4. Technology stack

| Layer | Technology |
|---|---|
| Backend language | C++17 (Clang on macOS, GCC on Linux), built with CMake ≥ 3.16 |
| Cryptography | OpenSSL 3: SHA-256, Ed25519 signatures, AES-256-GCM encryption, PBKDF2-SHA256 (120,000 iterations) |
| Database | SQLite 3 in WAL mode, single writer |
| HTTP | Small built-in HTTP/1.1 server: worker-thread pool, bounded queue, timeouts, graceful shutdown |
| Frontend | React 19, TypeScript, Vite, Tailwind CSS, Lucide icons; charts are hand-written SVG (no chart library) |
| Tests | Custom C++ test harness (`tlx-tests`, `tetl-tests`), shell end-to-end scripts, Node `node:test`, Playwright browser journeys |
| Platforms | macOS (Apple Silicon tested), Ubuntu 22.04/24.04 (24.04 tested), Windows only through WSL2 |

---

## 5. Users, roles and permissions

Every API route requires a permission. The server checks it on every request; the dashboard only hides what you cannot use (`frontend/src/lib/access.ts`). Defined in `backend/src/tlx/domain/Security.cpp`.

| Permission | admin | operator | approver | auditor |
|---|:-:|:-:|:-:|:-:|
| manage_users, manage_policy | ✓ | | | |
| open_account | ✓ | ✓ | | |
| manage_accounts (freeze, close, limits) | ✓ | | | |
| create_transaction | | ✓ | | |
| execute_transaction | | ✓ | | |
| approve_transaction | | | ✓ | |
| view_transactions | ✓ | ✓ | ✓ | ✓ |
| manage_disputes | ✓ | ✓ | | |
| verify_integrity, run_forensics | ✓ | | | ✓ |
| export_evidence | ✓ | ✓ | | ✓ |
| manage_devices | ✓ | ✓ | | |
| resolve_conflicts | ✓ | | ✓ | |
| view_audit | ✓ | | | ✓ |
| view_analytics | ✓ | ✓ | ✓ | ✓ |

**Separation of duties:**
* operators create and execute but cannot approve;
* approvers sign but cannot execute;
* the creator of a transaction can never approve it, even with both roles;
* admins manage users, policy and accounts but neither create nor approve transactions.

**Login:**
* Passwords are hashed with PBKDF2.
* Each user also has an Ed25519 signing key, sealed under their password and unlocked at login.
* Sessions last 8 hours; logout invalidates the token.
* The browser keeps only the session token, in `sessionStorage`.
* Login throttling: 5 wrong passwords within 15 minutes lock that username for 60 seconds, doubling up to 15 minutes. There is also a global limit (burst 20, then 30 per minute) and at most 4 password checks at once.

---

## 6. Money and accounts

**Money** (`backend/include/tlx/core/Money.h`):
* an **integer number of minor units** (paise, cents);
* never a floating-point number;
* arithmetic is overflow-checked;
* precision follows ISO 4217: INR/USD/EUR/GBP have 2 decimals, JPY 0, KWD 3;
* an amount more precise than its currency allows (₹12.345) is **rejected**, not rounded;
* the API only accepts amounts as strings (`"1250.50"`); a JSON number is rejected with 400.

**Account kinds:**

| Kind | Purpose |
|---|---|
| Customer | Normal accounts (`ACC-…`) |
| External | One per currency (`EXT-INR`, …): represents money entering or leaving the system, so every currency sums to zero |
| Internal / envelope hold | `HLD-<device>-<currency>`: money reserved for an offline device; system-managed, cannot be used directly |

**Account operations:**
* **Open:** holder name and currency. The name is encrypted at rest with AES-256-GCM; the chain stores only its hash.
* **Search:** by ID or holder name. Names are decrypted in memory to search, because the database cannot search ciphertext.
* **Freeze / unfreeze:** freezing blocks **debits**; credits are still accepted (by design).
* **Close:** permanent, and only at zero balance.
* **Limits:** a per-transaction limit and a daily debit limit (UTC day).

---

## 7. Transactions and their lifecycle

**Kinds**, each a C++ subclass of `FinancialTransaction`:

| Kind | Money flow |
|---|---|
| Credit | External → customer (deposit) |
| Debit | Customer → External (withdrawal) |
| Transfer | Customer → customer (same currency) |
| Refund | Partial or full return of a completed transaction (a new transaction) |
| Reversal | Exact mirror of a completed transaction (a new transaction) |

**States** (`TransactionStateMachine`; any other transition throws):

```
draft → pending_validation → pending_approval → approved → processing → completed
                          ↘ approved (small amounts)   ↘ scheduled → processing
pending_approval → rejected | expired | cancelled
approved → scheduled | cancelled | expired
scheduled → cancelled | expired (approvals lapsed before the due time)
processing → failed
completed → disputed | reversed;  disputed → completed | reversed
```

**Other behaviour:**
* **Validation** happens at submission **and again at execution**, so a balance that changed in between is caught.
* **Failed transactions** (insufficient funds, frozen account, limit) are recorded as `failed` with the reason, and no balance changes.
* **Idempotency:** an `Idempotency-Key` header (or body field) means a retry returns the original transaction instead of creating a second one. The same key with a different request gets a 409 conflict. Keys are scoped per creator.
* **Scheduled transactions:** `scheduledFor` (must be in the future). A background scheduler executes them when due. If the transaction needed approval, the scheduler **re-checks** that the approvals are still valid; if they lapsed, it marks the transaction `expired` and posts nothing.
* **Search and filters:** state, kind, account, date range and transaction-ID search, with pagination (up to 200 per page).

---

## 8. Double-entry accounting

* Every movement is a **journal entry** with balanced legs: total debits = total credits. A transfer of ₹400 is debit source ₹400 / credit destination ₹400; a credit is debit External / credit customer.
* `PostingEngine::apply` changes all accounts in memory first and only commits if everything succeeds: the strong exception guarantee.
* A `UnitOfWork` puts the journal lines, the account balances, the transaction state and the hash-chain event into **one SQLite transaction**. A crash in the middle leaves nothing half-done, which is tested with injected faults at three points.
* **Reconciliation** (`ReconciliationService`) checks that every account balance equals the sum of its journal lines and that every currency sums to zero across all accounts, including External.
* **Concurrency:** one writer at a time behind a platform lock, plus account version numbers. In tests, 20 simultaneous transfers against a ₹1,000 balance → exactly 10 succeed and the balance never goes negative.

---

## 9. Multi-party approval

* **Policy** (admin-editable): a rule per currency and amount threshold. The defaults are:

  | Currency | From | Approvals |
  |---|---|---|
  | INR | ₹50,000 | 2 |
  | INR | ₹10,00,000 | 3 |
  | USD, EUR, GBP | 1,000 | 2 |
  | JPY | ¥150,000 | 2 |
  | KWD | 300 | 2 |

  The highest matching rule wins.
* **Signing:** each approver's Ed25519 key signs a message that binds:
  * the transaction ID,
  * its **version** and SHA-256 **digest** of the canonical transaction,
  * the approver,
  * the decision,
  * timestamps,
  * the hash of the comment.
* **Amendment:** changing a pending transaction creates a new version. Every earlier signature becomes "superseded" and stops counting.
* **Rules:**
  * the creator cannot approve their own transaction;
  * the same approver cannot sign the same version twice;
  * a rejection needs a written reason;
  * approval records are **immutable**: SQL triggers forbid UPDATE and DELETE.
* **Expiry:** approvals are valid for 48 hours. A request with no decision expires after 72 hours (the scheduler marks it `expired`). Execution re-checks validity.
* **Execution:** only an operator can execute an approved transaction. Execution fails if signatures are no longer valid.

---

## 10. Refunds, reversals and disputes

* **Completed records are never edited.** Compensation is always a **new transaction** linked to the original.
* **Refund:**
  * any amount up to the remaining unrefunded amount; several partial refunds are allowed;
  * the remainder is re-checked at execution, so two refunds cannot together exceed the original;
  * a refund is refused while a reversal is in progress.
* **Reversal:**
  * the exact original amount, once;
  * not allowed after a partial refund (refund the rest instead);
  * marks the original `reversed`.
* **Disputes:**
  1. An operator or admin opens a dispute with a reason; the original becomes `disputed`.
  2. **Reject** → the dispute closes and the original stands.
  3. **Uphold** → a compensating reversal (or a refund of the remainder) is submitted. It goes through the same approval policy, so a large compensation needs two approvers.
  4. The dispute shows its real **settlement**:

     | Settlement | Meaning |
     |---|---|
     | awaiting decision | Not decided yet |
     | rejected — original stands | Dispute rejected |
     | upheld — compensation pending | No money has moved yet; the original stays disputed |
     | upheld — settled | The compensation executed |
     | upheld — compensation did not execute | Approvers rejected it, or it expired or failed. Nothing moved, and the dispute can be decided again |

---

## 11. Cryptographic integrity

**Hash chain:**
* every committed business event is appended to `tlx_chain`;
* each event's hash covers its sequence number, type, subject, timestamp, payload hash and **the previous event's hash**;
* changing, deleting, inserting or reordering any event breaks the chain from that point.

**Verification strategies** (Strategy pattern):

| Strategy | What it checks |
|---|---|
| **Full** | Re-hashes every event, checks every link, cross-checks ledger rows against the digests recorded in the chain, reconciles balances, verifies stored checkpoints and compares with the witness log. Splits work across threads for chains of 2,048+ events. |
| **Incremental** | Only the events since the last witnessed checkpoint, anchored on the witness-signed head |
| **Evidence** | Verifies an exported evidence package without the database (§13) |

**Merkle tree** (RFC 9162 style, `backend/include/tlx/crypto/Merkle.h`):
* all event hashes form a Merkle tree;
* an **inclusion proof** shows one event is in the tree;
* a **consistency proof** shows a newer tree extends an older one without rewriting it.

**Witness checkpoints:**
* a witness signs `(tree size, Merkle root, head hash)` with its own Ed25519 key and appends the signature to its own log;
* it **refuses** to sign unless a consistency proof shows the new tree extends the last one it signed;
* if the ledger is later rewritten or rolled back, its tree no longer matches what the witness signed, so verification reports `witness_divergence` or `rollback_detected`;
* checkpoints are taken automatically after enough events, or on request.

**Why a witness matters:** an attacker who controls the database can rewrite history *and* recompute every hash, which keeps the chain internally consistent ("consistent history rewrite"). Only a signature held somewhere the attacker cannot change reveals that.

---

## 12. Forensic laboratory

The ten attack scenarios run on a **disposable sandbox**: a fresh database, keys and witness, seeded through the real engine. They never touch live data.

| # | Scenario | How it is detected |
|---|---|---|
| 1 | Change a transaction amount in the table | `ledger_row_modified` (row no longer matches the digest in the chain) |
| 2 | Flip bytes in an encrypted memo | `encrypted_field_tampered` (GCM authentication fails) + row mismatch |
| 3 | Delete a chain event | `sequence_gap`, `chain_link_broken`, `checkpoint_root_mismatch`, `witness_divergence` |
| 4 | Back-date an event | `event_hash_mismatch` |
| 5 | Reorder two events | `event_hash_mismatch`, `chain_link_broken` |
| 6 | Overwrite a previous-hash link | `chain_link_broken`, `event_hash_mismatch` |
| 7 | Rewrite history consistently (recompute all hashes) | Only `witness_divergence`, `checkpoint_root_mismatch` |
| 8 | Restore an older database snapshot | `rollback_detected` (the witness signed a larger tree) |
| 9 | Tamper with a stored checkpoint | `checkpoint_signature_invalid` |
| 10 | Fully compromised host (rewrite + forged witness key) | `checkpoint_key_untrusted`, `witness_divergence` |

**Each incident report contains:**
* findings with expected and actual hashes;
* affected records;
* a timeline;
* evidence strength (strong / moderate / weak) with the reason;
* reproduction steps;
* a downloadable Markdown report.

**Live investigation** runs a read-only verification of the real ledger and opens an incident only if it finds something.

---

## 13. Evidence packages

An **evidence package** is a JSON file proving one executed transaction. It contains:
* the canonical transaction and its digest;
* the signed approvals;
* the journal legs;
* the transaction's chain events;
* a Merkle inclusion proof to a witness-signed checkpoint;
* a manifest of section hashes signed by the organisation key.

Names and memos are **not** included, only their hashes.

**Verification** (in the dashboard, or offline with the `tlx-verify` command, which has no database code at all):

| Result | Meaning |
|---|---|
| **VERIFIED** | Every check passed, and the signing keys match keys the verifier trusts (pinned) |
| **VERIFIED_UNPINNED** | Everything is internally consistent, but no trusted keys were supplied, so *who* signed is not established |
| **FAILED** | Something was altered or is missing: amount, signature, approval, manifest, Merkle proof or key |

`tlx-verify` exits 0 only for VERIFIED. An auditor should obtain the witness and organisation public keys out of band, not from the server being audited.

---

## 14. Offline synchronisation

**Devices are simulated:** each is an in-process object with its own Ed25519 key and its own SQLite log, standing in for a phone or tablet. The protocol and the server-side merge logic are what a real device would use.

**Offline log:** each offline spend is signed by the device and hash-linked to the previous one, so the device's own history is tamper-evident.

**Sync:** on reconnection, the server:
1. verifies each event's signature and hash link;
2. skips duplicates;
3. checks for gaps;
4. applies valid events as normal transactions;
5. returns a **signed finality receipt**.

Fault injection proves robustness: "interrupt after N events" and "lose the acknowledgement" show that re-syncing resumes and **never applies an event twice**.

**Spending envelopes:**
* Before going offline, money is moved from the customer's account into a device hold account (`HLD-…`).
* Spends inside the envelope are **final on the device**, because the money is already reserved.
* Spends beyond it are **provisional**.
* Unused money is released back.

**Conflicts:**
* **Insufficient funds / overdraft:** a provisional spend cannot be covered at merge time, so it becomes an open conflict instead of overdrawing the account. An approver or admin accepts or rejects it.
* **Equivocation (cloned device):** a device signs two different events with the same sequence number. This is cryptographic proof of cloning. The first-seen event stands, the second is held as proof, the device is **suspended**, and admins are notified. An approver or admin resolves the conflict and **reinstates** the device from Sync center → Conflicts.
* The cloned-device simulation writes into device logs, so it is **disabled** on normal instances (`TLX_ALLOW_DEVICE_ATTACK_SIMULATION`).

---

## 15. Analytics and risk indicators

**Metrics** (all computed from stored data):
* customer balances per currency;
* executed volume;
* transactions by state and by type;
* daily completed/failed counts and volume per UTC day;
* approval delays (median, 90th percentile, maximum, oldest pending);
* failure and rejection reasons;
* most active accounts **per currency**.

**Risk indicators** (`AnalyticsService::anomalies`). Each states the numbers that triggered it:

| Rule | Trigger | Severity |
|---|---|---|
| Amount outlier | Amount far above the account's usual outflow (robust z-score > 3.5 over prior transactions) | high |
| High velocity | 5 outgoing transactions from one account within 10 minutes | medium |
| Below-threshold pattern | 2+ transactions within 24 h each just below an approval threshold (possible splitting) | medium |
| Rapid pass-through | An inflow of at least 10,000 (in the account currency) followed by an outflow of ≥ 90% of it within 1 hour | medium |
| Repeated payment | Third identical payment to the same account within 24 h (possible duplicate) | low |
| Failed-attempt burst | 3+ failed transactions from one account within 1 hour | low |

These are **indicators for review, not fraud findings**; they never block a transaction.

---

## 16. Audit trail, notifications, reports

* **Audit trail:**
  * written by an observer for every committed event;
  * each line shows actor, time, category, readable message ("Submitted for approval: …", "Completed: …"), subject and the **hash-chain sequence number** it mirrors;
  * filterable by subject, paginated.
* **Notifications:**
  * role-targeted (approvers: "needs 2 approvals"; operators: "approved, ready to execute"; admins: disputes, cloned devices);
  * a notice that asks for action disappears once the transaction is no longer in that state.
* **Audit report:** runs a full verification and reconciliation and saves a Markdown report in the data folder's `reports/`.
* **Overview page:** summarises all of the above live.

---

## 17. Backups, restore and CSV import

| Mechanism | What it covers | Notes |
|---|---|---|
| In-app encrypted backup (Audit trail page, admin) | Database only, AES-256-GCM sealed with `backup.key` | Server may keep running; **not** a full recovery on its own (keys and witness are separate) |
| Cold backup script `scripts/backup-trustledger.sh` | The **entire** data directory: database, keys, witness, devices | Server must be stopped; SHA-256 manifest; refuses unencrypted or same-disk destinations unless `--same-device` is given |
| Restore script `scripts/restore-trustledger.sh` | Into a **new** directory only | Verifies the manifest, keys and permissions, then runs a full verification before finishing |
| CSV import (operators) | Bulk transactions | "All-or-nothing" or "best-effort" mode; every row goes through the normal engine and approval policy |

---

## 18. Security hardening

* **Loopback only:** the server binds to `127.0.0.1`, so other computers cannot connect.
* **Static files:**
  * only regular files inside the dashboard folder are served;
  * encoded or absolute paths, `..` traversal and symlink escapes are refused;
  * files that look like secrets are refused.
* **HTTP server:**
  * 16 worker threads and a bounded queue of 64 (beyond that: 503 with `Retry-After`);
  * a 10-second read deadline (408);
  * chunked bodies refused;
  * on Ctrl+C or SIGTERM: stops accepting, gives in-flight requests 5 seconds, joins all threads, closes the database.
* **Files:**
  * directories 0700 and files 0600;
  * key files are created exclusively and never overwritten.
* **Fail-closed start:**
  * with `TLX_REQUIRE_EXISTING_KEYS=1` (always set by the start scripts), a missing or malformed key stops the server instead of silently generating a new one;
  * the start script also compares keys against their recorded fingerprints and refuses loose permissions, a busy port, or a data directory already in use.
* **Encryption at rest:** holder names and memos (AES-256-GCM).
* **No secrets in the browser:** only the session token; approval signing happens on the server.

---

## 19. The dashboard, page by page

| Page | Who sees it | What it does |
|---|---|---|
| Login | everyone | Username and password; shows throttling messages |
| Overview | everyone | Balances, executed volume, approval queue, failures, integrity status, transaction lifecycle bar, recent activity |
| Transactions | all roles | Filterable list; **New transaction** (operator); detail page with Summary and tabs **Approvals**, **Journal**, **Hash chain**, **Related** (refunds, reversals, disputes); actions: approve, reject, execute, amend, cancel, refund, reverse, dispute, evidence — each shown only when the role and state allow it |
| Accounts | all roles | List with search and kind/status filters; **Open account** (admin, operator); detail with balance, journal lines, freeze/unfreeze/close/limits (admin) |
| Authorization | all roles | **Pending queue** (approvers sign or reject), **Decision history**, **Approval policy** (admin edits), **Users** (admin adds or deactivates) |
| Integrity | admin, auditor | Run full/incremental verification, request a checkpoint, witness status, hash-chain browser, reconciliation, verification history |
| Investigations | admin, auditor | Choose and run a sandboxed attack, investigate the live ledger, incident list and detailed incident pages with reports |
| Evidence | everyone (export: admin, operator, auditor) | Export and download a package; verify a pasted or loaded package with chosen trust anchors; per-check report |
| Sync center | admin, operator (devices); approver (conflicts) | Register devices; device page with disconnect/reconnect, record offline spend, sync with fault injection, envelopes, logs and sessions; Conflicts tab (resolve and reinstate: approver, admin) |
| Analytics | all roles | Charts over 7/30/90 days per currency, approval delays, failure reasons, top accounts, risk indicators with explanations |
| Audit trail | admin, auditor | Readable event log with chain sequence numbers; generate audit report; encrypted backup (admin); CSV import |
| TETL logger (v1) | listed only when the v1 logger runs | The original single-account logger |

Other UI behaviour:
* loading skeletons, empty states, error banners with retry;
* toasts with a dismiss button (at most three at once);
* confirmation dialogs for freeze and close;
* forms keep input after an error;
* keyboard-accessible dialogs (Escape closes; focus returns to the button that opened them);
* responsive layout tested at 1440, 1280 and 390 px.

Opening a page your role cannot use shows "Not available for your role" without calling the server.

---

## 20. Database design

Tables (`backend/src/tlx/storage/Store.cpp`):

| Table | Holds |
|---|---|
| `tlx_accounts` | Accounts: kind, currency, status, balance (minor units), encrypted holder name, limits, version |
| `tlx_transactions` | Every transaction: kind, state, amount, accounts, version, digest, idempotency key, schedule, encrypted memo |
| `tlx_journal` | Double-entry lines: account, side (debit/credit), amount (> 0), currency |
| `tlx_users`, `tlx_sessions` | Users (password hash, sealed signing key, roles) and login sessions |
| `tlx_approvals` | Signed approval/rejection records: version, digest, signature, expiry. **Immutable** (triggers block UPDATE/DELETE) |
| `tlx_policy_rules`, `tlx_settings` | Approval policy and settings |
| `tlx_chain` | The hash chain: sequence, event type, subject, payload, payload hash, previous hash, hash |
| `tlx_checkpoints` | Merkle checkpoints with witness signatures |
| `tlx_documents` | JSON documents by kind: incidents, devices, envelopes, conflicts, disputes, notifications, verification runs |
| `tlx_audit` | Readable audit trail, cross-referenced to chain sequence numbers |
| `tlx_offline_events` | Device events received during sync and their merge outcome |

Repositories (`AccountRepository`, `TransactionStore`, `JournalRepository`, …) wrap all SQL in prepared statements. A generic `DocumentRepository<T>` stores the JSON documents.

---

## 21. C++ object-oriented design

| Concept | Where to look |
|---|---|
| Classes, objects, encapsulation | `Account` (private balance, changed only through `PostingEngine`), `Money`, `JournalEntry` |
| Abstraction + inheritance + **runtime polymorphism** | Abstract `FinancialTransaction` (pure virtual `validate`, `postings`, `describe`) → `CreditTransaction`, `DebitTransaction`, `TransferTransaction`, `CompensatingTransaction` → `RefundTransaction`, `ReversalTransaction` (`backend/include/tlx/domain/Transactions.h`). The engine only calls base-class methods. |
| Compile-time polymorphism, templates | `Result<T,E>` (with a specialisation for `void`), `PagedResult<T>`, `DocumentRepository<T>` + `DocumentTraits<T>` specialisations, `TlxError<HttpStatus>` |
| Function and operator overloading | `Money::parse` overloads; `Money` operators `+ - < ==` with overflow checks |
| Exceptions | `TlxException` hierarchy (Validation 400, Authorization 403, NotFound 404, Conflict 409, InsufficientFunds 422, …) mapped to HTTP codes (`backend/include/tlx/core/Errors.h`) |
| RAII and smart pointers | `UnitOfWork` (commit or automatic rollback), signal guard in `HttpServer`, `SecureBytes` (wipes keys), `std::unique_ptr` ownership everywhere |
| STL | `std::map`, `std::vector`, `std::set`, `std::optional`, `std::variant`, algorithms |
| Multithreading | `ThreadPool` + futures, `BlockingQueue`, HTTP worker pool, scheduler thread, mutexes, condition variables, atomics |
| File handling | `SecureFiles` (exclusive creation, permissions), key files, device logs, reports |
| Design patterns | **Factory** (`TransactionFactory`), **Strategy** (`VerificationStrategy`), **Observer** (`EventBus` + four subscribers), **State machine** (`TransactionStateMachine`), **Repository**, **Unit of Work**, **Composition root** (`Platform`) |
| Database interaction | SQLite prepared statements, transactions, triggers |
| Cryptography | `Crypto.cpp`: SHA-256, Ed25519, AES-256-GCM (`SecretBox`), PBKDF2 (`PasswordHasher`); `Merkle.h` |

More detail with line references: `docs/CPP_CONCEPTS_GUIDE.md`.

---

## 22. The original TETL logger (v1)

The original project: a single-account tamper-evident logger with its own hash chain and HMAC checkpoint file.
* It is preserved under `/api`, with its own CLI (`tetl`) and its own 147-check test suite (`tetl-tests`).
* It needs its own encryption key, so the local setup leaves it **off**; the dashboard then hides its page.

TrustLedger X replaced its enum-driven processing with the polymorphic transaction hierarchy and added everything else in this handbook.

---

## 23. Testing

Results of the final run on 12 November 2026 (macOS Apple Silicon; the teammate kit also on Ubuntu 24.04):

| Suite | What it covers | Result |
|---|---|---|
| `tlx-tests` (C++) | Money, templates, event bus, thread pool, Merkle proofs, crypto, state machine, engine flows, approvals, expiry, scheduling, limits, disputes, crash injection, witnesses, parallel verification, all 10 attacks, evidence, backups, CSV, concurrency, sync, API permissions, HTTP server lifecycle, static-file security, login throttling, file permissions, fail-closed keys, seeding, regressions | **78 tests, 5,887 checks, 0 failed** (Debug and Release) |
| `tetl-tests` (C++) | The original logger | **147/147** |
| `scripts/tests/test-backup-restore.sh` | Cold backup and restore, corruption and missing-key cases | **42/42** |
| `scripts/tests/test-local-e2e.sh` | Real start/stop/init scripts, loopback-only, traversal refused, persistence, keys unchanged, SIGINT/SIGTERM, start-script refusals | **77/77** |
| Frontend `npm test`, typecheck, build | API client, coverage maths, daily series | **16/16**, typecheck and build pass |
| `scripts/qa/run-qa.sh` → API acceptance | Every workflow over real HTTP on disposable data | **206/206** |
| → Browser journeys (Playwright) | Real dashboard, one browser per role: create → 2 approvals → execute → refund → dispute (pending → settled) → reject → evidence export + verify + tamper → integrity → forensic incident → accounts → sync → mobile → logout | **58/58** |
| → Page survey | 4 roles × 11 pages × 3 screen sizes: no console errors, failed requests or overflow | **0 issues** |
| → Restart + cloned device | State identical after restart; equivocation detected; approver resolves and reinstates in the browser | **25/25** |
| Teammate kit | Fresh unzip → setup with tests → initialise → start → 17 smoke checks → stop, on macOS and Ubuntu | **Pass** |

Earlier rounds also ran the full C++ suite under AddressSanitizer + UndefinedBehaviorSanitizer and ThreadSanitizer on Linux, with no errors, leaks or data races.

---

## 24. Performance

Single laptop, synthetic data (`tlx-bench --quick`):

| Measurement | Result |
|---|---|
| Throughput (single writer) | ≈ 2,100 transfers per second |
| Latency | p50 ≈ 0.3 ms |
| Full verification, 1,199-event ledger | ≈ 12 ms |
| Chain verification, 20,000 events | 2.5× faster with 8 threads than with 1 |
| Evidence verification | ≈ 0.14 ms |
| Offline merge | ≈ 0.64 ms per event |
| Memory (peak, benchmark process) | ≈ 25 MB |

**Caveats:**
* warm cache, one machine;
* the offline-envelope experiment's "zero broken promises" holds **by construction**, and its naive baseline is deliberately weak.

---

## 25. Every known flaw and limitation

### Security model
* **Same-machine witness.** The witness key and log live on the same laptop as the database. Someone with full control of the laptop can roll back the database and the witness together, undetected. The design supports witnesses in other locations; this setup does not use one.
* **Restoring an old backup** restores the matching witness log too, so the rollback is not detectable, and data written after the backup is lost.
* **No MFA**, no hardware security module (HSM), and **no key-rotation workflow** for the organisation, PII and backup keys.
* **Approvers' signing keys are held in server memory** during their session, so a compromised server process could sign on their behalf.
* **Key fingerprints** are stored next to the data folder. They catch accidental key replacement, not a deliberate attacker who can change both.
* **HTTP without TLS.** Acceptable only because traffic never leaves the machine (loopback). Any program or user account on the same computer can reach the port; it still needs a login.
* **Limited DoS protection:** a bounded worker pool and timeouts, but not a hardened production server.
* **No change-password or password-reset feature.** Admins can add users and deactivate users. Lost passwords mean initialising a new demo folder.
* Session tokens are bearer tokens in `sessionStorage`; anything able to run script in that tab could use them (no XSS issues are known; there is no third-party script).
* Login throttling is per username and global, not per IP (pointless on loopback).

### Functional gaps
* **Devices are simulated**: no real mobile app.
* **No foreign exchange:** cross-currency transfers are refused.
* **Free-text transaction search matches the transaction ID only**, because memos are encrypted.
* **Account-name search decrypts names in memory**; fine for demo sizes, slow for millions of accounts.
* **Single SQLite writer:** throughput is limited to one machine and one writer.
* **Freeze blocks debits only**; credits still arrive (a design choice, but worth stating).
* **Daily limits use the UTC day**, not local time.
* **Idempotency keys are scoped per creator**, not globally.
* **An operator can create credits** (money entering from outside) below the approval threshold without anyone else approving. That is a business-policy risk, mitigated only by the threshold and the risk indicators.
* **The audit report is a Markdown file and is not signed**; evidence packages are the signed artefact.
* **Notifications are per role**, not per user, and cannot be marked as read.
* **The original v1 logger is disabled** in the local setup.
* **Native Windows is not supported** (POSIX APIs); use WSL2. Intel Macs are expected to work but are untested.

### Known small UI issues
* After an approver reinstates a suspended device, the **Reinstate** button stays visible until the page is refreshed. Clicking it again only shows "Device is not suspended".
* Charts are simple SVG bars without zoom or tooltips beyond the native browser title.

### Data and testing caveats
* All data is **synthetic**.
* Seeded pending approvals **expire 72 hours after initialisation**; create fresh ones for a demo.
* The cold-backup script's external encrypted-drive mode has not been exercised (no drive was attached); the same-device mode has.
* Sanitizer runs were done on Linux, because the macOS runtimes do not start with this toolchain.
* Browser tests need an installed Playwright. Without it the suites report "skipped" rather than "passed".
* Benchmarks are single-laptop, warm-cache measurements, not production capacity figures.

---

## 26. Glossary

| Term | Meaning |
|---|---|
| Minor units | The smallest unit of a currency (paise, cents); all money is stored as an integer of these |
| Double-entry | Every movement is recorded as equal debits and credits |
| Journal entry / leg | One balanced posting / one line of it |
| External account | Represents the outside world; lets every currency sum to zero |
| Hash chain | Each record includes the hash of the previous one, so changes break the chain |
| Digest | SHA-256 of the canonical form of a transaction; what approvers sign |
| Merkle tree / root | A tree of hashes; its root summarises all events |
| Inclusion / consistency proof | Proof that an event is in the tree / that a newer tree extends an older one |
| Witness checkpoint | A signed Merkle root held by a witness, used to detect rewrites and rollbacks |
| Quorum | The number of distinct approvals the policy requires |
| Equivocation | A device signing two different events with the same sequence number |
| Spending envelope | Money reserved for an offline device so its spends can be final |
| Finality receipt | A signed acknowledgement from the server after merging device events |
| Evidence package | Self-contained proof for one transaction, verifiable without the database |
| Pinned keys | Public keys the verifier trusts, obtained independently |
| Fail-closed | Refuse to run when something is missing, instead of guessing or regenerating |

---

## 27. Likely questions and short answers

| Question | Answer |
|---|---|
| Why not floats for money? | Binary floating point cannot represent 0.1 exactly; rounding errors create or lose money. Integers of paise are exact. |
| What stops an insider changing the database? | Nothing *prevents* it, but any change is **detected**: hashes break, rows no longer match chain digests, and the witness's signed Merkle root disagrees. |
| Why do you need the witness if you have a hash chain? | An attacker who controls the database can recompute every hash (scenario 7). Only a signature outside their control exposes the rewrite. |
| Is your witness independent? | Not in this setup: it is on the same laptop. That is a stated limitation; production would place it on separate infrastructure. |
| Why can't the creator approve? | Separation of duties: no single person can both request and authorise a large payment. |
| What happens if a transaction is edited after one approval? | Its version and digest change, so the old signature no longer matches and stops counting. |
| How do you prevent double-spending under concurrency? | One writer at a time, account versions, and re-validation at execution: 20 parallel transfers on ₹1,000 give exactly 10 successes. |
| What happens if the server crashes mid-transaction? | The SQLite transaction (Unit of Work) rolls back: no half-posted journal, tested with injected crashes. |
| Can an auditor verify without trusting your server? | Yes: `tlx-verify` checks the evidence file with no database, using public keys obtained out of band. |
| Are the offline devices real? | No, they are simulated in-process; the cryptographic protocol and merge logic are real. |
| Is this production-ready? | No. It is an academic prototype with the limitations listed in §25. |
| Which OOP concepts are used? | See §21: inheritance and runtime polymorphism in the transaction hierarchy, templates, operator overloading, RAII, exceptions, threads and five design patterns. |
