# Demonstration Script (≈ 20 minutes)

For a timed academic presentation (architecture, OOP design, talking points and limitations) use [PRESENTATION_WALKTHROUGH.md](PRESENTATION_WALKTHROUGH.md); this file is the detailed click-by-click script.

Everything below uses implemented features. Numbers you see will differ from any screenshot because demo data is generated per installation.

## Quick walkthrough on the persistent local instance

Use this when TrustLedger X is already running locally (`scripts/start-local-trustledger.sh`, <http://127.0.0.1:18080>, see [LOCAL_MAC_SETUP.md](LOCAL_MAC_SETUP.md)). The passwords are the ones you saved at initialisation. Use a normal window for one user and a private window for a second.

Everything below appends new, synthetic records to that ledger, which is how it is meant to be used. Nothing ever edits or deletes an earlier record.

| # | Feature | Who | Where and what to do |
|---|---|---|---|
| 1 | Login and roles | each user | Sign in as admin, operator, approver1 and auditor in turn. The sidebar changes per role; the server enforces the same rules (try any forbidden action through the API: 403). |
| 2 | Account creation | operator | **Accounts → Open account**, INR. The holder name is stored encrypted; search finds it by name or ID. |
| 3 | Credit, debit, transfer | operator | **Transactions → New transaction**: credit ₹20,000 into the new account; debit ₹1,500; transfer ₹2,000 to *Kaveri Supplies*. A debit larger than the balance is recorded as *Failed: insufficient funds*, and balances are unchanged. |
| 4 | Double-entry journal | operator | Open any completed transaction → **Journal** tab: one debit and one credit leg of equal amount. **Accounts** → an account → *Reconciled with journal*. |
| 5 | Lifecycle | operator | The transaction's **Hash chain** tab shows `txn.submitted` → `txn.completed`. Refund part of the transfer, then try to reverse it: refused, because it is partially refunded. |
| 6 | Multi-party approval | operator → approver1 → approver2 → operator | Transfer ₹60,000 from *Sunrise Traders Pvt Ltd — Treasury* (it needs 2 approvals above ₹50,000) → *Pending approval*. Sign as approver1 (**Authorization** or the transaction page → Approve → Sign approval), then approver2, then **Execute** as operator. |
| 7 | Separation of duties | operator, approver1 | The operator sees *Amend*, not *Approve*. approver1 cannot sign twice. **Amend** the amount → version 2 → earlier signatures show *stale version*. |
| 8 | Integrity verification | auditor | **Integrity → Run verification (Full)** → events re-hashed, witness *Consistent*. **Overview** shows "Verified through event #N" if newer events exist. |
| 9 | Witness checkpoints | auditor | **Integrity → Request checkpoint**; the witness card shows the signed tree size. Say explicitly: the witness runs on this Mac, so it demonstrates the mechanism, not independent rollback protection. |
| 10 | Forensic simulation | auditor | **Investigations → Tamper simulation** → *Rewrite history consistently* → Run in sandbox → incident with findings, timeline and expected-vs-actual hashes; **download the report**. Simulations run on a disposable sandbox copy (stored under the data directory's `sandbox/`); the live ledger is never attacked. *Investigate live ledger* is read-only. |
| 11 | Evidence export | auditor (or operator) | **Evidence**: the ₹60,000 transaction ID → Export & download. |
| 12 | Independent verification | anyone | Load the file → *This deployment's keys* → **VERIFIED**; *No pinned keys* → **VERIFIED_UNPINNED**. Edit one digit of `amountMinor` → **FAILED**. CLI: `./backend/build/tlx-verify <file> --witness-key <hex> --org-key <hex>`. |
| 13 | Offline sync | operator | **Sync center** → *Field tablet — Pune branch* → Disconnect → record an offline transfer → Reconnect → **Sync now** → merge results and a signed receipt. Tick *Lose the acknowledgement* and sync again → duplicates only, nothing posted twice. |
| 14 | Spending envelopes | operator | On the tablet: *Allocate envelope* from Ananya Iyer → the money moves to the device's hold account (shown as "reserved for offline devices" on the Overview). Spends it covers are final offline; **Release** returns the remainder. |
| 15 | Conflict resolution | operator → approver1 | *Collection agent handset* (offline since seeding, holding a ₹5,500 spend that would overdraw) → Reconnect → Sync → *overdraft* conflict. Sign in as approver1 → **Sync center → Conflicts** → Resolve with a note. Operators can see conflicts but cannot decide them. |
| 16 | Analytics | auditor | **Analytics**: volume, completed vs failed, approval delays, failure reasons, the six explainable risk indicators (labelled as indicators, not fraud). |
| 17 | Audit trail | auditor | **Audit trail**: actor, category, message, subject and chain sequence for every event; filter by subject. **Generate audit report**. |
| 18 | Backup and restore | terminal | Stop the server (Ctrl+C), run `scripts/backup-trustledger.sh … --same-device`, restore into a **new** folder with `scripts/restore-trustledger.sh`, restart. See [BACKUP_AND_RESTORE.md](BACKUP_AND_RESTORE.md). |

**Needs a separate, disposable instance (not the persistent one):**
- the cloned-device *equivocation* button, which writes a forged event into a device log and is off unless `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1`;
- the original TETL logger (v1), which needs its own key;
- anything you want to show without adding records.

Use the instructions below with a fresh `DEMO_DIR`.

Time-dependent seed data:
- the pending ₹65,000 *Bonus pool funding* request expires 72 h after initialisation;
- approvals are valid for 48 h.

Both are shown as new events, never as edits.

## 0. Setup (before the viva)
```bash
cd trustledger-x/backend
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
cd ../frontend && npm ci && npm run build && cd ..
# Use a FRESH data directory and port for the viva — never the development data in backend/data/tlx.
export DEMO_DIR="$HOME/tlx-demo-$(date +%Y%m%d-%H%M)"
cd backend
TLX_DATA_DIR="$DEMO_DIR" ./build/tlx seed-demo --quiet   # passwords go only to $DEMO_DIR/demo-credentials.txt (0600)
TLX_DATA_DIR="$DEMO_DIR" TETL_PORT=8090 TLX_STATIC_DIR="$PWD/../frontend/dist" ./build/tetl-server
```
Open <http://localhost:8090>. Passwords are in `$DEMO_DIR/demo-credentials.txt` (random per data directory, mode 0600). Keep two browser windows: one signed in as **operator**, one as **approver1** (use a private window for the second session).

To reset: stop the server (Ctrl+C or SIGTERM — it now exits at once and closes the database cleanly) and repeat the commands above with a **new** `DEMO_DIR`. Do not delete `backend/data/tlx` — it is the development dataset.

**Seeding modes.** `seed-demo` (standard) also creates a ₹5,000 transfer scheduled for +24 h, which the server's scheduler executes automatically. `seed-demo --public-demo` creates the same flows **without** that scheduled payment, and only into a new, empty, absolute `TLX_DATA_DIR`. Use it for any instance that keeps running (the persistent local setup in [LOCAL_MAC_SETUP.md](LOCAL_MAC_SETUP.md) does). In both modes the pending ₹65,000 request expires 72 h after seeding.

## 1. Create accounts (operator)
Accounts → **Open account** → "Demo Customer", INR. Point out: holder name encrypted at rest; chain records only its hash; External accounts make every currency sum to zero.

## 2. Deposit funds
Transactions → **New transaction** → Credit ₹20,000 into the new account → state *Completed*. Open it: **Journal** tab shows two legs (Debit EXT-INR, Credit account); **Hash chain** tab shows `txn.submitted` and `txn.completed` with linked hashes.

## 3. Withdraw funds
New transaction → Debit ₹1,500. Then try Debit ₹1,000,000 → it routes to approval (policy) — or try ₹25,000 → recorded as **Failed: Insufficient funds**, balances unchanged.

## 4. Transfer
Transfer ₹2,000 to another account. Explain atomicity: both legs or none (fault-injection test `./backend/build/tlx-tests fault_injection`).

## 5. Request approvals
Transfer ₹60,000 (above ₹50,000 threshold) → *Pending approval*, 0 of 2 signatures. Show the digest. Optional: **Amend** the amount → version 2, earlier approvals marked *Superseded*.

## 6. Approve (approver1, then approver2)
Authorization center → Approve → "Sign with my key". Show quorum bar. Operator cannot approve (separation of duties); approver cannot approve twice. After the second signature: *Approved* → operator clicks **Execute**.

## 7. Verify ledger integrity (auditor or admin)
Integrity center → Full verification → *Verified*, threads used, witness *Consistent*. Say explicitly: the demo witness runs on this same machine, so it illustrates the mechanism; real rollback protection needs the witness elsewhere. Show the chain visualisation and Merkle root; click **Request checkpoint**; run **Incremental** to show it checks only new events.

## 8. Tampering simulation
Investigations → choose **Rewrite history consistently** → Run in sandbox. Explain: the attacker recomputed every hash, so local checks pass — only the independent witness detects it (*Evidence: strong*). Repeat with **Restore an older database snapshot** → rollback detected.

## 9. Forensic investigation
Open the incident: timeline, findings with expected vs actual hashes, affected records, reproduction steps. Download **Forensic report** (Markdown). Point out the statement that it does not identify the attacker.

## 10. Export evidence
Open the executed ₹60,000 transfer → **Evidence** → Export & download.

## 11. Verify evidence independently
In the terminal (no server, no database):
```bash
# Use the package downloaded from the UI in step 10 (tlx-verify only reads the file; the server can keep running).
# Take the keys from a sheet you printed BEFORE the demo (an auditor must not trust keys served by the system being audited):
#   witness key: cat "$DEMO_DIR/witnesses/witness-1/witness.pub"     org key: GET /api/v2/evidence/anchors
./backend/build/tlx-verify ~/Downloads/evidence-<TXN-ID>.json --witness-key <hex> --org-key <hex>
``` Then edit one digit of `amountMinor` in the file and verify again → **FAILED**. In the UI, verify with "No pinned keys" → **VERIFIED_UNPINNED**.

## 12. Synchronise offline records
Sync center → "Field tablet — Pune branch": shows an envelope; **Disconnect**; record a ₹300 transfer (locally final, covered by envelope) and a large one (provisional); **Reconnect** → **Sync now**. Show device log vs server merge results and the signed receipt. Optionally tick "Lose the acknowledgement" then sync again → all *duplicate*, nothing double-posted.

## 13. Resolve a conflict
Open "Collection agent handset" (offline since seeding, with a ₹5,500 spend from an account another device already drew down) → Reconnect → Sync → conflict *overdraft*. Sign in as **approver1** (or admin): Sync center → Conflicts → Resolve → Accept or Reject with a note → recorded as `conflict.resolved` in the chain. (Operators can see conflicts but cannot decide them — separation of duties.) Optional equivocation demo: run `./backend/build/tlx-tests equivocation`; the "Simulate cloned device…" button appears only on an instance started with `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1`, because it writes a forged event into that instance's device log — use it only with a disposable `DEMO_DIR`.

## 14. Financial analytics
Analytics → daily volume, failures, approval delay statistics, and **Risk indicators**: canteen payments flagged for velocity and repetition, the electronics purchase as an amount outlier, two advances just below the approval threshold — each with the numbers that triggered it, labelled as indicators, not fraud.

## Backup / audit (if time permits)
Audit trail → Generate audit report; Encrypted backup (admin). CLI: `./backend/build/tlx backup verify <file>`. Explain that this in-app backup contains the database only (it cannot even be decrypted without `keys/backup.key`); a recoverable copy of the whole data directory is made with `scripts/backup-trustledger.sh` while the server is stopped ([BACKUP_AND_RESTORE.md](BACKUP_AND_RESTORE.md)).

## Benchmarks
`./backend/build-release/tlx-bench --quick` (≈2 s) — show the parallel speed-up and the envelope experiment table.
