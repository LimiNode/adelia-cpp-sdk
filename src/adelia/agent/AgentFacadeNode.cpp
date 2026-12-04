#include "AgentFacadeNode.hpp"

#include <utility>

namespace adelia {

AgentFacadeNode::AgentFacadeNode(AgentFacadeConfig config)
    : m_config(std::move(config)) {}

TypedPayload AgentFacadeNode::initial_state(
    SchemaId schema,
    std::uint32_t version) {
    return TypedPayload::from_string(std::move(schema), "", version);
}

Result<NodeTransitionOutput> AgentFacadeNode::transition(
    const NodeTransitionInput& input) const {
    if (input.delivered_messages.size() != 1) {
        return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected,
             "agent facade expects exactly one delivered signal", false});
    }

    const auto& signal = input.delivered_messages.front();
    NodeTransitionOutput output;
    output.next_state = input.local_state;

    if (signal.destination_port == m_config.public_input_port) {
        SignalDraft forwarded;
        forwarded.source_port = m_config.internal_entry_output_port;
        forwarded.destination = m_config.internal_entry_node;
        forwarded.destination_port = m_config.internal_entry_port;
        forwarded.payload = signal.payload;
        output.outgoing.push_back(std::move(forwarded));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }

    if (signal.destination_port == m_config.internal_result_port) {
        output.next_state = TypedPayload::from_string(
            input.local_state.schema, signal.payload.as_string(),
            input.local_state.version);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }

    return Result<NodeTransitionOutput>::failure(
        {FailureCode::transition_rejected,
         "signal arrived at an unpublished facade port", false});
}

}  // namespace adelia
