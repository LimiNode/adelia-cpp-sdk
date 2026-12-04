#include "AuthorityLedger.hpp"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <utility>

namespace adelia {
namespace {

template <typename Id>
Id sequenced_id(std::string_view prefix, Sequence sequence) {
    char digits[std::numeric_limits<Sequence>::digits10 + 2]{};
    const auto [end, error] =
        std::to_chars(std::begin(digits), std::end(digits), sequence);
    if (error != std::errc{}) {
        return Id{};
    }
    std::string value{prefix};
    value.append(digits, end);
    return Id{std::move(value)};
}

bool sequence_available(Sequence next) noexcept {
    return next != 0 && next != std::numeric_limits<Sequence>::max();
}

Failure exhausted(std::string what) {
    return {FailureCode::sequence_exhausted, std::move(what), false};
}

}  // namespace

bool AuthorityLedger::recorded_time_is_monotonic(
    AuthorityTime value) const noexcept {
    return m_evidence.empty() || value >= m_evidence.back().recorded_at;
}

Result<void> AuthorityLedger::register_authority(
    AuthorityDefinition definition,
    AuthorityTime recorded_at) try {
    if (m_id.empty() || !definition.valid()) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "authority definition is incomplete", false});
    }
    if (!recorded_time_is_monotonic(recorded_at)) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "authority evidence time cannot move backward", false});
    }
    if (m_authorities.find(definition.id) != m_authorities.end()) {
        return Result<void>::failure(
            {FailureCode::duplicate_id,
             "authority id is already registered", false});
    }
    if (!sequence_available(m_next_evidence_sequence)) {
        return Result<void>::failure(
            exhausted("authority evidence sequence is exhausted"));
    }

    auto authorities = m_authorities;
    auto evidence = m_evidence;
    const auto authority = definition.id;
    authorities.emplace(authority, AuthorityState{std::move(definition), 0,
                                                   std::nullopt});
    evidence.push_back({m_next_evidence_sequence, m_id,
                        AuthorityEvidenceKind::authority_registered,
                        recorded_at, authority, 0, std::nullopt,
                        std::nullopt});

    m_authorities.swap(authorities);
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    return Result<void>::failure(
        {FailureCode::internal_error,
         "authority registration allocation failed", false});
}

Result<AuthorityLease> AuthorityLedger::grant_lease(
    AuthorityLeaseGrant grant,
    AuthorityTime recorded_at) try {
    if (m_id.empty() || !grant.valid() || recorded_at > grant.valid_from) {
        return Result<AuthorityLease>::failure(
            {FailureCode::invalid_argument,
             "authority lease grant is incomplete, backdated, or empty",
             false});
    }
    if (!recorded_time_is_monotonic(recorded_at)) {
        return Result<AuthorityLease>::failure(
            {FailureCode::invalid_argument,
             "authority evidence time cannot move backward", false});
    }
    const auto found = m_authorities.find(grant.authority);
    if (found == m_authorities.end()) {
        return Result<AuthorityLease>::failure(
            {FailureCode::not_found, "authority is not registered", false});
    }
    const auto& current = found->second;
    if (grant.expected_epoch != current.epoch) {
        return Result<AuthorityLease>::failure(
            {FailureCode::validation_failed,
             "authority lease expected epoch is stale", false});
    }
    if (current.epoch == std::numeric_limits<AuthorityEpoch>::max()) {
        return Result<AuthorityLease>::failure(
            exhausted("authority epoch is exhausted"));
    }
    if (current.lease && current.lease->holder != grant.holder &&
        recorded_at < current.lease->expires_at) {
        return Result<AuthorityLease>::failure(
            {FailureCode::validation_failed,
             "an unexpired exclusive lease requires revocation before transfer",
             false});
    }
    if (!sequence_available(m_next_evidence_sequence) ||
        !sequence_available(m_next_lease_sequence)) {
        return Result<AuthorityLease>::failure(
            exhausted("authority lease or evidence sequence is exhausted"));
    }

    const auto next_epoch = current.epoch + 1;
    AuthorityLease lease{
        sequenced_id<AuthorityLeaseId>("authority-lease-",
                                       m_next_lease_sequence),
        m_id,
        grant.authority,
        std::move(grant.holder),
        std::move(grant.holder_fault_domain),
        std::move(grant.scope),
        next_epoch,
        grant.valid_from,
        grant.expires_at,
        m_next_evidence_sequence,
        recorded_at};
    if (!lease.valid()) {
        return Result<AuthorityLease>::failure(
            {FailureCode::internal_error,
             "authority lease construction failed", false});
    }

    auto authorities = m_authorities;
    auto evidence = m_evidence;
    auto& next = authorities.at(grant.authority);
    next.epoch = next_epoch;
    next.lease = lease;
    evidence.push_back({m_next_evidence_sequence, m_id,
                        AuthorityEvidenceKind::lease_granted,
                        recorded_at, grant.authority, next_epoch, lease,
                        std::nullopt});

    m_authorities.swap(authorities);
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    ++m_next_lease_sequence;
    return Result<AuthorityLease>::success(std::move(lease));
} catch (const std::bad_alloc&) {
    return Result<AuthorityLease>::failure(
        {FailureCode::internal_error,
         "authority lease allocation failed", false});
}

Result<AuthorityEpoch> AuthorityLedger::revoke_lease(
    const AuthorityId& authority,
    AuthorityEpoch expected_epoch,
    AuthorityTime recorded_at) try {
    if (m_id.empty() || authority.empty() || expected_epoch == 0) {
        return Result<AuthorityEpoch>::failure(
            {FailureCode::invalid_argument,
             "authority revocation identity or epoch is empty", false});
    }
    if (!recorded_time_is_monotonic(recorded_at)) {
        return Result<AuthorityEpoch>::failure(
            {FailureCode::invalid_argument,
             "authority evidence time cannot move backward", false});
    }
    const auto found = m_authorities.find(authority);
    if (found == m_authorities.end()) {
        return Result<AuthorityEpoch>::failure(
            {FailureCode::not_found, "authority is not registered", false});
    }
    if (found->second.epoch != expected_epoch) {
        return Result<AuthorityEpoch>::failure(
            {FailureCode::validation_failed,
             "authority revocation expected epoch is stale", false});
    }
    if (!found->second.lease) {
        return Result<AuthorityEpoch>::failure(
            {FailureCode::validation_failed,
             "authority has no current lease to revoke", false});
    }
    if (found->second.epoch == std::numeric_limits<AuthorityEpoch>::max() ||
        !sequence_available(m_next_evidence_sequence)) {
        return Result<AuthorityEpoch>::failure(
            exhausted("authority epoch or evidence sequence is exhausted"));
    }

    const auto next_epoch = found->second.epoch + 1;
    const auto revoked = found->second.lease;
    auto authorities = m_authorities;
    auto evidence = m_evidence;
    auto& next = authorities.at(authority);
    next.epoch = next_epoch;
    next.lease.reset();
    evidence.push_back({m_next_evidence_sequence, m_id,
                        AuthorityEvidenceKind::lease_revoked,
                        recorded_at, authority, next_epoch, revoked,
                        std::nullopt});

    m_authorities.swap(authorities);
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    return Result<AuthorityEpoch>::success(next_epoch);
} catch (const std::bad_alloc&) {
    return Result<AuthorityEpoch>::failure(
        {FailureCode::internal_error,
         "authority revocation allocation failed", false});
}

Result<AuthorityDecision> AuthorityLedger::evaluate(
    AuthorityPermissionRequest request,
    AuthorityEvaluationContext context) try {
    if (m_id.empty() || !request.valid()) {
        return Result<AuthorityDecision>::failure(
            {FailureCode::invalid_argument,
             "authority permission request is incomplete", false});
    }
    if (!recorded_time_is_monotonic(context.checked_at)) {
        return Result<AuthorityDecision>::failure(
            {FailureCode::invalid_argument,
             "authority evaluation time cannot move backward", false});
    }
    std::sort(context.reachable_authority_domains.begin(),
              context.reachable_authority_domains.end());
    if (std::any_of(context.reachable_authority_domains.begin(),
                    context.reachable_authority_domains.end(),
                    [](const FaultDomainId& domain) { return domain.empty(); })) {
        return Result<AuthorityDecision>::failure(
            {FailureCode::invalid_argument,
             "authority reachability evidence contains an empty fault domain",
             false});
    }
    context.reachable_authority_domains.erase(
        std::unique(context.reachable_authority_domains.begin(),
                    context.reachable_authority_domains.end()),
        context.reachable_authority_domains.end());
    if (!context.valid() ||
        !std::binary_search(context.reachable_authority_domains.begin(),
                            context.reachable_authority_domains.end(),
                            context.requester_fault_domain)) {
        return Result<AuthorityDecision>::failure(
            {FailureCode::invalid_argument,
             "authority reachability context lacks identity, frontier, or "
             "requester self-reachability",
             false});
    }
    if (!sequence_available(m_next_evidence_sequence) ||
        !sequence_available(m_next_decision_sequence)) {
        return Result<AuthorityDecision>::failure(
            exhausted("authority decision or evidence sequence is exhausted"));
    }

    AuthorityDecision decision;
    decision.id = sequenced_id<AuthorityDecisionId>(
        "authority-decision-", m_next_decision_sequence);
    decision.ledger = m_id;
    decision.evidence_sequence = m_next_evidence_sequence;
    decision.request = std::move(request);
    decision.evaluation_context = context;

    const auto found = m_authorities.find(decision.request.authority);
    if (decision.request.authority_ledger != m_id) {
        decision.reason = AuthorityRejectionReason::authority_ledger_mismatch;
    } else if (found == m_authorities.end()) {
        decision.reason = AuthorityRejectionReason::unknown_authority;
    } else {
        const auto& state = found->second;
        decision.current_epoch = state.epoch;
        decision.authority_home_fault_domain =
            state.definition.home_fault_domain;
        const auto reachable = std::binary_search(
            context.reachable_authority_domains.begin(),
            context.reachable_authority_domains.end(),
            state.definition.home_fault_domain);
        if (context.requester_fault_domain !=
            decision.request.holder_fault_domain) {
            decision.reason =
                AuthorityRejectionReason::requester_fault_domain_mismatch;
        } else if (!reachable) {
            decision.reason =
                AuthorityRejectionReason::authority_domain_unreachable;
        } else if (decision.request.operation != state.definition.operation) {
            decision.reason = AuthorityRejectionReason::operation_mismatch;
        } else if (decision.request.epoch < state.epoch) {
            decision.reason = AuthorityRejectionReason::stale_epoch;
        } else if (decision.request.epoch != state.epoch) {
            decision.reason = AuthorityRejectionReason::epoch_mismatch;
        } else if (!state.lease) {
            decision.reason = AuthorityRejectionReason::no_active_lease;
        } else {
            decision.evaluated_lease = state.lease;
            const auto& lease = *state.lease;
            if (decision.request.lease != lease.id) {
                decision.reason = AuthorityRejectionReason::lease_mismatch;
            } else if (decision.request.holder != lease.holder) {
                decision.reason = AuthorityRejectionReason::holder_mismatch;
            } else if (decision.request.holder_fault_domain !=
                       lease.holder_fault_domain) {
                decision.reason =
                    AuthorityRejectionReason::fault_domain_mismatch;
            } else if (decision.request.scope != lease.scope) {
                decision.reason = AuthorityRejectionReason::scope_mismatch;
            } else if (context.checked_at < lease.valid_from) {
                decision.reason = AuthorityRejectionReason::not_yet_valid;
            } else if (context.checked_at >= lease.expires_at) {
                decision.reason = AuthorityRejectionReason::expired;
            } else {
                decision.outcome = AuthorityDecisionOutcome::admitted;
                decision.reason = AuthorityRejectionReason::none;
            }
        }
    }
    if (!decision.valid()) {
        return Result<AuthorityDecision>::failure(
            {FailureCode::internal_error,
             "authority decision construction failed", false});
    }

    auto evidence = m_evidence;
    evidence.push_back({m_next_evidence_sequence, m_id,
                        AuthorityEvidenceKind::decision_recorded,
                        context.checked_at, decision.request.authority,
                        decision.current_epoch, std::nullopt, decision});
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    ++m_next_decision_sequence;
    return Result<AuthorityDecision>::success(std::move(decision));
} catch (const std::bad_alloc&) {
    return Result<AuthorityDecision>::failure(
        {FailureCode::internal_error,
         "authority evaluation allocation failed", false});
}

std::optional<AuthorityLease> AuthorityLedger::current_lease(
    const AuthorityId& authority) const {
    const auto found = m_authorities.find(authority);
    return found == m_authorities.end() ? std::nullopt : found->second.lease;
}

AuthorityEpoch AuthorityLedger::current_epoch(
    const AuthorityId& authority) const noexcept {
    const auto found = m_authorities.find(authority);
    return found == m_authorities.end() ? 0 : found->second.epoch;
}

}  // namespace adelia
