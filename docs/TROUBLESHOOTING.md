# Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `Missing prerequisites (nothing was built)` | The setup script lists each missing tool with its install command. Install them (see [TEAMMATE_SETUP.md](TEAMMATE_SETUP.md) §2) and run the setup again. |
| `Node.js … is too old` | The dashboard build (Vite 8) needs Node 20.19+ or 22.12+. On Ubuntu use nvm (`nvm install 22`). On macOS run `brew install node@22`. |
| CMake: `Could NOT find OpenSSL` | macOS: `brew install openssl@3`; CMake finds it under `/opt/homebrew` (Apple Silicon) or `/usr/local` (Intel). Elsewhere, pass `-DOPENSSL_ROOT_DIR=/path/to/openssl`. Ubuntu: `sudo apt install libssl-dev`. |
| CMake: `SQLite 3 development files not found` | macOS: `brew install sqlite`. Ubuntu: `sudo apt install libsqlite3-dev`. |
| `sqlite3 is required for the database checks` | Ubuntu: `sudo apt install sqlite3`. The initializer uses the CLI for read-only integrity checks. |
| `lsof is required` | Ubuntu: `sudo apt install lsof`. It is used to make sure only one server uses a data directory and to find the server on a port. |
| `… is not empty: it is already initialised` | The initializer never re-seeds data. Use it as it is, or pass a new `--data-dir`. |
| `… does not exist. Initialise it once` | Run `bash scripts/initialize-demo.sh` first, or pass the same `--data-dir` you initialised. |
| `port 18080 is already in use` | Another program, or a TrustLedger X you started earlier, is using the port. Stop it (`bash scripts/stop-local.sh`) or start with `--port 18090`. |
| `required key file(s) missing or malformed` / `key files differ from the fingerprints` | The server refuses to start rather than silently creating new keys (`TLX_REQUIRE_EXISTING_KEYS=1`). Something changed the data directory. Use a backup, or initialise a new demo directory. |
| `these entries are accessible to other users` | Permissions of the data directory were widened, for example by copying it. Restore 0700 for directories and 0600 for files, or initialise a new directory. |
| Browser shows "Cannot reach the TrustLedger X server" | The server is not running, or you opened a different port. Start it and open the URL it prints. |
| Login says "Too many attempts" (HTTP 429) | Login throttling locks a user name for 60 s after 5 wrong passwords (doubling up to 15 min). Wait, then use the password from your credentials file. |
| Lost the demo passwords | They exist only in the credentials file you were asked to save. If it is gone, initialise a new demo directory (passwords are random per installation). |
| WSL2: browser on Windows cannot open the page | Recent WSL2 versions forward `127.0.0.1` automatically. If not, open the page from a browser inside WSL or enable localhost forwarding (`[wsl2] localhostForwarding=true` in `%UserProfile%\.wslconfig`). |
| A page says "Not available for your role" | Expected: each role sees only what it may do. Sign in as `admin`, `operator`, `approver1`/`approver2` or `auditor` (see the runbook). |
| "TETL logger (v1)" is missing from the menu | Expected: the original v1 logger needs its own encryption key and is switched off in this setup. Its regression suite still runs: `./backend/build/tetl-tests`. |
