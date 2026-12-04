#include "PartitionSimulator.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <queue>

namespace adelia {
namespace {

bool sequence_available(Sequence next) noexcept {
    return next != 0 && next != std::numeric_limits<Sequence>::max();
}

}  // namespace

PartitionSimulator::Link PartitionSimulator::canonical_link(
    const FaultDomainId& first,
    const FaultDomainId& second) {
    return second < first ? Link{second, first} : Link{first, second};
}

bool PartitionSimulator::time_is_monotonic(
    AuthorityTime value) const noexcept {
    return !m_time_high_water || value >= *m_time_high_water;
}

Result<void> PartitionSimulator::register_domain(
    FaultDomainDefinition definition,
    AuthorityTime recorded_at) try {
    if (m_id.empty() || !definition.valid()) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "fault-domain definition is incomplete or self-supervised",
             false});
    }
    if (!time_is_monotonic(recorded_at)) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "partition evidence time cannot move backward", false});
    }
    if (m_domains.find(definition.id) != m_domains.end()) {
        return Result<void>::failure(
            {FailureCode::duplicate_id,
             "fault-domain id is already registered", false});
    }
    if (definition.supervisor &&
        m_domains.find(*definition.supervisor) == m_domains.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "fault-domain supervisor must be registered first", false});
    }
    if (!sequence_available(m_next_evidence_sequence)) {
        return Result<void>::failure(
            {FailureCode::sequence_exhausted,
             "partition evidence sequence is exhausted", false});
    }

    auto domains = m_domains;
    auto evidence = m_evidence;
    const auto domain = definition.id;
    const auto supervisor = definition.supervisor;
    domains.emplace(domain, std::move(definition));
    evidence.push_back({m_next_evidence_sequence,
                        PartitionEvidenceKind::domain_registered,
                        recorded_at, m_id, domain, supervisor});

    m_domains.swap(domains);
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    m_time_high_water = recorded_at;
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    return Result<void>::failure(
        {FailureCode::internal_error,
         "fault-domain registration allocation failed", false});
}

Result<void> PartitionSimulator::connect(
    const FaultDomainId& first,
    const FaultDomainId& second,
    AuthorityTime recorded_at) {
    return change_link(first, second, recorded_at, true);
}

Result<void> PartitionSimulator::disconnect(
    const FaultDomainId& first,
    const FaultDomainId& second,
    AuthorityTime recorded_at) {
    return change_link(first, second, recorded_at, false);
}

Result<void> PartitionSimulator::change_link(
    const FaultDomainId& first,
    const FaultDomainId& second,
    AuthorityTime recorded_at,
    bool connected) try {
    if (m_id.empty() || first.empty() || second.empty() || first == second) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "partition link endpoints must be distinct non-empty domains",
             false});
    }
    if (!time_is_monotonic(recorded_at)) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "partition evidence time cannot move backward", false});
    }
    if (m_domains.find(first) == m_domains.end() ||
        m_domains.find(second) == m_domains.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "partition link references an unknown fault domain", false});
    }
    const auto link = canonical_link(first, second);
    const auto exists = m_links.find(link) != m_links.end();
    if (exists == connected) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             connected ? "partition link is already connected"
                       : "partition link is already disconnected",
             false});
    }
    if (!sequence_available(m_next_evidence_sequence)) {
        return Result<void>::failure(
            {FailureCode::sequence_exhausted,
             "partition evidence sequence is exhausted", false});
    }

    auto links = m_links;
    auto evidence = m_evidence;
    if (connected) {
        links.insert(link);
    } else {
        links.erase(link);
    }
    evidence.push_back({
        m_next_evidence_sequence,
        connected ? PartitionEvidenceKind::link_connected
                  : PartitionEvidenceKind::link_disconnected,
        recorded_at, m_id, link.first, link.second});

    m_links.swap(links);
    m_evidence.swap(evidence);
    ++m_next_evidence_sequence;
    m_time_high_water = recorded_at;
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    return Result<void>::failure(
        {FailureCode::internal_error,
         "partition link mutation allocation failed", false});
}

bool PartitionSimulator::can_reach(
    const FaultDomainId& from,
    const FaultDomainId& to) const {
    if (m_id.empty() || m_domains.find(from) == m_domains.end() ||
        m_domains.find(to) == m_domains.end()) {
        return false;
    }
    if (from == to) {
        return true;
    }

    std::set<FaultDomainId> visited;
    std::queue<FaultDomainId> pending;
    visited.insert(from);
    pending.push(from);
    while (!pending.empty()) {
        const auto current = pending.front();
        pending.pop();
        for (const auto& link : m_links) {
            std::optional<FaultDomainId> neighbor;
            if (link.first == current) {
                neighbor = link.second;
            } else if (link.second == current) {
                neighbor = link.first;
            }
            if (!neighbor || !visited.insert(*neighbor).second) {
                continue;
            }
            if (*neighbor == to) {
                return true;
            }
            pending.push(*neighbor);
        }
    }
    return false;
}

bool PartitionSimulator::can_reach_supervisor(
    const FaultDomainId& domain) const {
    const auto found = m_domains.find(domain);
    if (found == m_domains.end()) {
        return false;
    }
    return !found->second.supervisor ||
           can_reach(domain, *found->second.supervisor);
}

Result<AuthorityEvaluationContext> PartitionSimulator::observe_reachability(
    const FaultDomainId& requester_domain,
    AuthorityTime checked_at) try {
    if (m_id.empty() || requester_domain.empty() ||
        m_domains.find(requester_domain) == m_domains.end()) {
        return Result<AuthorityEvaluationContext>::failure(
            {FailureCode::not_found,
             "authority evaluation requester fault domain is unknown", false});
    }
    if (!time_is_monotonic(checked_at)) {
        return Result<AuthorityEvaluationContext>::failure(
            {FailureCode::invalid_argument,
             "partition evaluation time precedes current topology evidence",
             false});
    }

    AuthorityEvaluationContext context;
    context.topology = m_id;
    context.requester_fault_domain = requester_domain;
    context.through_partition_evidence_sequence = m_evidence.back().sequence;
    context.checked_at = checked_at;
    context.reachable_authority_domains.reserve(m_domains.size());
    for (const auto& [domain, definition] : m_domains) {
        static_cast<void>(definition);
        if (can_reach(requester_domain, domain)) {
            context.reachable_authority_domains.push_back(domain);
        }
    }
    auto result =
        Result<AuthorityEvaluationContext>::success(std::move(context));
    m_time_high_water = checked_at;
    return result;
} catch (const std::bad_alloc&) {
    return Result<AuthorityEvaluationContext>::failure(
        {FailureCode::internal_error,
         "partition evaluation context allocation failed", false});
}

}  // namespace adelia
