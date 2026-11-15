# Setting up TrustLedger X on your own laptop

This guide builds TrustLedger X from source and runs it at <http://127.0.0.1:18080> on your own machine:

* All data (database, keys, users) is generated freshly on your laptop.
* Nothing is shared with anyone else's installation.
* No internet service is involved after the dependencies are installed.

## 1. Supported systems

| System | Status |
|---|---|
| macOS 13+ on Apple Silicon (arm64) | Supported, built and tested |
| macOS on Intel (x86_64) | Expected to work: same toolchain via Homebrew (`/usr/local`); not tested on Intel hardware |
| Ubuntu 22.04 / 24.04 (x86_64 or arm64) | Supported, built and tested on Ubuntu 24.04 with GCC 13 |
| Windows 10/11 | **Use WSL2 with Ubuntu**, then follow the Ubuntu steps inside WSL. Native Windows is **not** supported: the server uses POSIX APIs (`poll`, `sigaction`, `O_NOFOLLOW`). |

Disk space needed: about 1 GB for dependencies and build output.

## 2. Install the prerequisites (once)

You need:

| Tool | Version |
|---|---|
| C++17 compiler | Apple Clang (Xcode Command Line Tools) or GCC 9+ |
| CMake | 3.16 or newer |
| OpenSSL | 3 (with development headers) |
| SQLite | 3, development headers plus the `sqlite3` command |
| lsof | any |
| Node.js | 22 recommended: the build needs 20.19+ or 22.12+, and the frontend unit tests need 22.18+ (npm comes with it) |

### macOS

```bash
xcode-select --install
```

Install [Homebrew](https://brew.sh) if you do not have it, then:

```bash
brew install cmake openssl@3 node@22
```

`sqlite3` and `lsof` ship with macOS. If `node -v` still shows an old version, run `brew link --overwrite node@22`.

### Ubuntu / WSL2 (Ubuntu)

```bash
sudo apt update && sudo apt install -y build-essential cmake libssl-dev libsqlite3-dev sqlite3 lsof curl
```

Ubuntu's own `nodejs` package is usually too old for the frontend (Vite 8 needs Node 20.19+). Install Node 22 without sudo using nvm:

```bash
curl -o- https://raw.githubusercontent.com/nvm-sh/nvm/v0.40.1/install.sh | bash
```

Open a new terminal, then:

```bash
nvm install 22
```

## 3. Build

Unzip the kit, open a terminal in the `TrustLedgerX_Teammate_Kit` folder, and run the setup script for your system:

```bash
bash scripts/setup-macos.sh
```

```bash
bash scripts/setup-linux.sh
```

The script:
1. checks every prerequisite and lists the install command for anything missing (it never installs anything and never uses `sudo`);
2. builds the C++ backend (`backend/build/`, CMake Release);
3. installs the frontend packages and builds the dashboard (`frontend/dist/`).

The first build takes about 1–3 minutes. Add `--with-tests` to also run the test suites, for example `bash scripts/setup-macos.sh --with-tests`.

## 4. Create your own demo data (once)

```bash
bash scripts/initialize-demo.sh
```

This creates a new data directory:

| System | Location |
|---|---|
| macOS | `~/Library/Application Support/TrustLedgerX/demo` |
| Linux/WSL2 | `~/.local/share/TrustLedgerX/demo` |

Inside it, it generates:
* a new SQLite database with synthetic accounts, transactions, an approval queue, a dispute and two simulated offline devices;
* new encryption, organisation, backup, witness and device keys;
* five users (`admin`, `operator`, `approver1`, `approver2`, `auditor`) with **random passwords**.

The passwords are written only to `<data dir>/demo-credentials.txt` (readable by you alone). Open it, copy the passwords into your password manager, then delete the file. The script prints the exact commands.

It then checks key files, permissions (0700/0600), SQLite integrity and the full hash-chain verification, and records SHA-256 fingerprints of the keys.

## 5. Start, use, stop

```bash
bash scripts/start-local.sh
```

Open <http://127.0.0.1:18080> and sign in with one of your five users. The server runs in the foreground of that terminal.

* **Stop:** press Ctrl+C in that terminal, or run `bash scripts/stop-local.sh` from another one.
* **Port already in use:** run `bash scripts/start-local.sh --port 18090` and open <http://127.0.0.1:18090>. Stop it with `bash scripts/stop-local.sh --port 18090`.

The server listens on **127.0.0.1 only**: other computers on your network cannot reach it.

## 6. Starting over

The initializer never overwrites existing data. For a fresh demo, give it a **new** directory:

```bash
bash scripts/initialize-demo.sh --data-dir "$HOME/TrustLedgerX-demo-2"
```

```bash
bash scripts/start-local.sh --data-dir "$HOME/TrustLedgerX-demo-2"
```

You can delete an old data directory yourself once the server is stopped. It holds only synthetic data and that directory's own keys.

## 7. What to demonstrate

Follow [MAAM_DEMO_RUNBOOK.md](MAAM_DEMO_RUNBOOK.md). It is a 15–20 minute walkthrough that works on freshly initialised data. Problems: [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
