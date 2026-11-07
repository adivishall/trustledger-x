# Tamper-Evident Financial Transaction Logger

Team documentation for the OOP course project. This file explains **what the
project is**, **which technologies it uses**, and **what each part of the code
does**, so anyone on the team can pick it up quickly.

---

## 1. What the project is

A full-stack **financial transaction logging system** that guarantees two
separate things:

1. **Confidentiality** — sensitive transaction fields (customer name,
   description) are encrypted at rest with AES-256-GCM, so anyone who opens the
   SQLite file directly sees only ciphertext.
2. **Tamper evidence** — every stored record is linked to the previous one by a
   SHA-256 hash chain. Any modification of a record, a broken link, a
   malformed row, or truncation of the log tail produces a **verification
   finding** with the record's position (seq), transaction ID, failure
   category, and expected vs. actual hash.

It started as a console-only C++ program (see the original `main.cpp` at the
project root, kept for reference) and was upgraded into a full-stack app:

- **C++17 backend** that owns all business rules, validation, encryption,
  hashing, persistence, and verification.
- **React + TypeScript dashboard** that only *displays* what the backend says
  and sends user actions back to it. There is no frontend-only logic: every
  number you see is computed from the database by the C++ code.

### The original problem (why this project exists)

The first version stored records like this in a text file:

```
101|Aaron|100|payment|PREV:0000...0000|HASH:7207916f...
102|Aarav|150|withdraw|PREV:7207916f...|HASH:8224047c...
```

and had real weaknesses, all of which this project fixes:

| Original issue | How it is fixed now |
|---|---|
| Duplicate transaction IDs allowed | UNIQUE constraint in SQLite + application-level check |
| Amount stored as unvalidated string | Integer **paise** everywhere, range + positivity checks |
| Customer names with spaces broke parsing | Names encrypted inside a structured envelope; no `|`-splitting |
| Raw `new`/`delete` pointers | RAII, smart pointers, `override`, virtual destructors |
| Weak file I/O error handling | RAII `Database` wrapper, prepared statements, `TransactionGuard` |
| Legacy `payment`/`withdraw` types | Safe `import-legacy` migration that never rewrites history |
| Naive verification with basic messages | Full verifier with typed findings (payload/link/malformed/checkpoint) |
| Hash chain alone is not proof of anything | Trusted, HMAC-signed checkpoints detect rollback/truncation |
| No encryption, no dashboard, no summaries | AES-256-GCM at rest + REST API + React dashboard |

---

## 2. Tech stack

### Backend

| Technology | Why / where it is used |
|---|---|
| **C++17** | Core language: `std::optional`, structured bindings, smart pointers, `std::filesystem` |
| **OpenSSL** | SHA-256 hashing (`HashManager`) and AES-256-GCM authenticated encryption (`EncryptionManager`) |
| **SQLite3** | Structured persistence (`repositories/Database.*`), WAL mode, foreign keys, UNIQUE/CHECK constraints |
| **Custom HTTP server** (`src/api/HttpServer.cpp`) | Minimal threaded HTTP server for the REST API — no external web framework needed, so the project builds with only `g++`, OpenSSL and SQLite |
| **Makefile** (primary) + **CMakeLists.txt** (alternative) | `make` builds all three binaries; CMake is provided as an alternative |
| **`node --test` / shell assertions** | Backend test suite in `tests/test_main.cpp` |

Three binaries are produced:

| Binary | Source | Purpose |
|---|---|---|
| `build/tetl-server` | `src/main.cpp` | HTTP backend for the dashboard |
| `build/tetl` | `src/tools/tetl_cli.cpp` | CLI: `verify`, `import-legacy`, `seed-demo`, `demo-tamper`, `checkpoint`, `encrypt-demo` |
| `build/tetl-tests` | `tests/test_main.cpp` | Automated test suite |

### Frontend

| Technology | Where |
|---|---|
| **React 19** (function components + hooks) | `frontend/src/App.tsx` |
| **TypeScript 5** (`tsc --noEmit` in the build) | `frontend/src/api.ts`, `App.tsx`, `tsconfig.json` |
| **Vite 8** | dev server + production build, with an `/api` proxy to `127.0.0.1:8080` |
| **Tailwind CSS 4** (`@tailwindcss/vite`) | Utility classes in `App.tsx`, config in `tailwind.config.cjs` |
| **React Bootstrap 2 / Bootstrap 5** | Cards, buttons, tables |
| **Lucide React** | Icons |
| **Axios** | Typed API client in `frontend/src/api.ts` |

### How the two halves talk

```
Browser  ──►  Vite dev server (localhost:5173)
                    │  proxies /api  (vite.config.ts)
                    ▼
            C++ backend (127.0.0.1:8080)  ──►  SQLite (backend/data/financial_log.sqlite)
                    │
                    └── JSON envelope:  {"ok":true,"data":...}
                                        {"ok":false,"error":"human message"}
```

Every response uses the same envelope, so the frontend has exactly one error
path (`errorMessage()` in `api.ts`).

---

## 3. Architecture

```
┌──────────────────────────── FRONTEND ────────────────────────────┐
│  App.tsx (dashboard UI)  ──►  api.ts (typed Axios client)        │
│  loading / empty / error / notice states, form validation        │
└─────────────────────────────────┬────────────────────────────────┘
                                  │ REST + JSON  (/api/*)
┌─────────────────────────────────▼────────────────────────────────┐
│  API LAYER                                                       │
│  HttpServer.cpp   — HTTP parsing, threading, CORS                │
│  ApiRoutes.cpp    — endpoint dispatch, input validation,         │
│                     {"ok":...} envelope                          │
├──────────────────────────────────────────────────────────────────┤
│  SERVICE LAYER (business rules)                                  │
│  TransactionService    create / list / search / summary          │
│  IntegrityService      chain walk, findings, checkpoints         │
│  AnalyticsService      date-filtered totals + time series        │
│  LegacyImporter        payment/withdraw → credit/debit           │
│  EncryptionManager     AES-256-GCM (key from env)                │
│  HashManager           SHA-256                                   │
├──────────────────────────────────────────────────────────────────┤
│  REPOSITORY / DATA LAYER                                         │
│  TransactionRepository — prepared SQL, uniqueness, pagination    │
│  AuditRepository       — verification reports, alerts, events    │
│  Database              — RAII sqlite3*, WAL, TransactionGuard    │
├──────────────────────────────────────────────────────────────────┤
│  STORAGE                                                         │
│  data/financial_log.sqlite    encrypted records + hash chain     │
│  data/checkpoint.trusted      HMAC-signed trusted checkpoint     │
│  data/encryption.key          0600 key file (never committed)    │
└──────────────────────────────────────────────────────────────────┘
```

OOP concepts preserved from the original coursework: **inheritance**
(`Transaction` → `CreditTransaction` / `DebitTransaction`), **encapsulation**
(private members, accessors), **abstraction** (repository and service
interfaces), **polymorphism** (virtual destructor + `override`), plus RAII and
exception safety.

---

## 4. Explaining the code, file by file

### 4.1 Models (`backend/include/models/`, `backend/src/models/`)

**`Transaction.h/.cpp`** — base class holding `txnId`, customer name, amount
(`Money` in **paise**, an integer type — no floating point anywhere), type,
description and creation timestamp.

```cpp
class Transaction {
public:
    virtual ~Transaction() = default;              // virtual dtor (OOP requirement)
    virtual std::string typeName() const = 0;      // "credit" / "debit"
    std::string canonicalString() const;           // deterministic text used for hashing
    // ... getters, all const
};
class CreditTransaction : public Transaction { std::string typeName() const override; };
class DebitTransaction  : public Transaction { std::string typeName() const override; };
```

It also owns `validateTransactionFields(...)`, the single place where input
rules live: ID charset (letters, digits, `. _ -`, max 64), non-empty trimmed
name ≤ 256 chars, no control characters or `|`, amount > 0 and ≤ the
configured maximum, description ≤ 500 chars.

**`ChainRecord.h/.cpp`** — the *physical* row stored in SQLite:

```cpp
struct ChainRecord {
    std::int64_t seq;         // chain position (DB rowid)
    std::string  txnId;
    TransactionType type;
    Money        amount;
    std::string  encNonce;    // 12 bytes
    std::string  encTag;      // 16 bytes (GCM auth tag)
    std::string  encData;     // ciphertext of "name \x1F description"
    std::string  previousHash;// 64 hex chars
    std::string  hash;        // 64 hex chars
    std::string  createdAtIso;
    bool         isSample;
    std::string  legacySource; // original legacy type when migrated, else ""
};
```

Two important design decisions are documented in the header:

- **Encrypt first, then hash.** The record hash covers the *encrypted* bytes,
  so verification never needs the decryption key and never exposes plaintext.
- **`seq` is excluded from the record hash.** The hash must exist before the
  database assigns the rowid (chicken/egg); position is instead protected by
  the `previousHash` link from the successor *and* by the checkpoint's
  `lastSeq`.

`canonicalStoredString()` builds the deterministic byte layout
(`TETL-REC-v1` + unit-separator fields), `chainHashInput()` appends the
previous hash, and `calculateRecordHash()` hashes the result. `encryptFields()`
/ `decryptFields()` wrap name + description in one AES-256-GCM envelope.

### 4.2 Services (`backend/src/services/`)

**`HashManager.cpp`** — SHA-256 over a string via OpenSSL, returning lowercase
hex, plus the genesis (all-zero) hash.

**`EncryptionManager.cpp`** — AES-256-GCM. Loads the key from
`TETL_ENCRYPTION_KEY` (64 hex chars) or `TETL_ENCRYPTION_KEY_FILE`, generates
a **fresh random 12-byte nonce per encryption** (never reused), returns
`{nonce, tag, data}`, and throws on authentication failure during decrypt —
that is how ciphertext tampering is *detected*, not silently accepted.

**`TransactionService.cpp`** — the business layer:

1. Validate fields (throws `std::invalid_argument` with a human message that
   becomes the API `error`).
2. Check uniqueness in application code *and* rely on the DB UNIQUE constraint
   as the final guard.
3. Encrypt the name/description envelope.
4. Build the `ChainRecord` with `previousHash` = last record's hash, compute
   the new hash.
5. Insert inside a `TransactionGuard` (BEGIN IMMEDIATE … COMMIT), so a failed
   write leaves nothing behind. Never reports success before persistence.

It also handles list/search/filter/sort/pagination (SQL-side when there is no
full-text search requirement, so listing does not need decryption) and the
summary totals.

**`IntegrityService.cpp`** — the verifier. Walks every row in `seq` order and
emits typed findings instead of a pass/fail string:

| Category | Meaning |
|---|---|
| `payload_hash_mismatch` | stored bytes don't hash to the stored hash → record was modified |
| `chain_link_mismatch` | `previousHash` ≠ predecessor's hash → broken link / reorder |
| `malformed_record` | wrong field count, bad hex, unreadable row |
| `checkpoint_mismatch` | chain disagrees with the trusted checkpoint (truncation / rollback / rewrite) |
| `authentication_failure` | GCM tag does not authenticate |

The walk **continues after a break** (it re-synchronises on `seq` ordering and
keeps checking later records) so one bad row does not hide the rest. It stores
the report + findings + alerts + audit events, and it **never repairs,
rewrites, or deletes anything** — recovery is a separate, explicit CLI action.

**Checkpoints** — `createCheckpoint()` writes the trusted state (lastSeq,
lastHash, prefix digest) to `data/checkpoint.trusted`, HMAC-signed with
`TETL_CHECKPOINT_HMAC_KEY`, and *only* from the explicit `tetl checkpoint`
CLI command, never automatically. This is what detects truncation of the tail
records or a full rewrite of the chain, which a plain hash chain cannot do.

**`AnalyticsService.cpp`** — credits/debits/net flow/balance and time-series
buckets, all in integer paise, with `from`/`to` date filters computed in SQL.

**`LegacyImporter.cpp`** — reads the original `transactions.txt`, maps
`payment → credit` and `withdraw → debit` **only when unambiguous**, stores the
original type in `legacySource`, and reports every record it refuses to import.
It never modifies or discards the source file.

### 4.3 Repositories (`backend/src/repositories/`)

**`Database.cpp`** — thin RAII wrapper over `sqlite3*`:

- opens with `journal_mode=WAL`, `foreign_keys=ON`, `busy_timeout`;
- inner `Statement` class: compile-once prepared statements (SQL-injection
  safe), finalised in its destructor;
- `TransactionGuard`: `BEGIN IMMEDIATE` on construction, `COMMIT` on
  `commit()`, automatic `ROLLBACK` in the destructor if still open.

**`TransactionRepository.cpp`** — all SQL for transactions (insert with UNIQUE
check, paginated reads, filters, summary queries) via prepared statements.

**`AuditRepository.cpp`** — verification reports, findings, tampering alerts
and audit events. Alerts are only resolved through an explicit
`POST /api/alerts/{id}/resolve` call, never automatically.

### 4.4 API layer (`backend/src/api/`)

**`HttpServer.cpp`** — small threaded HTTP/1.1 server bound to `127.0.0.1`.
Handles request parsing, JSON bodies, CORS (default allowed origin
`http://localhost:5173`), and maps exceptions to HTTP status codes with the
`{"ok":false,"error":...}` envelope.

**`ApiRoutes.cpp`** — endpoint dispatch. Full list:

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/api/health` | liveness + transaction count |
| GET | `/api/transactions` | `?search&type&from&to&sort&order&page&pageSize` |
| GET | `/api/transactions/summary` | credits, debits, net flow, balance, count |
| GET | `/api/transactions/{id}` | single record + integrity status |
| POST | `/api/transactions` | create (validated, encrypted, chained) |
| GET | `/api/integrity/status` | latest saved report (no new run) |
| POST | `/api/integrity/verify` | run a fresh verification |
| GET | `/api/integrity/reports?limit=` | report history |
| GET | `/api/integrity/reports/{id}` | one report with findings |
| GET | `/api/alerts?status=` | tampering alerts |
| POST | `/api/alerts/{id}/resolve` | explicit, audited resolution with a note |
| GET | `/api/analytics/overview?from&to&type` | totals for a date range |
| GET | `/api/analytics/timeseries?from&to&type` | grouped time series |
| GET | `/api/analytics/distribution?from&to` | credit vs debit split |
| GET | `/api/settings` | runtime-safe config (no secrets) |

**`ServerContext.h`** — bundles the repositories/services the routes need
(moved in with `std::move` from `main`), so handlers stay thin.

**`main.cpp`** — reads env config (`TETL_DB_PATH`, `TETL_PORT`,
`TETL_ENCRYPTION_KEY[_FILE]`, `TETL_CHECKPOINT_HMAC_KEY`, `TETL_CORS_ORIGIN`,
`TETL_OPENING_BALANCE_PAISE`, `TETL_DATA_DIR`), creates the schema, starts the
server.

### 4.5 CLI (`backend/src/tools/tetl_cli.cpp`, binary `tetl`)

| Command | What it does |
|---|---|
| `tetl verify` | run verification from the terminal, print findings |
| `tetl import-legacy` | safe migration of `transactions.txt` |
| `tetl seed-demo` | load the clearly-labelled sample transactions (never runs silently; `--force` to overwrite) |
| `tetl demo-tamper` | copy the log, tamper with the **copy**, verify, show the alert — original untouched |
| `tetl checkpoint` | create the trusted checkpoint (explicit, manual) |
| `tetl encrypt-demo` | show that raw file bytes are ciphertext without the key |

### 4.6 Frontend (`frontend/src/`)

**`api.ts`** — the single API client:

- declares the TypeScript contracts (`Transaction`, `TransactionPage`,
  `Summary`, `IntegrityReport`, `TamperingAlert`) matching the JSON the C++
  layer emits;
- one `request()` wrapper that understands the `{"ok":...}` envelope;
- `formatMoney(paise)` → `Intl.NumberFormat('en-IN', INR)`, so the UI always
  formats the same integer paise the backend computed;
- `lastVerification(txn, report)` — **the integrity status rule**: a row is
  `failed` only if the last report actually covers its `seq` and lists a
  finding for it, otherwise `unverified`. New rows are never auto-marked
  "valid" just because they were created.

**`App.tsx`** — the dashboard. One component with four data slices loaded in
parallel via `Promise.allSettled`, so one failing endpoint shows a retryable
banner instead of a blank page:

- financial summary cards (credits, debits, net flow, balance, count);
- integrity card with the last report + a **Run Verification** button;
- tampering alert banner (shown only when alerts exist);
- transaction table (paginated, with per-row integrity status);
- add-transaction form (submits to the API, surfaces backend error messages
  verbatim, shows a notice on success);
- explicit loading, empty, error and notice states everywhere — no fake data,
  no hardcoded metrics.

**`tests/api.test.mjs`** — Node test runner tests for the envelope handling,
amount formatting, error messages and verification-status logic.

---

## 5. Security model (the important bit)

Three **distinct** mechanisms — do not conflate them when presenting:

| Mechanism | Provides | Does NOT provide |
|---|---|---|
| **AES-256-GCM** | Confidentiality of name/description; auth tag detects ciphertext edits | Integrity of the *whole* database; metadata (amounts, IDs, timestamps) stays visible by design |
| **SHA-256 hash chain** | Detects edits to a record and broken links between records | Proof of authenticity: an attacker who rewrites everything and recomputes hashes produces a "valid" chain |
| **HMAC-signed checkpoint** | Detects truncation, rollback, full-chain replacement, within its threat model | Protection if the HMAC key is also stolen |

Key handling:

- Keys live in `TETL_ENCRYPTION_KEY` / `TETL_ENCRYPTION_KEY_FILE` or
  `TETL_CHECKPOINT_HMAC_KEY` — never in source, never logged, never returned by
  any API.
- The workspace keeps its key in `backend/data/encryption.key` (git-ignored).
  **Do not regenerate it over an existing database** — encrypted rows would
  become permanently undecryptable; losing the key means the data is gone, and
  we do not pretend otherwise.
- SHA-256 here is an *unkeyed* integrity checksum, not a signature. The
  checkpoint's HMAC is what gives the anchor authenticity.

---

## 6. Running the project

### Backend (terminal 1)

```sh
cd backend
make
export TETL_ENCRYPTION_KEY_FILE="$PWD/data/encryption.key"
./build/tetl-server          # listens on http://127.0.0.1:8080
```

Fresh install with no existing data: `umask 077; openssl rand -hex 32 >
data/encryption.key` (never overwrite an existing key file).

### Frontend (terminal 2)

```sh
cd frontend
npm ci
npm run dev                  # http://localhost:5173
```

Open <http://localhost:5173>. Vite proxies `/api` to `127.0.0.1:8080`, so both
`localhost` and `127.0.0.1` work. The database starts empty — add a
transaction through the form, then press **Run Verification**. Refreshing the
page only loads the last saved report; it never fakes a fresh verification.

### Tests

```sh
cd backend && make test       # backend suite (validation, encryption, chains,
                              # persistence, API contracts, date filters,
                              # pagination, concurrency)
cd ../frontend && npm test    # API envelope, amounts, errors, money format
npm run build                 # TypeScript check + production build
```

Last verified run of the backend suite in this workspace: **100 passed,
0 failed**.

### Useful CLI demos

```sh
./build/tetl seed-demo        # labelled sample data (asks for --force to replace)
./build/tetl verify           # terminal verification report
./build/tetl demo-tamper      # tampers a COPY, verifies, shows the alert
./build/tetl checkpoint       # create trusted checkpoint
```

---

## 7. Typical demo flow (for the presentation)

1. `make` + start `tetl-server`, `npm ci` + `npm run dev`, open the dashboard.
2. Add two or three transactions (try an empty name, a duplicate ID and a
   negative amount to show backend validation errors).
3. **Run Verification** → status `valid`, records checked shown.
4. `./build/tetl demo-tamper` → shows a tampered copy producing
   `payload_hash_mismatch` findings with seq/txnId/expected vs actual hash.
5. Back in the dashboard, run verification again on the real log → still
   `valid`; then (optionally) tamper the real DB in a throwaway copy and show
   the red alert banner + audit entry.
6. Show `sqlite3 data/financial_log.sqlite "select enc_data from transactions"`
   → ciphertext only, proving encryption at rest.

---

## 8. Project layout

```
oop_cp/
├── backend/
│   ├── Makefile                  # make / make test / make clean
│   ├── CMakeLists.txt            # optional CMake build
│   ├── include/
│   │   ├── models/               # Transaction.h, ChainRecord.h
│   │   ├── services/             # HashManager, EncryptionManager,
│   │   │                         # TransactionService, IntegrityService,
│   │   │                         # AnalyticsService, LegacyImporter
│   │   ├── repositories/         # Database.h, TransactionRepository.h,
│   │   │                         # AuditRepository.h
│   │   ├── api/                  # ApiRoutes.h, HttpServer.h
│   │   └── util/                 # Hex.h, Json.h, Time.h
│   ├── src/                      # mirrors include/ + main.cpp,
│   │   └── tools/tetl_cli.cpp    #   `tetl` CLI
│   ├── tests/test_main.cpp       # automated suite
│   └── data/                     # sqlite db, encryption.key (git-ignored)
├── frontend/
│   ├── src/
│   │   ├── App.tsx               # dashboard UI
│   │   ├── api.ts                # typed API client + status logic
│   │   ├── main.tsx, styles.css
│   │   └── tests/api.test.mjs    # node:test suite
│   ├── vite.config.ts            # dev proxy /api → 127.0.0.1:8080
│   ├── tailwind.config.cjs, tsconfig.json, package.json
│   └── dist/                     # production build output
├── docs/                         # (planned: architecture / security / API)
├── main.cpp, main, transactions.txt, Requirement.txt   # original project, kept
├── README.md                     # quick start
└── PROJECT_SUMMARY.md            # this document
```

---

## 9. Known limitations (be honest about these)

1. **Single-machine trust model** — the checkpoint key and the database sit on
   the same host; an attacker with both wins. That is the stated boundary.
2. **Hash chains are not signatures** — without the checkpoint HMAC, a full
   rewrite with recomputed hashes is undetectable. We say this plainly.
3. **Only name and description are encrypted** — amounts, IDs and timestamps
   are stored in clear (but tamper-evident) so the dashboard can aggregate
   without the key.
4. **No user accounts / auth** — no login, single trusted local user.
5. **Opening balance defaults to 0** — "balance" = opening balance + net flow,
   configured with `TETL_OPENING_BALANCE_PAISE`.
6. **`docs/` is still empty** — architecture/security/API deep-dives are
   planned there; this file and `README.md` are the current documentation.
7. **Frontend preview tabs in some shared dev environments drop the Vite
   connection** — if you see a blank page, confirm with
   `curl http://localhost:5173` and reload; the app itself is unaffected.

---

## 10. Definition of done — where each requirement lives

| Requirement | Implemented in |
|---|---|
| Preserve and migrate legacy data | `LegacyImporter.cpp`, `tetl import-legacy` |
| Create transactions from the dashboard | `App.tsx` form → `POST /api/transactions` |
| Reject duplicate IDs / invalid amounts | `validateTransactionFields()` + SQLite UNIQUE |
| Encrypt sensitive fields at rest | `EncryptionManager.cpp` + `encryptFields()` |
| Decrypt for authorised display | `decryptFields()` on read paths |
| Verifier detects modified records | `IntegrityService.cpp` + tests (tamper categories) |
| Broken links / malformed rows reported with detail | typed findings with seq, txnId, expected/actual hash |
| Trusted checkpoints detect rollback/truncation | `checkpoint` CLI + `checkpoint_mismatch` findings |
| Tampering alerts on the dashboard | `/api/alerts` + alert card in `App.tsx` |
| Summary metrics from real data | `AnalyticsService.cpp` / `TransactionService` summary SQL |
| Analytics respond to date filters | `/api/analytics/*?from&to` |
| Frontend talks to the real C++ backend | `api.ts` + Vite proxy |
| Build and run with documented commands | `README.md` §Run locally |
| Automated tests | `backend/tests/test_main.cpp`, `frontend/tests/api.test.mjs` |
| No fake success messages / mock data | no fixtures in UI; status always from the last real report |

---

*Document version: written for team hand-off. If code changes, update the
endpoint table (§4.4) and the file map (§8) first — those go stale fastest.*
