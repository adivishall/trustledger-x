# Security Policy

TrustLedger X is an **academic and research prototype**. It is not hardened for production and must not hold real financial data.

## Reporting a vulnerability

Do not open a public issue. Report privately to the repository owner (GitHub: `@adivishall`) with steps to reproduce, the affected commit, and the impact. Use a GitHub private vulnerability report or direct message.

## Supported versions

Only the latest commit on `main` is maintained.

## Known limitations (by design of the current prototype)

* The default witness directory is on the same host as the database, so rollback detection holds only against an attacker who cannot write that directory. See `docs/SECURITY_ARCHITECTURE.md` and `docs/audit/SECURITY_AUDIT.md`.
* No TLS (the server binds to 127.0.0.1), no MFA, no login throttling, no key rotation.
* Approver signing keys are held in server memory during a session; offline devices are simulated with their keys on the server.

## Handling secrets

* Keys, databases and demo credentials are generated at run time under the data directory (`backend/data/` by default), which is git-ignored. Never commit them.
* Test fixtures contain **test-only** keys and passwords (e.g. `backend/tests/tlx/Fixtures.h`, NIST AES test vectors in `backend/tests/test_main.cpp`). They protect nothing and must never be reused.
* CI uses no repository secrets.
