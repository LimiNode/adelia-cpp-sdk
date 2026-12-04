#pragma once

#include "types.hpp"
#include "../core/result.hpp"

#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace adelia {

/// \brief One topology domain with an optional distinct supervisor.
struct FaultDomainDefinition {
    FaultDomainId id;
    std::optional<FaultDomainId> supervisor;

    bool valid() const noexcept {
        return !id.empty() && (!supervisor || !supervisor->empty()) &&
               (!supervisor || *supervisor != id);
    }
};

/// \brief Topology mutation recorded by the local partition simulator.
enum class PartitionEvidenceKind {
    domain_registered,
    link_connected,
    link_disconnected
};

/// \brief Ordered topology evidence qualified by its provider and clock profiles.
struct PartitionEvidenceRecord {
    Sequence sequence{0};
    PartitionEvidenceKind kind{PartitionEvidenceKind::domain_registered};
    AuthorityTime recorded_at;
    PartitionTopologyId topology;
    FaultDomainId domain;
    // Supervisor for domain registration; canonical peer for link evidence.
    std::optional<FaultDomainId> related_domain;
    AuthorityClockProfileRef clock_profile{};
    AuthorityEvidenceSourceProfileRef evidence_source_profile{};
    ReachabilityProviderProfileRef reachability_profile{};

    bool valid() const noexcept {
        if (sequence == 0 || topology.empty() || domain.empty() ||
            (related_domain && related_domain->empty()) ||
            !clock_profile.valid() || !evidence_source_profile.valid() ||
            !reachability_profile.valid()) {
            return false;
        }
        switch (kind) {
            case PartitionEvidenceKind::domain_registered:
                return !related_domain || *related_domain != domain;
            case PartitionEvidenceKind::link_connected:
            case PartitionEvidenceKind::link_disconnected:
                return related_domain && domain < *related_domain;
        }
        return false;
    }
};

/// \brief Deterministic undirected fault-domain topology for A5 safety tests. It is an
/// operator/test harness, not a network, scheduler, quorum, or authority source.
class PartitionSimulator final {
public:
    explicit PartitionSimulator(PartitionTopologyId id)
        : m_id(std::move(id)) {}

    PartitionSimulator(const PartitionSimulator&) = delete;
    PartitionSimulator& operator=(const PartitionSimulator&) = delete;
    PartitionSimulator(PartitionSimulator&&) = delete;
    PartitionSimulator& operator=(PartitionSimulator&&) = delete;

    const PartitionTopologyId& id() const noexcept { return m_id; }

    /// \brief Register a domain and append its topology evidence at monotonic time.
    Result<void> register_domain(
        FaultDomainDefinition definition,
        AuthorityTime recorded_at);

    /// \brief Add a canonical undirected link and append evidence if topology changes.
    Result<void> connect(
        const FaultDomainId& first,
        const FaultDomainId& second,
        AuthorityTime recorded_at);

    /// \brief Remove an undirected link and append evidence if topology changes.
    Result<void> disconnect(
        const FaultDomainId& first,
        const FaultDomainId& second,
        AuthorityTime recorded_at);

    /// \brief Test a path in the current simulated topology; this is not network observation.
    bool can_reach(
        const FaultDomainId& from,
        const FaultDomainId& to) const;
    /// \brief Test simulated reachability to the declared supervisor.
    bool can_reach_supervisor(const FaultDomainId& domain) const;

    // Producing point-in-time reachability evidence advances the simulator's
    // temporal high-watermark even when the topology itself is unchanged.
    Result<AuthorityEvaluationContext> observe_reachability(
        const FaultDomainId& requester_domain,
        AuthorityTime checked_at);

    /// \brief Borrow ordered simulation evidence until mutation or destruction.
    const std::vector<PartitionEvidenceRecord>& evidence() const noexcept {
        return m_evidence;
    }

private:
    using Link = std::pair<FaultDomainId, FaultDomainId>;

    static Link canonical_link(
        const FaultDomainId& first,
        const FaultDomainId& second);
    bool time_is_monotonic(AuthorityTime value) const noexcept;
    Result<void> change_link(
        const FaultDomainId& first,
        const FaultDomainId& second,
        AuthorityTime recorded_at,
        bool connected);

    std::map<FaultDomainId, FaultDomainDefinition> m_domains;
    std::set<Link> m_links;
    std::vector<PartitionEvidenceRecord> m_evidence;
    Sequence m_next_evidence_sequence{1};
    std::optional<AuthorityTime> m_time_high_water;
    PartitionTopologyId m_id;
};

}  // namespace adelia
