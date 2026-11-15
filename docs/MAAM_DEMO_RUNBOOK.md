# TrustLedger X: demonstration runbook (15–20 minutes)

A step-by-step script for presenting TrustLedger X on your own laptop. Every step has been run in a real browser against freshly seeded synthetic data by the automated journeys in `scripts/qa/` (see §6).

**Legend:** **Page** = sidebar entry · **Role** = user to sign in as · **Do** = exact action · **See** = expected result · **Say** = concept to explain.

---

## 0. Before the presentation (5 minutes, at home)

1. Start the application. On the persistent Mac instance:

   ```bash
   cd "$HOME/Projects/OOP cp/trustledger-x-github" && bash scripts/start-local-trustledger.sh --caffeinate
   ```

   With the teammate kit, run `bash scripts/start-local.sh` instead.
2. Open <http://127.0.0.1:18080>.
3. Have the five passwords ready from your password manager: `admin`, `operator`, `approver1`, `approver2`, `auditor`.
4. Use **three browser windows**, one normal plus two private/incognito, so three roles can be signed in at once. Each tab keeps its own session.
5. **The seeded ₹65,000 "Bonus pool funding" request is no longer usable.** Pending requests expire after 72 hours, and the scheduler records that as a new *Expired* event when the server runs. Do not try to revive it; step 9 creates a fresh one live.
6. Optional rehearsal on throw-away data (never touches your demo data). Initialise once:

   ```bash
   bash scripts/initialize-demo.sh --data-dir "$HOME/TrustLedgerX-rehearsal"
   ```

   Then start it on its own port:

   ```bash
   bash scripts/start-local.sh --data-dir "$HOME/TrustLedgerX-rehearsal" --port 18090
   ```

   Open <http://127.0.0.1:18090>. Its passwords are in `~/TrustLedgerX-rehearsal/demo-credentials.txt`.

**Implemented vs simulated:**
* **Real:**
  * double-entry ledger, approvals, Ed25519 signatures, SHA-256 hash chain, Merkle checkpoints;
  * AES-256-GCM field encryption, evidence packages and their offline verifier;
  * reconciliation, analytics, audit trail.
* **Simulated:**
  * offline devices: in-process objects, each with a real key and log, not phones;
  * forensic attacks: they run on a disposable sandbox copy;
  * the "independent" witness: it runs on the same laptop.

---

## 1. Introduction and problem (1 min) · no login

**Say:**
* Financial records must be **correct** (money is never created or lost), **authorised** (no single person moves large sums) and **provable** (an outsider can check that history was not altered).
* TrustLedger X grew from a single-account tamper-evident logger into a ledger that follows a payment from request → approval → double-entry posting → hash-chained record → witness checkpoint → independent evidence.
* It gives **tamper evidence, not tamper prevention**.

## 2. Architecture and technology (1.5 min) · no login

**Say**, with [ARCHITECTURE.md](ARCHITECTURE.md) open if you like:
* One **C++17** server (`backend/src/main.cpp`) serves both the **REST API** (`/api/v2`, `backend/src/tlx/api/TlxApi.cpp`) and the **React 19 + TypeScript** dashboard.
* Data lives in **SQLite** (WAL, a single writer).
* **OpenSSL 3** provides SHA-256, Ed25519 signatures, AES-256-GCM and PBKDF2.
* The server binds to **127.0.0.1 only**.
* Keys are files with 0600 permissions. The server refuses to start if any key is missing or changed (`TLX_REQUIRE_EXISTING_KEYS=1`).
* **Database:** `tlx_accounts`, `tlx_transactions`, `tlx_journal` (double-entry lines), `tlx_chain` (hash chain), `tlx_checkpoints`, `tlx_approvals` (immutable: SQL triggers forbid UPDATE/DELETE), users, and JSON documents for incidents, conflicts and devices (`backend/src/tlx/storage/Store.cpp`).

## 3. User roles and separation of duties (1 min) · Login page

| Do | See | Say |
|---|---|---|
| Sign in as **operator** in window 1, **approver1** in window 2, **auditor** in window 3 | Each sidebar shows a different set of pages | Roles map to permissions (`backend/src/tlx/domain/Security.cpp`). An operator creates and executes but never approves. An approver signs but never executes. The auditor only reads and verifies. The server enforces every permission on every API call; the menu merely mirrors it (`frontend/src/lib/access.ts`). |

## 4. Overview (0.5 min) · Overview · any role

**See:** customer balances per currency, executed volume, the approval queue, the integrity status (*Ledger verified*, witness *Consistent*, reconciliation *Balanced*) and recent activity.
**Say:** every number comes from the API. Nothing on this page is hard-coded.

## 5. Account creation (1 min) · Accounts · **operator**

| Do | See | Say |
|---|---|---|
| **Open account** → holder "Professor Demo", currency INR → **Open** | Toast "Account ACC-… opened"; the account appears with ₹0.00 | The holder name is **encrypted at rest** (AES-256-GCM); the hash chain stores only its SHA-256. |
| Type "professor" in the search box | The list filters to the new account | Search decrypts names in memory, because the database cannot search ciphertext. |

## 6. Transaction lifecycle (1.5 min) · Transactions · **operator**

| Do | See | Say |
|---|---|---|
| **New transaction → Credit** → destination "Professor Demo" → amount `5000` → **Submit** | State **Completed** | Money is an integer number of paise (`backend/include/tlx/core/Money.h`), never a floating-point number. The API rejects `"amount": 5000` sent as a JSON number. |
| **New transaction → Transfer** from "Professor Demo" to "Vikram Nair", amount `12.345` | Inline error "INR allows at most 2 decimal places" | Validation runs in the form and again on the server. |
| Change the amount to `1200` → **Submit** | **Completed** | Every transaction class follows a state machine (`TransactionStateMachine`); illegal transitions throw. |

## 7. Double-entry journal (1 min) · the transfer's page · **operator**

| Do | See | Say |
|---|---|---|
| Open the transfer → **Journal** tab | One **debit** of ₹1,200.00 on the source and one **credit** on the destination | Every posting balances, and posting is all-or-nothing in one SQLite transaction (`UnitOfWork`). Each subclass (`CreditTransaction`, `TransferTransaction`, `RefundTransaction`, …) produces its own legs through a virtual function: runtime polymorphism (`backend/include/tlx/domain/Transactions.h`). |
| **Hash chain** tab | The transaction's chain events with previous and own hashes | Each event's hash covers the previous hash, so history forms a chain. |

## 8–9. Multi-party approval and separation of duties (3 min)

| Window / role | Do | See | Say |
|---|---|---|---|
| 1 · **operator** | **New transaction → Transfer** from **Kaveri Supplies** to **Sunrise Traders — Payroll**, amount `60000`, memo "Professor demo" → **Submit** | Toast "Submitted — 2 approval(s) required"; state **Pending Approval**; no Approve button | Policy: ₹50,000 and above needs **two distinct approvers** (Authorization → *Approval policy*). The creator can never approve their own transaction. |
| 2 · **approver1** | **Authorization** → the card → **Approve** → **Sign with my key** | "1 of 2 signatures" | The approver's **Ed25519** key signs the transaction's **digest and version**. |
| 1 · **operator** (optional) | On the transaction page **Amend** the amount to `61000` | The earlier signature shows *Superseded by amendment*; 0 valid | Changing the transaction invalidates every earlier signature. |
| 2 · approver1 sign again (if amended), then **approver2** (sign in within window 2 or 3) → **Approve** | State **Approved** | Quorum reached. Approvals also expire after 48 h (covered by unit tests with a controllable clock). |
| 1 · **operator** | **Execute** | **Completed**; Journal shows the legs | Execution re-checks the signatures and their expiry. A scheduled transaction is re-checked by the scheduler when it falls due. |
| 2 · approver | On another pending request, click **Reject** | The button stays disabled until a reason is typed | Rejections must be justified and are recorded in the chain. |

## 10. Hash-chain integrity verification (1 min) · Integrity · **auditor**

| Do | See | Say |
|---|---|---|
| **Run verification** (Full) | "Full verification passed (N events)"; *Verified*, witness *Consistent*, reconciliation *Balanced* | Full verification re-hashes every event, checks every `prev_hash` link, cross-checks the ledger tables against the digests in the chain, and reconciles balances (every currency sums to zero against the external accounts). For chains of 2,048+ events it splits the work across threads (`backend/src/tlx/services/Integrity.cpp`). |

## 11. Witness checkpoint and Merkle tree (1 min) · Integrity · **auditor**

| Do | See | Say |
|---|---|---|
| **Request checkpoint** | "Checkpoint over N events co-signed by 1 witness(es)" | The witness signs the **Merkle root** of all events (`backend/include/tlx/crypto/Merkle.h`). It refuses to sign unless a **consistency proof** shows the new tree extends the one it signed before. **Here the witness runs on the same laptop, so it shows the mechanism, not independent rollback protection.** |

## 12. Forensic simulation in an isolated sandbox (2 min) · Investigations · **auditor**

| Do | See | Say |
|---|---|---|
| Attack scenario **Delete a historical chain record** → **Run in sandbox** | An incident page: findings *Sequence Gap*, *Chain Link Broken*, *Checkpoint Root Mismatch*, *Witness Divergence*, each with expected and actual hashes; a timeline; affected records; evidence strength *Strong* | The attack runs on a **disposable sandbox copy** (own database, keys and witness). Your ledger is never attacked. |
| Scenario **Rewrite history consistently** → run | Only *Witness Divergence* / *Checkpoint Root Mismatch* | A consistent rewrite fools the local chain; only a signature held outside the database exposes it. |
| **Forensic report** | A Markdown report downloads | |
| **Investigate live ledger** | "Live ledger verified clean — no incident opened." | Live investigation is read-only. |

All 10 scenarios are detected: amount change, encrypted-payload change, deletion, back-dating, reordering, previous-hash change, consistent rewrite, snapshot rollback, checkpoint tampering, compromised host.

## 13–14. Evidence export and independent verification (2 min) · **auditor**

| Do | See | Say |
|---|---|---|
| Open the ₹60,000 transfer → **Evidence** → **Export & download** | `evidence-TXN-….json` downloads | The package holds the canonical transaction and digest, both approval signatures, journal legs, chain events, a **Merkle inclusion proof** to a witness-signed checkpoint, and a manifest signed by the organisation key. Names and memos are excluded; only their hashes appear. |
| **Verify package** | **VERIFIED**; every check *pass* | |
| In the package text change one digit of `"amountMinor"` → **Verify package** | Checks fail; status is not VERIFIED | Any change breaks the manifest hash and the digest. |
| *(optional, Terminal)* `./backend/build/tlx-verify ~/Downloads/evidence-<TXN>.json` | `VERIFIED_UNPINNED` | The command-line verifier needs **no database**. Without pinned keys it proves internal consistency only. With `--witness-key` and `--org-key` (full keys from `GET /api/v2/evidence/anchors`, or better from a sheet printed in advance) it reports `VERIFIED`, and exits non-zero for anything else. |

## 15–17. Offline devices, spending envelopes, conflicts (2.5 min) · Sync center · **operator**

| Do | See | Say |
|---|---|---|
| **Register device** "Demo tablet" → open it | A device with its own Ed25519 public key | Devices are **simulated** in-process, but the protocol is real: signed, hash-linked logs. |
| **Spending envelopes:** account *Kaveri Supplies*, amount `500` → **Issue envelope** | The envelope is listed; ₹500 moves to a hold account `HLD-…` | Money is reserved before going offline, so spends inside the envelope can be final on the device. Hold accounts cannot be used by ordinary transactions. |
| **Disconnect** → record `120` from Kaveri Supplies to Vikram Nair → **Record on device** | "Recorded — covered by a spending envelope (locally final)" | |
| **Reconnect → Sync now** | "Merged: 1 applied, 0 duplicate, 0 conflict" | The server checks the signature, the hash link and for duplicates, applies the event, and returns a signed **finality receipt**. **Lose the acknowledgement** or **Interrupt after N events** shows that re-syncing never applies an event twice. |
| **Release** the envelope | The unused ₹380 returns | |
| **Conflicts** tab (as operator) | Open conflicts say "Awaiting an approver" | A spend that exceeds the available money becomes a conflict for a human decision. Only an approver or admin may resolve it, or reinstate a suspended device. |

(The cloned-device / equivocation simulation is disabled on the persistent instance because it writes into device logs. It is tested automatically on disposable data.)

## 18. Disputes (optional, 1 min) · transaction page · **operator**

**Do:** on a completed transfer, **Dispute** → reason → **Open dispute**. Then in **Related**, type a decision note → **Uphold**.

**See:** for a large amount the badge reads **"Upheld — compensation pending"**. It changes to **"Upheld — settled"** only after the compensating reversal or refund is approved and executed.

**Say:** a dispute is never shown as settled before money actually moves. Completed records are never edited; compensation is always a new, linked transaction.

## 19. Analytics (1 min) · Analytics · **auditor**

**See:** daily volume and completed/failed charts over the selected period (UTC days), approval delays, failure reasons, the most active accounts in the selected currency, and **risk indicators**:
* amount outlier;
* velocity;
* below-threshold splitting;
* rapid pass-through;
* repeated payment;
* failure burst.

**Say:** each risk indicator explains the numbers that triggered it. *These are indicators for review, not fraud findings*; they never block a transaction.

## 20. Audit trail (0.5 min) · Audit trail · **auditor**

**See:** a readable log ("Submitted for approval: …", "Completed: …") with actor, time, category, subject and the **hash-chain sequence number** of each entry. **Generate audit report** runs a full verification and reconciliation and saves a Markdown report in the data directory's `reports/` folder (it is not signed; evidence packages are the signed artefact).

**Close (Say):**
* **Limitations:**
  * no MFA or HSM;
  * keys are not rotated automatically;
  * approvers' signing keys are held in server memory during a session;
  * the witness is on the same machine;
  * a single SQLite writer;
  * devices are simulated;
  * HTTP on loopback only.
* It is an academic prototype, **not production banking software**.

---

## 5. C++ OOP concepts to point at (if asked)

| Concept | Where |
|---|---|
| Abstract class + runtime polymorphism | `FinancialTransaction` (pure virtual `validate`/`postings`) → `CreditTransaction`, `DebitTransaction`, `TransferTransaction`, `CompensatingTransaction` → `RefundTransaction`, `ReversalTransaction` (`backend/include/tlx/domain/Transactions.h`) |
| Encapsulation | `Account`: private balance; it changes only through `PostingEngine` (`backend/include/tlx/domain/Account.h`, `Ledger.h`) |
| Operator overloading, value semantics | `Money` (`+`, `-`, comparisons with overflow checks) (`backend/include/tlx/core/Money.h`) |
| Templates and specialisation | `Result<T,E>`, `PagedResult<T>`, `DocumentRepository<T>` + `DocumentTraits<T>`, `TlxError<HttpStatus>` |
| Design patterns | Factory (`TransactionFactory`), Strategy (`VerificationStrategy`), Observer (`EventBus`, `Platform::wireObservers`), Repository, Unit of Work, State machine |
| RAII, smart pointers | `UnitOfWork` (commits or rolls back), `std::unique_ptr` ownership throughout, signal guard in `HttpServer` |
| Exceptions | `TlxException` hierarchy mapped to HTTP status codes (`backend/include/tlx/core/Errors.h`) |
| Multithreading | `ThreadPool`, `BlockingQueue`, HTTP worker pool, background scheduler |
| File handling and cryptography | `SecureFiles` (0600 keys, `O_EXCL`), `Crypto.cpp` (SHA-256, Ed25519, AES-256-GCM, PBKDF2) |

Full guide with line references: [CPP_CONCEPTS_GUIDE.md](CPP_CONCEPTS_GUIDE.md).

## 6. How this runbook was verified

`bash scripts/qa/run-qa.sh` creates a brand-new synthetic instance on port 18180 under `…/TrustLedgerX/qa-runs/`; it refuses the real data directories and port 18080. It then runs:
* the API acceptance suite;
* browser journeys with one browser session per role (create → two approvals → execute → refund → dispute pending → settled → reject → evidence export and verify → tamper → integrity → forensic incident → accounts → sync → mobile → logout);
* a page survey at 1440, 1280 and 390 px;
* a restart and cloned-device check.

Results are in the final report and in [audit/FEATURE_VERIFICATION_MATRIX.md](audit/FEATURE_VERIFICATION_MATRIX.md).
