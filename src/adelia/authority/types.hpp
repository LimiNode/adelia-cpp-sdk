#pragma once

#include "time.hpp"
#include "../core/ids.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace adelia {

/// \brief Versioned interpretation of authority-validity timestamps.
struct AuthorityClockProfileRef {
    std::string id{"adelia-authority-clock-local"};
    Revision revision{1};

    bool valid() const noexcept { return !id.empty() && revision != 0; }
};

/// \brief Owner-specific provenance for the component that produced authority
/// evidence. This identifies the profile/incarnation used to interpret the
/// record; it does not authenticate the producer or grant authority.
struct AuthorityEvidenceSourceProfileRef {
    std::string id{"adelia-authority-evidence-local"};
    Revision revision{1};
    std::string incarnation{"process-local"};

    bool valid() const noexcept {
        return !id.empty() && revision != 0 && !incarnation.empty();
    }
};

/// \brief Provider incarnation and namespaces qualifying reachability evidence.
struct ReachabilityProviderProfileRef {
    std::string id{"adelia-partition-simulator-local"};
    Revision revision{1};
    std::string incarnation{"process-local"};
    std::string topology_namespace{"adelia-authority-topology-v1"};
    std::string evidence_frontier_namespace{
        "adelia-partition-evidence-frontier-v1"};

    bool valid() const noexcept {
        return !id.empty() && revision != 0 && !incarnation.empty() &&
               !topology_namespace.empty() &&
               !evidence_frontier_namespace.empty();
    }
};

/// \brief One exclusive authority namespace. It is intentionally independent from
/// character, perspective, agent, runtime, and node identities.
struct AuthorityDefinition {
    AuthorityId id;
    AuthorityOperationId operation;
    FaultDomainId home_fault_domain;

    bool valid() const noexcept {
        return !id.empty() && !operation.empty() &&
               !home_fault_domain.empty();
    }
};

/// \brief Expected-epoch request for one exclusive time-bounded authority lease.
struct AuthorityLeaseGrant {
    AuthorityId authority;
    AuthorityHolderId holder;
    FaultDomainId holder_fault_domain;
    AuthorityScopeId scope;
    AuthorityEpoch expected_epoch{0};
    AuthorityTime valid_from;
    AuthorityTime expires_at;

    bool valid() const noexcept {
        return !authority.empty() && !holder.empty() &&
               !holder_fault_domain.empty() && !scope.empty() &&
               valid_from < expires_at;
    }
};

/// \brief Committed lease evidence, scoped to one ledger, holder and epoch.
struct AuthorityLease {
    AuthorityLeaseId id;
    AuthorityLedgerId ledger;
    AuthorityId authority;
    AuthorityHolderId holder;
    FaultDomainId holder_fault_domain;
    AuthorityScopeId scope;
    AuthorityEpoch epoch{0};
    AuthorityTime valid_from;
    AuthorityTime expires_at;
    Sequence committed_evidence_sequence{0};
    AuthorityTime committed_at;

    bool valid() const noexcept {
        return !id.empty() && !ledger.empty() && !authority.empty() &&
               !holder.empty() &&
               !holder_fault_domain.empty() && !scope.empty() && epoch != 0 &&
               valid_from < expires_at && committed_evidence_sequence != 0 &&
               committed_at <= valid_from;
    }

    friend bool operator==(const AuthorityLease& lhs,
                           const AuthorityLease& rhs) noexcept {
        return lhs.id == rhs.id && lhs.ledger == rhs.ledger &&
               lhs.authority == rhs.authority &&
               lhs.holder == rhs.holder &&
               lhs.holder_fault_domain == rhs.holder_fault_domain &&
               lhs.scope == rhs.scope && lhs.epoch == rhs.epoch &&
               lhs.valid_from == rhs.valid_from &&
               lhs.expires_at == rhs.expires_at &&
               lhs.committed_evidence_sequence ==
                   rhs.committed_evidence_sequence &&
               lhs.committed_at == rhs.committed_at;
    }
};

/// \brief Exact authority, operation, lease and scope proposed for evaluation.
struct AuthorityPermissionRequest {
    AuthorityRequestId id;
    Revision revision{0};
    AuthorityLedgerId authority_ledger;
    AuthorityId authority;
    AuthorityOperationId operation;
    AuthorityHolderId holder;
    FaultDomainId holder_fault_domain;
    AuthorityLeaseId lease;
    AuthorityEpoch epoch{0};
    AuthorityScopeId scope;

    bool valid() const noexcept {
        return !id.empty() && revision != 0 && !authority_ledger.empty() &&
               !authority.empty() &&
               !operation.empty() && !holder.empty() &&
               !holder_fault_domain.empty() && !lease.empty() && epoch != 0 &&
               !scope.empty();
    }
};

/// \brief Reachability is host-supplied evidence. It grants nothing by itself and is
/// canonicalized as a semantic set by AuthorityLedger::evaluate().
struct AuthorityEvaluationContext {
    PartitionTopologyId topology;
    FaultDomainId requester_fault_domain;
    Sequence through_partition_evidence_sequence{0};
    AuthorityTime checked_at;
    std::vector<FaultDomainId> reachable_authority_domains;
    AuthorityClockProfileRef clock_profile{};
    AuthorityEvidenceSourceProfileRef evidence_source_profile{};
    ReachabilityProviderProfileRef reachability_profile{};

    bool valid() const noexcept {
        if (topology.empty() || requester_fault_domain.empty() ||
            through_partition_evidence_sequence == 0 ||
            reachable_authority_domains.empty() || !clock_profile.valid() ||
            !evidence_source_profile.valid() || !reachability_profile.valid()) {
            return false;
        }
        bool contains_requester = false;
        for (std::size_t index = 0;
             index < reachable_authority_domains.size(); ++index) {
            const auto& domain = reachable_authority_domains[index];
            if (domain.empty()) {
                return false;
            }
            if (index != 0 &&
                !(reachable_authority_domains[index - 1] < domain)) {
                return false;
            }
            contains_requester = contains_requester ||
                                 domain == requester_fault_domain;
        }
        return contains_requester;
    }
};

/// \brief Admission outcome under the local A5 authority contract.
enum class AuthorityDecisionOutcome { admitted, rejected };

/// \brief Reason a local authority evaluation rejects the request.
enum class AuthorityRejectionReason {
    none,
    authority_ledger_mismatch,
    unknown_authority,
    requester_fault_domain_mismatch,
    authority_domain_unreachable,
    operation_mismatch,
    no_active_lease,
    stale_epoch,
    epoch_mismatch,
    lease_mismatch,
    holder_mismatch,
    fault_domain_mismatch,
    scope_mismatch,
    not_yet_valid,
    expired
};

/// \brief Recorded authority assessment and the exact evidence it evaluated.
/// \details This record does not dispatch or reconcile an external effect.
struct AuthorityDecision {
    AuthorityDecisionId id;
    AuthorityLedgerId ledger;
    Sequence evidence_sequence{0};
    AuthorityPermissionRequest request;
    AuthorityEvaluationContext evaluation_context;
    AuthorityDecisionOutcome outcome{AuthorityDecisionOutcome::rejected};
    AuthorityRejectionReason reason{
        AuthorityRejectionReason::unknown_authority};
    AuthorityEpoch current_epoch{0};
    std::optional<FaultDomainId> authority_home_fault_domain;
    std::optional<AuthorityLease> evaluated_lease;

    bool valid() const noexcept {
        bool known_reason = false;
        switch (reason) {
            case AuthorityRejectionReason::none:
            case AuthorityRejectionReason::authority_ledger_mismatch:
            case AuthorityRejectionReason::unknown_authority:
            case AuthorityRejectionReason::requester_fault_domain_mismatch:
            case AuthorityRejectionReason::authority_domain_unreachable:
            case AuthorityRejectionReason::operation_mismatch:
            case AuthorityRejectionReason::no_active_lease:
            case AuthorityRejectionReason::stale_epoch:
            case AuthorityRejectionReason::epoch_mismatch:
            case AuthorityRejectionReason::lease_mismatch:
            case AuthorityRejectionReason::holder_mismatch:
            case AuthorityRejectionReason::fault_domain_mismatch:
            case AuthorityRejectionReason::scope_mismatch:
            case AuthorityRejectionReason::not_yet_valid:
            case AuthorityRejectionReason::expired:
                known_reason = true;
                break;
            default:
                break;
        }
        const auto outcome_matches_reason =
            (outcome == AuthorityDecisionOutcome::admitted &&
             reason == AuthorityRejectionReason::none) ||
            (outcome == AuthorityDecisionOutcome::rejected &&
             reason != AuthorityRejectionReason::none);
        if (id.empty() || ledger.empty() || evidence_sequence == 0 ||
            !request.valid() ||
            !evaluation_context.valid() ||
            !known_reason || !outcome_matches_reason ||
            (authority_home_fault_domain &&
             authority_home_fault_domain->empty()) ||
            (evaluated_lease && !evaluated_lease->valid())) {
            return false;
        }
        if (outcome != AuthorityDecisionOutcome::admitted) {
            return true;
        }
        return request.authority_ledger == ledger &&
               current_epoch == request.epoch &&
               authority_home_fault_domain && evaluated_lease &&
               evaluated_lease->authority == request.authority &&
               evaluated_lease->ledger == request.authority_ledger &&
               evaluated_lease->holder == request.holder &&
               evaluated_lease->holder_fault_domain ==
                   request.holder_fault_domain &&
               evaluated_lease->id == request.lease &&
               evaluated_lease->epoch == request.epoch &&
               evaluated_lease->scope == request.scope &&
               evaluation_context.checked_at >= evaluated_lease->valid_from &&
               evaluation_context.checked_at < evaluated_lease->expires_at;
    }

    bool admitted() const noexcept {
        return outcome == AuthorityDecisionOutcome::admitted;
    }
};

/// \brief Mutation or decision represented by an authority evidence record.
enum class AuthorityEvidenceKind {
    authority_registered,
    lease_granted,
    lease_revoked,
    decision_recorded
};

/// \brief Sequence-qualified registration, lease or decision evidence.
struct AuthorityEvidenceRecord {
    Sequence sequence{0};
    AuthorityLedgerId ledger;
    AuthorityEvidenceKind kind{AuthorityEvidenceKind::authority_registered};
    AuthorityTime recorded_at;
    AuthorityId authority;
    AuthorityEpoch epoch{0};
    std::optional<AuthorityLease> lease;
    std::optional<AuthorityDecision> decision;
    AuthorityClockProfileRef clock_profile{};
    AuthorityEvidenceSourceProfileRef evidence_source_profile{};
    ReachabilityProviderProfileRef reachability_profile{};

    bool valid() const noexcept {
        if (sequence == 0 || ledger.empty() || authority.empty() ||
            !clock_profile.valid() || !evidence_source_profile.valid() ||
            !reachability_profile.valid()) {
            return false;
        }
        switch (kind) {
            case AuthorityEvidenceKind::authority_registered:
                return epoch == 0 && !lease && !decision;
            case AuthorityEvidenceKind::lease_granted:
                return epoch != 0 && lease && lease->valid() && !decision &&
                       lease->ledger == ledger &&
                       lease->authority == authority && lease->epoch == epoch &&
                       lease->committed_evidence_sequence == sequence &&
                       lease->committed_at == recorded_at;
            case AuthorityEvidenceKind::lease_revoked:
                return epoch != 0 && lease && lease->valid() && !decision &&
                       lease->ledger == ledger &&
                       lease->authority == authority && lease->epoch < epoch;
            case AuthorityEvidenceKind::decision_recorded:
                return decision && decision->valid() &&
                       decision->ledger == ledger &&
                       decision->request.authority == authority &&
                       decision->evidence_sequence == sequence &&
                       decision->evaluation_context.checked_at == recorded_at &&
                       decision->current_epoch == epoch;
        }
        return false;
    }
};

}  // namespace adelia
