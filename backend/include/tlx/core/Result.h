#pragma once
// ===========================================================================
// TrustLedger X — core/Result.h
//
// Result<T, E>: a value-or-typed-error return type (syllabus: class
// templates, template specialization, std::variant, move semantics).
//
// Used where failure is an EXPECTED outcome that the caller must inspect,
// not an exceptional condition — e.g. verifying a single evidence section,
// parsing one row of an import file, or checking one approval signature.
// Exceptions remain for truly exceptional situations (I/O failure, bugs).
//
//   Result<Money, ParseError> r = Money::tryParse("12.50", Currency::INR);
//   if (r) use(r.value()); else report(r.error().message);
//
// Result<void, E> is a full specialization: there is no value to store, so
// the variant degenerates to std::optional<E>.
// ===========================================================================

#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace tlx {

// Tag wrapper so Result<std::string, std::string> stays unambiguous.
template <typename E>
struct Err {
    E error;
};

template <typename E>
Err<std::decay_t<E>> makeErr(E&& e) {
    return Err<std::decay_t<E>>{std::forward<E>(e)};
}

// A small default error type with a code + human message.
struct Error {
    std::string code;
    std::string message;
};

template <typename T, typename E = Error>
class [[nodiscard]] Result {
    static_assert(!std::is_reference_v<T>, "Result<T,E> cannot hold references");
    static_assert(!std::is_same_v<std::decay_t<T>, Err<E>>, "T must not be Err<E>");

public:
    using value_type = T;
    using error_type = E;

    // Implicit from a value or an Err<E>, so `return value;` and
    // `return makeErr(...)` both read naturally.
    Result(T value) : m_state(std::in_place_index<0>, std::move(value)) {}          // NOLINT
    Result(Err<E> err) : m_state(std::in_place_index<1>, std::move(err.error)) {}   // NOLINT

    bool ok() const noexcept { return m_state.index() == 0; }
    explicit operator bool() const noexcept { return ok(); }

    const T& value() const& {
        if (!ok()) throw std::logic_error("Result::value() called on an error result");
        return std::get<0>(m_state);
    }
    T&& value() && {
        if (!ok()) throw std::logic_error("Result::value() called on an error result");
        return std::get<0>(std::move(m_state));
    }
    const E& error() const& {
        if (ok()) throw std::logic_error("Result::error() called on a success result");
        return std::get<1>(m_state);
    }

    T valueOr(T fallback) const& { return ok() ? std::get<0>(m_state) : std::move(fallback); }

    // Function template members: transform the success value (map) or chain
    // another fallible step (andThen). The return type is deduced from F.
    template <typename F>
    auto map(F&& f) const -> Result<std::invoke_result_t<F, const T&>, E> {
        if (ok()) return std::forward<F>(f)(std::get<0>(m_state));
        return Err<E>{std::get<1>(m_state)};
    }

    template <typename F>
    auto andThen(F&& f) const -> std::invoke_result_t<F, const T&> {
        if (ok()) return std::forward<F>(f)(std::get<0>(m_state));
        return Err<E>{std::get<1>(m_state)};
    }

private:
    std::variant<T, E> m_state;
};

// ---------------------------------------------------------------------------
// Full specialization for operations that succeed without a value.
// ---------------------------------------------------------------------------
template <typename E>
class [[nodiscard]] Result<void, E> {
public:
    Result() = default;                                              // success
    Result(Err<E> err) : m_error(std::move(err.error)) {}            // NOLINT

    static Result success() { return Result(); }

    bool ok() const noexcept { return !m_error.has_value(); }
    explicit operator bool() const noexcept { return ok(); }
    const E& error() const {
        if (ok()) throw std::logic_error("Result<void>::error() called on success");
        return *m_error;
    }

private:
    std::optional<E> m_error;
};

} // namespace tlx
