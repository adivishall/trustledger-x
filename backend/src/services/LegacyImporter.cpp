// TETL — services/LegacyImporter.cpp
#include "services/LegacyImporter.h"

#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "models/ChainRecord.h"
#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "util/Json.h"
#include "util/Time.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>

namespace tetl {

static bool createDir(const std::string& path) {
#if defined(_WIN32)
    return _mkdir(path.c_str()) == 0 || errno == EEXIST;
#else
    return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

static bool copyFile(const std::string& from, const std::string& to) {
    std::ifstream in(from, std::ios::binary);
    if (!in) return false;
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << in.rdbuf();
    return out.good();
}

LegacyImporter::LegacyImporter(Database& db, const EncryptionManager& crypto,
                               const HashManager& hasher,
                               TransactionRepository& txns, AuditRepository& audit,
                               std::string dataDir)
    : m_db(&db), m_crypto(&crypto), m_hasher(&hasher),
      m_txns(&txns), m_audit(&audit), m_dataDir(std::move(dataDir)) {}

std::int64_t LegacyImporter::Result::importedCount() const {
    std::int64_t n = 0;
    for (const auto& o : outcomes) if (o.imported) ++n;
    return n;
}

std::int64_t LegacyImporter::Result::rejectedCount() const {
    return static_cast<std::int64_t>(outcomes.size()) - importedCount();
}

LegacyImporter::Result LegacyImporter::import(const std::string& path) {
    // 1. Archive the ORIGINAL first (we never edit or delete it).
    if (!createDir(m_dataDir + "/backups")) {
        throw std::runtime_error("unable to create backup directory " + m_dataDir + "/backups");
    }
    std::string stamp = timestampIso8601();
    std::replace(stamp.begin(), stamp.end(), ':', '-');
    const std::string base = path.substr(path.find_last_of("/\\") + 1);
    const std::string archiveDir = m_dataDir + "/backups/legacy_import_" + stamp;
    if (!createDir(archiveDir)) {
        throw std::runtime_error("unable to create archive dir " + archiveDir);
    }
    const std::string archivePath = archiveDir + "/" + base;
    if (!copyFile(path, archivePath)) {
        throw std::runtime_error("unable to archive " + path + " to " + archivePath);
    }

    // 2. Parse the ARCHIVE (the original is never touched again).
    std::ifstream in(archivePath);
    if (!in) {
        throw std::runtime_error("unable to read archived file " + archivePath);
    }

    Result result;
    result.archivePath = archivePath;

    // re-derive each legacy record's hash from the original format to prove
    // it was not silently edited since it was written:
    //   legacy hash input = "<body>|<prev>"  where body is everything before PREV:
    std::set<std::string> usedIds; // ids inside this legacy file
    std::string line;
    std::int64_t lineNo = 0;

    while (std::getline(in, line)) {
        ++lineNo;
        if (line.empty()) continue;

        LegacyRecordOutcome o;
        o.lineNumber = lineNo;

        const std::size_t prevPos = line.find("|PREV:");
        const std::size_t hashPos = line.find("|HASH:");
        if (prevPos == std::string::npos || hashPos == std::string::npos ||
            hashPos < prevPos) {
            o.reason = "malformed record: missing PREV/HASH markers";
            result.outcomes.push_back(std::move(o));
            continue;
        }

        const std::string body = line.substr(0, prevPos);
        const std::string storedPrev = line.substr(prevPos + 6, hashPos - (prevPos + 6));
        const std::string storedHash = line.substr(hashPos + 6);

        // split body: id|name|amount|legacy-type
        std::vector<std::string> parts;
        {
            std::istringstream ss(body);
            std::string part;
            while (std::getline(ss, part, '|')) parts.push_back(part);
        }
        if (parts.size() != 4) {
            o.reason = "malformed record: expected 4 fields in body, found " + std::to_string(parts.size());
            result.outcomes.push_back(std::move(o));
            continue;
        }

        o.txnId = parts[0];

        // Unambiguous type mapping (see header). 'payment'/'deposit'/'credit' -> credit
        // 'withdraw'/'withdrawal'/'debit' -> debit; anything else: refuse to guess.
        if (o.txnId.empty()) {
            o.reason = "empty transaction id";
            result.outcomes.push_back(std::move(o));
            continue;
        }

        const std::string legacyType = parts[3];
        TransactionType mapped;
        if (legacyType == "credit" || legacyType == "deposit" || legacyType == "payment") {
            mapped = TransactionType::Credit;
        } else if (legacyType == "debit" || legacyType == "withdraw" || legacyType == "withdrawal") {
            mapped = TransactionType::Debit;
        } else {
            o.reason = "legacy type '" + legacyType + "' cannot be mapped unambiguously; " +
                       "record preserved in the archive but not imported";
            result.outcomes.push_back(std::move(o));
            continue;
        }
        o.mappedType = transactionTypeName(mapped);

        // amount: legacy files stored a plain rupee string like "100"
        if (parts[2].find('.') != std::string::npos) {
            o.reason = "legacy amount has decimals; original format defined whole rupees";
            result.outcomes.push_back(std::move(o));
            continue;
        }
        if (parts[2].empty() || parts[2].find_first_not_of("0123456789") != std::string::npos) {
            o.reason = "legacy amount is not a plain non-negative integer";
            result.outcomes.push_back(std::move(o));
            continue;
        }
        const std::int64_t legacyRupees = std::stoll(parts[2]);
        if (legacyRupees <= 0) {
            o.reason = "legacy amount must be positive whole rupees";
            result.outcomes.push_back(std::move(o));
            continue;
        }

        // verify the legacy hash so we import provably-unmodified history
        if (legacyType == "credit" || legacyType == "debit") {
            // records written by the current-era app: hash = SHA256(body|prev)
            const std::string legacyInput = body + "|" + storedPrev;
            const std::string legacyHash = m_hasher->generateHash(legacyInput);
            if (legacyHash != storedHash) {
                o.reason = "legacy hash mismatch: the historical record no longer matches "
                           "its stored hash; not imported (preserved in the archive)";
                result.outcomes.push_back(std::move(o));
                continue;
            }
        } else {
            // For legacy-type records (payment/withdraw/etc.) the original
            // app computed hashes only for Credit/Debit forms? The sample
            // file contains hashes for payment/withdraw lines too, computed
            // with body|prev — same verification applies.
            const std::string legacyInput = body + "|" + storedPrev;
            const std::string legacyHash = m_hasher->generateHash(legacyInput);
            if (legacyHash != storedHash) {
                o.reason = "legacy hash mismatch: the historical record no longer matches "
                           "its stored hash; not imported (preserved in the archive)";
                result.outcomes.push_back(std::move(o));
                continue;
            }
        }

        // duplicate id handling: silent rewriting is forbidden; duplicates
        // (against the live chain or inside the legacy file) are renamed
        // deterministically with a legacy prefix and the outcome is recorded.
        std::string finalId = o.txnId;
        if (usedIds.count(finalId) || m_txns->txnIdExists(finalId)) {
            finalId = "LEG-" + o.txnId + "-L" + std::to_string(lineNo);
            o.reason = "imported with renamed id '" + finalId + "' because '" + o.txnId +
                       "' already exists";

            if (usedIds.count(finalId) || m_txns->txnIdExists(finalId)) {
                o.reason = "duplicate legacy id still collides after rename; not imported";
                result.outcomes.push_back(std::move(o));
                continue;
            }
        }

        // Build the migrated record.
        ChainRecord rec;
        rec.txnId = finalId;
        rec.type = mapped;
        rec.amount.paise = legacyRupees * 100;  // legacy stored whole rupees
        rec.createdAtIso = timestampIso8601();  // legacy format had no timestamps
        rec.legacySource = legacyType;
        rec.isSample = false;

        const EncryptedFieldsEnvelope env = encryptFields(parts[1], "", *m_crypto);
        rec.encNonce = env.nonce;
        rec.encTag = env.tag;
        rec.encData = env.data;

        const auto prev = m_txns->latest();
        rec.previousHash = prev ? prev->hash : HashManager::genesisHash();
        rec.hash = calculateRecordHash(rec, *m_hasher);

        try {
            m_txns->append(rec);
        } catch (const std::runtime_error& e) {
            o.reason = std::string("insert failed: ") + e.what();
            result.outcomes.push_back(std::move(o));
            continue;
        }

        o.imported = true;
        o.newSeq = rec.seq;
        usedIds.insert(finalId);
        result.outcomes.push_back(std::move(o));
    }

    // 3. Audit the migration (never silent).
    json::Value details = json::Value::object();
    details.set("archive", json::Value(result.archivePath));
    details.set("imported", json::Value(result.importedCount()));
    details.set("rejected", json::Value(result.rejectedCount()));
    m_audit->addAuditEvent("migration", "legacy import from " + path, details.serialize());

    for (const LegacyRecordOutcome& o : result.outcomes) {
        if (!o.imported && !o.reason.empty()) {
            json::Value od = json::Value::object();
            od.set("line", json::Value(o.lineNumber));
            od.set("reason", json::Value(o.reason));
            m_audit->addAuditEvent("migration", "legacy record not imported", od.serialize());
        }
    }
    return result;
}

} // namespace tetl
