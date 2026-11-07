# Security Audit — TrustLedger X

Audit date: 7 Nov 2026 · Commit `0401819` · Scope: `backend/` C++ code, HTTP API, frontend token handling, data directory, keys. Method: code review plus probes against **disposable** instances only (see [`evidence/`](evidence/)). This is an engineering review for an academic project, **not** a certification.

## 1. Summary

The cryptographic building blocks are chosen and used correctly, and the authorization layer held up under a full role × route test. The main weakness is architectural and already partly acknowledged in `SECURITY_ARCHITECTURE.md`. **In the default configuration the "independent" witness is a directory on the same host**, so the rollback and replacement detection that the project advertises can be defeated by anyone who can write files in the data directory. I reproduced this. Several documents describe rollback detection without that qualification.

| Area | Verdict |
|---|---|
| Algorithms and primitives | Sound (SHA-256, Ed25519, AES-256-GCM, PBKDF2-HMAC-SHA256, OpenSSL `RAND_bytes`) |
| Authorization (API) | Strong: 68 routes × 4 roles plus unauthenticated calls, 0 errors |
| Financial concurrency | Strong: single-writer mutex, optimistic versions, unique constraints; races tested |
| Rollback / replacement detection | **Conditional**: only against an attacker who cannot touch the witness. Default config fails this |
| Key management | Basic: keys generated at first run (0600), no rotation, keys live beside the data |
| Authentication | Basic: no throttling, no MFA, no TLS |

## 2. Cryptographic review

| Item | Finding | Evidence | Assessment |
|---|---|---|---|
| Hash construction | Chain hash covers seq, event id, type, subject, payload hash, timestamp, previous hash (actor details are inside the hashed payload); domain-separated prefixes (`TLX-EVT-v1`, `TLX-OFFLINE-v1`, `TLX-SESSION`) | `src/tlx/crypto/ChainModel.cpp`, `Sync.cpp:28`, `AuthService.cpp:14` | OK |
| Merkle tree | RFC 9162 leaf/node prefixes, inclusion and consistency proofs | `src/tlx/crypto/Merkle.cpp`; test over sizes 1–33 | OK |
| Signatures | Ed25519 via `EVP_DigestSign/Verify`; verify checks key and signature length and catches all errors | `Crypto.cpp` `verifyHex` | OK |
| Randomness | `RAND_bytes` for tokens (32 bytes), ids, salts, GCM nonces | `Clock.cpp randomHex`, `EncryptionManager.cpp:78` | OK. Legacy TETL uses `mt19937_64` for transaction ids (not secrets) |
| AES-256-GCM | Random 96-bit nonce per encryption, 128-bit tag checked by OpenSSL | `EncryptionManager.cpp` | OK. **No associated data**: a sealed holder name can be copied onto another row without detection by GCM (P3) |
| Password storage | PBKDF2-HMAC-SHA256, 120,000 iterations, 16-byte salt, constant-time comparison (`CRYPTO_memcmp`) | `Crypto.cpp` | Acceptable for a demo. OWASP's current guidance for PBKDF2-SHA256 is 600,000 iterations (P2) |
| Approver signing keys | Ed25519 seed sealed with an AES-GCM key derived from the password; unsealed at login and kept in server memory for the session | `AuthService::login` | Honest design note in docs; the **server** can sign as any logged-in approver (P3, documented) |
| Tag / MAC comparison | Constant-time where secrets are compared | `constantTimeEquals` | OK |
| Hardcoded secrets | None in TLX code or the frontend bundle. Test fixtures contain test-only keys (`tests/tlx/Fixtures.h`) | grep of `src`, `include`, `frontend/dist` | OK |
| Secrets in logs | `tlx seed-demo` **prints all demo passwords to stdout** as well as writing the 0600 file | observed in this audit | P2. Avoid running it in front of an audience or into recorded logs |
| Error disclosure | Unexpected `std::exception` messages are returned to the client (`internal_error`); e.g. a numeric `amount` gives HTTP 500 "field must be a string: amount" | `TlxApi.cpp:285`; probe T8 | Low (P2): no secrets observed, but internal messages reach clients |

## 3. Key management

| Key | Location (default) | Mode | Rotation | Risk |
|---|---|---|---|---|
| Organisation signing key | `<data>/keys/org.key` | 0600 | none | Same host as the ledger |
| PII key | `<data>/keys/pii.key` or `TLX_PII_KEY` | 0600 | none | Same host |
| Backup key | `<data>/keys/backup.key` | 0600 | none | **Stored next to the data it protects**, so backups copied with the data directory are not protected |
| Witness key | `<data>/witnesses/witness-1/witness.key` | 0600 | "by adding a new witness directory" | **Same host and same OS user as the ledger** |
| Device keys | `<data>/devices/DEV-*.key` | 0600 | none | Simulated devices: their private keys live on the server |
| Database | `<data>/trustledger.sqlite` | **0644** (world-readable) | — | Contains password hashes and sealed signing keys; other local users could brute-force offline (P2) |
| Data directories | `keys/`, `witnesses/` | **0755** | — | P2: should be 0700 |

Key files are written with the process umask and then `chmod 0600` (`Crypto.cpp` `saveToFile`). That leaves a short window where they may be world-readable (P3).

**"Pinned" keys are not independent.** `WitnessCoordinator::pinnedKey` returns the public key of whichever key file is currently in the witness directory, and `GET /evidence/anchors` serves the "trust anchors" from the same server that produced the evidence. An auditor who takes anchors from the server is not pinning anything. Real pinning requires obtaining keys out of band, for example printed in the report or held by the auditor beforehand.

## 4. Threat model

Residual risk: **H** high, **M** medium, **L** low (for an academic deployment; production would be stricter).

| # | Threat | Attack scenario | Existing mitigation | Remaining weakness | Evidence | Residual |
|---|---|---|---|---|---|---|
| T1 | Modified database row | Attacker edits amounts, memos or hashes in SQLite | Hash chain; ledger↔chain cross-check; append-only triggers | Triggers are bypassable by anyone with file access; detection still works | 10/10 sandbox attacks detected | L |
| T2 | Deleted records | Delete chain or journal rows | seq gaps, broken links, checkpoint root mismatch | — | `record_deletion` detected (strong) | L |
| T3 | Consistent history rewrite | Recompute every hash after an edit | Witness checkpoint root mismatch | Defeated if the attacker also rewrites the witness log (T5) | `hash_rewrite` detected in sandbox | M |
| T4 | Database rollback / snapshot replacement | Restore an older copy of `trustledger.sqlite` | Witness `compareAll` → `rollback` | Defeated if the attacker also truncates `witness-log.jsonl`; **no key needed** | `probe_rollback.cpp`: DB-only rollback → `rollback`/`invalid`; DB + witness-log truncation → `consistent`/`valid` | **H (default config)**, L with a witness outside the attacker's control |
| T5 | Compromised host (root or service user) | Full control of the data directory | Witness signature + consistency proofs | Default witness directory is on the same host and user; its key is readable by that user; the witness log is not verified against an external high-water mark | Code: `Witness.cpp` `latest()` reads the file; `pinnedKey` from file | **H (default)** |
| T6 | Checkpoint rollback | Replace stored checkpoints | Signature check against the witness key | Key "pin" comes from the witness directory | `checkpoint_modification` detected | M |
| T7 | Replayed or duplicated transactions | Resend a POST, retry after timeout | Idempotency key unique per creator; request hash comparison | Requests **without** a key are not deduplicated | 20 parallel identical requests → 1 txn | L |
| T8 | Double execution / double spend | Parallel execute or parallel transfers | Platform mutex, state machine, optimistic versions | — | 10 parallel executes → 1; 10 parallel ₹1,000 transfers on ₹1,000 → 1 completed, 9 failed | L |
| T9 | Stolen credentials | Password guessing or stolen token | PBKDF2; 256-bit tokens hashed at rest; logout revocation; session TTL | **No rate limit or lockout**; no MFA; tokens readable by any script on the page (sessionStorage) | code review | M |
| T10 | Login DoS | Flood `/auth/login` | — | Each login runs PBKDF2 twice **while holding the global platform mutex**, blocking all API requests; HTTP server creates a thread per connection (inherited, documented) | code: `TlxApi::handle` locks before dispatch | M |
| T11 | Malicious administrator | Admin creates extra approver accounts, then approves with them | Users and roles are audited in the chain | No admin quorum or separation; admin can change the approval policy alone (`PUT /policy`) | Role matrix | M (inherent; document it) |
| T12 | Malicious operator | Creates credits (money from External) below threshold repeatedly | Approval threshold; `below_threshold_pattern` and velocity analytics flags | No per-operator credit limit | Analytics probe shows indicators | M |
| T13 | Compromised approver key | Sign approvals | Keys sealed by password; separation of duties | Server holds unsealed keys during sessions; no rotation or revocation list | code | M (documented) |
| T14 | Fake or cloned device | Forge offline events | Ed25519 device signature, per-device hash chain, equivocation proof → suspension | Device keys stored on the server (simulation); server does not whitelist event kinds and does not enforce envelope expiry | `probe_sync.cpp`: forged `credit` and `debit` rejected by `validate()`; legitimate `transfer` applied | M |
| T15 | Offline conflicts | Two devices overspend one account | Explicit conflict queue, nothing silently resolved | Resolution status update is outside the unit of work; role gap (approver cannot list) | seeded conflict → resolved via API | L |
| T16 | Network interception | Sniff tokens or data | Bound to 127.0.0.1; CORS restricted | **No TLS** | code | H if exposed beyond localhost; L on localhost |
| T17 | Insider edits to evidence after export | Modify package | Signed manifest, digest, Merkle proofs | Anchors must be pinned out of band | `tlx-verify` tampered → FAILED | L |
| T18 | Static file traversal | `/../../keys/org.key` | Static server path normalisation | — | 5 traversal variants → 404 | L |
| T19 | Live "attack" endpoint | Auditor/admin calls `POST /sync/devices/:id/equivocate` on the live system | Requires `run_forensics` | Writes a forged event into a live device log; a later sync suspends the device and records a conflict | code review | L (no money moves) but contradicts "live records are never attacked" |

## 5. Authorization review

* Routes declare their permission in one table; `Router::dispatch` authenticates and checks the permission before calling the handler. Handlers add object-level checks: creator-only amend, creator-or-admin cancel, separation of duties in `decide`.
* Probe (`evidence/api_roles.py`): every protected route answered 401 without a token, 403 to every role lacking the permission, and never 403 to a role holding it. A tampered token → 401.
* UI visibility matches permissions for all four roles (browser, sandbox). Pages opened directly by URL show "Your role does not permit …" instead of a skeleton. Action buttons are still drawn, but the API refuses them.
* **Gap:** `resolve_conflicts` belongs to approver and admin, but listing conflicts (`GET /sync/conflicts`) and the Sync center need `manage_devices` (operator and admin). Only admins can complete conflict resolution from the UI.

## 6. Concurrency

* All `/api/v2` requests and the scheduler run under `Platform::mutex()`, so there is a single SQLite writer. Parallel verification workers receive copies, not the connection.
* Optimistic account versions and unique indexes back this up if a second process (the `tlx` CLI) writes the same database.
* Tested here: idempotency race, double-spend race, parallel approvals, parallel execution (results in §4). Built-in test `concurrent_requests_preserve_financial_invariants` (8 threads).
* **Not tested:** ThreadSanitizer. On this machine (macOS 27, Apple clang 17) the TSan runtime segfaults and ASan hangs, even on a one-line program, so no sanitizer verdict on threads or memory is available. UBSan ran cleanly on the project code.
* Cost: global serialisation (about 2,700 txn/s measured). PBKDF2 inside the lock makes logins block everything (T10).

## 7. Offline trust model

* Devices are simulated objects whose private keys are on the server's disk. Any claim that "the device proves X" therefore assumes the server did not forge it. Fine for a demonstration, not a real trust boundary.
* Envelope-covered spends are submitted with `preAuthorized = true`. They bypass per-transaction approval, on the reasoning that funding the envelope went through the normal approval policy (verified: `allocateEnvelope` calls `submit` without pre-authorisation). This is a policy decision and should be stated: an approved envelope authorises any payee.
* Server-side `covered` check (`Sync.cpp:615`) tests status, device, account, currency and remaining amount, but **not expiry**. Expiry is enforced only by the (simulated) device.
* Event kind is taken from the device payload. Credit and malformed debit events were rejected by type validation in my probe, but an explicit server-side allow-list would be safer.

## 8. Witness limitations

| Statement in the project | Verified? |
|---|---|
| "Witness checkpoints detect rollback … as long as at least one witness is not controlled by the attacker" (`SECURITY_ARCHITECTURE.md:22`) | **True**, and correctly qualified |
| "anchors its hash chain with independent witness checkpoints (closing a weakness where the integrity key lived on the attacked host)" (`PROJECT_REPORT.md` abstract) | **Not true by default.** The witness key and log also live on the attacked host |
| "any later alteration — including rollback or complete rewrite by the host — is detected" (`PROJECT_REPORT.md §3`) | **Overstated**: the host can rewrite the co-located witness log |
| VIVA Q46: "Detection needs an anchor the attacker cannot rewrite — our independent witness checkpoint" | True only with an external witness |
| Network witness | **Not implemented** (confirmed: only `DirectoryWitness` exists) |
| TLS | **Not implemented** (plain HTTP server bound to 127.0.0.1) |
| MFA | **Not implemented** |
| Key rotation | **Not implemented** beyond configuring a new witness directory |
| Real device client | **Not implemented** (in-process `DeviceNode`) |

**Guarantees that need an independent component.** Rollback detection, replacement detection and consistent-rewrite detection all need a witness (or out-of-band record of the latest checkpoint) that the ledger host cannot write. Non-repudiation of approvals needs approver keys the server cannot use (client-side signing). Device authenticity needs keys on real devices.

**Cheapest meaningful improvement for the demo:**
* Point `TLX_WITNESS_DIRS` at a directory owned by a different OS user or on removable media that you unmount.
* Print the witness public key and the latest checkpoint (tree size and root) on paper or in the report, so the "pin" exists outside the machine.

## 9. Remaining vulnerabilities and mitigations

Prioritised in the project's fix backlog (P0–P3; the P1 items have since been fixed — see the README). Summary:

1. Co-located witness defeats rollback detection; pins are self-referential. Correct the documentation claims now; separate the witness for the demo; longer term, a network witness plus a configured key pin plus a persisted high-water mark held outside the host.
2. No login throttling, and PBKDF2 inside the global lock. Add per-user and per-IP backoff, and hash outside the mutex.
3. Data directory and DB permissions. `umask 077` / `chmod 700` at start-up.
4. Scheduler executes without re-checking approval validity.
5. Server does not enforce envelope expiry or event-kind allow-list.
6. Live equivocation endpoint. Restrict it to sandbox platforms.
7. `seed-demo` prints passwords. Write them only to the 0600 file.
8. PBKDF2 iterations 120k → 600k (cost: slower logins).
