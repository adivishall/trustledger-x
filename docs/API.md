# API Reference (v2)

Base path `/api/v2`. JSON in and out. Every response is `{"ok":true,"data":…}` or `{"ok":false,"code":"…","error":"…"}`.
Authenticate with `POST /auth/login`, then send `Authorization: Bearer <token>`. `POST /transactions` also accepts an `Idempotency-Key` header.

Error codes come from the typed exception hierarchy (`backend/include/tlx/core/Errors.h`): `validation_failed` / `currency_mismatch` (400), `authentication_required` (401), `forbidden` (403), `not_found` (404), `conflict` / `invalid_state_transition` / `integrity_violation` / `reconciliation_failed` (409), `transaction_rejected` / `insufficient_funds` / `limit_exceeded` (422), `storage_failure` / `cryptographic_failure` / `internal_error` (500), `malformed_json` (400), `method_not_allowed` (405), `rate_limited` (429, with a `Retry-After` header in seconds).

**Amounts** are always JSON strings in the currency's minor-unit precision (`"1250.50"`); a JSON number is rejected with `400 validation_failed`, so no binary floating point ever touches money.

**Account list filters.** `GET /accounts?kind=customer|internal|external&status=active|frozen|closed&q=<text>`: `q` matches the account id or the holder name case-insensitively (holder names are encrypted at rest, so that match runs on decrypted rows in memory).

**Envelope hold accounts** (`HLD-<device>-<currency>`) belong to the offline-sync service: ordinary transactions, offline spends, CSV imports, status and limit changes that name them are rejected with `400`. Only envelope funding, envelope-covered spends and envelope release move money in or out. Releasing an envelope fails (and the envelope stays active) if the return transfer cannot complete.

**Overview.** `GET /overview` reports `customerAccounts` and `aggregateBalanceMinor` (customer accounts only), `reservedInEnvelopesMinor` and `internalBalanceMinor` separately; `accounts` (all non-external accounts) is kept for compatibility.

**Disputes.** `POST /disputes/:id/resolve {upheld, resolution}`. Dispute objects (in `GET /disputes`, the resolve response and `GET /transactions/:id` → `disputes`) carry `compensationState` (state of the compensating refund/reversal) and a derived `settlement`: `awaiting_decision`, `closed_original_stands`, `awaiting_compensation` (upheld, but the compensation has not executed, e.g. it needs approval), `settled`, or `compensation_unsuccessful` (the compensation was rejected, expired, cancelled or failed: no money moved, and the dispute may be resolved again). The original transaction stays `disputed` until its compensation executes.

**Scheduled transactions** that needed approval are executed by the scheduler only while their approvals are still valid; otherwise they become `expired` and nothing is posted.

**Notifications.** `GET /notifications` returns up to 25 notices per role of the caller, newest first. A notice that asks for action ("… needs 2 approval(s).", "Approved and ready to execute") is listed only while its transaction is still in that state, so decided, cancelled or failed transactions drop out of the inbox.

**Health.** `GET /health` (public) also reports `deviceAttackSimulation` and `legacyLogger` (whether the original v1 TETL logger is running on `/api`); the dashboard hides the v1 page when it is not.

**Analytics.** `GET /analytics/summary` → `topAccounts` lists the 8 most active accounts **per currency**, each with `currency` and `volumeMinor` (minor units are only comparable within one currency). `GET /analytics/daily?days=N` returns only days with activity; the dashboard fills quiet days with zero. Risk indicators (`/analytics/anomalies`) are explainable rules, never fraud verdicts; each transaction is flagged at most once per rule.

**Evidence verification.** `POST /evidence/verify` takes `{package, anchors, witnessKeys, organizationKeys}`. `anchors` is `deployment` (pin this server's own witness and organisation keys, plus any keys given), `none` (internal consistency only: `VERIFIED_UNPINNED`) or `custom` (only the keys given). If `anchors` is omitted, `deployment` is used. An auditor should pin keys obtained out of band (`custom`), not the keys served by the system being audited.

**Login throttling.** `POST /auth/login` is limited per account name (5 failed attempts within 15 minutes lock that name for 60 s, doubling per repeated lockout up to 15 minutes, never permanently; a successful login clears it), globally (burst 20, then 30 attempts per minute) and to 4 concurrent password checks. Unknown names are treated exactly like real ones. Limits are not per IP address, because the server is loopback-only and every client is 127.0.0.1. The HTTP server itself answers `503` with `Retry-After: 1` when its connection queue is full, `408` when a request is not received within the read deadline, and `501` for chunked request bodies.

The "Access" column comes from the route table in `src/tlx/api/TlxApi.cpp`: 70 routes = 69 registered in the router (the server prints "API routes: 69 under /api/v2" at startup) + `POST /auth/login`, which `TlxApi::login` handles before the router so that password checks run outside the platform lock. Two rows carry extra conditions, noted inline. Permissions map to roles in `src/tlx/domain/Security.cpp`.

| Method | Path | Access (permission) |
|---|---|---|
| `GET` | `/api/v2/health` | public |
| `POST` | `/api/v2/auth/login` | public |
| `POST` | `/api/v2/auth/logout` | any signed-in user |
| `GET` | `/api/v2/auth/me` | any signed-in user |
| `GET` | `/api/v2/directory` | any signed-in user |
| `POST` | `/api/v2/users` | manage_users |
| `POST` | `/api/v2/users/:id/active` | manage_users |
| `GET` | `/api/v2/overview` | any signed-in user |
| `GET` | `/api/v2/accounts` | view_transactions |
| `POST` | `/api/v2/accounts` | open_account |
| `GET` | `/api/v2/accounts/:id` | view_transactions |
| `POST` | `/api/v2/accounts/:id/status` | manage_accounts |
| `POST` | `/api/v2/accounts/:id/limits` | manage_accounts |
| `GET` | `/api/v2/transactions` | view_transactions |
| `POST` | `/api/v2/transactions` | create_transaction |
| `GET` | `/api/v2/transactions/:id` | view_transactions |
| `POST` | `/api/v2/transactions/:id/execute` | execute_transaction |
| `POST` | `/api/v2/transactions/:id/approve` | approve_transaction |
| `POST` | `/api/v2/transactions/:id/reject` | approve_transaction |
| `POST` | `/api/v2/transactions/:id/amend` | create_transaction |
| `POST` | `/api/v2/transactions/:id/cancel` | any signed-in user |
| `POST` | `/api/v2/transactions/:id/refund` | create_transaction |
| `POST` | `/api/v2/transactions/:id/reverse` | create_transaction |
| `POST` | `/api/v2/transactions/:id/dispute` | manage_disputes |
| `GET` | `/api/v2/approvals/pending` | view_transactions |
| `GET` | `/api/v2/approvals/history` | view_transactions |
| `GET` | `/api/v2/policy` | any signed-in user |
| `PUT` | `/api/v2/policy` | manage_policy |
| `GET` | `/api/v2/disputes` | view_transactions |
| `POST` | `/api/v2/disputes/:id/resolve` | manage_disputes |
| `GET` | `/api/v2/integrity/strategies` | verify_integrity |
| `POST` | `/api/v2/integrity/verify` | verify_integrity |
| `GET` | `/api/v2/integrity/runs` | verify_integrity |
| `GET` | `/api/v2/integrity/runs/:id` | verify_integrity |
| `GET` | `/api/v2/integrity/chain` | verify_integrity |
| `GET` | `/api/v2/integrity/checkpoints` | verify_integrity |
| `POST` | `/api/v2/integrity/checkpoints` | verify_integrity |
| `GET` | `/api/v2/integrity/witnesses` | verify_integrity |
| `GET` | `/api/v2/integrity/reconciliation` | verify_integrity |
| `GET` | `/api/v2/forensics/attacks` | run_forensics |
| `POST` | `/api/v2/forensics/simulate` | run_forensics |
| `POST` | `/api/v2/forensics/investigate` | run_forensics |
| `GET` | `/api/v2/forensics/incidents` | run_forensics |
| `GET` | `/api/v2/forensics/incidents/:id` | run_forensics |
| `GET` | `/api/v2/forensics/incidents/:id/report` | run_forensics |
| `POST` | `/api/v2/forensics/incidents/:id/close` | run_forensics |
| `GET` | `/api/v2/evidence/anchors` | export_evidence |
| `GET` | `/api/v2/evidence/:txnId` | export_evidence |
| `POST` | `/api/v2/evidence/verify` | any signed-in user |
| `GET` | `/api/v2/sync/devices` | manage_devices |
| `POST` | `/api/v2/sync/devices` | manage_devices |
| `GET` | `/api/v2/sync/devices/:id` | manage_devices |
| `POST` | `/api/v2/sync/devices/:id/online` | manage_devices |
| `POST` | `/api/v2/sync/devices/:id/reinstate` | resolve_conflicts |
| `POST` | `/api/v2/sync/devices/:id/offline-transactions` | manage_devices |
| `POST` | `/api/v2/sync/devices/:id/sync` | manage_devices |
| `POST` | `/api/v2/sync/devices/:id/envelopes` | manage_devices |
| `POST` | `/api/v2/sync/devices/:id/equivocate` | run_forensics; refused with 409 unless the server runs with `TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1` |
| `POST` | `/api/v2/sync/envelopes/:id/release` | manage_devices |
| `GET` | `/api/v2/sync/conflicts` | manage_devices **or** resolve_conflicts (checked in the handler) |
| `POST` | `/api/v2/sync/conflicts/:id/resolve` | resolve_conflicts |
| `GET` | `/api/v2/analytics/summary` | view_analytics |
| `GET` | `/api/v2/analytics/daily` | view_analytics |
| `GET` | `/api/v2/analytics/anomalies` | view_analytics |
| `GET` | `/api/v2/audit` | view_audit |
| `GET` | `/api/v2/notifications` | any signed-in user |
| `GET` | `/api/v2/backups` | manage_users |
| `POST` | `/api/v2/backups` | manage_users |
| `POST` | `/api/v2/imports` | create_transaction |
| `POST` | `/api/v2/reports/audit` | view_audit |

## Examples

```bash
TOKEN=$(curl -s http://127.0.0.1:18080/api/v2/auth/login -H 'Content-Type: application/json' \
  -d '{"username":"operator","password":"<from demo-credentials.txt>"}' | jq -r .data.token)

curl -s http://127.0.0.1:18080/api/v2/transactions -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' -H 'Idempotency-Key: order-4471' \
  -d '{"type":"transfer","amount":"1250.50","currency":"INR","sourceAccountId":"ACC-…","destinationAccountId":"ACC-…","memo":"Invoice 4471"}'
```

Money is always sent as a decimal string in the account currency and returned as `{minor, currency, decimal, display}`.

The legacy TETL API (`/api/health`, `/api/transactions`, `/api/integrity/*`, `/api/alerts`, `/api/analytics/*`, `/api/settings`) is unchanged; see the original `PROJECT_SUMMARY.md`.
