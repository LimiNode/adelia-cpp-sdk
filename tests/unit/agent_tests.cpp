#include "test.hpp"

#include <adelia/agent.hpp>

using namespace adelia;

TEST_CASE("fake memory distinguishes matches and no matches") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content =
        TypedPayload::from_string(SchemaId{"fact"}, "sky is cobalt");
    write.provenance.push_back(
        {RuntimeInstanceId{"runtime-a"}, ReplicaId{"replica-a"},
         EventId{"event-1"}, 1, TraceId{"trace-a"}});
    const auto stored = memory.write(write);
    REQUIRE(stored);
    REQUIRE(stored.value().stored);

    const auto hit = memory.recall({"user:1", "cobalt", 5});
    REQUIRE(hit);
    REQUIRE(hit.value().status == MemoryRecallStatus::matches);
    REQUIRE(hit.value().matches.size() == 1);
    REQUIRE(hit.value().matches.front().provenance.front().runtime_instance ==
            RuntimeInstanceId{"runtime-a"});

    const auto miss = memory.recall({"user:1", "amber", 5});
    REQUIRE(miss);
    REQUIRE(miss.value().status == MemoryRecallStatus::no_matches);
}

TEST_CASE("fake memory reports backend unavailability separately") {
    FakeMemoryBackend memory;
    memory.set_available(false);
    const auto recall = memory.recall({"user:1", "", 5});
    REQUIRE(recall);
    REQUIRE(recall.value().status ==
            MemoryRecallStatus::backend_unavailable);

    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content = TypedPayload::from_string(SchemaId{"fact"}, "value");
    const auto stored = memory.write(write);
    REQUIRE(!stored);
    REQUIRE(stored.error().code == FailureCode::backend_unavailable);
}

TEST_CASE("fake memory rejects unscoped runtime provenance") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content = TypedPayload::from_string(SchemaId{"fact"}, "value");
    write.provenance.push_back(
        {RuntimeInstanceId{}, std::nullopt, EventId{"event-1"}, 1,
         std::nullopt});

    const auto stored = memory.write(write);
    REQUIRE(!stored);
    REQUIRE(stored.error().code == FailureCode::invalid_argument);
}

TEST_CASE("fake memory rejects a zero-version typed payload") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content = TypedPayload::from_string(SchemaId{"fact"}, "value", 0);
    const auto stored = memory.write(write);
    REQUIRE(!stored);
    REQUIRE(stored.error().code == FailureCode::invalid_argument);
}

TEST_CASE("fake memory rejects contradictory runtime provenance") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content = TypedPayload::from_string(SchemaId{"fact"}, "value");
    write.provenance.push_back(
        {RuntimeInstanceId{"runtime-a"}, std::nullopt, EventId{"event-2"},
         1, std::nullopt});

    const auto stored = memory.write(write);
    REQUIRE(!stored);
    REQUIRE(stored.error().code == FailureCode::invalid_argument);

    write.provenance.clear();
    write.provenance.push_back(
        {RuntimeInstanceId{"runtime-a"}, ReplicaId{""}, EventId{"event-1"},
         1, TraceId{""}});
    REQUIRE(!memory.write(write));
}

TEST_CASE("fake memory recall limit zero returns no matches") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content =
        TypedPayload::from_string(SchemaId{"fact"}, "sky is cobalt");
    REQUIRE(memory.write(write));

    const auto recall = memory.recall({"user:1", "cobalt", 0});
    REQUIRE(recall);
    REQUIRE(recall.value().status == MemoryRecallStatus::no_matches);
    REQUIRE(recall.value().matches.empty());
}

TEST_CASE("fake memory does not reuse identities after clear") {
    FakeMemoryBackend memory;
    MemoryWriteRequest write;
    write.scope = "user:1";
    write.content = TypedPayload::from_string(SchemaId{"fact"}, "first");

    const auto first = memory.write(write);
    REQUIRE(first);
    memory.clear();
    REQUIRE(memory.records().empty());

    write.content = TypedPayload::from_string(SchemaId{"fact"}, "second");
    const auto second = memory.write(write);
    REQUIRE(second);
    REQUIRE(second.value().id != first.value().id);
}

TEST_CASE("agent facade routes public input without owning the graph") {
    AgentFacadeNode facade{AgentFacadeConfig{
        PortId{"public"}, PortId{"facade-output"},
        PortId{"result"}, NodeId{"entry"}, PortId{"input"}}};

    NodeTransitionInput input;
    input.local_state = AgentFacadeNode::initial_state();
    SignalEnvelope signal;
    signal.destination = NodeId{"facade"};
    signal.destination_port = PortId{"public"};
    signal.payload =
        TypedPayload::from_string(SchemaId{"text"}, "hello");
    input.delivered_messages.push_back(std::move(signal));

    const auto output = facade.transition(input);
    REQUIRE(output);
    REQUIRE(output.value().outgoing.size() == 1);
    REQUIRE(output.value().outgoing.front().source_port ==
            PortId{"facade-output"});
    REQUIRE(output.value().outgoing.front().destination == NodeId{"entry"});
    REQUIRE(output.value().outgoing.front().payload.as_string() == "hello");
}

TEST_CASE("agent facade preserves the runtime versioned state contract") {
    AgentFacadeNode facade{AgentFacadeConfig{
        PortId{"public"}, PortId{"facade-output"},
        PortId{"result"}, NodeId{"entry"}, PortId{"input"}}};

    NodeTransitionInput input;
    input.local_state = AgentFacadeNode::initial_state(
        SchemaId{"facade-state"}, 2);
    SignalEnvelope signal;
    signal.destination = NodeId{"facade"};
    signal.destination_port = PortId{"result"};
    signal.payload = TypedPayload::from_string(SchemaId{"internal-result"},
                                                "finished");
    input.delivered_messages.push_back(std::move(signal));

    const auto output = facade.transition(input);
    REQUIRE(output);
    REQUIRE(output.value().next_state.schema == SchemaId{"facade-state"});
    REQUIRE(output.value().next_state.version == 2);
    REQUIRE(output.value().next_state.as_string() == "finished");
}

int main() { return adelia::test::run_all(); }
