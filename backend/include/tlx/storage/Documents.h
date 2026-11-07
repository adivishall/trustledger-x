#pragma once
// ===========================================================================
// TrustLedger X — storage/Documents.h
//
// DocumentRepository<T>: one generic repository for the supporting record
// types (incidents, verification runs, devices, conflicts, sync sessions,
// disputes, notifications) stored as JSON in tlx_documents.
//
// TEMPLATE SPECIALIZATION is the mechanism: the primary template
// DocumentTraits<T> is declared but never defined, so using
// DocumentRepository<Foo> without a DocumentTraits<Foo> specialization is a
// compile-time error. Each record type supplies a full specialization saying
// how to name, index and (de)serialize it. The repository code is written
// once; seven record types reuse it.
// ===========================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "repositories/Database.h"
#include "tlx/core/Paged.h"
#include "tlx/storage/Store.h"
#include "util/Json.h"

namespace tlx {

template <typename T>
struct DocumentTraits;   // primary template intentionally undefined

template <typename T>
class DocumentRepository {
    using Traits = DocumentTraits<T>;

public:
    explicit DocumentRepository(Store& store) : m_store(store) {}

    // Insert or replace (records like incidents change status over time).
    void put(const T& doc, std::int64_t nowMs) {
        auto st = m_store.db().statement(
            "INSERT INTO tlx_documents (kind, id, status, subject, created_at, updated_at, body) "
            "VALUES (?1,?2,?3,?4,?5,?6,?7) ON CONFLICT(kind, id) DO UPDATE SET status=excluded.status, "
            "subject=excluded.subject, updated_at=excluded.updated_at, body=excluded.body");
        st.bind(1, std::string(Traits::kind));
        st.bind(2, Traits::id(doc));
        st.bind(3, Traits::status(doc));
        st.bind(4, Traits::subject(doc));
        st.bind(5, Traits::createdAt(doc));
        st.bind(6, nowMs);
        st.bind(7, Traits::toJson(doc).serialize());
        st.step();
    }

    std::optional<T> get(const std::string& id) const {
        auto st = m_store.db().statement("SELECT body FROM tlx_documents WHERE kind = ?1 AND id = ?2");
        st.bind(1, std::string(Traits::kind));
        st.bind(2, id);
        if (!st.stepRow()) return std::nullopt;
        return Traits::fromJson(tetl::json::parse(st.columnText(0)));
    }

    PagedResult<T> list(PageRequest page, const std::string& status = "", const std::string& subject = "") const {
        page = page.normalized();
        const std::string where = " WHERE kind = ?1 AND (?2 = '' OR status = ?2) AND (?3 = '' OR subject = ?3)";
        auto c = m_store.db().statement("SELECT COUNT(*) FROM tlx_documents" + where);
        bindFilter(c, status, subject);
        c.stepRow();
        PagedResult<T> out;
        out.total = c.columnInt(0);
        out.page = page.page;
        out.pageSize = page.pageSize;
        auto st = m_store.db().statement("SELECT body FROM tlx_documents" + where +
                                         " ORDER BY created_at DESC, id DESC LIMIT ?4 OFFSET ?5");
        bindFilter(st, status, subject);
        st.bind(4, page.pageSize);
        st.bind(5, page.offset());
        while (st.stepRow()) out.items.push_back(Traits::fromJson(tetl::json::parse(st.columnText(0))));
        return out;
    }

    std::vector<T> all(const std::string& status = "", const std::string& subject = "") const {
        auto page = list(PageRequest{1, PageRequest::kMaxPageSize}, status, subject);
        std::vector<T> out = std::move(page.items);
        for (std::int64_t p = 2; p <= page.totalPages(); ++p) {
            auto more = list(PageRequest{p, PageRequest::kMaxPageSize}, status, subject);
            for (auto& item : more.items) out.push_back(std::move(item));
        }
        return out;
    }

    std::int64_t count(const std::string& status = "") const {
        auto st = m_store.db().statement(
            "SELECT COUNT(*) FROM tlx_documents WHERE kind = ?1 AND (?2 = '' OR status = ?2)");
        st.bind(1, std::string(Traits::kind));
        st.bind(2, status);
        st.stepRow();
        return st.columnInt(0);
    }

private:
    static void bindFilter(tetl::Database::Statement& st, const std::string& status, const std::string& subject) {
        st.bind(1, std::string(Traits::kind));
        st.bind(2, status);
        st.bind(3, subject);
    }

    Store& m_store;
};

// Small JSON helpers shared by the traits specializations.
namespace docjson {
inline std::string str(const tetl::json::Value& v, const char* key) { return v.getOptionalString(key); }
inline std::int64_t num(const tetl::json::Value& v, const char* key) {
    const auto* f = v.find(key);
    return f ? f->asInt(0) : 0;
}
inline bool flag(const tetl::json::Value& v, const char* key) {
    const auto* f = v.find(key);
    return f ? f->asBool(false) : false;
}
inline tetl::json::Value strings(const std::vector<std::string>& items) {
    auto arr = tetl::json::Value::array();
    for (const auto& s : items) arr.pushBack(tetl::json::Value(s));
    return arr;
}
inline std::vector<std::string> stringList(const tetl::json::Value& v, const char* key) {
    std::vector<std::string> out;
    const auto* f = v.find(key);
    if (!f || !f->isArray()) return out;
    for (std::size_t i = 0; i < f->size(); ++i) out.push_back(f->at(i).asString());
    return out;
}
} // namespace docjson

} // namespace tlx
