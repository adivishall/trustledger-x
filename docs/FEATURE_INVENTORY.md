# Feature Inventory

Only features that are implemented and exercised by tests or the running UI are listed. "Demo" says how to show it.

## Core financial operations
| Feature | Implementation | Demo |
|---|---|---|
| Multiple accounts, 6 currencies with ISO precision | `domain/Account`, `core/Money` | Accounts → Open account |
| Credit, debit, transfer | `CreditTransaction`, `DebitTransaction`, `TransferTransaction` | Transactions → New |
| Partial refunds (bounded by remainder) | `RefundTransaction` | Transaction → Refund |
| Full reversals (once, not after partial refund) | `ReversalTransaction` | Transaction → Reverse |
| Double-entry journal, External accounts, zero-sum per currency | `PostingEngine`, `JournalRepository` | Transaction → Journal tab; Integrity → Reconciliation |
| Lifecycle state machine (13 states) | `TransactionStateMachine` | Transaction detail "allowed next states" |
| Scheduled transactions (approvals re-checked at the due time; lapsed approvals → expired, nothing posted) | `scheduledForMs` + scheduler thread (`TransactionEngine::runDue`) | New transaction → Schedule |
| Per-transaction and daily limits | `checkLimits` | Account → Limits |
| Freeze / unfreeze / close accounts | `Account::freeze` etc. | Account detail |
| Idempotency keys (header or field) | `TransactionStore::findByIdempotencyKey` | Double-click submit creates one txn |
| Disputes (uphold → reversal/refund, reject → original stands). Settlement shown from the compensation's real state: *compensation pending* until it executes, *settled* after, *did not execute* (decide again) if it was rejected/expired/failed | `openDispute`, `resolveDispute`, `disputeJson` | Transaction → Dispute → Related |
| Search, filters, pagination | `TransactionFilter`, `PagedResult` | Transactions filters |
| CSV import (all-or-nothing / best-effort) | `BackupService::importCsv` | Audit trail → Bulk import |

## OOP / C++ architecture
Polymorphic hierarchy, factory, strategy, observer, repository, unit of work, composition root, templates (`Result`, `EventBus`, `PagedResult`, `DocumentRepository`), exception hierarchy, RAII, thread pool — see `CPP_CONCEPTS_GUIDE.md`.

## Security
| Feature | Demo |
|---|---|
| Users, roles (admin, operator, approver, auditor), 16 permissions | Authorization → Users & roles |
| PBKDF2 passwords, hashed bearer tokens, logout revocation | API tests |
| PII sealed with AES-256-GCM | DB inspection shows ciphertext |
| Keys generated at first run (0600), none in code or browser | `data/tlx/keys` |
| Encrypted, authenticated backups; restore to a new file only | Audit trail → Encrypted backup; `tlx backup verify` |

## Integrity verification
| Feature | Demo |
|---|---|
| Hash-chained events (seq included) for every business change | Integrity → chain visualisation |
| Full verification (parallel), incremental, evidence strategies | Integrity → Run verification |
| Ledger cross-check against the chain | Live tamper test / investigation |
| Reconciliation (balances vs journal, zero-sum, journal balance) | Integrity → Reconciliation |
| Witness checkpoints with RFC 9162 consistency proofs; auto every 25 events | Request checkpoint; witness card |
| Rollback / divergence detection against witnesses — **only while the witness is outside the attacker's control**; the default witness directory is on the same host, so an attacker who can write it can hide a rollback (see `docs/audit/SECURITY_AUDIT.md`) | Investigations → snapshot rollback (sandbox; witness untouched) |

## Forensic investigation
| Feature | Demo |
|---|---|
| 10 sandboxed attack simulations through the real engine | Investigations → Run in sandbox |
| Incidents: findings, expected vs actual hashes, affected transactions, account impact, timeline, evidence strength, reproduction | Incident page |
| Live investigation (no data modified) | Investigate live ledger |
| Markdown forensic report | Forensic report button |

## Multi-party authorisation
| Feature | Demo |
|---|---|
| Configurable thresholds per currency, required approvals, validity and pending expiry | Authorization → Approval policy |
| Ed25519 signatures bound to transaction version + digest | Approval dialog; transaction approvals tab |
| Separation of duties (creator cannot approve; operators cannot approve) | Approve button hidden / 403 |
| Amendment invalidates earlier approvals | Amend → "Superseded" |
| Rejection with mandatory reason; expiry of approvals and pending items | Reject dialog; scheduler |
| Notifications to approvers/operators | Bell icon |

## Offline operation
| Feature | Demo |
|---|---|
| Device registration with own key and signed hash-linked log | Sync center → Register device |
| Spending envelopes (hold accounts, signed grants), release | Device → Issue envelope / Release |
| Final vs provisional offline spends | Device → Record offline transaction |
| Merge with signatures, continuity, duplicates, equivocation, conflicts | Sync now |
| Signed finality receipts; lost-receipt and interrupted-sync recovery | Sync options |
| Conflict resolution recorded in the chain (listed for operators and approvers; resolved by approvers or admins) | Sync center → Conflicts → Resolve (as approver or admin) |
| Device suspension / reinstatement (approvers and admins reinstate from Sync center → Conflicts); cloned-device (equivocation) simulation — **disabled by default** because it writes to a live device log; enable only on a disposable demo instance with `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1` | `./build/tlx-tests equivocation`, or Device → Simulate cloned device on an opted-in demo instance |

## Evidence management
| Feature | Demo |
|---|---|
| Per-transaction evidence package (no PII) with Merkle proofs, approvals, checkpoint, signed manifest | Evidence → Export |
| Independent verifier (CLI `tlx-verify`, UI, strategy) with pinned keys; text + JSON reports | Evidence → Verify; terminal |
| Parallel batch verification | test `evidence_package_independent_verification` |

## Analytics
Daily volume and completion/failure charts, counts by type/state, failure reasons, approval delay statistics, most active accounts, six explainable risk-indicator rules (amount outlier, velocity, repeated payment, below-threshold pattern, rapid pass-through, failed-attempt burst), live observer counters. Demo: Analytics page.

## Frontend
11 sections plus login (Overview, Transactions, Accounts, Authorization, Integrity, Investigations, Evidence, Sync center, Analytics, Audit trail, TETL logger v1 — listed only when the v1 logger runs); role-aware navigation and direct-URL guard sharing one permission table (`frontend/src/lib/access.ts`); loading, empty and error states; toasts; keyboard-accessible dialogs; responsive layout; session in sessionStorage only.

## Tooling
`tlx` CLI (seed-demo, status, verify, checkpoint, forensic, evidence, backup, import, report, user add), `tlx-verify`, `tlx-bench`, legacy `tetl`, `scripts/dev-backend.sh`.

## Not implemented (honest list)
Remote (network) witness service and out-of-band witness key pinning; automated rotation of org/PII keys; TLS termination; MFA; client-side (browser) signing keys; real physical device client; FX conversion between currencies; per-user notification read state; frontend component tests (only unit tests of client and formatting).
