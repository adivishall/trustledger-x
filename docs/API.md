# API Reference (v2)

Base path `/api/v2`. JSON in and out. Every response is `{"ok":true,"data":…}` or `{"ok":false,"code":"…","error":"…"}`.
Authenticate with `POST /auth/login`, then send `Authorization: Bearer <token>`. `POST /transactions` also accepts an `Idempotency-Key` header.

Error codes come from the typed exception hierarchy (`backend/include/tlx/core/Errors.h`): `validation_failed` / `currency_mismatch` (400), `authentication_required` (401), `forbidden` (403), `not_found` (404), `conflict` / `invalid_state_transition` / `integrity_violation` / `reconciliation_failed` (409), `transaction_rejected` / `insufficient_funds` / `limit_exceeded` (422), `storage_failure` / `cryptographic_failure` / `internal_error` (500), `malformed_json` (400), `method_not_allowed` (405).

The "Access" column is generated from the route table in `src/tlx/api/TlxApi.cpp` (70 routes); two rows carry extra conditions, noted inline. Permissions map to roles in `src/tlx/domain/Security.cpp`.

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
TOKEN=$(curl -s localhost:8080/api/v2/auth/login -H 'Content-Type: application/json' \
  -d '{"username":"operator","password":"<from demo-credentials.txt>"}' | jq -r .data.token)

curl -s localhost:8080/api/v2/transactions -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' -H 'Idempotency-Key: order-4471' \
  -d '{"type":"transfer","amount":"1250.50","currency":"INR","sourceAccountId":"ACC-…","destinationAccountId":"ACC-…","memo":"Invoice 4471"}'
```

Money is always sent as a decimal string in the account currency and returned as `{minor, currency, decimal, display}`.

The legacy TETL API (`/api/health`, `/api/transactions`, `/api/integrity/*`, `/api/alerts`, `/api/analytics/*`, `/api/settings`) is unchanged; see the original `PROJECT_SUMMARY.md`.
