#pragma once

#include "../runtime/node.hpp"

#include <cstdint>

namespace adelia {

/// \brief Port routing used by the facade to enter and observe an agent subgraph.
struct AgentFacadeConfig {
    PortId public_input_port;
    PortId internal_entry_output_port;
    PortId internal_result_port;
    NodeId internal_entry_node;
    PortId internal_entry_port;
};

/// \brief Routes one public input into a subgraph and stores its returned payload.
/// \details The facade preserves state when forwarding and rejects messages outside
/// its two configured input roles; it grants no authority to the subgraph.
class AgentFacadeNode final : public INodeBehavior {
public:
    /// \brief Own the routing configuration used for subsequent transitions.
    explicit AgentFacadeNode(AgentFacadeConfig config);

    /// \brief Forward one public input or retain one internal result; reject other messages.
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override;

    /// \brief Create an empty facade-state payload using the requested schema and revision.
    static TypedPayload initial_state(
        SchemaId schema = SchemaId{"adelia.agent.facade-state"},
        std::uint32_t version = 1);

private:
    AgentFacadeConfig m_config;
};

}  // namespace adelia
