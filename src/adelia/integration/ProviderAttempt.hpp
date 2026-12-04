#pragma once

#include "../core/result.hpp"
#include "../core/time.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace adelia::integration {

/// \brief A host-assigned identity for one provider-bound submission.
///
/// This is deliberately separate from workflow and A5b execution identities.
struct ProviderAttemptRequest {
    std::string attempt_id; ///< Stable identity for this physical submission.
    std::string kind; ///< Host/provider operation kind, not a capability grant.
    std::string payload; ///< Opaque bounded request bytes owned by the host.
    LogicalTime deadline{0}; ///< First logical time at which local admission closes.
    std::uint64_t generation{0}; ///< Binding/session fence for stale-result rejection.
};

/// \brief Terminal provider disposition carried by a completion observation.
enum class ProviderAttemptOutcome { success, failure, unknown };

/// \brief A provider completion observed by the host.
///
/// A completion is only an observation. It does not grant authority or prove
/// that an external effect completed.
struct ProviderAttemptCompletion {
    std::string attempt_id; ///< Request identity matched against the host attempt.
    std::uint64_t generation{0}; ///< Binding generation used for stale-result rejection.
    LogicalTime ready_at{0}; ///< Earliest logical time at which this result is valid.
    ProviderAttemptOutcome outcome{ProviderAttemptOutcome::unknown}; ///< Provider observation disposition.
    std::string payload; ///< Opaque bounded result bytes.
};

/// \brief Lifecycle state retained by a host-owned provider attempt.
enum class ProviderAttemptState {
    pending, completed, failed, unknown, cancelled, expired, moved_from
};

/// \brief Result of offering a completion to an attempt.
enum class ProviderAttemptDisposition {
    accepted,
    not_ready,
    wrong_binding,
    late,
    duplicate,
    cancelled,
    expired,
    moved_from
};

/// \brief State of delivery of an accepted provider completion.
///
/// A rejected delivery may be retried without redispatching the provider.
/// An uncertain delivery follows a throwing hook and is never retried
/// automatically because the hook may already have had an effect.
enum class ProviderAttemptDeliveryState { none, delivered, rejected, uncertain };

/// \brief The result of admitting one provider completion.
///
/// Admission and local delivery are separate transitions. `accepted` means
/// that the host retained the provider observation and moved the attempt to a
/// terminal provider state. `delivery` reports what happened when the
/// optional caller-owned replay hook was run. In particular,
/// `{accepted, rejected}` and `{accepted, uncertain}` are successful admission
/// results that require the host to inspect or continue local delivery; they
/// must not be interpreted as permission to redispatch the provider.
struct ProviderAttemptAcceptance {
    ProviderAttemptDisposition disposition{ProviderAttemptDisposition::moved_from}; ///< Provider admission disposition.
    ProviderAttemptDeliveryState delivery{ProviderAttemptDeliveryState::none}; ///< Local delivery outcome.
    std::optional<Failure> delivery_failure; ///< Bounded diagnostic from the initial local delivery attempt, when known.

    /// \brief Whether the provider completion was admitted and retained.
    bool admitted() const noexcept {
        return disposition == ProviderAttemptDisposition::accepted;
    }

    /// \brief Whether local delivery was confirmed by the replay hook.
    bool delivered() const noexcept {
        return delivery == ProviderAttemptDeliveryState::delivered;
    }
};

/// \brief Preserve source compatibility for disposition comparisons.
constexpr bool operator==(const ProviderAttemptAcceptance& result,
                           ProviderAttemptDisposition disposition) noexcept {
    return result.disposition == disposition;
}

constexpr bool operator==(ProviderAttemptDisposition disposition,
                           const ProviderAttemptAcceptance& result) noexcept {
    return result == disposition;
}

constexpr bool operator!=(const ProviderAttemptAcceptance& result,
                           ProviderAttemptDisposition disposition) noexcept {
    return !(result == disposition);
}

constexpr bool operator!=(ProviderAttemptDisposition disposition,
                           const ProviderAttemptAcceptance& result) noexcept {
    return !(result == disposition);
}

/// \brief Bounds applied before retaining a provider request or completion.
struct ProviderAttemptLimits {
    std::size_t max_identity_bytes{4096U}; ///< Inclusive bound for request/completion identities.
    std::size_t max_payload_bytes{1024U * 1024U}; ///< Inclusive bound for request/completion payloads.
};

/// \brief Synchronous host callback used to deliver an accepted completion.
///
/// It may record the result as runtime ingress; this class does not own a
/// scheduler, provider, transport or retry policy. A known rejection can be
/// retried with `deliver()` without redispatching the external provider. A
/// successful return means that delivery was confirmed by the hook. A failure
/// means that the hook definitely did not deliver the completion. If the hook
/// throws, delivery is uncertain and the attempt will not invoke it again
/// automatically. A hook must not return an ordinary failure after it has
/// already submitted the completion to an external system.
using ProviderReplayHook =
    std::function<Result<void>(const ProviderAttemptCompletion&)>;

/// \brief Move-only bounded lifecycle adapter for one provider submission.
///
/// The adapter validates identity, generation and deadline, rejects late or
/// duplicate completions, and optionally forwards one accepted observation to
/// a caller-owned delivery hook. It never dispatches provider work itself. A
/// completion remains retained after admission for the lifetime of this object,
/// including after confirmed delivery, rejection or uncertainty. Calls are
/// serialized by the owning host; this type does not provide synchronization.
/// The callback runs synchronously while the attempt is in a delivery section.
/// Re-entering `deliver()` is rejected and moves during delivery terminate.
/// Replacing or destroying this object from the callback is unsupported; the
/// caller must preserve its lifetime until delivery returns.
class ProviderAttempt final {
public:
    ProviderAttempt(const ProviderAttempt&) = delete;
    ProviderAttempt& operator=(const ProviderAttempt&) = delete;
    /// \brief Transfer the sole owner of an attempt and leave the source moved-from.
    /// \details The destination retains any accepted completion; the source can only
    /// report the moved-from state and cannot accept or deliver provider results.
    ProviderAttempt(ProviderAttempt&& other) noexcept;
    /// \brief Replace this owner with another attempt, releasing the prior state.
    /// \details Self-move is harmless. The source becomes moved-from and the
    /// destination receives its retained completion and delivery state.
    ProviderAttempt& operator=(ProviderAttempt&& other) noexcept;

    /// \brief Create a pending attempt after validating its bounded request.
    static Result<ProviderAttempt> create(
        ProviderAttemptRequest request,
        ProviderReplayHook replay = {},
        ProviderAttemptLimits limits = {});

    /// \brief Offer one provider observation at the host's current logical time.
    /// \details A successful result reports admission and local delivery
    /// separately. If delivery is rejected or uncertain, the completion is
    /// still retained and the provider must not be redispatched.
    /// An empty/oversized identity returns invalid_argument; an oversized payload
    /// returns budget_exceeded. Both are rejected before admission or time observation.
    Result<ProviderAttemptAcceptance> accept(
        const ProviderAttemptCompletion& completion,
        LogicalTime now);

    /// \brief Deliver a retained completion without redispatching the provider.
    ///
    /// A hook rejection is returned as a failure and leaves the completion
    /// retained for a later call. A hook exception returns a failure and marks
    /// delivery uncertain; a later call will not invoke the hook again.
    Result<ProviderAttemptDeliveryState> deliver();

    /// \brief Cancel locally; this does not claim that provider work stopped.
    Result<void> cancel(LogicalTime now);

    /// \brief Mark a pending attempt expired once its deadline has passed.
    Result<void> expire(LogicalTime now);

    /// \brief Borrow the host-owned request identity and bounded request bytes.
    /// \details The reference remains valid until this object is moved from or destroyed.
    const ProviderAttemptRequest& request() const noexcept { return m_request; }
    /// \brief Observe provider lifecycle state without changing it.
    ProviderAttemptState state() const noexcept { return m_state; }
    /// \brief Observe whether the retained completion has been delivered, rejected or made uncertain.
    /// \details This is local delivery state; it does not assert that an external provider effect occurred.
    ProviderAttemptDeliveryState delivery_state() const noexcept {
        return m_delivery_state;
    }
    /// \brief Borrow the completion retained after provider admission.
    /// \return A pointer valid until the next mutating operation or object destruction, or null when none is retained.
    const ProviderAttemptCompletion* retained_completion() const noexcept {
        return m_completion ? &*m_completion : nullptr;
    }
    /// \brief Return whether a completion can still be accepted.
    bool pending() const noexcept { return m_state == ProviderAttemptState::pending; }

private:
    ProviderAttempt(ProviderAttemptRequest request, ProviderReplayHook replay,
                    ProviderAttemptLimits limits)
        : m_request(std::move(request)), m_replay(std::move(replay)),
          m_limits(limits) {}

    bool matches(const ProviderAttemptCompletion& completion) const noexcept;
    Result<ProviderAttemptAcceptance> terminal_disposition() const;
    bool observe_time(LogicalTime now);
    void reset_moved_from() noexcept;

    ProviderAttemptRequest m_request;
    ProviderReplayHook m_replay;
    ProviderAttemptLimits m_limits;
    ProviderAttemptState m_state{ProviderAttemptState::pending};
    ProviderAttemptDeliveryState m_delivery_state{
        ProviderAttemptDeliveryState::none};
    std::optional<ProviderAttemptCompletion> m_completion;
    LogicalTime m_last_observed_time{0};
    bool m_has_observed_time{false};
    bool m_delivery_in_progress{false};
};

}  // namespace adelia::integration
