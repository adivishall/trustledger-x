# TrustLedger X: Presentation Walkthrough (15–20 minutes)

This is a run-of-show for an academic presentation on this MacBook. It uses the persistent local instance at <http://127.0.0.1:18080>. Every number and screen it mentions was produced by the code in this repository. Source references are relative to the repository root.

> **Before you start.** Start the server (`bash scripts/start-local-trustledger.sh`) and open the dashboard. Have your password manager ready with the five demo logins (admin, operator, approver1, approver2, auditor). Use separate browser windows for roles that act at the same time, for example a normal and a private window. Each tab keeps its own session.

---

## 0. Run of show

| Min | Section | Sign in as | Screen |
|---|---|---|---|
| 0–2 | Problem and architecture | — | slides / this document §1–2 |
| 2–5 | Double-entry transaction, OOP design | operator | Transactions → New transaction |
| 5–8 | Multi-party approval | approver1, approver2, operator | Authorization, transaction page |
| 8–11 | Integrity: hash chain, Merkle checkpoint, witness | auditor | Integrity |
| 11–14 | Forensic laboratory | auditor | Investigations |
| 14–16 | Evidence export and independent verification | auditor | Evidence + Terminal (`tlx-verify`) |
| 16–18 | Offline sync and spending envelopes | operator | Sync center |
| 18–20 | Analytics, testing, limitations, questions | auditor | Analytics; §9–10 |

---

## 1. The problem (what to say)

The original project was a single-account tamper-evident logger. TrustLedger X follows a financial event through its whole life:

> created → validated → approved by several people → executed with balanced double-entry → recorded in a hash chain → periodically sealed by a witness-signed Merkle checkpoint → verified, reconciled, disputed or compensated → proven to an outside auditor with an evidence package.

Its guarantee is **tamper evidence, not tamper prevention**. A change to stored records is *detected*. Detecting a rollback or wholesale replacement needs a witness the attacker does not control. In this local setup the witness runs on the same Mac, so it demonstrates the mechanism, not real independence (§10).

## 2. Architecture and technology

```
React 19 + TypeScript (Vite build, served by the C++ server)       frontend/src
        │  HTTP/JSON, bearer token, 127.0.0.1 only
        ▼
tetl-server (C++17): HTTP server with worker pool + router          backend/src/api/HttpServer.cpp, backend/src/main.cpp
        │  /api/v2/* → TlxApi (70 routes)                            backend/src/tlx/api/TlxApi.cpp
        ▼
Platform (composition root + observers + scheduler)                 backend/src/tlx/services/Platform.cpp
 ├─ TransactionEngine / AccountService   double-entry, approvals     backend/src/tlx/services/TransactionEngine.cpp
 ├─ IntegrityEngine + WitnessCoordinator  chain, Merkle, witnesses   backend/src/tlx/services/Integrity.cpp, Witness.cpp
 ├─ ForensicLab                           sandboxed attacks          backend/src/tlx/services/Forensics.cpp
 ├─ EvidenceService / EvidenceVerifier    proof packages             backend/src/tlx/services/EvidenceService.cpp, crypto/Evidence.cpp
 ├─ SyncService / DeviceNode              offline devices            backend/src/tlx/services/Sync.cpp
 └─ AnalyticsService, BackupService, AuthService (+ LoginRateLimiter)
        ▼
SQLite (single writer, WAL) + OpenSSL (SHA-256, Ed25519, AES-256-GCM, PBKDF2)   backend/src/tlx/storage/Store.cpp
```

* **Stack:** C++17, CMake, SQLite, OpenSSL 3, React 19, TypeScript, Vite, Tailwind, Lucide icons. Charts are plain SVG and use no charting library (`frontend/src/components/charts.tsx`).
* **Database** (`backend/src/tlx/storage/Store.cpp`): tables for accounts, transactions, journal lines (`tlx_journal`), the hash chain (`tlx_chain`), checkpoints, approvals, users, offline device events and generic JSON documents (incidents, conflicts, devices, notifications). Holder names, memos and other personal data are sealed with AES-256-GCM. The chain records only their hashes.
* **Data on this Mac:** `~/Library/Application Support/TrustLedgerX/production-demo` holds the database, keys, witness and device logs. Directories are 0700 and files 0600. The server refuses to start if a key is missing or changed (`TLX_REQUIRE_EXISTING_KEYS=1`).

## 3. C++ OOP design (point at the code)

| Concept | Where |
|---|---|
| Abstract base + polymorphism | `FinancialTransaction` with `CreditTransaction`, `DebitTransaction`, `TransferTransaction`, `CompensatingTransaction` → `RefundTransaction`, `ReversalTransaction` (`backend/include/tlx/domain/Transactions.h`). Each subclass builds its own journal legs. |
| State machine | `TransactionStateMachine`: only documented transitions are allowed, such as pending_approval → approved → completed (`Transactions.h`). |
| Factory | `TransactionFactory::create` / `specFromJson` (`backend/include/tlx/domain/TransactionFactory.h`) |
| Strategy | `VerificationStrategy` → `FullVerification`, `IncrementalVerification`, `EvidencePackageVerification` (`backend/include/tlx/services/Integrity.h`) |
| Observer | `EventBus` with four subscribers: audit trail, notifications, live metrics, checkpoint scheduler (`backend/include/tlx/core/EventBus.h`, `Platform::wireObservers`) |
| Unit of Work / RAII | `UnitOfWork` commits the ledger rows and the chain event in one SQLite transaction, or rolls both back (`backend/include/tlx/services/UnitOfWork.h`) |
| Templates and specialisation | `Result<T,E>` (`core/Result.h`), `PagedResult<T>` (`core/Paged.h`), `DocumentRepository<T>` with `DocumentTraits<T>` full specialisations (`storage/Documents.h`, `services/Records.h`), `TlxError<HttpStatus>` exception hierarchy (`core/Errors.h`) |
| Value type, exact arithmetic | `Money`: integer minor units with overflow checks and ISO 4217 precision (JPY 0, KWD 3 decimals) (`core/Money.h`) |
| Interface + test double | `Clock` → `SystemClock` / `ManualClock`. Tests move time forward to expire approvals (`core/Clock.h`). |
| Concurrency | `ThreadPool`, `BlockingQueue` (`core/Concurrency.h`) for parallel chain verification and the HTTP worker pool |

## 4. Live demo script

### 4.1 Double-entry transaction (operator)
1. **Transactions → New transaction → Transfer.** Choose a source and a destination account and enter a small amount, such as `250`. Submit.
2. The page shows **Completed**. Open **Journal**: one *debit* leg on the source and one *credit* leg on the destination, for the same amount.
3. Explain:
   * Money is never a floating-point number. The API rejects a JSON number (`"amount": 250` → 400) and accepts only `"250.00"`.
   * Every currency's balances sum to zero against the external `EXT-*` accounts (Integrity → Reconciliation).
   * Completed records are never edited. A refund or reversal is a new, linked transaction (`CompensatingTransaction`).
4. Optional: enter `12.345` to show the inline validation "INR allows at most 2 decimal places".

### 4.2 Multi-party approval (≈ 3 min)
1. **Operator:** create a transfer of `60000`. Policy routes amounts of ₹50,000 and above to **2 approvals** (Authorization → Approval policy). The state is **Pending Approval**, and the operator has no Approve button (separation of duties).
2. **approver1:** Authorization → the card → **Approve** → **Sign with my key**. The card shows "1 of 2 signatures". The Ed25519 signature covers the transaction **digest and version** (Transaction → Approvals shows the digest).
3. Optional: as the operator, **Amend** the amount. The earlier signature is shown as *Superseded by amendment* and counts for nothing.
4. **approver2:** approve. The state becomes **Approved**.
5. **Operator:** **Execute** → **Completed**. Approvals expire after 48 h. Pending requests expire after 72 h (unit test `approval_expiry_scheduling_and_limits`).
6. A rejection needs a written reason: the Reject button stays disabled until one is typed.

### 4.3 Integrity (auditor)
1. **Integrity → Run verification (Full).** Every event is re-hashed and each `prev_hash` link is checked. Ledger rows are cross-checked against the digests in the chain, balances are reconciled, and checkpoints are compared with the witness log.
2. **Request checkpoint.** The witness signs a Merkle root over all events (RFC 9162-style tree, `backend/include/tlx/crypto/Merkle.h`). It refuses to sign unless a consistency proof shows the new tree extends the one it signed before.
3. **Hash chain** panel: each block shows its sequence number, type, previous hash and own hash.
4. The parallel path is used for chains of 2,048+ events. On a 20,000-event chain, 8 threads verify 2.5× faster than 1 thread (`tlx-bench`, §9).

### 4.4 Forensic laboratory (auditor)
1. **Investigations → Attack scenario → "Delete a historical chain record" → Run in sandbox.** The attack runs on a disposable sandbox (own database, keys and witness) seeded through the real engine. Live records are never attacked.
2. The incident page shows:
   * findings `sequence_gap`, `chain_link_broken`, `checkpoint_root_mismatch` and `witness_divergence`, with expected and actual hashes;
   * the affected transaction;
   * a timeline;
   * evidence strength **strong**.
   **Forensic report** downloads a Markdown report.
3. Run **"Rewrite history consistently"**. The local chain is internally valid, so only the witness checkpoint exposes the attack (`witness_divergence`). This is the key argument for an external witness.
4. **Investigate live ledger** is read-only and reports the live ledger clean.

All ten scenarios have been verified to be detected:
* amount change;
* encrypted payload change;
* deletion;
* back-dating;
* reordering;
* previous-hash change;
* consistent rewrite;
* snapshot rollback;
* checkpoint tampering;
* compromised host.

*Each simulation adds a sandbox folder under the data directory and an audit entry. They do not change ledger balances.*

### 4.5 Evidence (auditor)
1. On a completed, approved transaction, click **Evidence → Export & download**. The JSON package contains:
   * the canonical transaction and its digest;
   * both signed approvals;
   * the journal legs and chain events;
   * a Merkle inclusion proof to a witness-signed checkpoint;
   * a manifest signed by the organisation key.
   Names and memos are excluded; only their hashes are committed.
2. **Verify package** → every check passes → **VERIFIED**.
3. In the package text, change one digit of `amountMinor` and verify again. The manifest and digest checks fail.
4. Independent check in Terminal, without the database:

   ```bash
   ./backend/build/tlx-verify ~/Downloads/evidence-<TXN>.json --witness-key <hex> --org-key <hex>
   ```

   It exits 0 only for `VERIFIED`. Without pinned keys it reports `VERIFIED_UNPINNED` and exits non-zero, because internal consistency alone does not prove who signed.

### 4.6 Offline synchronisation and spending envelopes (operator)
1. **Sync center → Register device.** Each simulated device has its own Ed25519 key and its own hash-linked log.
2. Open the device, then **Spending envelopes → Issue envelope** (for example ₹500). The money moves into a per-device hold account (`HLD-…`). Those accounts cannot be used directly by any other transaction.
3. **Disconnect**, then **Record on device** ₹120. The device shows *covered by a spending envelope (locally final)*.
4. **Reconnect → Sync now**: "Merged: 1 applied". The server verifies:
   * the device signature;
   * the hash link;
   * duplicates (resending never applies an event twice);
   * funds.
   It then issues a signed finality receipt.
5. Fault injection: **Interrupt after N events** and **Lose the acknowledgement** show that re-syncing resumes without double-posting.
6. A spend beyond the envelope with insufficient funds becomes a **conflict**. Operators can see it, but only an approver or admin can resolve it.
7. A cloned device that signs two different events with the same sequence number is suspended, and both signatures are kept as proof. This simulation writes to device logs, so the persistent instance refuses it. The automated tests exercise it on disposable data.

### 4.7 Analytics and audit (auditor)
* **Analytics:**
  * daily volume and completed/failed counts per UTC day over the selected period;
  * approval delays;
  * failure reasons;
  * most active accounts per currency;
  * **risk indicators**: amount outliers (robust z-score), velocity, below-threshold splitting, rapid pass-through, repeated payments and failure bursts. Each one states the numbers that triggered it. *They are indicators for review, not fraud findings, and never block a transaction.*
* **Audit trail:** a readable log of every committed event ("Submitted for approval: …", "Completed: …"). Each entry links to its hash-chain sequence number.

## 5. Security measures in this local setup

* Bound to **127.0.0.1** only (`backend/src/main.cpp`). Static files are served with path-traversal and symlink containment (`backend/src/api/StaticFiles.cpp`).
* Passwords are hashed with PBKDF2. Each user's Ed25519 signing key is sealed under their password.
* Login throttling per account name plus a global limit (`LoginRateLimiter`).
* Role permissions are enforced on every API route. The dashboard uses the same table, so pages a role cannot use are hidden and refused (`frontend/src/lib/access.ts`).
* Key files are created exclusively (`O_EXCL`) and the server starts fail-closed when keys are missing.
* The HTTP server has a bounded worker pool, read deadlines and graceful shutdown.
* Full cold backup and restore into a new directory, with a SHA-256 manifest (`docs/BACKUP_AND_RESTORE.md`).

## 6–8. Further reading

* Architecture: `docs/ARCHITECTURE.md`
* Security: `docs/SECURITY_ARCHITECTURE.md`
* Sync protocol: `docs/SYNC_PROTOCOL.md`
* C++ concepts with line references: `docs/CPP_CONCEPTS_GUIDE.md`
* Likely viva questions: `docs/VIVA_QA.md`

## 9. Testing and performance (measured on this MacBook Air M4)

| Suite | Result |
|---|---|
| `tlx-tests` (Debug and Release) | 78 cases, 5,887 checks, 0 failures |
| `tetl-tests` (original logger) | 147 / 147 |
| Backup/restore script tests | 42 / 42 |
| Local end-to-end script (`scripts/tests/test-local-e2e.sh`, port 18180) | 77 / 77 |
| Frontend unit tests | 16 / 16, plus typecheck and production build |
| API acceptance, disposable instance on 18180 | 206 checks: accounts, all transaction kinds, failures, idempotency, 20-way concurrency, approvals, integrity, 10 forensic scenarios, sync, evidence, analytics, audit |
| Browser journeys (real React build, one browser session per role) | 58 checks: create → 2 approvals → execute → refund → dispute (compensation pending → settled) → reject → evidence export and verify → integrity → forensic incident → accounts → sync → mobile |
| Browser page survey | 4 roles × 11 pages × 3 sizes (1440, 1280, 390 px): no console errors, failed requests or horizontal overflow |
| Restart and cloned-device phase | 25 checks: transactions, chain head, every balance and approvals identical after restart; equivocating device suspended; operator sees "Awaiting an approver"; approver resolves and reinstates in the browser |

`tlx-bench --quick`:
* single-writer throughput ≈ 2,100 transfers/s (p50 0.30 ms);
* full verification of a 1,199-event ledger 12 ms;
* evidence verification 0.14 ms;
* offline merge 0.64 ms per event.

## 10. Known limitations (say these plainly)

* **Same-device witness.** The witness key and log are on this Mac. Anyone who controls the Mac can roll back the database and the witness together, and that would go undetected. The design supports an external witness directory; this setup does not use one.
* **Not production banking security:**
  * no MFA;
  * no HSM;
  * no key rotation for the organisation, PII and backup keys;
  * approver signing keys are held in server memory during a session;
  * a small hand-written HTTP server;
  * a single SQLite writer;
  * HTTP without TLS (loopback only).
* **Devices are simulated** in-process. Each has its own key and SQLite file, and the merge logic is what a real device would use.
* **Risk indicators are heuristics**, not fraud detection.
* **Same-device backups** (`--same-device`) do not protect against SSD failure or loss of the Mac. Independent backups need an external encrypted drive.
* All data is synthetic.
