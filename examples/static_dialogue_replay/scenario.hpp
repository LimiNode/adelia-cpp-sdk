#pragma once

#include <adelia/agent.hpp>
#include <adelia/core.hpp>
#include <adelia/runtime.hpp>

#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace adelia::example {

inline const SchemaId& text_schema() {
    static const SchemaId value{"example.dialogue.text"};
    return value;
}

inline const SchemaId& state_schema() {
    static const SchemaId value{"example.dialogue.state"};
    return value;
}

inline const SchemaId& facade_state_schema() {
    static const SchemaId value{"adelia.agent.facade-state"};
    return value;
}

inline TypedPayload state_payload(std::string value) {
    return TypedPayload::from_string(state_schema(), std::move(value));
}

inline SignalDraft outgoing(
    PortId source_port,
    NodeId destination,
    PortId port,
    std::string text) {
    SignalDraft draft;
    draft.source_port = std::move(source_port);
    draft.destination = std::move(destination);
    draft.destination_port = std::move(port);
    draft.payload = TypedPayload::from_string(text_schema(), std::move(text));
    return draft;
}

class UserInputNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1 ||
            input.delivered_messages.front().destination_port !=
                PortId{"from-facade"}) {
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected,
                 "UserInputNode received an invalid delivery", false});
        }
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.outgoing.push_back(outgoing(
            PortId{"user-to-planner"},
            NodeId{"planner"}, PortId{"user-message"},
            input.delivered_messages.front().payload.as_string()));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class PlannerStubNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1) {
            return rejected("PlannerStubNode expects one message");
        }

        const auto& message = input.delivered_messages.front();
        const auto phase = input.local_state.as_string();
        NodeTransitionOutput output;
        output.next_state = input.local_state;

        if (message.destination_port == PortId{"user-message"} &&
            phase == "awaiting-first-input") {
            output.next_state = state_payload("waiting-for-write-result");
            output.outgoing.push_back(outgoing(
                PortId{"planner-to-write"},
                NodeId{"memory"}, PortId{"write"},
                message.payload.as_string()));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
        if (message.destination_port == PortId{"write-completed"} &&
            phase == "waiting-for-write-result") {
            output.next_state = state_payload("awaiting-recall-input");
            output.outgoing.push_back(outgoing(
                PortId{"planner-to-response"},
                NodeId{"response"}, PortId{"planner-result"}, "stored"));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
        if (message.destination_port == PortId{"user-message"} &&
            phase == "awaiting-recall-input") {
            output.next_state = state_payload("waiting-for-recall-result");
            output.outgoing.push_back(outgoing(
                PortId{"planner-to-recall"},
                NodeId{"memory"}, PortId{"recall"},
                message.payload.as_string()));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
        if (message.destination_port == PortId{"recall-completed"} &&
            phase == "waiting-for-recall-result") {
            output.next_state = state_payload("complete");
            output.outgoing.push_back(outgoing(
                PortId{"planner-to-response"},
                NodeId{"response"}, PortId{"planner-result"},
                message.payload.as_string()));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
        return rejected("PlannerStubNode phase/port mismatch");
    }

private:
    static Result<NodeTransitionOutput> rejected(std::string message) {
        return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected, std::move(message), false});
    }
};

class FakeMemoryNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1) {
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected,
                 "FakeMemoryNode expects one message", false});
        }

        const auto& message = input.delivered_messages.front();
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        if (message.destination_port == PortId{"write"}) {
            auto records = input.local_state.as_string();
            if (!records.empty()) {
                records.push_back('\n');
            }
            records += message.payload.as_string();
            output.next_state = state_payload(std::move(records));
            output.outgoing.push_back(outgoing(
                PortId{"memory-write-result"},
                NodeId{"planner"}, PortId{"write-completed"}, "stored"));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }

        if (message.destination_port == PortId{"recall"}) {
            const auto query = message.payload.as_string();
            std::istringstream records{input.local_state.as_string()};
            std::string record;
            std::string match;
            while (std::getline(records, record)) {
                if (query.empty() || record.find(query) != std::string::npos) {
                    match = record;
                    break;
                }
            }
            const std::string result =
                match.empty() ? "NO_MATCHES" : "MATCH:" + match;
            output.outgoing.push_back(outgoing(
                PortId{"memory-recall-result"},
                NodeId{"planner"}, PortId{"recall-completed"}, result));
            return Result<NodeTransitionOutput>::success(std::move(output));
        }

        return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected,
             "FakeMemoryNode received an unknown operation", false});
    }
};

class ResponseNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1 ||
            input.delivered_messages.front().destination_port !=
                PortId{"planner-result"}) {
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected,
                 "ResponseNode received an invalid delivery", false});
        }
        NodeTransitionOutput output;
        output.next_state = state_payload(
            input.delivered_messages.front().payload.as_string());
        output.outgoing.push_back(outgoing(
            PortId{"response-to-facade"},
            NodeId{"agent-facade"}, PortId{"internal-result"},
            input.delivered_messages.front().payload.as_string()));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

inline SystemDefinition dialogue_definition();

inline Result<ValidatedSystemDefinition> validated_dialogue_definition() {
    return GraphValidator{}.validate_definition(dialogue_definition());
}

inline Result<void> register_dialogue_nodes(DeterministicRuntime& runtime) {
    const auto issues = GraphValidator{}.validate(dialogue_definition());
    if (!issues.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "static dialogue graph failed preflight validation: " +
                 issues.front().message,
             false});
    }

    auto result = runtime.register_node(
        NodeRegistration{
            NodeId{"agent-facade"},
            std::make_unique<AgentFacadeNode>(AgentFacadeConfig{
                PortId{"public-input"},
                PortId{"facade-to-user"},
                PortId{"internal-result"},
                NodeId{"user-input"},
                PortId{"from-facade"}})},
        AgentFacadeNode::initial_state());
    if (!result) {
        return result;
    }
    result = runtime.register_node(
        NodeRegistration{NodeId{"user-input"}, std::make_unique<UserInputNode>()},
        state_payload("ready"));
    if (!result) {
        return result;
    }
    result = runtime.register_node(
        NodeRegistration{NodeId{"planner"}, std::make_unique<PlannerStubNode>()},
        state_payload("awaiting-first-input"));
    if (!result) {
        return result;
    }
    result = runtime.register_node(
        NodeRegistration{NodeId{"memory"}, std::make_unique<FakeMemoryNode>()},
        state_payload(""));
    if (!result) {
        return result;
    }
    return runtime.register_node(
        NodeRegistration{NodeId{"response"}, std::make_unique<ResponseNode>()},
        state_payload(""));
}

inline Result<EventId> send_user_text(
    DeterministicRuntime& runtime,
    std::string text) {
    return runtime.submit(outgoing(
        PortId{},
        NodeId{"agent-facade"}, PortId{"public-input"}, std::move(text)));
}

inline std::string facade_response(const DeterministicRuntime& runtime) {
    const auto inspection = runtime.inspect();
    if (!inspection) {
        return {};
    }
    const auto* state = inspection.value().find_node(NodeId{"agent-facade"});
    return state ? state->state.as_string() : std::string{};
}

inline SystemDefinition dialogue_definition() {
    SystemDefinition definition;
    definition.schemas.push_back({text_schema(), 1});
    definition.schemas.push_back({state_schema(), 1});
    definition.schemas.push_back({facade_state_schema(), 1});
    definition.nodes = {
        {NodeId{"agent-facade"}, "agent-facade", std::nullopt,
         facade_state_schema(), 1},
        {NodeId{"user-input"}, "user-input", std::nullopt, state_schema(),
         1},
        {NodeId{"planner"}, "planner-stub", std::nullopt, state_schema(),
         1},
        {NodeId{"memory"}, "fake-memory", std::nullopt, state_schema(), 1},
        {NodeId{"response"}, "response", std::nullopt, state_schema(), 1}};

    const auto add_port = [&](std::string id, std::string node,
                              PortDirection direction, bool required,
                              bool external_ingress = false) {
        definition.ports.push_back(
            {PortId{std::move(id)}, NodeId{std::move(node)}, direction,
             text_schema(), 1, required, false, false, false,
             external_ingress});
    };

    add_port("public-input", "agent-facade", PortDirection::input, false,
             true);
    add_port("facade-to-user", "agent-facade", PortDirection::output, false);
    add_port("internal-result", "agent-facade", PortDirection::input, true);
    add_port("from-facade", "user-input", PortDirection::input, true);
    add_port("user-to-planner", "user-input", PortDirection::output, false);
    add_port("user-message", "planner", PortDirection::input, true);
    add_port("planner-to-write", "planner", PortDirection::output, false);
    add_port("planner-to-recall", "planner", PortDirection::output, false);
    add_port("planner-to-response", "planner", PortDirection::output, false);
    add_port("write", "memory", PortDirection::input, true);
    add_port("recall", "memory", PortDirection::input, true);
    add_port("memory-write-result", "memory", PortDirection::output, false);
    add_port("memory-recall-result", "memory", PortDirection::output, false);
    add_port("write-completed", "planner", PortDirection::input, true);
    add_port("recall-completed", "planner", PortDirection::input, true);
    add_port("planner-result", "response", PortDirection::input, true);
    add_port("response-to-facade", "response", PortDirection::output, false);

    definition.links = {
        {LinkId{"facade-user"}, PortId{"facade-to-user"},
         PortId{"from-facade"}},
        {LinkId{"user-planner"}, PortId{"user-to-planner"},
         PortId{"user-message"}},
        {LinkId{"planner-write"}, PortId{"planner-to-write"}, PortId{"write"}},
        {LinkId{"planner-recall"}, PortId{"planner-to-recall"},
         PortId{"recall"}},
        {LinkId{"write-planner"}, PortId{"memory-write-result"},
         PortId{"write-completed"}},
        {LinkId{"recall-planner"}, PortId{"memory-recall-result"},
         PortId{"recall-completed"}},
        {LinkId{"planner-response"}, PortId{"planner-to-response"},
         PortId{"planner-result"}},
        {LinkId{"response-facade"}, PortId{"response-to-facade"},
         PortId{"internal-result"}}};
    return definition;
}

}  // namespace adelia::example
