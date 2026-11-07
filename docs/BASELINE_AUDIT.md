# Baseline Audit of the Original TETL Project

Audited from `oop_cp.zip` (unchanged copy kept in `OOP cp/original/`) on 7 November 2026, **before** any change.

## Build and test baseline (measured)

| Item | Result |
|---|---|
| Backend build (CMake, Apple clang 17, OpenSSL 3.6.5, SQLite 3.53) | **Success**, 2 warnings (`-Wunused-private-field` in `AnalyticsService.h`, `LegacyImporter.h`) |
| Backend tests (`tetl-tests`, custom runner) | **147 checks passed, 0 failed** |
| Frontend `npm ci` / `npm test` / `npm run build` | Success / **6 of 6 tests pass** / success (CSS 244 KB, JS 293 KB) |
| Coverage | Not measurable with the existing setup (no coverage tooling configured) |
| Dependencies | C++17, OpenSSL 3, SQLite 3, React 19, Vite 8, Tailwind 4 **and** Bootstrap 5 + react-bootstrap, axios, lucide-react, TypeScript 5.9, Node 22 |

## Previously reported compile issues — verified

| Claim | Verdict |
|---|---|
| Missing `<cstdint>` in `LegacyImporter.h` | **True.** Uses `std::int64_t` without the header; compiles on macOS only through transitive includes. Fixed. |
| Ambiguous `Value(std::stoll(...))` in `ApiRoutes.cpp` | **True on LP64 Linux** (where `int64_t` is `long` and `stoll` returns `long long`): reproduced with a minimal program giving "call to constructor is ambiguous". Fixed at the source with one constrained integral constructor in `util/Json.h`. |
| Missing `<stdexcept>` in `HttpServer.cpp` | **True** (relies on transitive includes). Fixed. |

## 1. Existing features
Single-ledger credit/debit logging; AES-256-GCM encryption of customer name and description; SHA-256 hash chain over stored records; HMAC-signed checkpoint file; verification reports, findings and de-duplicated alerts; legacy pipe-file importer; summary and daily analytics; hand-written HTTP server with 15 JSON endpoints; CLI (`tetl`: verify, seed, demo-tamper, checkpoint, import); React dashboard.

## 2. Architectural strengths
Integer paise (no floats); RAII wrappers for OpenSSL and SQLite; prepared statements everywhere (no SQL injection); strict JSON parser with depth limits; chain computed over ciphertext so verification never decrypts; verification continues past the first break; honest documentation of limitations; meaningful tests with temporary databases.

## 3. Architectural weaknesses
* **A-1 (confirmed):** `CreditTransaction`/`DebitTransaction` exist, but the processing path (`TransactionService::create`, repositories, analytics) works on `ChainRecord` + `enum TransactionType`; the subclasses are not used to drive behaviour — no runtime polymorphism in the main path.
* One account only (balance = opening + credits − debits); no double-entry, no transfers, refunds, reversals, approvals, users or roles.
* `ApiRoutes::handle` is a long if/else chain; errors classified by inspecting message strings.
* `HttpServer` spawns one detached thread per connection with no upper bound.
* A single global mutex serialises every request (acceptable for SQLite, but undocumented in code).
* Five backup copies of `IntegrityService.cpp` (`.bak`, `.orig`, …) in `src/`, and a compiled binary `main` in the repository.

## 4. Missing OOP concepts
Project-defined templates (none — finding confirmed); operator overloading beyond `==`; exception hierarchy (only `sqlite_error`); design patterns (no factory/strategy/observer); move semantics used only implicitly; no multithreading beyond per-connection threads.

## 5. Under-used OOP concepts
Inheritance (two trivial subclasses); encapsulation (`Money` and `ChainRecord` are public-field structs); polymorphism (virtual functions only return type names).

## 6. Security weaknesses
* **S-1 (confirmed):** the HMAC checkpoint key (`TETL_CHECKPOINT_HMAC_KEY`) and the database live on the same host. An attacker with host access can rewrite the log, recompute every hash and re-sign the checkpoint. Truncation/rollback detection therefore depends on a secret held by the very machine being attacked.
* Checkpoints are optional and created only manually; without one, rollback is undetectable.
* No authentication or authorisation on any endpoint.
* The encryption key file and SQLite database were included inside the submitted zip.
* CORS allows a configurable single origin; no security headers.

## 7. Performance bottlenecks
Search over encrypted names decrypts the whole filtered table (documented trade-off); verification is single-threaded; the checkpoint prefix digest re-reads the whole prefix.

## 8. Technical debt
Backup source files; committed binary; duplicated SQL column lists; string-based error mapping; `AnalyticsService::m_txns` and `LegacyImporter::m_db` unused.

## 9. Missing tests
No frontend component tests; no concurrency stress beyond a basic case; no crash/fault-injection tests; no tests for rollback via snapshot replacement; no Linux build in CI.

## 10. Opportunities
Real polymorphic transaction hierarchy; double-entry multi-account ledger; independent witnesses for checkpoints; evidence export for auditors; multi-party signed approvals; offline device reconciliation; explainable analytics. These became milestones M1–M6.

## What was preserved
The original engine is untouched apart from the three compile fixes and two small additions (`Database::Statement::columnIsNull`, HTTP status texts/CORS headers). It still runs on `/api/*`, its 147 tests still pass, and the dashboard keeps a "TETL logger (v1)" page for it.
