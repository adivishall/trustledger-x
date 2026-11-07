#pragma once
// ===========================================================================
// TrustLedger X — core/Errors.h
//
// Typed exception hierarchy (syllabus: exception handling, inheritance,
// runtime polymorphism).
//
//                    std::runtime_error
//                           |
//                     TlxException  (abstract: code(), httpStatus())
//    ┌──────────┬───────────┼─────────────┬──────────────┬─────────────┐
// Validation  Auth*      Integrity    Storage      Transaction   NotFound ...
//    |                      |                         |
// CurrencyMismatch    Cryptographic          InsufficientFunds
//                                            StateTransition
//
// Why a hierarchy instead of error strings?
//  * The HTTP layer catches `const TlxException&` ONCE and asks the object
//    for its status code via a virtual call — no if/else ladder on messages.
//  * Callers can catch exactly the failure they can handle
//    (e.g. the engine catches InsufficientFundsException to mark a
//    transaction Failed, but lets StorageException propagate).
// ===========================================================================

#include <stdexcept>
#include <string>

namespace tlx {

class TlxException : public std::runtime_error {
public:
    explicit TlxException(const std::string& message) : std::runtime_error(message) {}
    ~TlxException() override = default;

    // Stable machine-readable code returned to API clients.
    virtual const char* code() const noexcept = 0;
    // HTTP status the API layer should use.
    virtual int httpStatus() const noexcept = 0;
};

// Helper macro-free CRTP-like template: every concrete exception just names
// its code and status. Demonstrates a class template with non-type template
// parameters (an int) used for a real purpose.
template <int Status>
class TlxError : public TlxException {
public:
    using TlxException::TlxException;
    int httpStatus() const noexcept override { return Status; }
};

class ValidationException : public TlxError<400> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "validation_failed"; }
};

class CurrencyMismatchException final : public ValidationException {
public:
    using ValidationException::ValidationException;
    const char* code() const noexcept override { return "currency_mismatch"; }
};

class AuthenticationException final : public TlxError<401> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "authentication_required"; }
};

class AuthorizationException final : public TlxError<403> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "forbidden"; }
};

class NotFoundException final : public TlxError<404> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "not_found"; }
};

class ConflictException : public TlxError<409> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "conflict"; }
};

class TransactionException : public TlxError<422> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "transaction_rejected"; }
};

class InsufficientFundsException final : public TransactionException {
public:
    using TransactionException::TransactionException;
    const char* code() const noexcept override { return "insufficient_funds"; }
};

class LimitExceededException final : public TransactionException {
public:
    using TransactionException::TransactionException;
    const char* code() const noexcept override { return "limit_exceeded"; }
};

class StateTransitionException final : public ConflictException {
public:
    using ConflictException::ConflictException;
    const char* code() const noexcept override { return "invalid_state_transition"; }
};

class IntegrityException : public TlxError<409> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "integrity_violation"; }
};

class CryptographicException final : public TlxError<500> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "cryptographic_failure"; }
};

class StorageException final : public TlxError<500> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "storage_failure"; }
};

class ReconciliationException final : public TlxError<409> {
public:
    using TlxError::TlxError;
    const char* code() const noexcept override { return "reconciliation_failed"; }
};

} // namespace tlx
