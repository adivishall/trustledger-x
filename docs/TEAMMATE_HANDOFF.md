# TrustLedger X: teammate handoff

You have the complete TrustLedger X source code: a C++17 backend plus a React dashboard. It contains **no data, keys or passwords from anyone else's laptop**. When you initialise it, your own copy generates its own database, cryptographic keys and demo users. It runs only on your machine at <http://127.0.0.1:18080>.

## 1. What to install

* **macOS (Apple Silicon or Intel):** Xcode Command Line Tools, then `brew install cmake openssl@3 node@22`.
* **Ubuntu 22.04/24.04:** `sudo apt install build-essential cmake libssl-dev libsqlite3-dev sqlite3 lsof`, plus Node 22 (via nvm).
* **Windows:** install **WSL2 with Ubuntu** and follow the Ubuntu steps inside WSL. Native Windows is not supported.

Details: [TEAMMATE_SETUP.md](TEAMMATE_SETUP.md) §2.

## 2. Build (once, about 1–3 minutes)

From the unzipped `TrustLedgerX_Teammate_Kit` folder, run the script for your system:

```bash
bash scripts/setup-macos.sh
```

```bash
bash scripts/setup-linux.sh
```

The script checks every prerequisite (it installs nothing and never uses sudo), then builds `backend/build/` and `frontend/dist/`. Add `--with-tests` to also run the test suites.

## 3. Initialise your own demo (once)

```bash
bash scripts/initialize-demo.sh
```

This creates a fresh synthetic database, new keys and five users with random passwords, in:

| System | Location |
|---|---|
| macOS | `~/Library/Application Support/TrustLedgerX/demo` |
| Linux | `~/.local/share/TrustLedgerX/demo` |

The passwords are written **only** to `demo-credentials.txt` in that folder (readable by you alone). The script prints its path.

## 4. Log in

Open the credentials file and copy the five passwords into your password manager:

| User | Role |
|---|---|
| `admin` | admin |
| `operator` | creates and executes transactions |
| `approver1`, `approver2` | sign approvals |
| `auditor` | verifies, investigates, exports evidence |

Then delete the file (`rm "<data folder>/demo-credentials.txt"`). Do not put the passwords in documents or chats.

## 5. Start and stop

```bash
bash scripts/start-local.sh
```

Open <http://127.0.0.1:18080>. Stop with **Ctrl+C** in that terminal, or run `bash scripts/stop-local.sh` from another one.

Port 18080 busy? Use `bash scripts/start-local.sh --port 18090` and open <http://127.0.0.1:18090>.

## 6. Reset to a fresh demo

Nothing is ever overwritten. Initialise a **new** folder and start with it:

```bash
bash scripts/initialize-demo.sh --data-dir "$HOME/TrustLedgerX-demo-2"
```

```bash
bash scripts/start-local.sh --data-dir "$HOME/TrustLedgerX-demo-2"
```

Delete old demo folders yourself when the server is stopped.

## 7. Demonstrate

Follow [MAAM_DEMO_RUNBOOK.md](MAAM_DEMO_RUNBOOK.md). Steps 3–20 work on freshly initialised data. Step 0 shows a rehearsal setup on a second port.

## 8. Known limitations (say these honestly)

* An academic prototype, **not** production banking software.
* No MFA, no HSM, no automatic key rotation.
* Approvers' signing keys are held in server memory during a session.
* The witness that signs checkpoints runs on the same machine. It demonstrates the mechanism but does **not** give independent rollback protection.
* One SQLite writer; a small built-in HTTP server with limited DoS protection; HTTP on loopback only.
* Offline devices are **simulated** in-process. Forensic attacks run in disposable sandboxes.
* Risk indicators are explainable heuristics, not fraud detection.

## 9. Troubleshooting

See [TROUBLESHOOTING.md](TROUBLESHOOTING.md). The most common causes are a missing prerequisite (the setup script names it), an old Node version, or a port that is already in use.
