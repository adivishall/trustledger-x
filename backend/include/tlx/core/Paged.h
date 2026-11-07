#pragma once
// ===========================================================================
// TrustLedger X — core/Paged.h
//
// PagedResult<T> + PageRequest: one pagination abstraction reused by every
// list endpoint (transactions, accounts, incidents, approvals, devices…).
//
// Templates demonstrated:
//   * class template PagedResult<T>
//   * function template paginate(container, request) constrained with
//     SFINAE/static_assert so it only accepts random-access containers
//     (a std::list would silently be O(n) per page — rejected at compile
//     time instead).
//   * PagedResult<T>::map(F) — function template member producing
//     PagedResult<U>, used to convert domain objects to JSON.
// ===========================================================================

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace tlx {

struct PageRequest {
    std::int64_t page{1};
    std::int64_t pageSize{20};

    static constexpr std::int64_t kMaxPageSize = 200;

    // Clamps instead of throwing: pagination parameters are UX, not security.
    PageRequest normalized() const noexcept {
        PageRequest r = *this;
        if (r.page < 1) r.page = 1;
        if (r.pageSize < 1) r.pageSize = 20;
        if (r.pageSize > kMaxPageSize) r.pageSize = kMaxPageSize;
        if (r.page > 1'000'000) r.page = 1'000'000;
        return r;
    }
    std::int64_t offset() const noexcept { return (page - 1) * pageSize; }
};

template <typename T>
struct PagedResult {
    std::vector<T> items;
    std::int64_t total{0};
    std::int64_t page{1};
    std::int64_t pageSize{20};

    std::int64_t totalPages() const noexcept {
        return pageSize <= 0 ? 0 : (total + pageSize - 1) / pageSize;
    }
    bool hasNext() const noexcept { return page < totalPages(); }

    template <typename F>
    auto map(F&& f) const -> PagedResult<std::invoke_result_t<F, const T&>> {
        PagedResult<std::invoke_result_t<F, const T&>> out;
        out.items.reserve(items.size());
        std::transform(items.begin(), items.end(), std::back_inserter(out.items),
                       std::forward<F>(f));
        out.total = total;
        out.page = page;
        out.pageSize = pageSize;
        return out;
    }
};

// Type trait used as a compile-time constraint (C++17 has no concepts).
template <typename C, typename = void>
struct is_random_access_container : std::false_type {};

template <typename C>
struct is_random_access_container<
    C, std::void_t<decltype(std::declval<C&>().begin()), typename C::value_type>>
    : std::is_base_of<std::random_access_iterator_tag,
                      typename std::iterator_traits<decltype(std::declval<C&>().begin())>::iterator_category> {};

// In-memory pagination of an already filtered/sorted container.
template <typename Container>
PagedResult<typename Container::value_type> paginate(const Container& all, PageRequest req) {
    static_assert(is_random_access_container<Container>::value,
                  "paginate() requires a random-access container (vector/deque/array)");
    req = req.normalized();
    PagedResult<typename Container::value_type> out;
    out.total = static_cast<std::int64_t>(all.size());
    out.page = req.page;
    out.pageSize = req.pageSize;
    const std::int64_t off = req.offset();
    if (off < out.total) {
        const auto first = all.begin() + off;
        const auto last = all.begin() + std::min<std::int64_t>(out.total, off + req.pageSize);
        out.items.assign(first, last);
    }
    return out;
}

} // namespace tlx
