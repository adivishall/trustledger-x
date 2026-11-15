# Security Architecture and Guarantees

This document states what each mechanism **does** and **does not** guarantee. Every "detected" claim below is backed by a test or a forensic simulation in the repository.

## 1. Trust model

| Party | Trusted for | Not trusted for |
|---|---|---|
| Ledger host (server, DB, `keys/`) | Availability; executing business rules | Integrity of its own history (it may be compromised) |
| Witness(es) | Not signing two inconsistent histories | Availability, confidentiality |
| Approver | Their own decisions (signed with their key) | — |
| Auditor | Choosing which public keys to pin | — |
| Field device | Its own signed log | Honesty (equivocation is detected) |

## 2. Mechanisms

| Mechanism | Implementation | Guarantee | Limit |
|---|---|---|---|
| Event hash chain | `crypto/ChainModel.cpp`; seq, type, subject, payload hash, timestamp and previous hash all hashed | Any edit, deletion, reorder or back-dating of an event is detected **unless** the attacker recomputes every later hash | Alone, cannot detect a consistent rewrite or rollback (demonstrated by `hash_rewrite`) |
| Ledger cross-check | `crossCheckLedger()` | Edits to `tlx_transactions` / `tlx_journal` that bypass the chain are detected (digest and legs compared) | Depends on the chain itself being intact |
| Reconciliation | `ReconciliationService` | Balances = journal; each currency sums to 0; every journal balances | Financial invariant, not proof of authorship |
| Witness checkpoints | `services/Witness.cpp` | Rollback, truncation, snapshot replacement and consistent rewrites of witnessed history are detected — **as long as at least one witness is not controlled by the attacker** | Events after the last checkpoint are protected only by the local chain until the next checkpoint (auto every 25 events in the server) |
| Pinned witness keys | `WitnessCoordinator::pinnedKey`, `checkLocalCheckpoints` | Locally stored checkpoints re-signed with an attacker key are rejected (`compromised_host`) | Pins come from configuration; an attacker who changes server config *and* runs their own witness is out of model |
| Ed25519 approvals | `ApprovalRecord::signingMessage` | Approval binds txn id, **version, digest**, approver, decision, times and reason hash; any edit voids it | Server holds the unlocked key during the session (see 3) |
| AES-256-GCM for PII | `Store::sealPii` (original `EncryptionManager`) | Confidentiality at rest; ciphertext edits fail authentication (`encrypted_payload_modification`) | Key on the host |
| Evidence packages | `crypto/Evidence.cpp`, `tlx-verify` | Third party can verify one transaction offline; status `VERIFIED` only with pinned keys | Proves cryptographic facts, not business legitimacy |
| Device logs | `services/Sync.cpp` | Device tampering after signing is rejected; equivocation produces a cryptographic proof and suspends the device | A device whose key is stolen can sign new valid events |
| Idempotency | engine + sync | Retries and lost acknowledgements never double-post | Keys are per creator |
| Sessions | `AuthService` | Bearer token = 32 random bytes; only SHA-256 stored; 8 h expiry; logout revokes | No MFA; HTTP is plain (deploy behind TLS) |
| Passwords | PBKDF2-HMAC-SHA256, 120,000 iterations, per-user salt | Offline guessing cost; unknown users cost the same work (no timing enumeration) | Iteration count tuned for a demo laptop |
| Login throttling | `services/LoginRateLimiter.cpp`, `TlxApi::login` | Per-name temporary lockout (5 failures / 15 min → 60 s, doubling, max 15 min), global bucket (burst 20, 30/min), ≤ 4 concurrent verifications, ≤ 4,096 tracked names; HTTP 429 + `Retry-After`. Password hashing runs **outside** the platform mutex | Not per IP (on a loopback-only server every client is 127.0.0.1); a flood can delay logins, though signed-in users keep working |
| Static files | `api/StaticFiles.cpp` | Only regular files inside the canonical dashboard root: absolute, encoded, traversal and symlink-escape paths, special files and secret-looking names (`.key`, `.sqlite`, credentials…) are refused; the root may not overlap the data directory | — |
| HTTP lifecycle | `api/HttpServer.cpp` | Loopback bind by default (`TLX_BIND_ADDRESS` opts a hosted container in to `0.0.0.0` behind an HTTPS proxy, see DEPLOY_RENDER.md); `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`, `nosniff`; fixed worker pool and bounded queue (`503`); per-request read deadline (`408`); SIGINT/SIGTERM via a self-pipe stop the accept loop at once; all workers are joined before the database closes | Hand-written HTTP/1.1 subset, no TLS; one request per connection |

**Hashing alone never prevents deletion, rollback or replacement of a database.** It makes changes detectable relative to an anchor the attacker cannot rewrite — here, the witness.

## 3. Key management

| Key | Location | Purpose |
|---|---|---|
| `keys/pii.key` (or `TLX_PII_KEY`) | Generated on first run | Seal holder names and memos |
| `keys/org.key` | Generated on first run | Sign evidence manifests, envelope grants, finality receipts |
| `keys/backup.key` | Generated on first run | Encrypt the in-app database backups |
| `witnesses/*/witness.key` | Witness directory — **move off-host in production** | Cosign checkpoints |
| User signing seeds | `tlx_users.signing_sealed`, AES-GCM under PBKDF2(password, separate salt) | Approvals; unlocked into memory at login, wiped on logout |
| Device keys | `devices/<id>.key` (simulated devices) | Sign offline events |

No secret is compiled into the program; demo passwords are random per installation (`demo-credentials.txt`, mode 0600; `seed-demo --quiet` keeps them off the terminal). The browser never receives a key.

**File creation (since the hosting hardening):** keys are created with exclusive-create semantics and mode 0600 set on the open descriptor (never overwritten, no world-readable window); new directories are 0700; the SQLite database is pre-created 0600 so its `-wal`/`-shm` files inherit 0600; backups, reports, evidence exports, witness logs and credential files are 0600. Existing directories are not chmod-ed.

**Fail-closed startup:** with `TLX_REQUIRE_EXISTING_KEYS=1`, a missing or malformed database, PII/organisation/backup key, witness key, witness log (when the ledger records checkpoints from that witness) or device key/log stops startup, and nothing is generated or overwritten. Without it (development default) missing keys are generated, which on a restored directory would silently replace identities. The local start script (`scripts/start-local-trustledger.sh`) always sets it and also compares the key files with fingerprints recorded at initialisation; see [LOCAL_MAC_SETUP.md](LOCAL_MAC_SETUP.md).

**Key rotation:** witness rotation is supported by configuring a new witness directory (new id/key) alongside the old one during a transition; checkpoints carry the witness id and key, and verification compares them with the key of the configured witness **of that id**. Note that this "pin" is the key currently found in the witness directory, so it only means something if that directory is outside the attacker's control; auditors should take witness and organisation keys from an out-of-band source (printed sheet, prior evidence), not from `GET /evidence/anchors` on the server being audited. Automated rotation workflows for org/PII keys are **not implemented** (documented limitation).

## 4. Tested attacks (tests/tlx/test_integrity.cpp, test_sync.cpp, test_api.cpp)

| Attack | Detected by | Evidence strength |
|---|---|---|
| Change transaction amount | `ledger_row_modified` | moderate |
| Modify encrypted memo | `encrypted_field_tampered` | strong |
| Delete chain record | `sequence_gap`, `witness_divergence` | strong |
| Back-date event | `event_hash_mismatch` | moderate |
| Reorder events | `event_hash_mismatch`, `chain_link_broken` | moderate |
| Modify previous hash | `chain_link_broken` | moderate |
| Consistent rewrite | `witness_divergence`, `checkpoint_root_mismatch` only | strong |
| Restore old snapshot | `rollback_detected` | strong |
| Modify stored checkpoint | `checkpoint_signature_invalid` | strong |
| Compromised host with forged key | `checkpoint_key_untrusted`, `witness_divergence` | strong |
| Direct balance edit (live) | `balance_mismatch`, `ledger_unbalanced` | weak/moderate |
| Tampered evidence / missing approvals / wrong keys | evidence verifier `FAILED` | — |
| Device log tampering, equivocation, duplicates, replay | sync tests | — |
| Unauthenticated / unauthorised API calls, malformed JSON | 401 / 403 / 400 in API tests | — |
| Static-file escape (`//etc/hosts`, `//<abs>/keys/org.key`, `%2F`, `%2e%2e`, mixed encodings, symlinks, FIFOs) | refused with 404/400 (`test_http.cpp`, unit and through a live loopback server) | — |
| Password guessing / login flood | 429 after the limits above; other API requests unaffected (`test_hosting.cpp`) | — |
| Missing/malformed keys or witness/device state with fail-closed startup | startup refused, nothing generated (`test_hosting.cpp`, `scripts/tests/test-backup-restore.sh`) | — |

**Tested and NOT detected (by design of the default configuration):** restoring an old database **and** truncating the co-located witness log to the matching size — verification reports *valid* (reproduced in `docs/audit/evidence/probe_rollback.cpp`). This is the "witness controlled by the attacker" case.

**Not tested and therefore not claimed:** TLS, large-scale denial of service (only bounded-resource behaviour is tested), side channels, a colluding witness, stolen device keys, SQL-level attacks while the server is running concurrently with an attacker.

## 5. Residual risks
Witness co-located by default (rollback detection is then defeatable by anyone who can write the data directory); in-memory signing keys on the server; login throttling is per account name and global, not per client; no TLS (the server only binds to 127.0.0.1 and is meant for use on the same machine); hand-written HTTP/1.1 subset (bounded, but not a hardened production server); a determined flood can still exhaust the worker pool or the login budget (availability, not integrity); no MFA; no org/PII/backup key-rotation workflow; simulated devices. Local-only operation and its limits: [LOCAL_MAC_SETUP.md](LOCAL_MAC_SETUP.md).

The cloned-device (equivocation) simulation endpoint writes to a device log of the server it runs on; it is therefore refused unless the instance is started with `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1`, which should only be done for disposable demo data.
