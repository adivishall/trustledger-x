# Demonstration Script (≈ 20 minutes)

Everything below uses implemented features. Numbers you see will differ from any screenshot because demo data is generated per installation.

## 0. Setup (before the viva)
```bash
cd trustledger-x/backend
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
cd ../frontend && npm ci && npm run build && cd ..
# Use a FRESH data directory and port for the viva — never the development data in backend/data/tlx.
export DEMO_DIR="$HOME/tlx-demo-$(date +%Y%m%d-%H%M)"
cd backend
TLX_DATA_DIR="$DEMO_DIR" ./build/tlx seed-demo     # prints the new passwords: do this before the audience arrives, then `clear`
TLX_DATA_DIR="$DEMO_DIR" TETL_PORT=8090 TLX_STATIC_DIR="$PWD/../frontend/dist" ./build/tetl-server
```
Open <http://localhost:8090>. Passwords are in `$DEMO_DIR/demo-credentials.txt` (random per data directory, mode 0600). Keep two browser windows: one signed in as **operator**, one as **approver1** (use a private window for the second session).

To reset: stop the server and repeat the commands above with a **new** `DEMO_DIR`. Do not delete `backend/data/tlx` — it is the development dataset.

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
Audit trail → Generate audit report; Encrypted backup (admin). CLI: `./backend/build/tlx backup verify <file>`.

## Benchmarks
`./backend/build-release/tlx-bench --quick` (≈2 s) — show the parallel speed-up and the envelope experiment table.
