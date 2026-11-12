// TrustLedger X — services/BackupService.cpp
#include "tlx/services/BackupService.h"

#include "services/EncryptionManager.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/services/Analytics.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"
#include "util/Hex.h"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace tlx {

namespace fs = std::filesystem;
using tetl::json::Value;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw StorageException("Cannot read " + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// 0600 temp file + rename (atomic on POSIX).
void writeFileAtomic(const std::string& path, const std::string& data) { securefs::replacePrivateFileAtomic(path, data); }

// Writes a NEW file; never replaces an existing one (link() fails with EEXIST).
void writeFileNoClobber(const std::string& path, const std::string& data) {
    const std::string tmp = path + ".restoring-" + randomHex(6);
    securefs::writeNewPrivateFile(tmp, data);
    if (::link(tmp.c_str(), path.c_str()) != 0) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw ValidationException("Refusing to overwrite an existing file: " + path);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

std::string loadKey(const std::string& path, bool allowCreate) {
    if (!fs::exists(path)) {
        if (!allowCreate) {
            throw StorageException("Required key file missing: " + path +
                                   " (TLX_REQUIRE_EXISTING_KEYS=1 forbids generating a replacement).");
        }
        securefs::createPrivateDirectories(fs::path(path).parent_path());
        securefs::writeNewPrivateFile(path, randomHex(32) + "\n");   // exclusive create, 0600
    }
    const std::string hex = securefs::readFirstLine(path);
    if (!securefs::isHex64(hex)) throw CryptographicException("Key file " + path + " is malformed (expected 64 hex characters).");
    return hex;
}

// Splits a CSV line honouring double quotes ("a,b" stays one field).
std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') { cur.push_back('"'); ++i; }
            else if (c == '"') quoted = false;
            else cur.push_back(c);
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            out.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    if (quoted) throw ValidationException("Unterminated quoted field.");
    out.push_back(cur);
    return out;
}

} // namespace

BackupService::BackupService(Platform& platform, std::string backupDir, std::string backupKeyPath, bool allowCreateKey)
    : m_platform(platform), m_dir(std::move(backupDir)),
      m_key(std::make_unique<tetl::EncryptionManager>(loadKey(backupKeyPath, allowCreateKey))) {}

BackupInfo BackupService::createBackup() {
    securefs::createPrivateDirectories(m_dir);
    Store& store = m_platform.store();
    const std::string snapshot = m_dir + "/snapshot-" + randomHex(4) + ".sqlite";
    securefs::ensurePrivateFile(snapshot);   // the short-lived plaintext snapshot is 0600 too
    // SQLite ONLINE BACKUP API: consistent snapshot while the DB stays open.
    sqlite3* dest = nullptr;
    if (sqlite3_open(snapshot.c_str(), &dest) != SQLITE_OK) {
        sqlite3_close(dest);
        throw StorageException("Cannot create backup snapshot.");
    }
    sqlite3_backup* b = sqlite3_backup_init(dest, "main", store.db().handle(), "main");
    if (!b) {
        sqlite3_close(dest);
        fs::remove(snapshot);
        throw StorageException("sqlite3_backup_init failed.");
    }
    sqlite3_backup_step(b, -1);
    const int rc = sqlite3_backup_finish(b);
    sqlite3_close(dest);
    if (rc != SQLITE_OK) {
        fs::remove(snapshot);
        throw StorageException("Backup snapshot failed.");
    }

    const std::string plain = readFile(snapshot);
    fs::remove(snapshot);
    const auto head = ChainRepository(store).head();
    BackupInfo info;
    info.createdAtMs = m_platform.clock().nowMillis();
    info.chainHeadSeq = head ? head->seq : 0;
    info.chainHeadHash = head ? head->hash : ChainEvent::genesisHash();
    info.plaintextSha256 = crypto::sha256Hex(plain);
    info.bytes = static_cast<std::int64_t>(plain.size());
    const tetl::Ciphertext c = m_key->encrypt(plain);

    Value header = Value::object();
    header.set("schema", Value("tlx-backup/1"));
    header.set("createdAtMs", Value(info.createdAtMs));
    header.set("chainHeadSeq", Value(info.chainHeadSeq));
    header.set("chainHeadHash", Value(info.chainHeadHash));
    header.set("plaintextSha256", Value(info.plaintextSha256));
    header.set("bytes", Value(info.bytes));
    header.set("nonce", Value(tetl::toHex(c.nonce)));
    header.set("tag", Value(tetl::toHex(c.tag)));
    info.path = m_dir + "/tlx-backup-" + isoFromMillis(info.createdAtMs).substr(0, 19) + ".tlxbak";
    for (char& ch : info.path) if (ch == ':') ch = '-';
    writeFileAtomic(info.path, header.serialize() + "\n" + c.data);
    return info;
}

BackupInfo BackupService::verifyBackup(const std::string& path) const {
    const std::string raw = readFile(path);
    const std::size_t nl = raw.find('\n');
    if (nl == std::string::npos) throw CryptographicException("Backup file is truncated (no header).");
    Value header;
    try {
        header = tetl::json::parse(raw.substr(0, nl));
    } catch (const std::exception&) {
        throw CryptographicException("Backup header is corrupted.");
    }
    if (header.getOptionalString("schema") != "tlx-backup/1") throw CryptographicException("Not a TrustLedger X backup.");
    tetl::Ciphertext c;
    try {
        c.nonce = tetl::fromHex(header.getOptionalString("nonce"));
        c.tag = tetl::fromHex(header.getOptionalString("tag"));
    } catch (const std::exception&) {
        throw CryptographicException("Backup header is corrupted.");
    }
    c.data = raw.substr(nl + 1);
    std::string plain;
    try {
        plain = m_key->decrypt(c);
    } catch (const std::exception&) {
        throw CryptographicException("Backup failed authentication: the file is corrupted, truncated or was "
                                     "encrypted with a different key.");
    }
    if (crypto::sha256Hex(plain) != header.getOptionalString("plaintextSha256")) {
        throw CryptographicException("Backup content hash mismatch.");
    }
    BackupInfo info;
    info.path = path;
    info.createdAtMs = header.find("createdAtMs")->asInt();
    info.chainHeadSeq = header.find("chainHeadSeq")->asInt();
    info.chainHeadHash = header.getOptionalString("chainHeadHash");
    info.plaintextSha256 = header.getOptionalString("plaintextSha256");
    info.bytes = static_cast<std::int64_t>(plain.size());
    return info;
}

BackupInfo BackupService::restoreTo(const std::string& backupPath, const std::string& targetDbPath) const {
    if (fs::exists(targetDbPath)) throw ValidationException("Refusing to overwrite an existing file: " + targetDbPath);
    const BackupInfo info = verifyBackup(backupPath);
    const std::string raw = readFile(backupPath);
    const std::size_t nl = raw.find('\n');
    const Value header = tetl::json::parse(raw.substr(0, nl));
    tetl::Ciphertext c{tetl::fromHex(header.getOptionalString("nonce")), tetl::fromHex(header.getOptionalString("tag")),
                       raw.substr(nl + 1)};
    writeFileNoClobber(targetDbPath, m_key->decrypt(c));
    return info;
}

std::vector<BackupInfo> BackupService::listBackups() const {
    std::vector<BackupInfo> out;
    if (!fs::exists(m_dir)) return out;
    for (const auto& entry : fs::directory_iterator(m_dir)) {
        if (entry.path().extension() != ".tlxbak") continue;
        try {
            out.push_back(verifyBackup(entry.path().string()));
        } catch (const TlxException& e) {
            BackupInfo bad;
            bad.path = entry.path().string();
            bad.plaintextSha256 = std::string("INVALID: ") + e.what();
            out.push_back(bad);
        }
    }
    std::sort(out.begin(), out.end(), [](const BackupInfo& a, const BackupInfo& b) { return a.createdAtMs > b.createdAtMs; });
    return out;
}

ImportReport BackupService::importCsv(const std::string& csvText, const std::string& actorId, const std::string& mode) {
    if (mode != "all_or_nothing" && mode != "best_effort") {
        throw ValidationException("Import mode must be all_or_nothing or best_effort.");
    }
    if (csvText.size() > 2 * 1024 * 1024) throw ValidationException("Import file exceeds 2 MiB.");
    ImportReport report;
    report.mode = mode;
    std::istringstream in(csvText);
    std::string line;
    std::size_t lineNo = 0;
    std::vector<std::pair<std::size_t, Result<TransactionSpec>>> parsed;
    while (std::getline(in, line)) {
        ++lineNo;
        if (line.empty() || line == "\r") continue;
        if (lineNo == 1 && line.rfind("type,", 0) == 0) continue;   // header
        ++report.rows;
        // Result<T,E>: each row is parsed into a spec OR a typed error.
        auto row = [&]() -> Result<TransactionSpec> {
            try {
                const auto f = splitCsv(line);
                if (f.size() != 7) return makeErr(Error{"columns", "expected 7 columns, found " + std::to_string(f.size())});
                const auto cur = currencyFromCode(f[2]);
                if (!cur) return makeErr(Error{"currency", "unsupported currency '" + f[2] + "'"});
                auto amount = Money::tryParse(f[1], *cur);
                if (!amount) return makeErr(amount.error());
                TransactionSpec s;
                s.kind = f[0];
                s.amount = amount.value();
                s.sourceAccountId = f[3];
                s.destinationAccountId = f[4];
                s.memo = f[5];
                s.idempotencyKey = f[6].empty() ? "" : "import:" + f[6];
                TransactionEngine::rejectSystemManagedAccounts(s.sourceAccountId, s.destinationAccountId);
                s.category = "import";
                if (!m_platform.factory().supports(s.kind)) return makeErr(Error{"type", "unsupported type '" + s.kind + "'"});
                return s;
            } catch (const std::exception& e) {
                return makeErr(Error{"parse", e.what()});
            }
        }();
        parsed.emplace_back(lineNo, std::move(row));
    }
    const bool anyBad = std::any_of(parsed.begin(), parsed.end(), [](const auto& p) { return !p.second.ok(); });
    if (mode == "all_or_nothing" && anyBad) {
        for (const auto& [ln, r] : parsed) {
            report.results.push_back({ln, r.ok(), r.ok() ? "valid (not imported: file rejected)" : r.error().message, "", ""});
            if (!r.ok()) ++report.rejected;
        }
        report.committed = false;
        return report;
    }
    for (const auto& [ln, r] : parsed) {
        if (!r.ok()) {
            report.results.push_back({ln, false, r.error().message, "", ""});
            ++report.rejected;
            continue;
        }
        try {
            auto result = m_platform.engine().submit(r.value(), actorId);
            report.results.push_back({ln, true, result.replayed ? "already imported (idempotent)" : "imported",
                                      result.txn->id(), toString(result.txn->state())});
            ++report.imported;
        } catch (const TlxException& e) {
            report.results.push_back({ln, false, e.what(), "", ""});
            ++report.rejected;
        }
    }
    report.committed = report.imported > 0;
    return report;
}

std::string BackupService::writeAuditReport(const std::string& actorId) {
    const std::string reportsDir = (fs::path(m_dir).parent_path() / "reports").string();
    securefs::createPrivateDirectories(reportsDir);
    const std::int64_t now = m_platform.clock().nowMillis();
    const auto run = m_platform.integrity().run("full", actorId);
    const auto recon = m_platform.reconciliation().reconcile(now);
    const auto overview = m_platform.analytics().overview();
    std::ostringstream md;
    md << "# TrustLedger X Audit Report\n\nGenerated " << isoFromMillis(now) << " by " << actorId << "\n\n"
       << "## Integrity\n\n- Verification run: " << run.id << " (" << run.strategy << ")\n"
       << "- Status: **" << run.status << "**, witness status: " << run.witnessStatus << "\n"
       << "- Events checked: " << run.eventsChecked << " using " << run.threadsUsed << " thread(s) in "
       << run.durationMicros / 1000.0 << " ms\n- Findings: " << run.findings.size() << "\n\n";
    for (const auto& f : run.findings) md << "  - `" << f.category << "` " << f.subjectId << ": " << f.detail << "\n";
    md << "\n## Reconciliation\n\n- Status: **" << recon.status << "**\n- Accounts checked: " << recon.accountsChecked
       << "\n- Journal lines: " << recon.journalLines << "\n";
    for (const auto& [cur, total] : recon.currencyTotals) md << "- Sum of balances in " << cur << ": " << total << " (must be 0)\n";
    md << "\n## Overview\n\n```json\n" << overview.serialize() << "\n```\n";
    const std::string path = reportsDir + "/audit-" + std::to_string(now) + ".md";
    writeFileAtomic(path, md.str());
    return fs::weakly_canonical(path).string();
}

} // namespace tlx
