# Running TrustLedger X locally on a Mac

TrustLedger X runs as a web application **for this Mac only** at <http://127.0.0.1:18080>. Nothing is published to the internet or the local network, and no hosting service, tunnel, domain or paid service is involved.

## 1. Architecture

```
Browser on this Mac ──http──▶ 127.0.0.1:18080  tetl-server (C++17)
                                               ├─ /api/v2/*  API (OpenSSL, single SQLite writer)
                                               └─ /*         built React dashboard (frontend/dist)
                                                        │
          ~/Library/Application Support/TrustLedgerX/production-demo/   (0700, outside Git)
          ├── trustledger.sqlite (+ -wal/-shm)        ledger database
          ├── keys/pii.key, org.key, backup.key        PII sealing, organisation signing, backup encryption
          ├── witnesses/witness-1/                     witness key, public key, checkpoint log
          ├── devices/                                 simulated device keys and logs
          ├── sandbox/  reports/  backups/  exports/   forensic sandboxes, audit reports, in-app DB backups, evidence
          └── demo-credentials.txt                     only until you move the passwords to a password manager
          production-demo.key-fingerprints.sha256      SHA-256 of the key files, recorded at initialisation
```

* The server binds to **127.0.0.1 only** (hard-coded in `backend/src/main.cpp`). It is unreachable from other devices on the network, which `scripts/tests/test-local-e2e.sh` verifies.
* Every new directory is created 0700 and every new key, database, backup, report, log and credentials file 0600.
* The start script always runs with `TLX_REQUIRE_EXISTING_KEYS=1`, so a missing or malformed key stops the server instead of being regenerated. It also compares the key files with the fingerprints recorded at initialisation.
* The development data in `backend/data/tlx` is never used. The scripts refuse any data directory inside the Git checkout or under `backend/data`.

## 2. One-time build

The local hardening is on the branch `local/mac-hosting-hardening`. Build output goes to `backend/build` and `frontend/dist`, both ignored by Git.

```bash
cd "$HOME/Projects/OOP cp/trustledger-x-github"
```

```bash
git branch --show-current
```

Expected output: `local/mac-hosting-hardening`.

```bash
cmake -S backend -B backend/build -DCMAKE_BUILD_TYPE=Release && cmake --build backend/build -j
```

```bash
(cd backend/build && ./tlx-tests && ./tetl-tests)
```

```bash
(cd frontend && npm ci && npm test && npm run build)
```

Optional full local test. It uses a temporary data directory on port **18180** (so it never collides with your running instance on 18080), refuses to run if any path would resolve to the real data directory, and removes everything it created:

```bash
bash scripts/tests/test-local-e2e.sh
```

Rebuild after pulling changes with the same commands. Your data directory is not affected.

## 3. First-time initialisation (once)

```bash
bash scripts/init-local-trustledger.sh
```

This creates `~/Library/Application Support/TrustLedgerX/production-demo` (refusing if it already exists and is not empty) and runs `tlx seed-demo --public-demo --quiet`. That generates **synthetic** records and credentials:

* accounts, transactions, approvals, a dispute and two simulated offline devices;
* five users (admin, operator, approver1, approver2, auditor) with random passwords;
* all keys (PII, organisation, backup, witness, devices).

Details:

* `--public-demo` creates **no** automatically scheduled payment; the standard seed would add a ₹5,000 transfer that the scheduler executes 24 h later.
* `--quiet` writes the passwords only to `demo-credentials.txt` (mode 0600), never to the terminal.
* The script never seeds an existing database and never overwrites a credentials file.

It then checks:
* every key file exists and is well-formed;
* permissions are 0700 for directories and 0600 for files;
* SQLite `integrity_check` and `foreign_key_check` pass;
* there are no scheduled transactions;
* `tlx status` and a full `tlx verify` pass with `TLX_REQUIRE_EXISTING_KEYS=1`.

Finally it records the key fingerprints.

Save the passwords, then delete the file:

```bash
open -e "$HOME/Library/Application Support/TrustLedgerX/production-demo/demo-credentials.txt"
```

```bash
rm "$HOME/Library/Application Support/TrustLedgerX/production-demo/demo-credentials.txt"
```

Still time-dependent (synthetic, by design): the pending ₹65,000 "Bonus pool funding" request is marked **Expired** by the scheduler 72 h after seeding, and approvals are valid for 48 h. These are new ledger events, never rewrites.

## 4. Daily use

1. Open Terminal.
2. Start the application:

   ```bash
   cd "$HOME/Projects/OOP cp/trustledger-x-github" && bash scripts/start-local-trustledger.sh
   ```

3. Open <http://127.0.0.1:18080> and sign in.
4. Use TrustLedger X.
5. Press **Ctrl+C** in that Terminal window to stop it.

   Alternatively, from another window:

   ```bash
   bash scripts/stop-local-trustledger.sh
   ```

The start script prints the URL and runs the server in the foreground. It refuses to start if:
* the build or the dashboard is missing;
* the data directory is not initialised, is inside the checkout, or holds files readable by other users;
* a key is missing, malformed or different from its recorded fingerprint;
* another process has the data directory open;
* port 18080 is already in use.

It runs the server with `umask 077`, a clean environment (`env -i`), `TLX_REQUIRE_EXISTING_KEYS=1` and the device-attack simulation off.

Ctrl+C (SIGINT) or the stop script (SIGTERM) shut down cleanly:
* new connections are refused;
* in-flight requests get up to 5 s;
* every worker thread is joined;
* the database is closed.

The stop script sends SIGTERM only to a process it has confirmed is `tetl-server`. It waits up to 30 s, verifies the port is closed, and never uses `kill -9`.

Check the listener at any time:

```bash
lsof -nP -iTCP:18080 -sTCP:LISTEN
```

It must show only `127.0.0.1:18080`.

The first lines of server output include "Legacy TETL logger disabled …". That is expected: the original TETL logger is off in this setup.

## 5. Keeping the Mac awake (optional)

```bash
bash scripts/start-local-trustledger.sh --caffeinate
```

This starts `caffeinate -i -s -w <server pid>`, a temporary power assertion that keeps the Mac from idle-sleeping while the server runs and ends automatically when it stops. Your power settings (`pmset`) are not changed. `-s` only applies on the power adapter. Closing the lid still puts a MacBook to sleep.

After a restart or power cut: log in as usual (FileVault unlocks the disk at login) and run the start command again. Nothing starts automatically: no launchd job, no automatic login.

## 6. Backups and restore

Stop the server first; the backup script refuses while anything has the data directory open.

**Same-device backup (convenience).** Make the folder once:

```bash
mkdir -m 700 "$HOME/Library/Application Support/TrustLedgerX/local-backups"
```

Then for each backup:

```bash
bash scripts/backup-trustledger.sh --source "$HOME/Library/Application Support/TrustLedgerX/production-demo" --dest "$HOME/Library/Application Support/TrustLedgerX/local-backups" --same-device
```

This copies the **whole** data directory (database, all keys, witness, devices, sandboxes, reports), verifies every file against a SHA-256 manifest and records permissions. It is labelled `SAME DEVICE` in its metadata and output.

It protects against accidental deletion, a mistaken change or a corrupted data directory. It does **not** protect against loss, theft or failure of this Mac or its SSD.

**Independent backup (disaster recovery).** Use an external drive formatted *APFS (Encrypted)*, unlocked by you, and the same command without `--same-device`. The script refuses unencrypted or same-disk destinations in that mode. Also keep the key files' contents in a password manager.

**Restore** always goes into a **new** directory; the live one is never touched:

```bash
bash scripts/restore-trustledger.sh --backup "$HOME/Library/Application Support/TrustLedgerX/local-backups/trustledger-backup-<UTC>-<pid>" --target "$HOME/Library/Application Support/TrustLedgerX/production-demo-restored-$(date +%Y%m%d)" --tlx "$PWD/backend/build/tlx"
```

The restore script:
1. verifies the manifest;
2. checks every key, witness and device file before any binary runs;
3. checks permissions;
4. runs `tlx status` and `tlx verify full --no-record` in fail-closed mode.

To use the restored copy, keep its key fingerprints (the keys are identical to the backed-up ones), then start the server with `--data-dir` pointing at it:

```bash
cd "$HOME/Library/Application Support/TrustLedgerX" && cp -p production-demo.key-fingerprints.sha256 "production-demo-restored-<date>.key-fingerprints.sha256"
```

```bash
cd "$HOME/Projects/OOP cp/trustledger-x-github" && bash scripts/start-local-trustledger.sh --data-dir "$HOME/Library/Application Support/TrustLedgerX/production-demo-restored-<date>"
```

Full details: [BACKUP_AND_RESTORE.md](BACKUP_AND_RESTORE.md).

## 7. Configuration reference

The start script sets exactly these variables (everything else is cleared by `env -i`):

| Variable | Value |
|---|---|
| `TLX_DATA_DIR` | absolute data directory (default above; `--data-dir` to change) |
| `TLX_STATIC_DIR` | absolute `frontend/dist` (`--static-dir`) |
| `TLX_REQUIRE_EXISTING_KEYS` | `1` |
| `TETL_PORT` | `18080` (`--port`) |
| `TETL_CORS_ORIGIN` | `http://127.0.0.1:18080` |
| `TLX_ORG_NAME` | `TrustLedger X (local)` |
| `HOME`, `PATH` | your home, `/usr/bin:/bin` |

Not set, therefore off: `TLX_ALLOW_DEVICE_ATTACK_SIMULATION`, `TLX_PII_KEY`, `TLX_WITNESS_DIRS` (the witness stays inside the data directory so backups include it), and `TETL_ENCRYPTION_KEY[_FILE]` (legacy logger off).

The HTTP limits use their defaults: 16 workers, 64 queued connections, a 10 s request read deadline and 5 s shutdown grace.

## 8. Limitations

* **Local only.** Any program or user account on this Mac can connect to 127.0.0.1:18080 (they still need a TrustLedger X login). HTTP is unencrypted, but the traffic never leaves the machine.
* **Not hardened for production banking:**
  * no MFA;
  * no key-rotation workflow for the organisation, PII and backup keys;
  * approver signing keys are held in server memory during a session;
  * a single SQLite writer;
  * a small hand-written HTTP server.
* **Witness on the same machine.** Anyone who can write the data directory can roll it back together with the witness log undetected. Hashing and the local witness make tampering *visible*; they do not prevent it.
* **Same-device backups are not disaster recovery.** Without an external encrypted backup, an SSD failure or a lost Mac loses the data.
* **Key fingerprints sit next to the data directory.** They catch accidental replacement, not a deliberate attacker who can write both files.
* Devices are simulated, and all data is synthetic.
