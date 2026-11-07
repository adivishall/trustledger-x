# Feature Verification Matrix

Audit date: 7 Nov 2026 · Branch `trustledger-x-dev` @ `0401819` · Auditor: independent release-readiness audit (AI-assisted).

**How to read this.** "Tests" lists automated tests in `backend/tests/tlx/` (run: 35 cases, 436 checks, all pass). "Audit probe" means I exercised it myself in this audit against a **disposable** instance (port 18080, separate data directory) or a disposable `Platform`. Scripts and outputs are in [`evidence/`](evidence/). The live demo on :8080 was **not** modified.

Statuses: **VERIFIED** (code + automated test + audit probe) · **IMPLEMENTED — INSUFFICIENT TESTING** · **PARTIALLY IMPLEMENTED** · **SIMULATED** · **DOCUMENTED ONLY** · **PLANNED** · **BROKEN** · **NOT FOUND**.

Paths are relative to `backend/`.

## 1. Financial functionality

| Feature | Documentation claim | Implementation | API route | Test evidence | Audit/live evidence | Status | Limitations |
|---|---|---|---|---|---|---|---|
| Account creation | Accounts in 6 currencies | `AccountService::open` (`src/tlx/services/TransactionEngine.cpp:606`), `Account` | `POST /accounts` | `engine_credit_debit_transfer_and_double_entry_invariants` | Created 6 accounts via API (probe `api_flows.py`) | VERIFIED | Holder name is free text |
| Account management (freeze/unfreeze/close, limits) | Freeze, close, limits | `AccountService::setStatus/setLimits` | `POST /accounts/:id/status`, `/limits` | `approval_expiry_scheduling_and_limits` | Frozen account: debit recorded as **failed** "debits are blocked" | VERIFIED | |
| Credits / debits / transfers | Polymorphic types | `CreditTransaction`, `DebitTransaction`, `TransferTransaction` (`src/tlx/domain/Transactions.cpp`) | `POST /transactions` | `factory_builds_polymorphic_hierarchy_without_type_switches`, `engine_credit_debit_transfer_and_double_entry_invariants` | Probes T1–T3, T8 | VERIFIED | Operator can create credits (money from External) up to the approval threshold without approval — business-policy risk |
| Double-entry accounting | Every movement balanced; External accounts make each currency sum to zero | `PostingEngine::apply` (`src/tlx/domain/Account.cpp:114`), `JournalRepository` | — | `posting_engine_is_all_or_nothing`, `engine_credit_debit_transfer_and_double_entry_invariants` | Every probe ended with reconciliation `balanced` | VERIFIED | |
| Atomic transactions | All-or-nothing | `UnitOfWork` + fault hooks | — | `fault_injection_crash_mid_transfer_rolls_back_completely` (3 crash points) | — | VERIFIED | |
| Refunds | Partial, bounded by remainder | `RefundTransaction` | `POST /transactions/:id/refund` | `engine_refunds_reversals_never_rewrite_history` | Refund 101 of 100 → 400; refund 40 → 201 | VERIFIED | |
| Reversals | Once, not after partial refund, as new record | `ReversalTransaction` | `POST /transactions/:id/reverse` | `engine_refunds_reversals_never_rewrite_history` | 2nd reversal → 422; after partial refund → 422; original keeps its 2 journal lines, state `reversed` | VERIFIED | |
| Scheduled transactions | Executed by scheduler at due time | `scheduledForMs`, `TransactionEngine::runDue` (`:553`), `Platform::schedulerLoop` | `POST /transactions` with `scheduledFor` | `approval_expiry_scheduling_and_limits` (ManualClock) | Past date → 400 | IMPLEMENTED — INSUFFICIENT TESTING | Scheduler path does **not** re-check approval validity (execute path does) — backlog P2-1 |
| Idempotency | Same key + same body → original; different body → conflict | `findByIdempotencyKey`, unique index `(created_by, key)` | header or body | `engine_idempotency_keys_prevent_duplicates` | 20 parallel identical requests → **1** transaction, 19 replays; different body → 409 | VERIFIED | Scope is per creator |
| Multiple currencies | INR/USD/EUR/GBP/JPY/KWD, ISO precision | `Money`, `kCurrencies` (`src/tlx/core/Money.cpp:15`) | all | `money_parsing_overloads_and_precision`, `money_operators_are_exact_and_checked` | INR 3 decimals rejected; INR→USD transfer → `currency_mismatch` | VERIFIED | No FX (documented) |
| Transaction limits | Per-transaction and daily | `checkLimits` (`TransactionEngine.cpp:204`) | `/accounts/:id/limits` | `approval_expiry_scheduling_and_limits` | — | VERIFIED (tests) | Daily window is UTC day |
| Account reconciliation | Balances vs journal, zero-sum, journal balance | `ReconciliationService` | `GET /integrity/reconciliation` | `full_and_incremental_verification_on_clean_ledger` | `balanced` after every probe | VERIFIED | |
| Transaction history | Detail with journal, chain events, approvals | `TransactionEngine::detail` | `GET /transactions/:id` | `api_end_to_end_maker_checker_flow_and_evidence` | Used throughout probes | VERIFIED | |
| Search / filter / pagination | Filters, PagedResult | `TransactionFilter`, `PagedResult`, `kMaxPageSize = 200` | `GET /transactions` | `api_end_to_end_maker_checker_flow_and_evidence` | SQL-like search string returns 200 safely; page size clamped 1..200 | VERIFIED | |
| Disputes | Uphold → reversal/refund; reject → original stands | `openDispute/resolveDispute` (`:471`, `:492`) | `/transactions/:id/dispute`, `/disputes/:id/resolve` | `disputes_compensate_through_new_transactions` | Seeded dispute present | VERIFIED (tests) | Compensation above threshold goes to approval while the dispute already shows "upheld" |
| CSV import | All-or-nothing / best-effort | `BackupService::importCsv` | `POST /imports` | `encrypted_backups_and_csv_imports` | — | IMPLEMENTED — INSUFFICIENT TESTING | Not probed via API |
| Encrypted backup / restore | AES-GCM backups, restore to new file | `BackupService` | `/backups` | `encrypted_backups_and_csv_imports` | — | VERIFIED (tests) | |

## 2. Authorization

| Feature | Claim | Implementation | Route | Tests | Audit evidence | Status | Limitations |
|---|---|---|---|---|---|---|---|
| Roles admin/operator/approver/auditor | 4 roles, 16 permissions | `permissionsFor` (`src/tlx/domain/Security.cpp:14`) | all | `api_authentication_authorization_and_errors` | **68 routes × 4 roles + unauthenticated: 0 wrongly allowed, 0 wrongly denied** (`api_roles.py`) | VERIFIED | Admin can create approver accounts (no admin quorum) |
| Backend enforcement independent of UI | Declarative per-route permissions | `Router::dispatch` (`src/tlx/api/Router.cpp:68`) | all | — | Same matrix; tampered token → 401 | VERIFIED | |
| Multi-party approval + quorum | ≥ ₹50,000 → 2, ≥ ₹10,00,000 → 3 | `ApprovalPolicy`, `validApprovalCount` (`TransactionEngine.cpp:336`) | `/approve` | `multi_party_approval_binding_separation_of_duties_and_amendment` | ₹60,000 → `pending_approval`, required 2; execute before quorum → 409 | VERIFIED | |
| Separation of duties | Creator and operators cannot approve | `decide` (`:351`) | `/approve` | `multi_party_approval_binding_separation_of_duties_and_amendment` | Operator/auditor approve → 403; dual-role user approving own txn → 403 | VERIFIED | |
| Duplicate / concurrent approvals | One approval per approver per version | `UNIQUE(transaction_id, txn_version, approver_id)` | | | Same approver twice → 409; 5 parallel approvals by approver2 → 1 accepted, 4 × 409 | VERIFIED | |
| Rejection | Mandatory reason; terminal | `decide` | `/reject` | `multi_party_approval_binding_separation_of_duties_and_amendment` | No reason → 400; approve/execute after reject → 409 | VERIFIED | |
| Approval / pending expiry | 48 h validity, 72 h pending window | `ApprovalPolicy`, `runDue`, `execute` | | `approval_expiry_scheduling_and_limits` | Not time-travelled in live probe | VERIFIED (tests) | Approved transactions expire only when someone tries to execute them |
| Version binding | Amend invalidates prior signatures | `FinancialTransaction::amend`, digest | `/amend` | `multi_party_approval_binding_separation_of_duties_and_amendment` | After amend: 2 approval rows but only 1 valid → still pending; re-approval → approved | VERIFIED | |
| Approval history | Signed records, immutable | `tlx_approvals` + triggers | `/approvals/history` | | Triggers block UPDATE/DELETE | VERIFIED | |
| Exactly-once execution | Retries cannot double-execute | state machine + optimistic account versions + platform mutex | `/execute` | `concurrent_requests_preserve_financial_invariants` (8 threads) | **10 parallel executes → 1 × 200, 9 × 409; 2 journal lines; balance moved once** | VERIFIED | |
| Unauthorized handling | 401/403 JSON | `TlxApi::handle` | | | UI shows "Your role does not permit …" (browser, sandbox) | VERIFIED | UI still renders action buttons on directly-opened pages |

## 3. Integrity and security

| Feature | Claim | Implementation | Tests | Audit evidence | Status | Limitations |
|---|---|---|---|---|---|---|
| SHA-256 hash chain | Every business change chained, seq included | `ChainEvent::computeHash` (`src/tlx/crypto/ChainModel.cpp`) | `full_and_incremental_verification_on_clean_ledger` | sandbox attacks detected | VERIFIED | Alone cannot detect consistent rewrite (correctly documented) |
| HMAC checkpoints (legacy TETL) | Original feature kept | `src/services/IntegrityService.cpp` | 147 legacy checks | legacy tests pass ~94% of runs (flaky test, see report) | VERIFIED (legacy) | Key co-located (original weakness) |
| Encryption | AES-256-GCM for names/memos/backups | `EncryptionManager`, `Store::sealPii` | `ed25519_signatures_passwords_and_secretbox` | random 96-bit nonces from `RAND_bytes` | VERIFIED | No AAD binding ciphertext to its row |
| Digital signatures | Ed25519 approvals, witness, org, devices | `Ed25519KeyPair` (`src/tlx/crypto/Crypto.cpp`) | `ed25519_signatures_passwords_and_secretbox` | Tampered evidence → FAILED | VERIFIED | |
| Verification strategies | Full / incremental / evidence | `VerificationStrategy` subclasses (`include/tlx/services/Integrity.h:79`) | `full_and_incremental_verification_on_clean_ledger` | UI + API runs | VERIFIED | |
| Incremental verification | Only new events since checkpoint | `IncrementalStrategy` | `full_and_incremental_verification_on_clean_ledger` | bench: 0.21–0.23 ms | VERIFIED | |
| Parallel full verification | Segmented, boundary-checked | `verifyChainEvents` (`src/tlx/services/Integrity.cpp:82`) | `parallel_chain_verification_matches_sequential` | 2.40–2.54× on 8 threads | VERIFIED | |
| Rollback detection | Witness checkpoints detect rollback | `WitnessCoordinator::compareAll` (`src/tlx/services/Witness.cpp`) | `witness_refuses_rollback_fork_and_rewritten_history`, sandbox `snapshot_rollback` | **DB-only rollback detected; DB rollback + truncation of the co-located witness log → `consistent` / `valid` (not detected)** — `probe_rollback.cpp` | PARTIALLY IMPLEMENTED | Holds only while the witness is outside the attacker's control; default config puts it on the same host |
| Database replacement detection | Detected via witness | same | sandbox `compromised_host` | same caveat | PARTIALLY IMPLEMENTED | same |
| Checkpoint verification | Signed, pinned key | `Checkpoint::signatureValid`, Integrity.cpp:276 | sandbox `checkpoint_modification` | detected in sandbox | VERIFIED (mechanism) | "Pinned" key = key read from witness directory at start-up — not an independent pin |
| Key management | Keys generated at first run, 0600, none in code/browser | `Platform` key setup, `saveToFile` | | No hardcoded keys found; keys 0600; DB 0644; data dir 0755 | PARTIALLY IMPLEMENTED | No rotation; server holds unsealed signing keys during sessions; file perms |
| Witness verification | k-of-n witnesses with consistency proofs | `DirectoryWitness::cosign` | `witness_refuses_rollback_fork_and_rewritten_history` | — | VERIFIED (mechanism) | Only directory witnesses; no network witness |
| Integrity reports | Run records, Markdown reports | `IntegrityEngine`, forensic report | `full_and_incremental_verification_on_clean_ledger` | UI shows run detail | VERIFIED | |
| Passwords / sessions | PBKDF2, hashed bearer tokens, logout | `AuthService`, `PasswordHasher` | `api_authentication_authorization_and_errors` | 256-bit CSPRNG tokens; constant-time compare | VERIFIED | No throttling/lockout; 120k iterations (below current OWASP 600k guidance); no MFA |

## 4. Forensic investigation

| Feature | Implementation | Tests | Audit evidence | Status | Limitations |
|---|---|---|---|---|---|
| Attack simulator (10 scenarios) | `ForensicLab` (`src/tlx/services/Forensics.cpp`), separate sandbox `Platform` | `forensic_simulations_detect_every_attack_in_sandbox` | **All 10 detected** via API on sandbox: amount mod (moderate), encrypted payload (strong), deletion (strong), timestamp (moderate), reorder (strong), prev-hash (moderate), consistent rewrite (strong), snapshot rollback (strong), checkpoint mod (strong), compromised host (strong) | SIMULATED (by design) / VERIFIED | No scenario models an attacker who also controls the co-located witness |
| Incident identification, affected records, timeline, evidence strength | `Incident` records | `forensic_simulations_detect_every_attack_in_sandbox` | Incidents returned with findings | VERIFIED | |
| Live investigation (read-only) | `investigateLive` | `live_tampering_is_investigated_without_modifying_data` | Sandbox: clean | VERIFIED | |
| Investigation history | `/forensics/incidents` | API | listed | VERIFIED | Sandbox directories accumulate on disk |
| Cloned-device ("equivocation") simulation | `POST /sync/devices/:id/equivocate` → `DeviceNode::forgeEquivocation` | `device_equivocation_is_proven_and_device_suspended` | **Operates on live devices**, not a sandbox | IMPLEMENTED — contradicts "live records are never attacked" | Suspends a real (simulated) device and writes a conflict to the live chain |

## 5. Offline synchronisation

| Feature | Implementation | Tests | Audit evidence | Status | Limitations |
|---|---|---|---|---|---|
| Device registration, signed hash-linked log | `SyncService::provisionDevice`, `DeviceNode::record` | `tampered_offline_events_are_rejected` | — | SIMULATED device, VERIFIED server side | Devices are in-process objects with keys on the server's disk |
| Spending envelopes | `allocateEnvelope` (funding via normal approval policy), hold accounts `HLD-*` | `offline_envelope_spends_are_locally_final_and_merge_safely` | Probe: covered spend applied from hold account | VERIFIED | Server does not enforce envelope **expiry**; device enforces it |
| Event identifiers / idempotent merge | `offline:<eventId>` keys | `lost_receipts_and_interrupted_sync_never_duplicate` | — | VERIFIED (tests) | |
| Duplicate / equivocation / discontinuity detection | `synchronize` (`src/tlx/services/Sync.cpp:492`) | `device_equivocation_is_proven_and_device_suspended`, `tampered_offline_events_are_rejected` | Forged `credit` / malformed `debit` events from a device key → **rejected** by polymorphic `validate()` | VERIFIED | Server does not whitelist event kinds (defence in depth) |
| Conflict detection | overdraft / insufficient_funds conflicts | `concurrent_offline_overspend_becomes_explicit_conflict` | Seeded "Collection agent handset" → 1 overdraft conflict | VERIFIED | |
| Conflict resolution | `resolveConflict` | `concurrent_offline_overspend_becomes_explicit_conflict` | Approver resolved (reject) via API | PARTIALLY IMPLEMENTED | Approver can resolve but cannot list conflicts or open Sync center; operator can list but not resolve → only **admin** can do it in the UI. Status updates are outside the unit of work |
| Signed finality receipts | receipts in `SyncSession` | `lost_receipts_and_interrupted_sync_never_duplicate` | — | VERIFIED (tests) | |
| Recovery after interrupted sync | `interruptAfter` option | `lost_receipts_and_interrupted_sync_never_duplicate` | — | VERIFIED (tests) | |
| Real device client | — | — | — | PLANNED | Documented as not implemented |

## 6. Evidence verification

| Feature | Implementation | Tests | Audit evidence | Status | Limitations |
|---|---|---|---|---|---|
| Export (no PII, Merkle proofs, approvals, checkpoint, signed manifest) | `EvidenceService::exportPackage` | `evidence_package_independent_verification` | Exported 5.3 KB package from sandbox | VERIFIED | |
| Import / verify in UI | `POST /evidence/verify` | `api_end_to_end_maker_checker_flow_and_evidence` | — | VERIFIED (tests) | |
| Manifest, signature, hash, checkpoint checks | `EvidenceVerifier::verify` (`src/tlx/crypto/Evidence.cpp`) | `evidence_package_independent_verification` | Pinned → exit 0; unpinned → 2; wrong witness key → 1; amount edited → 1 (manifest + digest failures) | VERIFIED | |
| Independent verifier | `tools/tlx_verify.cpp` links `tlx_foundation` only | — | `otool -L`: no SQLite | VERIFIED | Auditor must obtain keys out of band; `/evidence/anchors` serves them from the same server (circular if used as the trust source) |
| Report generation | text + JSON | `evidence_package_independent_verification` | report text produced | VERIFIED | |

## 7. Analytics

| Feature | Implementation | Audit evidence | Status | Limitations |
|---|---|---|---|---|
| Statistics, daily volume, counts by type/state | `Analytics.cpp` | Overview + Analytics pages render | VERIFIED (UI) | |
| Velocity, repeated payments, amount outlier, below-threshold, pass-through, failed bursts | six rules | 14 indicators returned on sandbox, each with numeric explanation | VERIFIED | Rule-based indicators, not fraud detection (correctly labelled) |
| Approval analytics | approval delay stats | UI | IMPLEMENTED — INSUFFICIENT TESTING | |
| Reconciliation analytics | reconciliation endpoint | balanced | VERIFIED | |
| Live observer counters | `LiveMetrics` (atomics) | UI | VERIFIED (UI) | Reset on restart |

## 8. Platform / tooling

| Feature | Status | Evidence |
|---|---|---|
| `/api/v2` 70 routes match `docs/API.md` | VERIFIED | Script compared route table vs doc: 70/70, 0 permission mismatches |
| Legacy TETL `/api` | VERIFIED (legacy suite) | 147 checks; one test flaky (6.25 % theoretical, 10/200 measured) |
| `tlx` CLI | IMPLEMENTED — INSUFFICIENT TESTING | `seed-demo` exercised; prints passwords to stdout |
| `tlx-bench` | VERIFIED | Re-run twice; within ±5 % of committed results |
| Frontend 11 sections + login | VERIFIED (sandbox browser) | Role navigation correct for all 4 roles; no JS exceptions; no horizontal overflow at 375 px |
| Network witness, TLS, MFA, key rotation, real device client, browser-side signing, FX | PLANNED / NOT IMPLEMENTED | Confirmed absent in code; correctly listed as not implemented in FEATURE_INVENTORY |
