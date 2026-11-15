# Putting TrustLedger X online (Render)

This guide publishes a **separate, fresh demo copy** of TrustLedger X at a public HTTPS address such as `https://trustledger-x.onrender.com`. Anyone with the link sees the login page. Only people you give a password to can sign in.

The hosted copy creates its own database, keys and synthetic data when it starts. **Nothing from your laptop is uploaded:** not your demo database, not your keys, not your passwords. `.dockerignore` keeps data, keys, credentials and build outputs out of the image.

Vercel cannot host this app. Vercel runs websites and short functions, while TrustLedger X is a long-running C++ server with a database and key files on disk. Render runs it as a Docker container.

## What was added for hosting

| File | Purpose |
|---|---|
| `Dockerfile` | Builds the dashboard (Node 22) and the C++ server (Debian, OpenSSL 3, SQLite) into one small image that runs as a non-root user. |
| `deploy/docker-entrypoint.sh` | On first start, seeds a fresh demo with passwords from the host's secret settings. Then starts the server fail-closed (`TLX_REQUIRE_EXISTING_KEYS=1`). |
| `render.yaml` | Render Blueprint: one free web service, health check, five generated passwords. |
| `.dockerignore` | Keeps local data, keys, credentials, `node_modules` and builds out of the image. |
| `TLX_BIND_ADDRESS` (server setting) | The server still listens on `127.0.0.1` only by default. The container sets `0.0.0.0` so Render's HTTPS proxy can reach it. |
| `tlx seed-demo --passwords-from-env` | Takes the five demo passwords from `TLX_DEMO_PASSWORD_ADMIN`, `_OPERATOR`, `_APPROVER1`, `_APPROVER2` and `_AUDITOR` (12–256 characters each). It writes no credentials file and prints nothing. |

Running locally with `scripts/start-local-trustledger.sh` is unchanged: loopback only, same data, same keys.

## Deploy (about 15 minutes, once)

1. **Get the code onto GitHub's `main`.** Merge pull request #2 on GitHub. Or deploy from the `local/mac-hosting-hardening` branch in step 4.
2. **Create a Render account** at <https://render.com> (sign up with GitHub). The free plan needs no card.
3. In the Render dashboard, click **New → Blueprint**, then **Connect** next to `trustledger-x`. Allow Render to read the repository if GitHub asks.
4. Name the Blueprint (for example `trustledger-x`), choose the branch, review the one service it proposes, and click **Deploy Blueprint**.
5. Wait for the first build. It compiles C++ and takes roughly 5–10 minutes. The log ends with `TrustLedger X listening on http://0.0.0.0:10000`.
6. Open the service. Its address is at the top of the page (`https://trustledger-x.onrender.com`, or with a suffix if that name is taken).
7. **Passwords:** open the service → **Environment**. Reveal `TLX_DEMO_PASSWORD_ADMIN`, `…_OPERATOR`, `…_APPROVER1`, `…_APPROVER2` and `…_AUDITOR`. Render generated these randomly, and only people with access to your Render account can see them. Give each teammate only the password for the role they need.

To change a password, edit its value in **Environment**. It takes effect on the next fresh start (see below).

## How the free plan behaves (read before demonstrating)

* **It sleeps.** After 15 minutes without visitors, Render stops the service. The next visit wakes it in about a minute. **Open the link 2–3 minutes before you present.**
* **It forgets.** The free plan has no persistent disk. Every wake-up, restart or redeploy starts from a **fresh demo** (83 seeded events, same passwords). Anything you created earlier is gone. For a live demo that is usually what you want.
* **It is small:** 0.1 CPU and 512 MB RAM. Logins take a moment because passwords are hashed with PBKDF2 (120,000 iterations).
* **To keep data,** change `plan: free` to a paid plan in `render.yaml`, uncomment the `disk:` block, and redeploy. The disk is mounted at `/data`. *This setup was tested with a local Docker volume, not with a Render disk.* If the first start reports a permission error on `/data`, the disk's owner does not match the container's user `tlx` (uid 10001).
* **Deploys are manual** (`autoDeployTrigger: off`). After pushing changes, click **Manual Deploy** in Render.
* **To take it offline,** open the service → **Settings → Suspend** (reversible) or **Delete**.

## Security: what changes when it is public

| Topic | Local (laptop) | Hosted (Render) |
|---|---|---|
| Who can reach it | This laptop only (`127.0.0.1`) | Anyone with the URL can see the login page |
| Transport | HTTP on loopback | HTTPS from Render's proxy; the container itself speaks HTTP |
| Data | Your persistent demo | A fresh synthetic demo; never put real data in it |
| Passwords | Your password manager | Render's Environment page |
| Keys | Files in your data folder | Generated inside the container on first start; never leave it |

Still true in both cases (say this if asked):

* There is no MFA. Login throttling is per username: 5 failures in 15 minutes lock that user for 60 s, doubling up to 15 minutes. A stranger can therefore temporarily lock a username by guessing wrongly.
* There is only basic protection against floods of requests (16 workers, a queue of 64, 10 s timeouts).
* The witness runs inside the same container.
* Attack simulation stays **off**. Forensic attacks still run only on disposable sandbox copies.
* Responses carry `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY` and `Referrer-Policy: no-referrer`. The dashboard is served from the same origin as the API.

## Test the image on your own machine first (optional)

You need Docker. Build the image once:

```bash
docker build -t trustledger-x:local .
```

Create a private file of five test passwords. Each must be at least 12 characters; the `-a`, `-o`, … suffixes keep them different:

```bash
umask 077; P=$(openssl rand -hex 12); printf 'TLX_DEMO_PASSWORD_ADMIN=%s-a\nTLX_DEMO_PASSWORD_OPERATOR=%s-o\nTLX_DEMO_PASSWORD_APPROVER1=%s-1\nTLX_DEMO_PASSWORD_APPROVER2=%s-2\nTLX_DEMO_PASSWORD_AUDITOR=%s-u\n' $P $P $P $P $P > ~/tlx-docker.env
```

Run it on <http://127.0.0.1:18380>. Your laptop instance on 18080 is not touched:

```bash
docker run --rm --name tlx-local -p 127.0.0.1:18380:10000 -e PORT=10000 --env-file ~/tlx-docker.env trustledger-x:local
```

Stop it with Ctrl+C. Delete `~/tlx-docker.env` when you are done.

## How this was verified

On 16 November 2026 the image was built locally (Docker 29.5.2) and run with a throw-away volume on `127.0.0.1:18380`. The following were checked:

* A 17-check smoke test passed: health, dashboard, all five logins, account opening, credit, a ₹60,000 transfer needing two approvals, operator refused, quorum, execution, balance, full verification with a consistent witness, balanced reconciliation, evidence export.
* The server runs as `tlx`, not root, with `TLX_REQUIRE_EXISTING_KEYS=1`.
* The demo passwords are absent from the server's environment and logs, and no credentials file is written.
* Data files are mode 0600 and directories 0700.
* The image contains no `.key`, `.sqlite`, `.env` or credential files.
* Path traversal to the data folder returns 404, and a wrong password returns 401.
* A restart keeps the data and does not reseed.
* With a key deleted, the server refuses to start.
* With no passwords set, start-up fails with a clear message.
* The server also answers on `PORT=10000`, the port Render expects.

The Render deployment itself has not been run, because it needs your Render account.
