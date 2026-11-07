// TETL — services/TransactionService.cpp
#include "services/TransactionService.h"

#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "util/Json.h"
#include "util/Time.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>

namespace tetl {

namespace {

// Amount parsing (backend is the source of truth; the UI validates only as
// a courtesy). Accepts "456.78" or "456" or "45678p" (paise-suffix).
// Rejects negatives, zero, exponent notation, and float semantics entirely:
// everything is converted to integer paise via string inspection.
Money parseAmount(const std::string& raw) {
    if (raw.empty()) throw std::invalid_argument("Amount is required.");
    std::string s = trimCopy(raw);

    // 'p' suffix accepts an exact paise count, e.g. "45789p" == Rs 457.89.
    bool paiseSuffix = false;
    if (s.size() > 1 && (s.back() == 'p' || s.back() == 'P')) {
        paiseSuffix = true;
        s.pop_back();
    }

    if (paiseSuffix) {
        if (s.empty() || s.size() > 15) throw std::invalid_argument("Amount is invalid.");
        for (char c : s) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                throw std::invalid_argument("Amount must be a plain positive number, e.g. 456.78");
            }
        }
        Money m;
        m.paise = std::stoll(s);
        return m;
    }

    std::size_t dot = s.find('.');
    if (s.find(',') != std::string::npos) {
        throw std::invalid_argument("Amount must use '.' as the decimal separator.");
    }
    if (s.find('e') != std::string::npos || s.find('E') != std::string::npos ||
        s.find('-') != std::string::npos || s.find('+') != std::string::npos) {
        throw std::invalid_argument("Amount must be a plain positive number, e.g. 456.78");
    }

    std::int64_t rupees = 0, paise = 0;
    if (dot == std::string::npos) {
        if (s.empty() || s.size() > 15) throw std::invalid_argument("Amount is invalid.");
        for (char c : s) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                throw std::invalid_argument("Amount must be a plain positive number, e.g. 456.78");
            }
        }
        rupees = std::stoll(s);
    } else {
        std::string whole = s.substr(0, dot);
        std::string frac  = s.substr(dot + 1);
        if (frac.size() > 2) {
            throw std::invalid_argument("Amount supports at most 2 decimal places (paise).");
        }
        if (whole.empty()) whole = "0";
        for (char c : whole) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                throw std::invalid_argument("Amount must be a plain positive number, e.g. 456.78");
            }
        }
        for (char c : frac) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                throw std::invalid_argument("Amount must be a plain positive number, e.g. 456.78");
            }
        }
        rupees = whole.empty() ? 0 : std::stoll(whole);
        while (frac.size() < 2) frac.push_back('0');
        paise = frac.size() == 2 ? std::stoll(frac) : 0; // exactly 2 after padding
    }

    if (rupees == 0 && paise == 0) {
        throw std::invalid_argument("Amount must be greater than zero.");
    }
    if (rupees > Money::kMaxPaise / 100 || rupees * 100 + paise > Money::kMaxPaise) {
        throw std::invalid_argument("Amount exceeds the maximum supported value (Rs 100,00,00,000).");
    }
    Money m;
    m.paise = rupees * 100 + paise;
    return m;
}

std::string generateTxnId(const TransactionRepository& txns) {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<int> dist(1000, 9999);
    for (int attempt = 0; attempt < 64; ++attempt) {
        std::ostringstream ss;
        ss << "TXN-" << timestampIso8601().substr(0, 10) << "-" << dist(gen) << "-"
           << static_cast<long long>(gen() % 100000);
        const std::string candidate = ss.str();
        // '-' and '.' are allowed by validation: candidate is valid chars.
        if (!txns.txnIdExists(candidate)) return candidate;
    }
    throw std::runtime_error("unable to generate a unique transaction id (retry)");
}

} // namespace

TransactionService::TransactionService(Database& db, const EncryptionManager& crypto,
                                       const HashManager& hasher)
    : m_db(&db), m_crypto(&crypto), m_hasher(&hasher) {}

TransactionView TransactionService::create(const NewTransactionRequest& req) {
    // 1. Resolve the id FIRST (auto-generated when not supplied) so every
    // later validation sees the FINAL id; empty request id = "generate one".
    TransactionRepository txns(*m_db);
    const std::string finalId = req.txnId.empty() ? generateTxnId(txns) : req.txnId;
    if (txns.txnIdExists(finalId)) {
        throw std::invalid_argument("Transaction ID already exists: '" + finalId + "'.");
    }

    // 2. Validate (backend is the source of truth; the UI only helps).
    TransactionType type;
    if (!transactionTypeFromName(req.transactionType, type)) {
        throw std::invalid_argument("Transaction type must be 'credit' or 'debit'.");
    }
    const Money amount = parseAmount(req.amountString);
    validateTransactionFields(finalId, req.customerName, amount, req.description);

    // 3. Build record: encrypt envelope, compute hash chain entry.
    ChainRecord rec;
    rec.txnId = finalId;
    rec.type = type;
    rec.amount = amount;
    const EncryptedFieldsEnvelope env = encryptFields(req.customerName, req.description, *m_crypto);
    rec.encNonce = env.nonce;
    rec.encTag = env.tag;
    rec.encData = env.data;
    rec.createdAtIso = timestampIso8601();

    const auto prev = txns.latest();
    rec.previousHash = prev ? prev->hash : HashManager::genesisHash();
    rec.hash = calculateRecordHash(rec, *m_hasher);

    // 4. Persist (single SQLite INSERT; DB enforces unique txn_id too).
    try {
        txns.append(rec);
    } catch (const std::runtime_error& e) {
        // convert sqlite UNIQUE failure into a friendly 409-style message
        std::string msg = e.what();
        if (msg.find("UNIQUE") != std::string::npos || msg.find("duplicate") != std::string::npos) {
            throw std::invalid_argument("Transaction ID already exists: '" + finalId + "'.");
        }
        throw; // real I/O error propagates to the HTTP layer as 500
    }

    // 5. Audit trail (append-only; failures here must not lose the txn).
    try {
        AuditRepository audit(*m_db);
        json::Value d = json::Value::object();
        d.set("txn_id", json::Value(finalId));
        d.set("seq", json::Value(rec.seq));
        audit.addAuditEvent("transaction", "created", d.serialize());
    } catch (...) {
        // audit is best-effort; the transaction itself is durable
    }

    TransactionView v;
    v.seq = rec.seq;
    v.txnId = rec.txnId;
    v.type = transactionTypeName(rec.type);
    v.amountPaise = rec.amount.paise;
    v.customerName = req.customerName;
    v.description = req.description;
    v.createdAtIso = rec.createdAtIso;
    v.verified = false;             // status is Unverified until a verify runs
    v.verificationFailed = false;
    v.decryptionFailed = false;
    return v;
}

TransactionService::ListResult TransactionService::list(const ListQuery& q) const {
    ListResult result;
    result.page = q.page < 1 ? 1 : q.page;
    result.pageSize = q.pageSize < 1 ? 20 : (q.pageSize > 100 ? 100 : q.pageSize);
    if (result.page - 1 > std::numeric_limits<std::int64_t>::max() / result.pageSize) {
        throw std::invalid_argument("Page is too large.");
    }

    std::vector<TransactionView> selected;

    // Decrypt a stored record into a display view (records whose ciphertext
    // will not authenticate are surfaced as decryptionFailed in the UI).
    auto makeView = [&](const ChainRecord& rec) {
        TransactionView v;
        v.seq = rec.seq;
        v.txnId = rec.txnId;
        v.type = transactionTypeName(rec.type);
        v.amountPaise = rec.amount.paise;
        v.createdAtIso = rec.createdAtIso;
        EncryptedFieldsEnvelope env{rec.encNonce, rec.encTag, rec.encData};
        try {
            decryptFields(env, *m_crypto, v.customerName, v.description);
        } catch (const std::exception&) {
            v.decryptionFailed = true;
            v.customerName = "[decryption failed]";
            v.description = "";
        }
        return v;
    };

    if (q.contains.empty()) {
        // SQL-side filtering + pagination (no search => no full-table scan of
        // decryptions; type/date/sort are answered by SQL directly).
        const std::string where =
            " WHERE (?1 = '' OR type = ?1)"
            " AND (?2 = '' OR created_at >= ?2 || 'T00:00:00Z')"
            " AND (?3 = '' OR created_at <= ?3 || 'T23:59:59Z')";

        std::string sort;
        if (q.sortBy == "amount")      sort = " ORDER BY amount_paise ";
        else if (q.sortBy == "id")     sort = " ORDER BY txn_id COLLATE NOCASE ";
        else                           sort = " ORDER BY created_at ";
        sort += q.descending ? "DESC" : "ASC";
        sort += ", seq DESC";   // tie-breaker keeps pagination stable

        Database::Statement countStmt = m_db->statement(
            "SELECT COUNT(*) FROM transactions" + where);
        Database::Statement pageStmt = m_db->statement(
            "SELECT seq, txn_id, type, amount_paise, enc_nonce, enc_tag, enc_data, "
            "created_at, is_sample, legacy_source FROM transactions"
            + where + sort + " LIMIT ?4 OFFSET ?5");

        countStmt.bind(1, q.typeFilter);
        countStmt.bind(2, q.fromDateIso);
        countStmt.bind(3, q.toDateIso);
        pageStmt.bind(1, q.typeFilter);
        pageStmt.bind(2, q.fromDateIso);
        pageStmt.bind(3, q.toDateIso);
        pageStmt.bind(4, result.pageSize);
        pageStmt.bind(5, (result.page - 1) * result.pageSize);

        if (countStmt.stepRow()) result.total = countStmt.columnInt(0);
        while (pageStmt.stepRow()) {
            ChainRecord rec;
            rec.seq = pageStmt.columnInt(0);
            rec.txnId = pageStmt.columnText(1);

            transactionTypeFromName(pageStmt.columnText(2), rec.type);
            rec.amount.paise = pageStmt.columnInt(3);
            rec.encNonce = pageStmt.columnBlob(4);
            rec.encTag = pageStmt.columnBlob(5);
            rec.encData = pageStmt.columnBlob(6);
            rec.createdAtIso = pageStmt.columnText(7);
            rec.isSample = pageStmt.columnInt(8) != 0;
            rec.legacySource = pageStmt.columnText(9);
            selected.push_back(makeView(rec));
        }
        result.rows = std::move(selected);
        return result;
    }

    // Search request: encrypted columns are not searchable, so matching is
    // done after decryption over the whole (type/date-filtered) set. This is
    // a documented trade-off; pagination still bounds the returned page.
    const std::string where =
        " WHERE (?1 = '' OR type = ?1)"
        " AND (?2 = '' OR created_at >= ?2 || 'T00:00:00Z')"
        " AND (?3 = '' OR created_at <= ?3 || 'T23:59:59Z')";
    Database::Statement scanStmt = m_db->statement(
        "SELECT seq, txn_id, type, amount_paise, enc_nonce, enc_tag, enc_data, "
        "created_at, is_sample, legacy_source FROM transactions"
        + where + " ORDER BY seq ASC");
    scanStmt.bind(1, q.typeFilter);
    scanStmt.bind(2, q.fromDateIso);
    scanStmt.bind(3, q.toDateIso);

    const std::string needle = trimCopy(q.contains);
    std::string needleLower;
    needleLower.reserve(needle.size());
    for (char ch : needle) needleLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));

    while (scanStmt.stepRow()) {
        ChainRecord rec;
        rec.seq = scanStmt.columnInt(0);
        rec.txnId = scanStmt.columnText(1);

        transactionTypeFromName(scanStmt.columnText(2), rec.type);
        rec.amount.paise = scanStmt.columnInt(3);
        rec.encNonce = scanStmt.columnBlob(4);
        rec.encTag = scanStmt.columnBlob(5);
        rec.encData = scanStmt.columnBlob(6);
        rec.createdAtIso = scanStmt.columnText(7);
        rec.isSample = scanStmt.columnInt(8) != 0;
        rec.legacySource = scanStmt.columnText(9);

        TransactionView v = makeView(rec);
        const bool idMatch = v.txnId.find(needle) != std::string::npos;
        std::string nameLower;
        nameLower.reserve(v.customerName.size());
        for (char ch : v.customerName) {
            nameLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
        if (idMatch || nameLower.find(needleLower) != std::string::npos) {
            selected.push_back(std::move(v));
        }
    }

    auto compare = [&q](const TransactionView& a, const TransactionView& b) {
        if (q.sortBy == "amount") {
            if (a.amountPaise != b.amountPaise) return a.amountPaise < b.amountPaise;
            return a.seq < b.seq;
        }
        if (q.sortBy == "id") {
            if (a.txnId != b.txnId) return a.txnId < b.txnId;
            return a.seq < b.seq;
        }
        if (a.createdAtIso != b.createdAtIso) return a.createdAtIso < b.createdAtIso;
        return a.seq < b.seq;
    };

    if (q.descending) {
        std::sort(selected.begin(), selected.end(), [&](const auto& a, const auto& b) {
            return compare(b, a);
        });
    } else {
        std::sort(selected.begin(), selected.end(), compare);
    }

    result.total = static_cast<std::int64_t>(selected.size());
    const std::int64_t offset = (result.page - 1) * result.pageSize;
    if (offset < result.total) {
        const auto from = selected.begin() + static_cast<std::vector<TransactionView>::difference_type>(offset);
        const auto length = std::min(result.pageSize, result.total - offset);
        const auto to = from + static_cast<std::vector<TransactionView>::difference_type>(length);
        result.rows.assign(std::make_move_iterator(from),
                           std::make_move_iterator(to));
    }
    return result;
}

std::optional<TransactionView> TransactionService::byId(const std::string& txnId) const {
    TransactionRepository txns(*m_db);
    const auto rec = txns.byTxnId(txnId);
    if (!rec) return std::nullopt;
    TransactionView v;
    v.seq = rec->seq;
    v.txnId = rec->txnId;
    v.type = transactionTypeName(rec->type);
    v.amountPaise = rec->amount.paise;
    v.createdAtIso = rec->createdAtIso;
    EncryptedFieldsEnvelope env{rec->encNonce, rec->encTag, rec->encData};
    try {
        decryptFields(env, *m_crypto, v.customerName, v.description);
    } catch (const std::exception&) {
        v.decryptionFailed = true;
        v.customerName = "[decryption failed]";
    }
    return v;
}

std::optional<TransactionView> TransactionService::bySeq(std::int64_t seq) const {
    TransactionRepository txns(*m_db);
    const auto rec = txns.bySeq(seq);
    if (!rec) return std::nullopt;
    TransactionView v;
    v.seq = rec->seq;
    v.txnId = rec->txnId;
    v.type = transactionTypeName(rec->type);
    v.amountPaise = rec->amount.paise;
    v.createdAtIso = rec->createdAtIso;
    EncryptedFieldsEnvelope env{rec->encNonce, rec->encTag, rec->encData};
    try {
        decryptFields(env, *m_crypto, v.customerName, v.description);
    } catch (const std::exception&) {
        v.decryptionFailed = true;
        v.customerName = "[decryption failed]";
    }
    return v;
}

TransactionService::Summary TransactionService::summary() const {
    Summary s;
    TransactionRepository txns(*m_db);
    s.totalRecords = txns.count();

    Database::Statement agg = m_db->statement(
        "SELECT "
        " COALESCE(SUM(CASE WHEN type='credit' THEN amount_paise ELSE 0 END),0),"
        " COALESCE(SUM(CASE WHEN type='debit'  THEN amount_paise ELSE 0 END),0),"
        " COALESCE(MAX(amount_paise),0)"
        " FROM transactions");
    if (agg.stepRow()) {
        s.totalCreditsPaise = agg.columnInt(0);
        s.totalDebitsPaise = agg.columnInt(1);
        s.netFlowPaise = s.totalCreditsPaise - s.totalDebitsPaise;
        s.largestPaise = agg.columnInt(2);
    }
    s.balancePaise = s.openingBalancePaise + s.netFlowPaise;
    s.verificationStatus = "never_verified";
    if (const auto rep = AuditRepository(*m_db).latestReport()) {
        s.verificationStatus = rep->status;
        s.validRecords = rep->validRecords;
        s.failedRecords = rep->failedRecords;
        s.malformedRecords = rep->malformedRecords;
    }
    // largest txn id
    Database::Statement lg = m_db->statement(
        "SELECT txn_id FROM transactions ORDER BY amount_paise DESC LIMIT 1");
    if (lg.stepRow()) s.largestTxnId = lg.columnText(0);
    return s;
}

} // namespace tetl
