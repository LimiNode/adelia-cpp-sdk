#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace adelia {

/// \brief Stable operational-failure categories shared by local APIs.
enum class FailureCode {
    invalid_argument,
    duplicate_id,
    not_found,
    schema_mismatch,
    validation_failed,
    mailbox_full,
    budget_exceeded,
    sequence_exhausted,
    transition_rejected,
    backend_unavailable,
    internal_error
};

/// \brief Failure evidence returned to a caller, including retry disposition.
struct Failure {
    FailureCode code{FailureCode::internal_error};
    std::string message;
    bool retryable{false};
};

/// \cond
namespace result_detail {

// C++17 needs a base with deleted special members to expose accurate traits.
template <bool Copy, bool Move>
struct ResultAssignmentControl {};

template <>
struct ResultAssignmentControl<false, true> {
    ResultAssignmentControl() = default;
    ResultAssignmentControl(const ResultAssignmentControl&) = default;
    ResultAssignmentControl(ResultAssignmentControl&&) = default;
    ResultAssignmentControl& operator=(const ResultAssignmentControl&) = delete;
    ResultAssignmentControl& operator=(ResultAssignmentControl&&) = default;
};

template <>
struct ResultAssignmentControl<false, false> {
    ResultAssignmentControl() = default;
    ResultAssignmentControl(const ResultAssignmentControl&) = default;
    ResultAssignmentControl(ResultAssignmentControl&&) = default;
    ResultAssignmentControl& operator=(const ResultAssignmentControl&) = delete;
    ResultAssignmentControl& operator=(ResultAssignmentControl&&) = delete;
};

template <typename T>
struct ResultStorage {
    explicit ResultStorage(T&& initial) : value(std::move(initial)) {}
    explicit ResultStorage(Failure&& initial) : error(std::move(initial)) {}
    ResultStorage(const ResultStorage&) = default;
    ResultStorage(ResultStorage&&) = default;

    ResultStorage& operator=(const ResultStorage& other) {
        return assign(other);
    }

    ResultStorage& operator=(ResultStorage&& other) noexcept(
        std::is_nothrow_move_assignable_v<std::optional<T>> &&
        std::is_nothrow_move_assignable_v<std::optional<Failure>>) {
        return assign(std::move(other));
    }

    template <typename Other>
    ResultStorage& assign(Other&& other) {
        if (this == &other) return *this;
        // Prepare the incoming alternative before discarding the old one.
        if (other.value) {
            value = std::forward<Other>(other).value;
            error.reset();
        } else {
            error = std::forward<Other>(other).error;
            value.reset();
        }
        return *this;
    }

    std::optional<T> value;
    std::optional<Failure> error;
};

}  // namespace result_detail
/// \endcond

/// \brief A discriminated success value or operational failure.
/// \details `Result` is not a universal `noexcept` or allocation-exception
/// boundary. Each public operation that returns a result owns and
/// documents its exception policy. Accessors enforce the active variant:
/// calling `value()` or `take_value()` on a failure, or `error()` on a
/// success, throws `std::logic_error` for programmer misuse.
/// Assignment preserves an accessible active alternative if it throws;
/// same-alternative assignment retains the payload's own exception guarantee.
/// Self-assignment is a no-op. Copy/move availability follows `std::optional<T>`.
/// \see docs/RESULT_AND_EXCEPTION_POLICY.md
template <typename T>
class Result : private result_detail::ResultAssignmentControl<
                   std::is_copy_assignable_v<std::optional<T>>,
                   std::is_move_assignable_v<std::optional<T>>> {
public:
    /// \brief Construct a success owning the supplied value.
    static Result success(T value) {
        return Result(std::move(value));
    }

    /// \brief Construct a failure owning its diagnostic evidence.
    static Result failure(Failure error) {
        return Result(std::move(error));
    }

    /// \brief Whether the active variant contains a success value.
    bool has_value() const noexcept { return m_storage.value.has_value(); }
    explicit operator bool() const noexcept { return has_value(); }

    /// \brief Borrow the active success value; reassignment/destruction may invalidate it.
    /// \pre `has_value()` is true; otherwise throws `std::logic_error`.
    const T& value() const {
        if (!m_storage.value) {
            throw std::logic_error("Result has no value");
        }
        return *m_storage.value;
    }

    /// \brief Borrow the mutable success value; reassignment/destruction may invalidate it.
    /// \pre `has_value()` is true; otherwise throws `std::logic_error`.
    T& value() {
        if (!m_storage.value) {
            throw std::logic_error("Result has no value");
        }
        return *m_storage.value;
    }

    /// \brief Expose the success value for moving; the result stays engaged.
    /// \note The returned rvalue reference borrows storage; it does not own the value.
    /// \pre `has_value()` is true; otherwise throws `std::logic_error`.
    T&& take_value() {
        if (!m_storage.value) {
            throw std::logic_error("Result has no value");
        }
        return std::move(*m_storage.value);
    }

    /// \brief Borrow failure evidence; reassignment/destruction may invalidate it.
    /// \pre `has_value()` is false; otherwise throws `std::logic_error`.
    const Failure& error() const {
        if (!m_storage.error) {
            throw std::logic_error("Result has no error");
        }
        return *m_storage.error;
    }

private:
    explicit Result(T value) : m_storage(std::move(value)) {}
    explicit Result(Failure error) : m_storage(std::move(error)) {}

    result_detail::ResultStorage<T> m_storage;
};

/// \brief A success/failure result for operations without a value.
/// \details `error()` has the same programmer-misuse precondition as the value
/// result: it is valid only when `has_value()` is false and otherwise
/// throws `std::logic_error`. The class does not make allocation failures
/// from its callers disappear; those boundaries remain operation-specific.
/// Assignment retains a valid alternative on exception, without promising
/// preservation of the previous success flag or diagnostic fields.
template <>
class Result<void> {
public:
    /// \brief Construct a success without a payload.
    static Result success() { return Result(true, {}); }
    /// \brief Construct a failure owning its diagnostic evidence.
    static Result failure(Failure error) {
        return Result(false, std::move(error));
    }

    /// \brief Whether the operation succeeded.
    bool has_value() const noexcept { return m_success; }
    explicit operator bool() const noexcept { return m_success; }

    /// \brief Borrow failure evidence; reassignment/destruction may invalidate it.
    /// \pre `has_value()` is false; otherwise throws `std::logic_error`.
    const Failure& error() const {
        if (m_success) {
            throw std::logic_error("Result has no error");
        }
        return m_error;
    }

private:
    Result(bool success, Failure error)
        : m_success(success), m_error(std::move(error)) {}

    bool m_success{false};
    Failure m_error;
};

}  // namespace adelia
