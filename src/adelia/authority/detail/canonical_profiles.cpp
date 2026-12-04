#include "canonical_profiles.hpp"

#include "../../core/detail/canonical_bytes.hpp"

#include <algorithm>
#include <utility>

namespace adelia::detail {
namespace {

constexpr std::string_view kContextProfile =
    "adelia-authority-evaluation-context-v1";
constexpr std::string_view kPartitionProfile =
    "adelia-partition-evidence-v1";
constexpr std::string_view kEvidenceProfile =
    "adelia-authority-evidence-v1";

CanonicalDigestProfile digest_profile(std::string_view id) {
    return {std::string{id}, 1, "sha-256", 1};
}

void append_clock_profile(
    CanonicalByteWriter& encoded,
    const AuthorityClockProfileRef& profile) {
    encoded.append_token(profile.id);
    encoded.append_integer_token(profile.revision);
}

void append_evidence_source_profile(
    CanonicalByteWriter& encoded,
    const AuthorityEvidenceSourceProfileRef& profile) {
    encoded.append_token(profile.id);
    encoded.append_integer_token(profile.revision);
    encoded.append_token(profile.incarnation);
}

void append_reachability_profile(
    CanonicalByteWriter& encoded,
    const ReachabilityProviderProfileRef& profile) {
    encoded.append_token(profile.id);
    encoded.append_integer_token(profile.revision);
    encoded.append_token(profile.incarnation);
    encoded.append_token(profile.topology_namespace);
    encoded.append_token(profile.evidence_frontier_namespace);
}

void append_optional_domain(
    CanonicalByteWriter& encoded,
    const std::optional<FaultDomainId>& domain) {
    encoded.append_token(domain ? "1" : "0");
    if (domain) encoded.append_token(domain->value());
}

const char* partition_kind(PartitionEvidenceKind kind) noexcept {
    switch (kind) {
        case PartitionEvidenceKind::domain_registered:
            return "domain_registered";
        case PartitionEvidenceKind::link_connected:
            return "link_connected";
        case PartitionEvidenceKind::link_disconnected:
            return "link_disconnected";
    }
    return "unknown";
}

const char* evidence_kind(AuthorityEvidenceKind kind) noexcept {
    switch (kind) {
        case AuthorityEvidenceKind::authority_registered:
            return "authority_registered";
        case AuthorityEvidenceKind::lease_granted:
            return "lease_granted";
        case AuthorityEvidenceKind::lease_revoked:
            return "lease_revoked";
        case AuthorityEvidenceKind::decision_recorded:
            return "decision_recorded";
    }
    return "unknown";
}

void append_lease(CanonicalByteWriter& encoded, const AuthorityLease& lease) {
    encoded.append_token(lease.id.value());
    encoded.append_token(lease.ledger.value());
    encoded.append_token(lease.authority.value());
    encoded.append_token(lease.holder.value());
    encoded.append_token(lease.holder_fault_domain.value());
    encoded.append_token(lease.scope.value());
    encoded.append_integer_token(lease.epoch);
    encoded.append_integer_token(lease.valid_from.value());
    encoded.append_integer_token(lease.expires_at.value());
    encoded.append_integer_token(lease.committed_evidence_sequence);
    encoded.append_integer_token(lease.committed_at.value());
}

void append_validated_context(
    CanonicalByteWriter& encoded,
    const AuthorityEvaluationContext& context) {
    append_clock_profile(encoded, context.clock_profile);
    append_evidence_source_profile(encoded, context.evidence_source_profile);
    append_reachability_profile(encoded, context.reachability_profile);
    encoded.append_token(context.topology.value());
    encoded.append_token(context.requester_fault_domain.value());
    encoded.append_integer_token(context.through_partition_evidence_sequence);
    encoded.append_integer_token(context.checked_at.value());
    auto domains = context.reachable_authority_domains;
    std::sort(domains.begin(), domains.end());
    domains.erase(std::unique(domains.begin(), domains.end()), domains.end());
    encoded.append_integer_token(domains.size());
    for (const auto& domain : domains) encoded.append_token(domain.value());
}

bool profile_refs_valid(
    const AuthorityClockProfileRef& clock,
    const AuthorityEvidenceSourceProfileRef& source,
    const ReachabilityProviderProfileRef& reachability) noexcept {
    return clock.valid() && source.valid() && reachability.valid();
}

Result<AuthorityEvaluationContext> normalize_context(
    const AuthorityEvaluationContext& context) {
    auto normalized = context;
    std::sort(normalized.reachable_authority_domains.begin(),
              normalized.reachable_authority_domains.end());
    normalized.reachable_authority_domains.erase(
        std::unique(normalized.reachable_authority_domains.begin(),
                    normalized.reachable_authority_domains.end()),
        normalized.reachable_authority_domains.end());
    if (!normalized.valid() ||
        !profile_refs_valid(normalized.clock_profile,
                            normalized.evidence_source_profile,
                            normalized.reachability_profile)) {
        return Result<AuthorityEvaluationContext>::failure(
            {FailureCode::validation_failed,
             "authority evaluation context lacks D0 profile identity", false});
    }
    for (const auto& domain : normalized.reachable_authority_domains) {
        if (domain.empty()) {
            return Result<AuthorityEvaluationContext>::failure(
                {FailureCode::validation_failed,
                 "authority evaluation context contains an empty domain",
                 false});
        }
    }
    return Result<AuthorityEvaluationContext>::success(std::move(normalized));
}

}  // namespace

Result<std::string> canonical_authority_evaluation_context_bytes(
    const AuthorityEvaluationContext& context) {
    auto normalized = normalize_context(context);
    if (!normalized) return Result<std::string>::failure(normalized.error());
    CanonicalByteWriter encoded;
    encoded.append_token(kContextProfile);
    append_validated_context(encoded, normalized.value());
    return Result<std::string>::success(std::move(encoded).take());
}

Result<QualifiedDigest> canonical_authority_evaluation_context_digest(
    const AuthorityEvaluationContext& context) {
    auto bytes = canonical_authority_evaluation_context_bytes(context);
    if (!bytes) return Result<QualifiedDigest>::failure(bytes.error());
    return digest_canonical_bytes(digest_profile(kContextProfile), bytes.value());
}

Result<std::string> canonical_partition_evidence_bytes(
    const PartitionEvidenceRecord& record) {
    if (!record.valid() ||
        !profile_refs_valid(record.clock_profile,
                            record.evidence_source_profile,
                            record.reachability_profile)) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "partition evidence lacks D0 profile identity", false});
    }
    CanonicalByteWriter encoded;
    encoded.append_token(kPartitionProfile);
    encoded.append_integer_token(record.sequence);
    encoded.append_token(partition_kind(record.kind));
    append_clock_profile(encoded, record.clock_profile);
    append_evidence_source_profile(encoded, record.evidence_source_profile);
    append_reachability_profile(encoded, record.reachability_profile);
    encoded.append_integer_token(record.recorded_at.value());
    encoded.append_token(record.topology.value());
    encoded.append_token(record.domain.value());
    append_optional_domain(encoded, record.related_domain);
    return Result<std::string>::success(std::move(encoded).take());
}

Result<QualifiedDigest> canonical_partition_evidence_digest(
    const PartitionEvidenceRecord& record) {
    auto bytes = canonical_partition_evidence_bytes(record);
    if (!bytes) return Result<QualifiedDigest>::failure(bytes.error());
    return digest_canonical_bytes(digest_profile(kPartitionProfile), bytes.value());
}

Result<std::string> canonical_authority_evidence_bytes(
    const AuthorityEvidenceRecord& record) {
    if (!record.valid() ||
        !profile_refs_valid(record.clock_profile,
                            record.evidence_source_profile,
                            record.reachability_profile)) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "authority evidence lacks D0 profile identity", false});
    }
    CanonicalByteWriter encoded;
    encoded.append_token(kEvidenceProfile);
    encoded.append_integer_token(record.sequence);
    encoded.append_token(record.ledger.value());
    encoded.append_token(evidence_kind(record.kind));
    append_clock_profile(encoded, record.clock_profile);
    append_evidence_source_profile(encoded, record.evidence_source_profile);
    append_reachability_profile(encoded, record.reachability_profile);
    encoded.append_integer_token(record.recorded_at.value());
    encoded.append_token(record.authority.value());
    encoded.append_integer_token(record.epoch);
    encoded.append_token(record.lease ? "1" : "0");
    if (record.lease) append_lease(encoded, *record.lease);
    encoded.append_token(record.decision ? "1" : "0");
    if (record.decision) {
        const auto& decision = *record.decision;
        const auto nested_context = normalize_context(decision.evaluation_context);
        if (!nested_context) {
            return Result<std::string>::failure(nested_context.error());
        }
        encoded.append_token(decision.id.value());
        encoded.append_token(decision.ledger.value());
        encoded.append_integer_token(decision.evidence_sequence);
        encoded.append_token(decision.request.id.value());
        encoded.append_integer_token(decision.request.revision);
        encoded.append_token(decision.request.authority_ledger.value());
        encoded.append_token(decision.request.authority.value());
        encoded.append_token(decision.request.operation.value());
        encoded.append_token(decision.request.holder.value());
        encoded.append_token(decision.request.holder_fault_domain.value());
        encoded.append_token(decision.request.lease.value());
        encoded.append_integer_token(decision.request.epoch);
        encoded.append_token(decision.request.scope.value());
        append_validated_context(encoded, nested_context.value());
        encoded.append_token(decision.outcome == AuthorityDecisionOutcome::admitted
                                 ? "admitted"
                                 : "rejected");
        encoded.append_integer_token(static_cast<int>(decision.reason));
        encoded.append_integer_token(decision.current_epoch);
        encoded.append_token(decision.authority_home_fault_domain ? "1" : "0");
        if (decision.authority_home_fault_domain) {
            encoded.append_token(decision.authority_home_fault_domain->value());
        }
        encoded.append_token(decision.evaluated_lease ? "1" : "0");
        if (decision.evaluated_lease) append_lease(encoded, *decision.evaluated_lease);
    }
    return Result<std::string>::success(std::move(encoded).take());
}

Result<QualifiedDigest> canonical_authority_evidence_digest(
    const AuthorityEvidenceRecord& record) {
    auto bytes = canonical_authority_evidence_bytes(record);
    if (!bytes) return Result<QualifiedDigest>::failure(bytes.error());
    return digest_canonical_bytes(digest_profile(kEvidenceProfile), bytes.value());
}

}  // namespace adelia::detail
