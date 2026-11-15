# TrustLedger X — Multi-Party Financial Transaction Provenance and Integrity Platform

*Project report (evolved from the "Tamper-Evident Financial Transaction Logger", TETL).*

## 1. Abstract
TrustLedger X is a C++17 financial ledger with a React/TypeScript dashboard that follows a financial event from creation through approval, double-entry execution, tamper-evident recording, verification, reconciliation, dispute, compensation and independent audit. It replaces the original single-account logger's enum-driven processing with a polymorphic transaction hierarchy, adds signed multi-party approvals, anchors its hash chain with witness checkpoints signed by a key that *can* live off the attacked host (the original integrity key had to live on it; in the demo configuration the witness still runs on the same machine, so it shows the mechanism, not real independence), provides sandboxed forensic simulation of ten tampering attacks, exports evidence packages that auditors verify without database access, and supports offline devices with spending envelopes and signed finality receipts. The system is tested by 78 C++ test cases (5,887 checks), the preserved 147-check legacy suite (a separate binary), 42 backup/restore script checks, 77 local end-to-end checks and 16 frontend tests, and benchmarked on real runs. A separate acceptance run drives every workflow through the real API (206 checks) and the real React build in a browser (58 journey checks, plus a page survey of 4 roles × 11 pages × 3 screen sizes); see [PRESENTATION_WALKTHROUGH.md](PRESENTATION_WALKTHROUGH.md).

## 2. Introduction
Financial records must be correct (accounting invariants), attributable (who authorised what), and provably unaltered. Simple logs record events but cannot show that a powerful insider did not rewrite or roll them back.

## 3. Problem statement
Build a ledger where (a) money is never created or destroyed by software errors, (b) high-value actions need several independently signed approvals, (c) any later alteration — including rollback or complete rewrite by the host — is detected and explained, **provided at least one witness holding a checkpoint is outside the attacker's control** (hashing alone cannot detect a rollback), (d) evidence can be checked by outsiders, and (e) branches can keep working offline without silently losing or duplicating money.

## 4. Motivation
Audit findings on the original project (docs/BASELINE_AUDIT.md): polymorphism not used in processing, no templates, one account only, and an HMAC checkpoint key stored on the same machine as the database.

## 5. Objectives
Academic: demonstrate core C++/OOP concepts in real code. Engineering: complete, secure, tested system. Research: evaluate an offline-finality mechanism experimentally and report the results honestly.

## 6. Existing system
TETL: C++17 + SQLite + OpenSSL; AES-GCM encrypted names; SHA-256 chain; HMAC checkpoint file; 15 HTTP endpoints; React dashboard.

## 7. Limitations of the existing system
See BASELINE_AUDIT.md §3–§9 (single account, no approvals, enum dispatch, co-located HMAC key, optional manual checkpoints, no auth).

## 8. Proposed system
Feature list: FEATURE_INVENTORY.md. The original logger is preserved on `/api/*`.

## 9. System architecture
ARCHITECTURE.md §1–§2 (context diagram; four libraries; independent auditor tool links no database code).

## 10–13. UML: class, sequence, use-case diagrams
Class and sequence diagrams: ARCHITECTURE.md §3–§4. Use cases:

```mermaid
flowchart LR
  Op((Operator)) --> UC1[Open account] & UC2[Create transaction] & UC3[Execute approved] & UC4[Manage devices / sync] & UC5[Open dispute]
  Ap((Approver)) --> UC6[Approve / reject with signature] & UC7[Resolve sync conflict]
  Au((Auditor)) --> UC8[Verify integrity] & UC9[Run forensic simulation] & UC10[Export / verify evidence] & UC11[View audit trail]
  Ad((Admin)) --> UC12[Manage users & policy] & UC13[Backups] & UC8
  Ext((External auditor)) --> UC14[tlx-verify package]
```

## 14. Database schema
ARCHITECTURE.md §5 (13 tables, migrations v1–v3, append-only triggers, CHECK constraints).

## 15. Data flow
Request → Router (authenticate, permission) → service under platform mutex → UnitOfWork (rows + chain event) → COMMIT → EventBus observers (audit, notifications, metrics, integrity monitor) → scheduler creates witness checkpoints and reconciles in the background.

## 16. Algorithms
* **Posting:** validate journal balanced → project balances on copies → reject overdraft → apply (strong guarantee).
* **Approval counting:** distinct approvers, approve decision, same version and digest, unexpired, valid signature, not the creator.
* **Parallel chain verification:** segment, verify in workers, check boundaries (Integrity.cpp `verifyChainEvents`).
* **RFC 9162 Merkle** root, inclusion and consistency proofs (`crypto/Merkle.cpp`).
* **Witness cosign:** refuse smaller tree, refuse same size with different root, verify consistency proof, sign, append to own log.
* **Offline merge:** SYNC_PROTOCOL.md.
* **Anomaly rules:** robust z-score (median/MAD > 3.5), 10-minute velocity window, repeated payments, structuring band (90–100% of threshold), pass-through, failed bursts.

## 17. Cryptographic architecture
SECURITY_ARCHITECTURE.md: SHA-256 chain, Ed25519 approvals/witness/org/device signatures, AES-256-GCM PII and backups, PBKDF2 passwords, sealed signing keys, pinned trust anchors.

## 18. C++ OOP concepts
CPP_CONCEPTS_GUIDE.md (16 sections with file:line references).

## 19. Design patterns
Factory, Strategy, Observer (required) plus Repository, Unit of Work, Composition Root/DI, Template Method, Prototype, State Machine, table-driven Router.

## 20. Financial workflows
Deposit/withdraw/transfer; maker–checker for amounts above policy thresholds; scheduled payments; refunds and reversals as new compensating transactions; disputes; offline envelopes and conflict resolution.

## 21. Security analysis
SECURITY_ARCHITECTURE.md §4–§5, including untested threats that are therefore not claimed.

## 22. Testing
| Suite | Scope | Result (final run) |
|---|---|---|
| `tlx-tests` (78 cases, 5,887 checks) | Money, templates, EventBus, thread pool, Merkle (all sizes 1–33), Ed25519/PBKDF2/SecretBox, state machine, factory polymorphism, posting strong guarantee, engine flows, idempotency, approvals, expiry, scheduling, limits, disputes, fault injection, witnesses, parallel verification, 10 forensic attacks, live tamper, evidence (tamper/missing/unpinned), backups/corruption, CSV, 8-thread concurrency, offline sync (envelopes, conflicts, lost receipts, interrupted sync, equivocation, tampering), API auth/authz/errors/end-to-end, conflict visibility, attack-simulation opt-in; hosting hardening: static-file containment (absolute/encoded/traversal/symlink paths), HTTP server lifecycle (SIGINT/SIGTERM in a child process, in-flight completion, overload 503, read deadlines, concurrency, restart), login throttling and 429, file permissions, fail-closed keys, `seed-demo --public-demo`; audit regressions (envelope hold accounts protected, failed envelope release not recorded, numeric JSON amount → 400, fully-refunded reversal message, stale approval notifications hidden, risk flag de-duplication, audit lines naming the lifecycle step, per-currency top accounts, legacy-logger health flag, readable equivocation detail, scheduled execution re-checks approvals, disputes settled only when their compensation executes) | **All pass** |
| `tetl-tests` (legacy) | Original TETL behaviour | **147 / 147 pass** |
| Frontend `npm test` | Legacy API client (6) + money formatting, amount validation, v2 client (3) | **9 / 9 pass** |
| Browser walkthrough | Overview, transactions, integrity, investigations (sandbox simulation), sync center, analytics, authorization (approval signing to quorum) | Worked; three UI defects found and fixed (two layout, one endless loading state on forbidden pages) |
| Independent release audit (`docs/audit/`) | Role × route matrix (68 routes × 4 roles), concurrency races, malformed input, benchmark re-runs, rollback probes | Invariants held; findings and fixes summarised in the README |

Reliability: crash between database operations (fault hooks at three points) leaves balances and journal unchanged and the transaction retryable; interrupted sync and lost receipts never duplicate; corrupted backups are rejected.

## 23. Performance evaluation
docs/benchmarks/RESULTS.md (Apple M4, optimised build): ~2,600 transfers/s single writer (p50 0.25 ms, p99 4.2 ms); full verification of 8,007 events incl. cross-check 79 ms; incremental 0.22 ms; 250,000-event chain re-hash 302 ms on 1 thread vs 125 ms on 8 (2.4×); evidence export 9.6 ms, verification 0.15 ms; offline merge 0.52 ms/event; peak RSS 186 MiB.

## 24. Results
All required milestones implemented; every simulated attack detected with the expected finding category; independent evidence verification works without database access. Offline experiment: envelope-covered spends were never refused at merge (0 in 60 trials — guaranteed by construction because envelopes never exceed the balance, so this verifies the implementation rather than measuring an effect), versus 29–427 refused promises (totals over 20 trials per K) when every offline spend is promised without any limit. The 6–13% lower value applied comes mostly from not returning unused envelope money before provisional spends are merged; see `docs/audit/BENCHMARK_VALIDATION.md` §4. The experiment does not establish novelty.

## 25. Limitations
Default witness co-located with the server — an attacker who can write the data directory can roll back the database **and** truncate the witness log, and verification then passes (reproduced in the audit); real separation needs a witness on another machine or account (`TLX_WITNESS_DIRS`) and a key pinned out of band; server-held session signing keys; simulated devices; no TLS/MFA; single SQLite writer; no FX; no automated org/PII key rotation; synthetic benchmark workloads.

## 26. Future scope
Network witness service and k-of-n witnesses across organisations; WebCrypto client-side signing; real mobile device client; PostgreSQL backend with row-level concurrency; key rotation workflows; formal verification of the state machine; a fairer offline experiment (online spending during the offline window, staggered sync).

## 27. Conclusion
The project now uses C++ and OOP to enforce financial and security properties rather than merely illustrate syntax, and it is honest about what cryptography can and cannot guarantee: hashing detects changes, but only an independent anchor detects rollback.

## 28. References
* RFC 9162, Certificate Transparency v2 (Merkle trees, inclusion and consistency proofs).
* RFC 8032, Ed25519. NIST SP 800-38D, GCM. RFC 8018, PBKDF2.
* S. Crosby, D. Wallach, *Efficient Data Structures for Tamper-Evident Logging*, USENIX Security 2009.
* A. Ahmad, S. Lee, M. Peinado, *HardLog*, IEEE S&P 2022.
* P. O'Neil, *The Escrow Transactional Method*, ACM TODS 11(4), 1986.
* D. Barbará, H. Garcia-Molina, *The Demarcation Protocol*, EDBT 1992 / VLDB J. 3, 1994.
* C2SP tlog-cosignature specification; transparency.dev witness.
