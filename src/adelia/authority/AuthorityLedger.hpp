#pragma once

#include "types.hpp"
#include "../core/result.hpp"

#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace adelia {

/// \brief Deterministic, process-local A5 baseline. It owns authority evidence and its
/// current projection, but no runtime transitions, providers, receipts, network,
/// or durable D1 storage.
class AuthorityLedger final {
public:
    /// \brief Create an empty ledger in a host-owned continuing identity namespace.
    explicit AuthorityLedger(AuthorityLedgerId id) : m_id(std::move(id)) {}

    AuthorityLedger(const AuthorityLedger&) = delete;
    AuthorityLedger& operator=(const AuthorityLedger&) = delete;
    AuthorityLedger(AuthorityLedger&&) = delete;
    AuthorityLedger& operator=(AuthorityLedger&&) = delete;

    const AuthorityLedgerId& id() const noexcept { return m_id; }

    /// \brief Append a new authority definition at nondecreasing evidence time.
    Result<void> register_authority(
        AuthorityDefinition definition,
        AuthorityTime recorded_at);

    /// \brief Check the expected epoch and append a new exclusive lease generation.
    /// \details Reject stale epochs, backdating and transfer of an unexpired lease
    /// without prior revocation.
    Result<AuthorityLease> grant_lease(
        AuthorityLeaseGrant grant,
        AuthorityTime recorded_at);

    /// \brief Revoke the current lease under expected-epoch comparison and advance its epoch.
    Result<AuthorityEpoch> revoke_lease(
        const AuthorityId& authority,
        AuthorityEpoch expected_epoch,
        AuthorityTime recorded_at);

    /// \brief Record a decision from the exact request, current head and reachability evidence.
    /// \details Evaluation never dispatches an external effect.
    Result<AuthorityDecision> evaluate(
        AuthorityPermissionRequest request,
        AuthorityEvaluationContext context);

    /// \brief Copy the current lease head if the authority has one; this is not fresh admission.
    std::optional<AuthorityLease> current_lease(
        const AuthorityId& authority) const;
    /// \brief Return the current local epoch, or zero for an unknown authority.
    AuthorityEpoch current_epoch(const AuthorityId& authority) const noexcept;
    /// \brief Borrow append-ordered evidence until mutation or destruction of this ledger.
    const std::vector<AuthorityEvidenceRecord>& evidence() const noexcept {
        return m_evidence;
    }

private:
    struct AuthorityState {
        AuthorityDefinition definition;
        AuthorityEpoch epoch{0};
        std::optional<AuthorityLease> lease;
    };

    bool recorded_time_is_monotonic(AuthorityTime value) const noexcept;

    std::map<AuthorityId, AuthorityState> m_authorities;
    std::vector<AuthorityEvidenceRecord> m_evidence;
    Sequence m_next_evidence_sequence{1};
    Sequence m_next_lease_sequence{1};
    Sequence m_next_decision_sequence{1};
    AuthorityLedgerId m_id;
};

}  // namespace adelia
