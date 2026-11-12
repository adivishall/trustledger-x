# Backup and Restore

TrustLedger X has **two different backup mechanisms**. Only the second one can rebuild a working instance.

| | In-app encrypted backup | Full cold backup (scripts) |
|---|---|---|
| Command | `tlx backup create` / dashboard "Encrypted backup" | `scripts/backup-trustledger.sh` |
| Server state | may run (SQLite online-backup API) | **must be stopped** (the script refuses otherwise) |
| Contents | `trustledger.sqlite` only, AES-256-GCM sealed with `keys/backup.key` | the **entire** data directory: database (+ `-wal`/`-shm`), `keys/` (pii, org, backup), `witnesses/` (keys, public keys, checkpoint logs), `devices/` (keys and logs), `sandbox/`, `backups/`, `reports/`, `exports/` |
| Stored | `<data>/backups/` on the **same disk** | a new directory on an **independent, encrypted** volume, or — explicitly labelled with `--same-device` — a local folder on this Mac |
| Needs to restore | `keys/backup.key` (to decrypt) **and** `keys/pii.key`, `keys/org.key`, the witness state and device state from somewhere else | nothing else |
| Integrity | header SHA-256 + GCM tag | SHA-256 manifest of every file, permission list, then `tlx verify` on the restored copy |

The in-app backup is useful as an extra point-in-time copy of the database, and it lands inside the data directory, so the next full backup carries it. On its own it is **not** a recovery plan.

## 1. Making a full backup

1. Stop the server (Ctrl+C, or `scripts/stop-local-trustledger.sh`; see [LOCAL_MAC_SETUP.md](LOCAL_MAC_SETUP.md)). Do not run any `tlx` command at the same time.
2. Connect the encrypted backup volume and unlock it yourself.
3. Run:

```bash
bash scripts/backup-trustledger.sh --source "$HOME/Library/Application Support/TrustLedgerX/production-demo" --dest "/Volumes/<EncryptedBackupVolume>/TrustLedgerX"
```

The script refuses, without writing anything, when:

* `--source`/`--dest` are missing, relative, overlapping, or the source is not a TrustLedger X data directory;
* any process has a file under the source open (`lsof`): the server or a `tlx` command is still running;
* the source contains symlinks, FIFOs, sockets or device files;
* the destination is on the **same physical disk** as the source (APFS volumes of one container and disk images stored on that disk count as the same disk), unless `--same-device` is given;
* the destination's encryption cannot be verified (it accepts APFS-encrypted/FileVault volumes and mounted encrypted disk images);
* there is not enough free space.

It never formats, erases, mounts, unlocks or reconfigures a disk. It writes `trustledger-backup-<UTC>-<pid>.partial`, verifies every file against `MANIFEST.sha256` (made from the source) and compares permissions, writes `BACKUP-METADATA.txt` (time, source path, application revision, file count, key-file **names**), then renames the directory to its final name. If any step fails, only that `.partial` directory is removed. Key contents are never printed.

Layout of a backup:

```
trustledger-backup-20261108T101500Z-4242/
├── data/                 exact copy of the data directory (modes preserved)
├── MANIFEST.sha256       SHA-256 of every file in data/
├── PERMISSIONS.txt       mode of every entry
└── BACKUP-METADATA.txt
```

### Same-device backups

`--same-device` allows a destination on this Mac's own SSD, for example `~/Library/Application Support/TrustLedgerX/local-backups`:

```bash
bash scripts/backup-trustledger.sh --source "$HOME/Library/Application Support/TrustLedgerX/production-demo" --dest "$HOME/Library/Application Support/TrustLedgerX/local-backups" --same-device
```

Encryption is still verified (the internal disk passes when FileVault is on). The backup is labelled `independence: SAME DEVICE …` in `BACKUP-METADATA.txt`, and the script prints a warning. It protects against accidental deletion, a mistaken change or a corrupted data directory. It does **not** protect against SSD failure, loss or theft of the Mac. For that, use an external encrypted drive without `--same-device`.

## 2. Restoring (always into a new directory)

```bash
bash scripts/restore-trustledger.sh --backup "/Volumes/<EncryptedBackupVolume>/TrustLedgerX/trustledger-backup-<…>" --target "$HOME/Library/Application Support/TrustLedgerX/production-demo-restored-$(date +%Y%m%d)" --tlx "<app>/build/tlx"
```

Order of checks: the backup is verified against its manifest **in place**; the target must not exist; the copy is made in `<target>.partial` and verified again; the key files (`pii`, `org`, `backup`, every `witness.key`, every device `.key`) must be present and well-formed, witness public keys present, and every device key paired with its log **before any TrustLedger X binary runs**; permissions must be 0700/0600 (`--tighten-permissions` fixes only the new copy); then `tlx status` and `tlx verify full --no-record` run with `TLX_REQUIRE_EXISTING_KEYS=1`, which also refuses a missing witness log or device state. Only then is `<target>.partial` renamed to `<target>`. The backup is only read; the live directory and any running server are never touched or re-pointed.

To use the restored copy, stop the server and start it with `TLX_DATA_DIR` set to the new directory (keep `TLX_REQUIRE_EXISTING_KEYS=1`). The old directory stays as it was.

Limit: with the witness inside the data directory, restoring an older backup restores the matching witness log too, so the ledger cannot detect that it was rolled back. Data written after the backup is lost.

## 3. Independent destination and key escrow

* **Destination:** an external drive formatted as *APFS (Encrypted)*, or an encrypted disk image (`hdiutil create -encryption AES-256 …`) stored on an external drive or another computer you own. The internal SSD alone is **not** an independent backup.
* **Key escrow:** also store the 64-hex contents of `keys/pii.key`, `keys/org.key`, `keys/backup.key` and `witnesses/witness-1/witness.key` in a password manager. They are what makes old data and evidence readable and verifiable.
* Test a restore after the first backup and after any change to the setup.

## 4. Tests

`scripts/tests/test-backup-restore.sh <path/to/tlx>` runs 42 checks against a synthetic `seed-demo --public-demo` directory in a temporary folder: argument and path validation, refusal while the database is open, refusal of symlinks, refusal of the internal disk in real mode, a complete backup and byte-identical restore with integrity verification, an existing target, a corrupted file, a missing manifest, an unfinished `.partial` backup, extra files, missing or malformed keys, missing device logs, a missing witness key, a missing witness log (caught by the fail-closed binary), loose permissions, and proof that neither the live directory nor the backup is modified. Backups in these tests use `--test-mode` (plus `TLX_BACKUP_TEST_MODE=1`), which skips only the disk and encryption checks and marks the metadata "NOT AN INDEPENDENT BACKUP".

`scripts/tests/test-local-e2e.sh` additionally runs a **real-mode** same-device backup on the FileVault-encrypted internal disk (disk and encryption detection active), checks that it is labelled `SAME DEVICE`, that it is refused without `--same-device`, and restores it into a new directory with integrity verification.

**Not yet exercised:** a backup onto an external encrypted volume. No such volume was attached when the scripts were written. Run the first real backup and restore test before relying on them.
