#pragma once

#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <utility>

namespace adelia {

/// \brief Owned string identity whose tag prevents mixing distinct identity domains.
template <typename Tag>
class StrongId {
public:
    StrongId() = default;
    explicit StrongId(std::string value) : m_value(std::move(value)) {}

    const std::string& value() const noexcept { return m_value; }
    bool empty() const noexcept { return m_value.empty(); }
    explicit operator bool() const noexcept { return !empty(); }

    friend bool operator==(const StrongId& lhs, const StrongId& rhs) noexcept {
        return lhs.m_value == rhs.m_value;
    }
    friend bool operator!=(const StrongId& lhs, const StrongId& rhs) noexcept {
        return !(lhs == rhs);
    }
    friend bool operator<(const StrongId& lhs, const StrongId& rhs) noexcept {
        return lhs.m_value < rhs.m_value;
    }

private:
    std::string m_value;
};

template <typename Tag>
std::ostream& operator<<(std::ostream& stream, const StrongId<Tag>& id) {
    return stream << id.value();
}

struct NodeIdTag;
struct PortIdTag;
struct LinkIdTag;
struct EventIdTag;
struct TraceIdTag;
struct PerspectiveIdTag;
struct CharacterIdTag;
struct AuthorityIdTag;
struct AuthorityLedgerIdTag;
struct AuthorityHolderIdTag;
struct AuthorityLeaseIdTag;
struct AuthorityRequestIdTag;
struct AuthorityDecisionIdTag;
struct AuthorityScopeIdTag;
struct AuthorityOperationIdTag;
struct FaultDomainIdTag;
struct PartitionTopologyIdTag;
struct SchemaIdTag;
struct AgentIdTag;
struct MemoryIdTag;
struct IdempotencyKeyTag;
struct ActionKindIdTag;
struct ActionIntentIdTag;
struct RuntimeInstanceIdTag;
struct ReplicaIdTag;

using NodeId = StrongId<NodeIdTag>;
using PortId = StrongId<PortIdTag>;
using LinkId = StrongId<LinkIdTag>;
using EventId = StrongId<EventIdTag>;
using TraceId = StrongId<TraceIdTag>;
using PerspectiveId = StrongId<PerspectiveIdTag>;
using CharacterId = StrongId<CharacterIdTag>;
using AuthorityId = StrongId<AuthorityIdTag>;
using AuthorityLedgerId = StrongId<AuthorityLedgerIdTag>;
using AuthorityHolderId = StrongId<AuthorityHolderIdTag>;
using AuthorityLeaseId = StrongId<AuthorityLeaseIdTag>;
using AuthorityRequestId = StrongId<AuthorityRequestIdTag>;
using AuthorityDecisionId = StrongId<AuthorityDecisionIdTag>;
using AuthorityScopeId = StrongId<AuthorityScopeIdTag>;
using AuthorityOperationId = StrongId<AuthorityOperationIdTag>;
using FaultDomainId = StrongId<FaultDomainIdTag>;
using PartitionTopologyId = StrongId<PartitionTopologyIdTag>;
using SchemaId = StrongId<SchemaIdTag>;
using AgentId = StrongId<AgentIdTag>;
using MemoryId = StrongId<MemoryIdTag>;
using IdempotencyKey = StrongId<IdempotencyKeyTag>;
using ActionKindId = StrongId<ActionKindIdTag>;
using ActionIntentId = StrongId<ActionIntentIdTag>;
using RuntimeInstanceId = StrongId<RuntimeInstanceIdTag>;
using ReplicaId = StrongId<ReplicaIdTag>;

using Revision = std::uint64_t;
using Sequence = std::uint64_t;
using AuthorityEpoch = std::uint64_t;

}  // namespace adelia

namespace std {

/// \brief Hash the owned spelling of a tag-qualified identity.
template <typename Tag>
struct hash<adelia::StrongId<Tag>> {
    std::size_t operator()(const adelia::StrongId<Tag>& id) const noexcept {
        return std::hash<std::string>{}(id.value());
    }
};

}  // namespace std
