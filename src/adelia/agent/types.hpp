#pragma once

#include "../core/ids.hpp"
#include "../core/payload.hpp"
#include "../core/time.hpp"

#include <optional>
#include <string>
#include <vector>

namespace adelia {

/// \brief Declared agent membership and public facade ports.
struct AgentDefinition {
    AgentId id;
    CharacterId character;
    NodeId facade_node;
    std::vector<NodeId> declared_members;
    std::vector<PortId> public_input_ports;
    std::vector<PortId> public_output_ports;
};

/// \brief Availability classification of an observed agent projection.
enum class AgentHealth { healthy, degraded, partitioned, unavailable };

/// \brief Point-in-time agent membership, memory and capability evidence.
/// \details Observed authorities are evidence, never permission grants.
struct AgentProjection {
    AgentId agent;
    CharacterId character;
    std::vector<NodeId> participating_nodes;
    std::vector<MemoryId> reachable_memory;
    std::vector<std::string> capabilities;
    // Observed/reconstructed authority evidence; never a permission grant.
    std::vector<AuthorityId> observed_authorities;
    AgentHealth health{AgentHealth::healthy};
    LogicalTime valid_at{0};
};

}  // namespace adelia
