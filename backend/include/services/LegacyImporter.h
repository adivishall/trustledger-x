#pragma once
// ===========================================================================
// TETL — services/LegacyImporter.h
//
// Reads the ORIGINAL pipe-delimited file:
//     id|name|amount|type|PREV:<hex>|HASH:<hex>
// with legacy types: credit, debit, deposit, payment, withdraw, wage, purchase ...
// Unambiguous mapping (documented):
//   "credit" | "deposit" | "payment" (inflow sense of the source project) -> credit
//   "debit"  | "withdraw" | "withdrawal"                                -> debit
// Anything else is recorded, never guessed.
//
// NEVER deletes or edits the original: the file is COPIED to
// data/backups/legacy_import_<utc-stamp>/<basename> first, and the copy is
// the only thing parsed. Outcomes per record (imported | rejected) plus the
// reason are written to the audit event store and returned.
//
// Duplicate txnIds inside the legacy file or against the current chain are
// imported with a deterministic id suffix only when the legacy record's
// hash is valid — otherwise rejected as unsafe to rename. Chosen ids are
// kept as-is otherwise (no silent rewriting of user-chosen identifiers).
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace tetl {

class Database;
class EncryptionManager;
class HashManager;
class TransactionRepository;
class AuditRepository;

struct LegacyRecordOutcome {
    std::int64_t lineNumber{0};      // 1-based position in the ORIGINAL file
    bool imported{false};
    std::string txnId;
    std::string mappedType;          // "" when not mappable
    std::string reason;              // human explanation on reject / renoID
    std::int64_t newSeq{0};          // 0 when rejected
};

class LegacyImporter {
public:
    LegacyImporter(Database& db, const EncryptionManager& crypto,
                   const HashManager& hasher,
                   TransactionRepository& txns, AuditRepository& audit,
                   std::string dataDir);

    // Performs the full migration described above. Throws std::runtime_error
    // only on flat-out failures (unable to archive, unable to read file).
    struct Result {
        std::string archivePath;
        std::vector<LegacyRecordOutcome> outcomes;
        std::int64_t importedCount() const;
        std::int64_t rejectedCount() const;
    };
    Result import(const std::string& path);

private:
    Database* m_db;
    const EncryptionManager* m_crypto;
    const HashManager* m_hasher;
    TransactionRepository* m_txns;
    AuditRepository* m_audit;
    std::string m_dataDir;
};

} // namespace tetl
