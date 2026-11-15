# Feature Verification Matrix

**Audit date:** 12 Nov 2026.
**Scope:** branch `local/mac-hosting-hardening` (base `6639a1e`) plus the uncommitted local hardening and product changes.
**Supersedes:** the 7 Nov 2026 matrix for `trustledger-x-dev` @ `0401819`, which remains in Git history.

Every status below is backed by a test that **was executed** in this audit. Evidence columns:

| Column | Meaning |
|---|---|
| **Unit** | `tlx-tests` case that calls C++ classes directly (`backend/tests/tlx/test_*.cpp`) |
| **API** | `tlx-tests` case that drives `TlxApi::handle` in-process (`test_api.cpp`, `test_regressions.cpp`), or `scripts/qa/api-acceptance.mjs` (**A**) over real HTTP |
| **E2E** | `scripts/tests/test-local-e2e.sh` (**E**), `scripts/qa/restart-and-clone.mjs` (**R**), `scripts/tests/test-backup-restore.sh` (**B**) |
| **Browser** | `scripts/qa/ui-journeys.mjs` (**J**: real React build, one browser session per role) and `ui-survey.mjs` (**S**: every page × 4 roles × 1440/1280/390 px) |

All automated QA ran against disposable synthetic data on port 18180. The QA harness refuses `production-demo`, `restore-test-*`, `local-backups` and port 18080.

**Statuses:**
* **VERIFIED**: code + automated test + end-to-end/browser exercise;
* **VERIFIED (unit/API)**: automated tests only;
* **SIMULATED**: works, but stands in for a real-world component;
* **PARTIALLY IMPLEMENTED**;
* **NOT IMPLEMENTED**.

## 1. Financial functionality

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Accounts: open, view, search, filter | `AccountService` (`src/tlx/services/TransactionEngine.cpp`), `AccountRepository::list` (in-memory decrypted name search) | `engine_credit_debit_transfer_and_double_entry_invariants` | A (Accounts: 13 checks), J (open + search), S | VERIFIED | Name search decrypts in memory |
| Freeze / unfreeze / close | `Account::freeze/close`, `isSystemManaged` | `regression_envelope_hold_accounts_cannot_be_used_directly` | A (freeze blocks debits, credits still accepted; closed refuses credits; reopen refused; external refused), J (freeze/unfreeze) | VERIFIED | Freeze blocks debits only, by design |
| Per-transaction and daily limits | `TransactionEngine::checkLimits` | `approval_expiry_scheduling_and_limits` | A (per-transaction limit enforced) | VERIFIED | Daily window is the UTC day |
| Credit / debit / transfer | `CreditTransaction`, `DebitTransaction`, `TransferTransaction` | `factory_builds_polymorphic_hierarchy_without_type_switches`, `engine_credit_debit_transfer_and_double_entry_invariants` | A, J | VERIFIED | |
| Input validation (zero, negative, precision, overflow, JSON numbers, currency mismatch, unknown accounts, malformed JSON) | `Money::parse`, `TransactionFactory::specFromJson`, `validate()` | `money_parsing_overloads_and_precision`, `money_operators_are_exact_and_checked`, `regression_numeric_json_amount_is_a_validation_error` | A (15 invalid-input checks, int64-limit amount) | VERIFIED | Leading/trailing spaces are trimmed |
| Double-entry posting, all-or-nothing | `PostingEngine::apply`, `UnitOfWork`, fault hooks | `posting_engine_is_all_or_nothing`, `fault_injection_crash_mid_transfer_rolls_back_completely` | A (balanced legs; balances unchanged after failure), J (journal tab) | VERIFIED | |
| Concurrency (no double spend) | Single writer behind the platform mutex; optimistic account versions | `concurrent_requests_preserve_financial_invariants` | A (20 parallel transfers on ₹1,000: exactly 10 complete, balance 0) | VERIFIED | Single SQLite writer |
| Idempotency | Unique `(created_by, idempotency_key)`, request hash | `engine_idempotency_keys_prevent_duplicates` | A (replay → 200 same id, posted once; same key + other body → 409) | VERIFIED | Scope is per creator |
| Refunds | `RefundTransaction` (bounded by completed refunds, re-validated at execution) | `engine_refunds_reversals_never_rewrite_history` | A (partial, over-refund refused), J (refund dialog) | VERIFIED | |
| Reversals | `ReversalTransaction` | `engine_refunds_reversals_never_rewrite_history`, `regression_reversal_of_fully_refunded_transaction_message` | A | VERIFIED | Not allowed after a partial refund (refund the rest instead) |
| Scheduled transactions | `TransactionEngine::runDue`, `Platform` scheduler | `approval_expiry_scheduling_and_limits`, **`scheduled_execution_revalidates_approvals_at_due_time`** | A (scheduled state, cancel, past date refused) | VERIFIED | **Fixed 12 Nov:** the scheduler now re-checks approvals at the due time |
| Disputes and compensation | `openDispute`, `resolveDispute`, settlement derived from the compensation's state (`disputeJson` in `src/tlx/api/TlxApi.cpp`) | `disputes_compensate_through_new_transactions`, **`regression_dispute_is_settled_only_when_its_compensation_executes`**, **`regression_dispute_refund_path_closes_original_after_refund`** | A (open, resolve), J (dispute → "compensation pending" → approvals → "settled") | VERIFIED | **Fixed 12 Nov:** a dispute is no longer shown as final before the compensation executes; an unsuccessful compensation can be decided again |
| Search, filters, pagination | `TransactionFilter`, `PagedResult` | `paged_result_and_constrained_paginate` | A (disjoint pages, ID search, account/kind filters, bad date → 400) | VERIFIED | Free-text search matches the transaction ID only; memos are encrypted |
| Reconciliation | `ReconciliationService` | `full_and_incremental_verification_on_clean_ledger` | A (balanced after every section), R (after restart) | VERIFIED | |
| CSV import | `BackupService::importCsv` | `encrypted_backups_and_csv_imports`, `regression_envelope_hold_accounts_cannot_be_used_directly` | — | VERIFIED (unit/API) | Not driven through the browser |

## 2. Authorization

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Role permissions (admin, operator, approver, auditor) | `permissionsFor` (`src/tlx/domain/Security.cpp`), `Router::addProtected` | `api_authentication_authorization_and_errors` | A (11 forbidden cases), S (every page per role; direct URL to a forbidden page shows "Not available for your role" with no failing request) | VERIFIED | |
| Multi-party approval: threshold, two signatures, execute | `ApprovalPolicy`, `TransactionEngine::decide/execute` | `multi_party_approval_binding_separation_of_duties_and_amendment`, `api_end_to_end_maker_checker_flow_and_evidence` | A, J (approver1 in Authorization, approver2 on the transaction page, operator executes) | VERIFIED | |
| Signatures bound to version + digest; amendment invalidates | `ApprovalRecord`, `validApprovalCount` | `multi_party_approval_binding_separation_of_duties_and_amendment` | A (stale_version after amend) | VERIFIED | |
| Separation of duties (creator ≠ approver; operator can't approve; approver and auditor can't execute) | `validApprovalCount`, permissions | same | A (dual-role user cannot approve own) | VERIFIED | |
| Rejection needs a reason; duplicates refused | `decide` | same | A, J (button disabled until a reason is typed) | VERIFIED | |
| Approval and pending expiry | `ApprovalRecord::expiredAt`, `runDue` | `approval_expiry_scheduling_and_limits`, `scheduled_execution_revalidates_approvals_at_due_time` | — (needs simulated time) | VERIFIED (unit) | |
| Login, sessions, logout | `AuthService` (PBKDF2, sealed Ed25519 keys) | `api_authentication_authorization_and_errors` | A (logout invalidates the token), J (wrong password, reload keeps the session, sign out) | VERIFIED | No MFA |
| Login throttling | `LoginRateLimiter` | `login_limiter_*` (3), `login_api_returns_429_and_recovers_after_the_lockout`, `login_password_checks_do_not_block_other_api_requests` | — | VERIFIED (unit/API) | Per name + global; not per IP (loopback only) |

## 3. Integrity and forensics

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Hash chain, full verification, ledger cross-check | `IntegrityEngine`, `FullVerification` | `full_and_incremental_verification_on_clean_ledger` | A, J (Run verification), R (valid after restart) | VERIFIED | |
| Incremental verification | `IncrementalVerification` | same | A | VERIFIED | |
| Parallel verification | `verifyChainEvents` (threads for ≥ 2,048 events) | `parallel_chain_verification_matches_sequential`, `tlx-bench` | — | VERIFIED (unit + benchmark) | Small ledgers use 1 thread |
| Merkle inclusion and consistency proofs | `MerkleTree` (RFC 9162 style) | `merkle_inclusion_and_consistency_proofs_rfc9162` | A (evidence Merkle check) | VERIFIED | |
| Witness checkpoints | `WitnessCoordinator`, `DirectoryWitness` | `witness_refuses_rollback_fork_and_rewritten_history` | A, J (Request checkpoint) | VERIFIED | **Same-machine witness:** demonstrates the mechanism, not independent rollback protection |
| Ten forensic attack simulations | `ForensicLab` (disposable sandbox per run) | `forensic_simulations_detect_every_attack_in_sandbox` | A (all 10 detected with expected findings, timeline, strength), J (incident page + report download) | VERIFIED | Simulations; they never touch live records |
| Live investigation (read-only) | `ForensicLab::investigateLive` | `live_tampering_is_investigated_without_modifying_data` | A, J (clean; chain unchanged) | VERIFIED | |

## 4. Evidence

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Export (signed manifest, approvals, Merkle proof, checkpoint) | `EvidenceService` | `evidence_package_independent_verification` | A, J (download) | VERIFIED | Names and memos excluded (hashes only) |
| In-app verification: VERIFIED / VERIFIED_UNPINNED / FAILED | `EvidenceVerifier` | same | A (deployment, unpinned, wrong keys, tampered amount, missing approvals, bad signature), J (VERIFIED, then tampered → failed) | VERIFIED | |
| Independent CLI `tlx-verify` (no database) | `tools/tlx_verify.cpp` | — | A (pinned → VERIFIED exit 0; unpinned → non-zero; tampered → non-zero) | VERIFIED | Auditors should pin keys obtained out of band |

## 5. Offline synchronisation (simulated devices)

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Device provisioning, signed hash-linked offline logs | `SyncService`, `DeviceNode` | `offline_envelope_spends_are_locally_final_and_merge_safely`, `tampered_offline_events_are_rejected` | A, J | SIMULATED (devices) / VERIFIED (protocol) | Devices are in-process objects |
| Sync, duplicates, interrupted sync, lost acknowledgement, finality receipts | `SyncService::synchronize` | `lost_receipts_and_interrupted_sync_never_duplicate` | A (interrupt, drop receipt, resync without double posting), J | VERIFIED | |
| Spending envelopes (reserve, spend, release) | `allocateEnvelope`, `releaseEnvelope`, `HLD-*` accounts | `offline_envelope_spends_are_locally_final_and_merge_safely`, `regression_failed_envelope_release_is_not_recorded_as_released` | A, J | VERIFIED | |
| Overdraft conflicts and resolution | `SyncConflict`, `resolveConflict` | `concurrent_offline_overspend_becomes_explicit_conflict`, `api_conflict_visibility_and_device_attack_opt_in` | A (operator 403, approver resolves, resolving twice refused) | VERIFIED | |
| Equivocation, suspension, reinstatement | `SyncService` | `device_equivocation_is_proven_and_device_suspended` | R (cloned device on a disposable instance: suspended, both signatures kept, approver resolves, operator sees "Awaiting an approver", approver reinstates in the browser) | VERIFIED | The simulation is disabled on the normal instance (`TLX_ALLOW_DEVICE_ATTACK_SIMULATION`) |

## 6. Analytics, audit, operations

| Feature | Implementation | Unit / API tests | QA / browser | Status | Limitations |
|---|---|---|---|---|---|
| Overview, daily volume, states, types, approval delays, failure reasons, top accounts per currency | `AnalyticsService`, `LiveMetrics` | `regression_top_accounts_are_ranked_per_currency` | A (totals match the transaction list and chain head), S | VERIFIED | |
| Risk indicators: amount outlier, velocity, below-threshold pattern, rapid pass-through, repeated payment, failed-attempt burst | `AnalyticsService::anomalies` | `regression_rapid_pass_through_flags_each_outflow_once` | A (every flag has an explanation and score) | VERIFIED | Heuristic indicators, not fraud findings |
| Audit trail (actor, time, category, subject, chain sequence), filter, pagination, report | `AuditLogRepository`, observer in `Platform::wireObservers` | `regression_audit_trail_names_the_transaction_step` | A, S | VERIFIED | The audit report is a Markdown file, not signed |
| Notifications (only still-actionable work) | Notification observer + read-time filter | `regression_notifications_hide_work_that_is_already_done` | A | VERIFIED | |
| In-app encrypted backup | `BackupService` (AES-256-GCM) | `encrypted_backups_and_csv_imports` | A | VERIFIED | Database only; use the cold backup scripts for full recovery |
| Cold backup / restore of the whole data directory | `scripts/backup-trustledger.sh`, `restore-trustledger.sh` | — | B (42 checks), E (real same-device backup + restore) | VERIFIED | External-drive mode not exercised (no drive attached) |
| Persistence across restart | SQLite + key files | `http_server_repeated_start_stop_cycles` | E, R (counts, chain head, every balance identical) | VERIFIED | |
| Loopback-only HTTP server, static-file containment, graceful shutdown, overload/timeout handling | `HttpServer`, `StaticFileServer` | `static_files_*` (4), `http_server_*` (11), `platform_shutdown_on_sigterm_closes_database_after_last_request` | E (LAN refused, traversal refused, SIGINT/SIGTERM) | VERIFIED | Limited DoS protection; HTTP without TLS (loopback) |
| Private file permissions, fail-closed keys | `SecureFiles`, `TLX_REQUIRE_EXISTING_KEYS` | `hosting_*` (6) | E (missing, replaced or exposed keys refused) | VERIFIED | Key rotation not implemented |
| Public-demo seeding | `tlx seed-demo --public-demo --quiet` | `public_demo_seed_*` (2), `standard_seed_still_schedules_the_payment` | E, QA runs | VERIFIED | |
| Legacy TETL logger (v1) | `src/api/ApiRoutes.cpp` etc. | `tetl-tests` (147) | Hidden when disabled (`legacyLogger` in `/health`) | VERIFIED (unit) | Off in the local setup (needs its own key) |
| MFA, key rotation, HSM, real device clients, independent remote witness | — | — | — | NOT IMPLEMENTED | Documented limitations |
