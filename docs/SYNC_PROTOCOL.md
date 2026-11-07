# Offline Synchronisation Protocol (tlx-offline/1)

## Consistency model
* **Per-device total order.** Each device appends to its own log; event *i* has `hash_i = SHA-256("TLX-OFFLINE-v1|" + hash_{i-1} + "|" + payload_i)` and an Ed25519 signature over `hash_i`.
* **No global order while disconnected.** Wall-clock timestamps are advisory. A hash chain orders events *within* one device only.
* **Causality across devices** is captured by `baseServerSeq`: the server chain position the device had seen. A merged event from another device whose application seq is greater than this value is *concurrent*.
* **Final order** is assigned by the server when it appends to its own chain; the device learns it from the signed receipt.

## Event payload
`{schema, deviceId, deviceSeq, eventId, kind, amountMinor, currency, source, destination, idempotencyKey, envelopeId, baseServerSeq, lamport, recordedBy, recordedAtMs}` — canonical JSON, no PII.

## Envelopes (pre-authorised offline limits)
1. Device online → `allocateEnvelope`: a normal (approval-governed) transfer moves funds to hold account `HLD-<device>-<CUR>`; the organisation key signs `TLX-ENVELOPE-v1|id|device|account|hold|currency|amount|created|expires`.
2. The device verifies the grant against the org key pinned at provisioning.
3. A spend is **final** if an active, unexpired envelope for that account has enough remaining value; otherwise **provisional**.
4. `releaseEnvelope` (device synced first) returns unused value by a transfer from the hold account.

## Merge algorithm (per event, in device order)
1. Verify signature, payload hash, device id and sequence → else `rejected`.
2. Same `(device, seq)` already merged: same hash → `duplicate` (return earlier outcome); different hash → `equivocation` (store both signed events as proof, suspend device, stop).
3. Gap in sequence / broken prev-hash → `rejected` (cursor not advanced).
4. Envelope-covered → transaction from the hold account, `preAuthorized`, idempotency key `offline:<eventId>` → `applied_final`.
5. Provisional → if funds available (or already applied under the same key) submit normally → `applied_provisional` / `pending_approval`; else create a conflict (`overdraft` if concurrent spends exist, otherwise `insufficient_funds`) → `conflict`.
6. Persist the merge row, envelope settlement and device cursor in one SQLite transaction.

## Finality receipt
`{schema:"tlx-receipt/1", deviceId, sessionId, results:[{eventId, deviceSeq, outcome, txnId, detail}], serverChainSeq, issuedAtMs}` signed with `TLX-RECEIPT-v1|SHA-256(receipt)` by the organisation key. The device marks events acknowledged only after verifying the signature.

## Failure handling and recovery
| Failure | Behaviour | Test |
|---|---|---|
| Crash between ledger effect and merge row | Re-merge replays the idempotent transaction; settlement counted once | design + engine idempotency tests |
| Sync interrupted after N events | Session `interrupted`, no receipt; next sync resumes (duplicates recognised) | `lost_receipts_and_interrupted_sync_never_duplicate` |
| Receipt lost | Device resends; every event returns `duplicate` with the original outcome | same test |
| Device tampering after signing | `rejected` | `tampered_offline_events_are_rejected` |
| Equivocation | Proof stored, device suspended, admin reinstates | `device_equivocation_is_proven_and_device_suspended` |
| Overspend across devices | Explicit conflict, decided by a user with `resolve_conflicts`; decision recorded as `conflict.resolved` | `concurrent_offline_overspend_becomes_explicit_conflict` |

Conflicts are **never** resolved silently.
