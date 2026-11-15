#pragma once
// ===========================================================================
// TrustLedger X — services/BackupService.h
//
// FILE HANDLING for operational data transfer:
//   * Encrypted backups  — SQLite online-backup API snapshot, sealed with
//                          AES-256-GCM under a dedicated backup key. The
//                          header commits to the chain head and the
//                          plaintext SHA-256, so a corrupted or truncated
//                          backup is rejected on verification/restore.
//   * CSV import         — controlled parsing with per-row Result<T,E>,
//                          "all_or_nothing" (validate every row first) or
//                          "best_effort" (import good rows, report bad ones).
//   * Audit report       — Markdown report written atomically to disk.
//
// SCOPE (important): an encrypted backup contains the main SQLite database
// ONLY. It does not contain keys/ (including backup.key, without which it
// cannot be decrypted), witnesses/, devices/ or sandbox/. A full recovery
// copy of the whole data directory is made with scripts/backup-trustledger.sh
// while the server is stopped (docs/BACKUP_AND_RESTORE.md).
// ===========================================================================

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tlx/core/Result.h"

namespace tetl {
class EncryptionManager;
}

namespace tlx {

class Platform;

struct BackupInfo {
    std::string path;
    std::int64_t createdAtMs{0};
    std::int64_t chainHeadSeq{0};
    std::string chainHeadHash;
    std::string plaintextSha256;
    std::int64_t bytes{0};
};

struct ImportRowResult {
    std::size_t line{0};
    bool ok{false};
    std::string message;
    std::string transactionId;
    std::string state;
};

struct ImportReport {
    std::string mode;
    std::size_t rows{0};
    std::size_t imported{0};
    std::size_t rejected{0};
    bool committed{false};
    std::vector<ImportRowResult> results;
};

class BackupService {
public:
    // allowCreateKey = false (TLX_REQUIRE_EXISTING_KEYS=1): a missing backup
    // key is an error instead of being generated.
    BackupService(Platform& platform, std::string backupDir, std::string backupKeyPath, bool allowCreateKey = true);

    BackupInfo createBackup();                       // caller holds the platform mutex
    BackupInfo verifyBackup(const std::string& path) const;   // throws CryptographicException
    // Restores to a NEW file (never overwrites the live database).
    BackupInfo restoreTo(const std::string& backupPath, const std::string& targetDbPath) const;
    std::vector<BackupInfo> listBackups() const;

    // CSV columns: type,amount,currency,source,destination,memo,idempotencyKey
    ImportReport importCsv(const std::string& csvText, const std::string& actorId, const std::string& mode);

    std::string writeAuditReport(const std::string& actorId);   // returns file path

private:
    Platform& m_platform;
    std::string m_dir;
    std::unique_ptr<tetl::EncryptionManager> m_key;
};

} // namespace tlx
