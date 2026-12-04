#include "ProviderAttempt.hpp"

#include <algorithm>
#include <cassert>
#include <exception>

namespace adelia::integration {
namespace {

constexpr std::size_t max_callback_diagnostic_bytes = 256U;

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}

Failure budget(std::string message) {
    return {FailureCode::budget_exceeded, std::move(message), false};
}

Failure internal(std::string message) {
    return {FailureCode::internal_error, std::move(message), false};
}

Failure internal() noexcept {
    return {FailureCode::internal_error, {}, false};
}

std::string bounded_message(const std::string& message) {
    return message.substr(0U, std::min(message.size(), max_callback_diagnostic_bytes));
}

Failure bounded_callback_failure(const Failure& source) noexcept {
    try {
        return {source.code, bounded_message(source.message), source.retryable};
    } catch (...) {
        return {source.code, {}, source.retryable};
    }
}

Failure callback_exception_failure(const std::exception& error) noexcept {
    try {
        const char* message = error.what();
        if (message == nullptr)
            return {FailureCode::transition_rejected, {}, false};
        std::size_t length = 0U;
        while (length < max_callback_diagnostic_bytes && message[length] != '\0')
            ++length;
        return {FailureCode::transition_rejected, std::string(message, length), false};
    } catch (...) {
        return {FailureCode::transition_rejected, {}, false};
    }
}

void capture_delivery_failure(
    ProviderAttemptAcceptance& acceptance,
    const Result<ProviderAttemptDeliveryState>& delivery) noexcept {
    if (delivery)
        return;
    const Failure& source = delivery.error();
    const Failure bounded = bounded_callback_failure(source);
    try {
        acceptance.delivery_failure = bounded;
    } catch (...) {
        // The admission result must remain observable even when retaining the
        // bounded diagnostic itself cannot allocate. Preserve its stable fields
        // and intentionally drop only the optional message.
        try {
            acceptance.delivery_failure.emplace(
                Failure{source.code, {}, source.retryable});
        } catch (...) {
            acceptance.delivery_failure.reset();
        }
    }
}

bool bounded_nonempty(const std::string& value, std::size_t limit) noexcept {
    return !value.empty() && value.size() <= limit;
}

}  // namespace

Result<ProviderAttempt> ProviderAttempt::create(
    ProviderAttemptRequest request, ProviderReplayHook replay,
    ProviderAttemptLimits limits) {
    if (limits.max_identity_bytes == 0U || limits.max_payload_bytes == 0U)
        return Result<ProviderAttempt>::failure(
            invalid("provider attempt limits must be positive"));
    if (!bounded_nonempty(request.attempt_id, limits.max_identity_bytes) ||
        !bounded_nonempty(request.kind, limits.max_identity_bytes))
        return Result<ProviderAttempt>::failure(
            invalid("provider attempt identity is invalid"));
    if (request.payload.size() > limits.max_payload_bytes)
        return Result<ProviderAttempt>::failure(
            budget("provider attempt payload exceeds its bound"));
    if (request.deadline < 0 || request.generation == 0U)
        return Result<ProviderAttempt>::failure(
            invalid("provider attempt deadline or generation is invalid"));
    try {
        return Result<ProviderAttempt>::success(
            ProviderAttempt{std::move(request), std::move(replay), limits});
    } catch (const std::bad_alloc&) {
        return Result<ProviderAttempt>::failure(internal());
    }
}

ProviderAttempt::ProviderAttempt(ProviderAttempt&& other) noexcept
    : m_request(std::move(other.m_request)),
      m_replay(std::move(other.m_replay)),
      m_limits(other.m_limits),
      m_state(other.m_state),
      m_delivery_state(other.m_delivery_state),
      m_completion(std::move(other.m_completion)),
      m_last_observed_time(other.m_last_observed_time),
      m_has_observed_time(other.m_has_observed_time),
      m_delivery_in_progress(other.m_delivery_in_progress) {
    assert(!other.m_delivery_in_progress);
    if (other.m_delivery_in_progress)
        std::terminate();
    other.reset_moved_from();
}

ProviderAttempt& ProviderAttempt::operator=(ProviderAttempt&& other) noexcept {
    if (this == &other)
        return *this;
    assert(!m_delivery_in_progress && !other.m_delivery_in_progress);
    if (m_delivery_in_progress || other.m_delivery_in_progress)
        std::terminate();
    m_request = std::move(other.m_request);
    m_replay = std::move(other.m_replay);
    m_limits = other.m_limits;
    m_state = other.m_state;
    m_delivery_state = other.m_delivery_state;
    m_completion = std::move(other.m_completion);
    m_last_observed_time = other.m_last_observed_time;
    m_has_observed_time = other.m_has_observed_time;
    m_delivery_in_progress = other.m_delivery_in_progress;
    other.reset_moved_from();
    return *this;
}

void ProviderAttempt::reset_moved_from() noexcept {
    m_request = {};
    m_replay = {};
    m_limits = {};
    m_state = ProviderAttemptState::moved_from;
    m_delivery_state = ProviderAttemptDeliveryState::none;
    m_completion.reset();
    m_last_observed_time = 0;
    m_has_observed_time = false;
    m_delivery_in_progress = false;
}

bool ProviderAttempt::matches(
    const ProviderAttemptCompletion& completion) const noexcept {
    return completion.attempt_id == m_request.attempt_id &&
           completion.generation == m_request.generation;
}

Result<ProviderAttemptAcceptance> ProviderAttempt::terminal_disposition() const {
    switch (m_state) {
    case ProviderAttemptState::cancelled:
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::cancelled, m_delivery_state,
             std::nullopt});
    case ProviderAttemptState::expired:
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::expired, m_delivery_state,
             std::nullopt});
    case ProviderAttemptState::moved_from:
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::moved_from, m_delivery_state,
             std::nullopt});
    case ProviderAttemptState::completed:
    case ProviderAttemptState::failed:
    case ProviderAttemptState::unknown:
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::duplicate, m_delivery_state,
             std::nullopt});
    case ProviderAttemptState::pending:
        break;
    }
    return Result<ProviderAttemptAcceptance>::failure(
        internal("provider attempt has no terminal disposition"));
}

bool ProviderAttempt::observe_time(LogicalTime now) {
    if (now < 0 || (m_has_observed_time && now < m_last_observed_time)) {
        return false;
    }
    m_last_observed_time = now;
    m_has_observed_time = true;
    return true;
}

Result<ProviderAttemptAcceptance> ProviderAttempt::accept(
    const ProviderAttemptCompletion& completion, LogicalTime now) {
    if (now < 0)
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider observation time is invalid"));
    if (m_state == ProviderAttemptState::moved_from)
        return terminal_disposition();
    if (!bounded_nonempty(completion.attempt_id, m_limits.max_identity_bytes))
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider completion identity is invalid"));
    if (completion.payload.size() > m_limits.max_payload_bytes)
        return Result<ProviderAttemptAcceptance>::failure(
            budget("provider completion payload exceeds its bound"));
    switch (completion.outcome) {
    case ProviderAttemptOutcome::success:
    case ProviderAttemptOutcome::failure:
    case ProviderAttemptOutcome::unknown:
        break;
    default:
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider completion outcome is invalid"));
    }
    if (!observe_time(now))
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider observation time moved backwards"));
    if (!matches(completion))
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::wrong_binding,
             ProviderAttemptDeliveryState::none, std::nullopt});
    if (m_state != ProviderAttemptState::pending)
        return terminal_disposition();
    if (completion.ready_at < 0)
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider completion ready time is invalid"));
    if (now >= m_request.deadline) {
        m_state = ProviderAttemptState::expired;
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::late, m_delivery_state,
             std::nullopt});
    }
    if (now < completion.ready_at)
        return Result<ProviderAttemptAcceptance>::success(
            {ProviderAttemptDisposition::not_ready,
             ProviderAttemptDeliveryState::none, std::nullopt});

    try {
        m_completion.emplace(completion);
    } catch (const std::bad_alloc&) {
        return Result<ProviderAttemptAcceptance>::failure(internal());
    }

    switch (completion.outcome) {
    case ProviderAttemptOutcome::success:
        m_state = ProviderAttemptState::completed;
        break;
    case ProviderAttemptOutcome::failure:
        m_state = ProviderAttemptState::failed;
        break;
    case ProviderAttemptOutcome::unknown:
        m_state = ProviderAttemptState::unknown;
        break;
    default:
        // Validated above; keep the switch exhaustive for future enum values.
        return Result<ProviderAttemptAcceptance>::failure(
            invalid("provider completion outcome is invalid"));
    }

    m_delivery_state = m_replay
        ? ProviderAttemptDeliveryState::rejected
        : ProviderAttemptDeliveryState::delivered;
    ProviderAttemptAcceptance acceptance{
        ProviderAttemptDisposition::accepted, m_delivery_state, std::nullopt};
    if (m_replay) {
        const auto delivery = deliver();
        acceptance.delivery = m_delivery_state;
        capture_delivery_failure(acceptance, delivery);
        // Admission has already succeeded and the completion is retained.
        // A known delivery rejection or uncertain hook result is represented
        // by the structured success value so a caller cannot redispatch the
        // provider merely because local delivery failed.
    }
    return Result<ProviderAttemptAcceptance>::success(std::move(acceptance));
}

Result<ProviderAttemptDeliveryState> ProviderAttempt::deliver() {
    if (!m_completion)
        return Result<ProviderAttemptDeliveryState>::success(
            ProviderAttemptDeliveryState::none);
    if (m_delivery_state == ProviderAttemptDeliveryState::delivered ||
        m_delivery_state == ProviderAttemptDeliveryState::uncertain) {
        return Result<ProviderAttemptDeliveryState>::success(m_delivery_state);
    }
    if (!m_replay)
        return Result<ProviderAttemptDeliveryState>::success(
            ProviderAttemptDeliveryState::delivered);
    if (m_delivery_in_progress)
        return Result<ProviderAttemptDeliveryState>::failure(
            {FailureCode::transition_rejected,
             "provider delivery is already in progress", false});

    m_delivery_in_progress = true;
    struct DeliveryGuard {
        bool& active;
        ~DeliveryGuard() noexcept { active = false; }
    } guard{m_delivery_in_progress};
    try {
        auto replayed = m_replay(*m_completion);
        if (!replayed) {
            m_delivery_state = ProviderAttemptDeliveryState::rejected;
            return Result<ProviderAttemptDeliveryState>::failure(
                bounded_callback_failure(replayed.error()));
        }
        m_delivery_state = ProviderAttemptDeliveryState::delivered;
        return Result<ProviderAttemptDeliveryState>::success(
            ProviderAttemptDeliveryState::delivered);
    } catch (const std::bad_alloc&) {
        m_delivery_state = ProviderAttemptDeliveryState::uncertain;
        return Result<ProviderAttemptDeliveryState>::failure(internal());
    } catch (const std::exception& error) {
        m_delivery_state = ProviderAttemptDeliveryState::uncertain;
        return Result<ProviderAttemptDeliveryState>::failure(
            callback_exception_failure(error));
    } catch (...) {
        m_delivery_state = ProviderAttemptDeliveryState::uncertain;
        return Result<ProviderAttemptDeliveryState>::failure(
            {FailureCode::transition_rejected, {}, false});
    }
}

Result<void> ProviderAttempt::cancel(LogicalTime now) {
    try {
        if (m_state != ProviderAttemptState::pending)
            return Result<void>::failure(
                {FailureCode::transition_rejected,
                 "provider attempt is no longer pending", false});
        if (!observe_time(now))
            return Result<void>::failure(invalid("provider cancellation time is invalid"));
        if (now >= m_request.deadline) {
            m_state = ProviderAttemptState::expired;
            return Result<void>::success();
        }
        m_state = ProviderAttemptState::cancelled;
        return Result<void>::success();
    } catch (const std::bad_alloc&) {
        return Result<void>::failure(internal());
    }
}

Result<void> ProviderAttempt::expire(LogicalTime now) {
    try {
        if (m_state != ProviderAttemptState::pending)
            return Result<void>::failure(
                {FailureCode::transition_rejected,
                 "provider attempt is no longer pending", false});
        if (!observe_time(now))
            return Result<void>::failure(
                {FailureCode::invalid_argument,
                 "provider expiration time moved backwards", false});
        if (now < m_request.deadline)
            return Result<void>::failure(
                {FailureCode::invalid_argument,
                 "provider attempt deadline has not elapsed", false});
        m_state = ProviderAttemptState::expired;
        return Result<void>::success();
    } catch (const std::bad_alloc&) {
        return Result<void>::failure(internal());
    }
}

}  // namespace adelia::integration
