#include "test.hpp"

#include <adelia/runtime.hpp>

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace adelia;

namespace {

static_assert(!std::is_copy_constructible_v<DeterministicRuntime>);
static_assert(!std::is_copy_assignable_v<DeterministicRuntime>);
static_assert(std::is_move_constructible_v<DeterministicRuntime>);
static_assert(std::is_move_assignable_v<DeterministicRuntime>);

static_assert(std::is_same_v<
              decltype(&INodeBehavior::transition),
              Result<NodeTransitionOutput> (INodeBehavior::*)(
                  const NodeTransitionInput&) const>);

ValidatedSystemDefinition checked_definition(SystemDefinition definition) {
    auto result = GraphValidator{}.validate_definition(std::move(definition));
    REQUIRE(result);
    return result.take_value();
}

void seal_runtime(DeterministicRuntime& runtime) {
    REQUIRE(runtime.seal());
    REQUIRE(runtime.sealed());
}

RuntimeInspectionSnapshot inspect_runtime(const DeterministicRuntime& runtime) {
    auto inspection = runtime.inspect();
    REQUIRE(inspection);
    return inspection.take_value();
}

void require_same_signal(
    const SignalEnvelope& lhs,
    const SignalEnvelope& rhs) {
    REQUIRE(lhs.event_sequence == rhs.event_sequence);
    REQUIRE(lhs.event_id == rhs.event_id);
    REQUIRE(lhs.trace_id == rhs.trace_id);
    REQUIRE(lhs.cause == rhs.cause);
    REQUIRE(lhs.origin == rhs.origin);
    REQUIRE(lhs.source_port == rhs.source_port);
    REQUIRE(lhs.destination == rhs.destination);
    REQUIRE(lhs.destination_port == rhs.destination_port);
    REQUIRE(lhs.payload == rhs.payload);
    REQUIRE(lhs.accepted_at == rhs.accepted_at);
    REQUIRE(lhs.deliver_at == rhs.deliver_at);
    REQUIRE(lhs.enqueue_sequence == rhs.enqueue_sequence);
}

void require_same_frame(
    const RuntimeInspectionSnapshot& lhs,
    const RuntimeInspectionSnapshot& rhs) {
    REQUIRE(lhs.runtime_instance == rhs.runtime_instance);
    REQUIRE(lhs.logical_time == rhs.logical_time);
    REQUIRE(lhs.paused == rhs.paused);
    REQUIRE(lhs.next_enqueue_sequence == rhs.next_enqueue_sequence);
    REQUIRE(lhs.next_event_number == rhs.next_event_number);
    REQUIRE(lhs.next_journal_sequence == rhs.next_journal_sequence);
    REQUIRE(lhs.journal_records == rhs.journal_records);
    REQUIRE(lhs.node_states.size() == rhs.node_states.size());
    for (std::size_t index = 0; index < lhs.node_states.size(); ++index) {
        const auto& left = lhs.node_states[index];
        const auto& right = rhs.node_states[index];
        REQUIRE(left.node == right.node);
        REQUIRE(left.state == right.state);
        REQUIRE(left.revision == right.revision);
        REQUIRE(left.perspective == right.perspective);
    }
    REQUIRE(lhs.pending_signals.size() == rhs.pending_signals.size());
    for (std::size_t index = 0; index < lhs.pending_signals.size(); ++index) {
        require_same_signal(lhs.pending_signals[index],
                            rhs.pending_signals[index]);
    }
}

void require_same_historical_perspective(
    const HistoricalPerspectiveView& lhs,
    const HistoricalPerspectiveView& rhs) {
    REQUIRE(lhs.runtime_instance == rhs.runtime_instance);
    REQUIRE(lhs.node == rhs.node);
    REQUIRE(lhs.through_journal_sequence == rhs.through_journal_sequence);
    REQUIRE(lhs.frontier_time == rhs.frontier_time);
    REQUIRE(lhs.perspective == rhs.perspective);
    REQUIRE(lhs.freshness.perspective_recorded_journal_sequence ==
            rhs.freshness.perspective_recorded_journal_sequence);
    REQUIRE(lhs.freshness.perspective_recorded_at ==
            rhs.freshness.perspective_recorded_at);
    REQUIRE(lhs.freshness.age_at_frontier ==
            rhs.freshness.age_at_frontier);
    REQUIRE(lhs.frame_source == rhs.frame_source);
    REQUIRE(lhs.delivered_events.size() == rhs.delivered_events.size());
    for (std::size_t index = 0; index < lhs.delivered_events.size(); ++index) {
        REQUIRE(lhs.delivered_events[index].same_evidence(
            rhs.delivered_events[index]));
    }
}

void require_same_reconstruction(
    const SystemReconstruction& lhs,
    const SystemReconstruction& rhs) {
    REQUIRE(lhs.frontier.runtime_instance == rhs.frontier.runtime_instance);
    REQUIRE(lhs.frontier.through_journal_sequence ==
            rhs.frontier.through_journal_sequence);
    REQUIRE(lhs.frontier.frontier_time == rhs.frontier.frontier_time);
    REQUIRE(lhs.requested_nodes == rhs.requested_nodes);
    REQUIRE(lhs.coverage == rhs.coverage);
    REQUIRE(lhs.consistency == rhs.consistency);
    REQUIRE(lhs.confidence == rhs.confidence);
    REQUIRE(lhs.represented_nodes.size() == rhs.represented_nodes.size());
    for (std::size_t index = 0; index < lhs.represented_nodes.size(); ++index) {
        require_same_historical_perspective(
            lhs.represented_nodes[index], rhs.represented_nodes[index]);
    }
    REQUIRE(lhs.unreachable_nodes.size() == rhs.unreachable_nodes.size());
    for (std::size_t index = 0; index < lhs.unreachable_nodes.size(); ++index) {
        REQUIRE(lhs.unreachable_nodes[index].node ==
                rhs.unreachable_nodes[index].node);
        REQUIRE(lhs.unreachable_nodes[index].reason ==
                rhs.unreachable_nodes[index].reason);
    }
}

TypedPayload inspected_state(
    const DeterministicRuntime& runtime,
    const NodeId& node) {
    const auto inspection = inspect_runtime(runtime);
    const auto* state = inspection.find_node(node);
    REQUIRE(state != nullptr);
    return state->state;
}

Revision inspected_revision(
    const DeterministicRuntime& runtime,
    const NodeId& node) {
    const auto inspection = inspect_runtime(runtime);
    const auto* state = inspection.find_node(node);
    REQUIRE(state != nullptr);
    return state->revision;
}

SystemDefinition single_node_definition(std::string node) {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{node}, "test-node", std::nullopt, SchemaId{"state"}, 1});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{std::move(node)}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});
    return definition;
}

SystemDefinition colliding_link_definition() {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"state"}, 1});
    definition.ports.push_back(
        {PortId{"source-in"}, NodeId{"source"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});
    definition.ports.push_back(
        {PortId{"a"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false, false});
    definition.ports.push_back(
        {PortId{"a\nb"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false, false});
    definition.ports.push_back(
        {PortId{"b\nc"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false, false});
    definition.ports.push_back(
        {PortId{"c"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, false});
    definition.links.push_back(
        {LinkId{"allowed"}, PortId{"a"}, PortId{"b\nc"}});
    return definition;
}

SystemDefinition forwarding_definition() {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"state"}, 1});
    definition.ports.push_back(
        {PortId{"source-in"}, NodeId{"source"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});
    definition.ports.push_back(
        {PortId{"source-out"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false, false});
    definition.ports.push_back(
        {PortId{"sink-in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false, false});
    definition.links.push_back(
        {LinkId{"source-sink"}, PortId{"source-out"}, PortId{"sink-in"}});
    return definition;
}

SystemDefinition alternate_forwarding_definition() {
    auto definition = forwarding_definition();
    definition.ports.push_back(
        {PortId{"source-out-alternate"}, NodeId{"source"},
         PortDirection::output, SchemaId{"text"}, 1, false, false, false,
         false, false});
    definition.links.push_back(
        {LinkId{"source-sink-alternate"}, PortId{"source-out-alternate"},
         PortId{"sink-in"}});
    return definition;
}

SystemDefinition two_ingress_definition() {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"a"}, "test-node", std::nullopt, SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"b"}, "test-node", std::nullopt, SchemaId{"state"}, 1});
    definition.ports.push_back(
        {PortId{"a-in"}, NodeId{"a"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});
    definition.ports.push_back(
        {PortId{"b-in"}, NodeId{"b"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});
    return definition;
}

void renumber_journal(std::vector<JournalRecord>& records) {
    for (std::size_t index = 0; index < records.size(); ++index) {
        records[index].journal_sequence = index + 1;
    }
}

class RecordingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        auto state = input.local_state.as_string();
        if (!state.empty()) {
            state += ",";
        }
        state += input.delivered_messages.front().payload.as_string();
        output.next_state =
            TypedPayload::from_string(SchemaId{"state"}, std::move(state));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }

};

class IdentityFreeBehavior final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, input.delivered_messages.empty()
                                    ? "untouched"
                                    : input.delivered_messages.front()
                                          .payload.as_string());
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class CountingNode final : public INodeBehavior {
public:
    explicit CountingNode(std::shared_ptr<std::size_t> calls)
        : m_calls(std::move(calls)) {}

    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        ++*m_calls;
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, input.local_state.as_string());
        return Result<NodeTransitionOutput>::success(std::move(output));
    }

private:
    std::shared_ptr<std::size_t> m_calls;
};

class InvalidOutputNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput&) const override {
        NodeTransitionOutput output;
        output.next_state =
            TypedPayload::from_string(SchemaId{"state"}, "changed");
        SignalDraft invalid_signal;
        invalid_signal.source_port = PortId{"out"};
        invalid_signal.destination = NodeId{"missing"};
        invalid_signal.destination_port = PortId{"in"};
        invalid_signal.payload =
            TypedPayload::from_string(SchemaId{"text"}, "bad");
        output.outgoing.push_back(std::move(invalid_signal));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class PerspectiveRecordingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, input.perspective.id.value());
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class PerspectiveFactOrderNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, input.perspective.facts.front().as_string());
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class PerspectiveTimeNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, std::to_string(input.perspective.valid_at) +
                                   ":" + std::to_string(input.transition_time));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ReentrantNode final : public INodeBehavior {
public:
    explicit ReentrantNode(DeterministicRuntime* runtime) : m_runtime(runtime) {}
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput&) const override {
        NodeTransitionOutput output;
        const auto submit = m_runtime->submit(SignalDraft{});
        const auto step = m_runtime->step();
        const auto run = m_runtime->run_until_idle();
        const auto snapshot = m_runtime->snapshot();
        const auto pause = m_runtime->pause();
        const auto resume = m_runtime->resume();
        const auto advance = m_runtime->advance_time(1);
        const auto advance_to = m_runtime->advance_time_to(1);
        const auto perspective =
            m_runtime->set_perspective(NodeId{"reentrant"}, {});
        const auto restore = m_runtime->restore(RuntimeSnapshot{});
        const auto inspection = m_runtime->inspect();
        const auto reconstruction = m_runtime->reconstruct_system(
            {NodeId{"reentrant"}}, 1);
        output.next_state = TypedPayload::from_string(
            SchemaId{"state"}, submit || step || run || snapshot || pause ||
                                   resume || advance || advance_to ||
                                   perspective || restore || inspection ||
                                   reconstruction
                               ? "unsafe"
                               : "blocked");
        return Result<NodeTransitionOutput>::success(std::move(output));
    }

private:
    DeterministicRuntime* m_runtime;
};

class SchemaChangingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput&) const override {
        NodeTransitionOutput output;
        output.next_state =
            TypedPayload::from_string(SchemaId{"other-state"}, "changed");
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ForwardingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        SignalDraft draft;
        draft.source_port = PortId{"source-out"};
        draft.destination = NodeId{"sink"};
        draft.destination_port = PortId{"sink-in"};
        draft.payload = input.delivered_messages.front().payload;
        output.outgoing.push_back(std::move(draft));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ContributionNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.contribution_drafts.push_back(
            TypedPayload::from_string(SchemaId{"text"}, "draft"));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ActionIntentNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        ActionIntentDraft draft;
        draft.kind = ActionKindId{"test.effect"};
        draft.idempotency_key = IdempotencyKey{"effect-1"};
        draft.request =
            TypedPayload::from_string(SchemaId{"text"}, "intent");
        output.action_intent_drafts.push_back(std::move(draft));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class MalformedActionIntentNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        ActionIntentDraft draft;
        draft.kind = ActionKindId{"test.effect"};
        draft.request =
            TypedPayload::from_string(SchemaId{"text"}, "intent");
        output.action_intent_drafts.push_back(std::move(draft));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class DuplicateActionIntentNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        for (const auto* value : {"first", "second"}) {
            ActionIntentDraft draft;
            draft.kind = ActionKindId{"test.effect"};
            draft.idempotency_key = IdempotencyKey{"same-logical-effect"};
            draft.request =
                TypedPayload::from_string(SchemaId{"text"}, value);
            output.action_intent_drafts.push_back(std::move(draft));
        }
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class OversizedActionIntentNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        ActionIntentDraft draft;
        draft.kind = ActionKindId{"test.effect"};
        draft.idempotency_key = IdempotencyKey{"large-logical-effect"};
        draft.request = TypedPayload::from_string(
            SchemaId{"text"},
            std::string(input.budget.max_action_intent_payload_bytes + 1,
                        'x'));
        output.action_intent_drafts.push_back(std::move(draft));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class CollidingLinkNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        SignalDraft draft;
        draft.source_port = PortId{"a\nb"};
        draft.destination = NodeId{"sink"};
        draft.destination_port = PortId{"c"};
        draft.payload = input.delivered_messages.front().payload;
        output.outgoing.push_back(std::move(draft));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ThrowingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput&) const override {
        throw std::runtime_error{"boom"};
    }
};

class BadAllocNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput&) const override {
        throw std::bad_alloc{};
    }
};

class FixedClock final : public IClock {
public:
    explicit FixedClock(LogicalTime time) : m_time(time) {}
    LogicalTime now() const noexcept override { return m_time; }

private:
    LogicalTime m_time{0};
};

SignalDraft input_to(
    std::string node,
    std::string value,
    std::optional<LogicalTime> at = std::nullopt,
    std::string port = "in") {
    SignalDraft draft;
    draft.destination = NodeId{std::move(node)};
    draft.destination_port = PortId{std::move(port)};
    draft.payload =
        TypedPayload::from_string(SchemaId{"text"}, std::move(value));
    draft.deliver_at = at;
    return draft;
}

DeterministicRuntime clock_runtime(
    std::string id, std::shared_ptr<IClock> clock) {
    DeterministicRuntime runtime{
        checked_definition(single_node_definition("recorder")),
        RuntimeInstanceId{std::move(id)}, std::move(clock)};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    return runtime;
}

bool rejects_clock_binding(const std::shared_ptr<ManualClock>& clock) {
    try {
        auto duplicate = clock_runtime("duplicate-clock-owner", clock);
        (void)duplicate;
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE("action intent contracts preserve proposal and host boundaries") {
    ActionIntentDraft draft;
    draft.kind = ActionKindId{"tool.write"};
    draft.idempotency_key = IdempotencyKey{"logical-effect-1"};
    draft.request =
        TypedPayload::from_string(SchemaId{"tool-request"}, "payload");
    REQUIRE(draft.valid());

    ActionIntent intent;
    intent.id = ActionIntentId{"intent-1"};
    intent.requester = NodeId{"planner"};
    intent.requested_by =
        {RuntimeInstanceId{"runtime-a"}, std::nullopt, EventId{"event-1"},
         1, TraceId{"trace-1"}};
    intent.draft = draft;
    REQUIRE(intent.valid());
    intent.draft.idempotency_key = IdempotencyKey{};
    REQUIRE(!intent.valid());

    intent.draft = draft;
    intent.draft.request.bytes.clear();
    REQUIRE(!intent.valid());
}

TEST_CASE("node registration separates identity from behavior execution") {
    auto definition = checked_definition(single_node_definition("registered"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"registration-test"},
        std::make_shared<ManualClock>()};

    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"registered"},
                         std::make_unique<IdentityFreeBehavior>()},
        TypedPayload::from_string(SchemaId{"state"}, "initial")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("registered", "advanced")));
    REQUIRE(runtime.run_until_idle());
    REQUIRE(inspected_state(runtime, NodeId{"registered"}).as_string() ==
            "advanced");

    const auto inspection = inspect_runtime(runtime);
    REQUIRE(!inspection.journal_records.empty());
    REQUIRE(inspection.find_node(NodeId{"registered"}) != nullptr);

    auto pair_definition = checked_definition(two_ingress_definition());
    DeterministicRuntime pair_runtime{
        std::move(pair_definition), RuntimeInstanceId{"registration-pair"},
        std::make_shared<ManualClock>()};
    REQUIRE(pair_runtime.register_node(
        NodeRegistration{NodeId{"a"}, std::make_unique<IdentityFreeBehavior>()},
        TypedPayload::from_string(SchemaId{"state"}, "a0")));
    REQUIRE(pair_runtime.register_node(
        NodeRegistration{NodeId{"b"}, std::make_unique<IdentityFreeBehavior>()},
        TypedPayload::from_string(SchemaId{"state"}, "b0")));
    seal_runtime(pair_runtime);
    REQUIRE(pair_runtime.submit(input_to("a", "a1", 0, "a-in")));
    REQUIRE(pair_runtime.submit(input_to("b", "b1", 0, "b-in")));
    REQUIRE(pair_runtime.run_until_idle());
    REQUIRE(inspected_state(pair_runtime, NodeId{"a"}).as_string() == "a1");
    REQUIRE(inspected_state(pair_runtime, NodeId{"b"}).as_string() == "b1");
}

TEST_CASE("runtime rejects unsupported message budgets before callback") {
    auto definition = checked_definition(single_node_definition("guarded"));
    auto calls = std::make_shared<std::size_t>(0);
    ExecutionBudget budget;
    budget.max_messages = 2;
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"budget-admission-test"},
        std::make_shared<ManualClock>(), budget};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"guarded"},
                         std::make_unique<CountingNode>(calls)},
        TypedPayload::from_string(SchemaId{"state"}, "initial")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("guarded", "work")));

    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(step.value().rejection->code == FailureCode::invalid_argument);
    REQUIRE(*calls == 0);
    REQUIRE(inspected_state(runtime, NodeId{"guarded"}).as_string() ==
            "initial");
    const auto inspection = inspect_runtime(runtime);
    REQUIRE(inspection.journal_records.back().kind ==
            JournalKind::transition_rejected);
    REQUIRE(inspection.journal_records.back().detail.find(
                "exactly one message") != std::string::npos);
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    const auto playback = runtime.replay(snapshot.value(), ReplayMode::playback);
    REQUIRE(playback);
    REQUIRE(playback.value().frame.journal_records ==
            inspection.journal_records);
}

TEST_CASE("manual clock binding survives moves and releases on destruction or failure") {
    const auto clock = std::make_shared<ManualClock>(7);
    bool invalid_id_rejected = false;
    try {
        DeterministicRuntime invalid{
            checked_definition(single_node_definition("recorder")),
            RuntimeInstanceId{}, clock};
    } catch (const std::invalid_argument&) {
        invalid_id_rejected = true;
    }
    REQUIRE(invalid_id_rejected);

    auto source = clock_runtime("move-clock-owner", clock);
    REQUIRE(rejects_clock_binding(clock));
    {
        auto moved = std::move(source);
        REQUIRE(rejects_clock_binding(clock));
        REQUIRE(moved.advance_time_to(11));
        REQUIRE(clock->now() == 11);
    }
    // The moved-from runtime still lives but no longer owns this clock.
    auto reacquired = clock_runtime("reacquired-clock-owner", clock);
    REQUIRE(reacquired.advance_time_to(13));
    REQUIRE(clock->now() == 13);
}

TEST_CASE("runtime move assignment releases its old clock and transfers the new binding") {
    const auto old_clock = std::make_shared<ManualClock>(3);
    const auto new_clock = std::make_shared<ManualClock>(9);
    auto destination = clock_runtime("old-clock-owner", old_clock);
    auto source = clock_runtime("new-clock-owner", new_clock);
    destination = std::move(source);
    auto old_reacquired = clock_runtime("old-clock-reacquired", old_clock);
    REQUIRE(old_reacquired.advance_time_to(4));
    REQUIRE(rejects_clock_binding(new_clock));
    REQUIRE(destination.advance_time_to(12));
    REQUIRE(old_clock->now() == 4);
    REQUIRE(new_clock->now() == 12);

    std::weak_ptr<ManualClock> replaced_lifetime;
    {
        auto only_owner = std::make_shared<ManualClock>(1);
        replaced_lifetime = only_owner;
        auto replacement = clock_runtime("last-clock-reference", only_owner);
        only_owner.reset();
        auto fresh = clock_runtime("replacement-clock", std::make_shared<ManualClock>(5));
        replacement = std::move(fresh);
        REQUIRE(replaced_lifetime.expired());
        REQUIRE(replacement.advance_time_to(6));
    }
}

TEST_CASE("restoring an independent runtime cannot rewind another runtime clock") {
    const auto shared = std::make_shared<ManualClock>(0);
    std::optional<RuntimeSnapshot> checkpoint_b;
    {
        auto original_b = clock_runtime("clock-B", shared);
        const auto snapshot = original_b.snapshot();
        REQUIRE(snapshot);
        checkpoint_b = snapshot.value();
        REQUIRE(original_b.advance_time_to(10));
    }
    // Original B has been destroyed; A and replacement B have distinct live IDs.
    std::optional<RuntimeSnapshot> checkpoint_a;
    {
        auto a = clock_runtime("clock-A", shared);
        REQUIRE(a.submit(input_to("recorder", "at10")));
        const auto before = inspect_runtime(a);
        REQUIRE(rejects_clock_binding(shared));
        require_same_frame(before, inspect_runtime(a));

        const auto independent = std::make_shared<ManualClock>(10);
        auto b = clock_runtime("clock-B", independent);
        REQUIRE(b.restore(*checkpoint_b));
        REQUIRE(independent->now() == 0);
        REQUIRE(shared->now() == 10);
        require_same_frame(before, inspect_runtime(a));

        const auto copied = std::make_shared<ManualClock>(*shared);
        auto c = clock_runtime("clock-C", copied);
        REQUIRE(c.advance_time_to(20));
        REQUIRE(copied->now() == 20);
        REQUIRE(shared->now() == 10);

        REQUIRE(a.submit(input_to("recorder", "still10")));
        const auto snapshot = a.snapshot();
        REQUIRE(snapshot);
        checkpoint_a = snapshot.value();
        const auto live = inspect_runtime(a);
        const auto playback = a.replay(*checkpoint_a, ReplayMode::playback);
        REQUIRE(playback);
        REQUIRE(playback.value().frame.journal_records == live.journal_records);
        require_same_frame(live, inspect_runtime(a));
    }
    auto restored_a = clock_runtime("clock-A", std::make_shared<ManualClock>());
    REQUIRE(restored_a.restore(*checkpoint_a));
    REQUIRE(inspect_runtime(restored_a).logical_time == 10);
    REQUIRE(inspect_runtime(restored_a).journal_records == checkpoint_a->journal_records);
    REQUIRE(restored_a.resume());
    REQUIRE(restored_a.run_until_idle());
    REQUIRE(inspected_state(restored_a, NodeId{"recorder"}).as_string() == "at10,still10");
}

TEST_CASE("host-managed nonmanual clocks retain their existing sharing semantics") {
    const auto fixed = std::make_shared<FixedClock>(17);
    auto first = clock_runtime("fixed-clock-A", fixed);
    auto second = clock_runtime("fixed-clock-B", fixed);
    REQUIRE(inspect_runtime(first).logical_time == 17);
    REQUIRE(inspect_runtime(second).logical_time == 17);
    REQUIRE(!first.advance_time_to(18));
    REQUIRE(!second.snapshot());
}

TEST_CASE("runtime uses logical time and deterministic enqueue order") {
    auto clock = std::make_shared<ManualClock>(10);
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(runtime.submit(input_to("recorder", "later", 20)));
    REQUIRE(runtime.submit(input_to("recorder", "first", 10)));
    REQUIRE(runtime.submit(input_to("recorder", "second", 10)));
    REQUIRE(runtime.run_until_idle());
    REQUIRE(inspected_state(runtime, NodeId{"recorder"}).as_string() ==
            "first,second");
    REQUIRE(inspect_runtime(runtime).pending_signals.size() == 1);

    REQUIRE(runtime.advance_time_to(20));
    REQUIRE(runtime.run_until_idle());
    REQUIRE(inspected_state(runtime, NodeId{"recorder"}).as_string() ==
            "first,second,later");
}

TEST_CASE("runtime instance identity is explicit and recoverable") {
    auto rejected_definition =
        checked_definition(single_node_definition("recorder"));
    bool rejected_empty_identity = false;
    try {
        DeterministicRuntime invalid_runtime{
            std::move(rejected_definition), RuntimeInstanceId{},
            std::make_shared<ManualClock>()};
        (void)invalid_runtime;
    } catch (const std::invalid_argument&) {
        rejected_empty_identity = true;
    }
    REQUIRE(rejected_empty_identity);

    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-a"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.runtime_instance() == RuntimeInstanceId{"runtime-a"});
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "one")));
    REQUIRE(runtime.run_until_idle());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().runtime_instance == RuntimeInstanceId{"runtime-a"});
    REQUIRE(!snapshot.value().journal_records.empty());
    for (const auto& record : snapshot.value().journal_records) {
        REQUIRE(record.runtime_instance == RuntimeInstanceId{"runtime-a"});
    }

    auto resumed_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime resumed{
        std::move(resumed_definition), RuntimeInstanceId{"runtime-a"},
        std::make_shared<ManualClock>()};
    REQUIRE(resumed.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(resumed);
    REQUIRE(resumed.restore(snapshot.value()));
    REQUIRE(resumed.runtime_instance() == RuntimeInstanceId{"runtime-a"});
    REQUIRE(inspect_runtime(resumed).runtime_instance ==
            RuntimeInstanceId{"runtime-a"});
}

TEST_CASE("restore rejects a different runtime instance atomically") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-a"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "one")));
    REQUIRE(runtime.run_until_idle());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    const auto before = inspect_runtime(runtime);

    auto wrong_instance = snapshot.value();
    wrong_instance.runtime_instance = RuntimeInstanceId{"runtime-b"};
    REQUIRE(!runtime.restore(wrong_instance));

    auto wrong_record = snapshot.value();
    wrong_record.journal_records.front().runtime_instance =
        RuntimeInstanceId{"runtime-b"};
    REQUIRE(!runtime.restore(wrong_record));

    const auto after = inspect_runtime(runtime);
    REQUIRE(after.runtime_instance == before.runtime_instance);
    REQUIRE(after.logical_time == before.logical_time);
    REQUIRE(after.node_states.front().state == before.node_states.front().state);
    REQUIRE(semantic_journal(after.journal_records) ==
            semantic_journal(before.journal_records));
}

TEST_CASE("historical perspective hides deliveries beyond its frontier") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-history"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    PermittedPerspective first;
    first.id = PerspectiveId{"first"};
    first.owner = NodeId{"recorder"};
    first.accessible_nodes = {NodeId{"recorder"}};
    first.facts = {TypedPayload::from_string(SchemaId{"text"}, "known-first")};
    REQUIRE(runtime.set_perspective(NodeId{"recorder"}, first));
    REQUIRE(runtime.submit(input_to("recorder", "later", 10)));

    const auto accepted = inspect_runtime(runtime);
    const auto accepted_frontier =
        accepted.journal_records.back().journal_sequence;
    const auto before_delivery = runtime.historical_perspective(
        NodeId{"recorder"}, accepted_frontier);
    REQUIRE(before_delivery);
    REQUIRE(before_delivery.value().runtime_instance ==
            RuntimeInstanceId{"runtime-history"});
    REQUIRE(before_delivery.value().perspective.id == PerspectiveId{"first"});
    REQUIRE(before_delivery.value().delivered_events.empty());
    REQUIRE(before_delivery.value().frame_source ==
            ReconstructionFrameSource::runtime_journal);
    REQUIRE(before_delivery.value()
                .freshness.perspective_recorded_journal_sequence == 2);
    REQUIRE(before_delivery.value().freshness.perspective_recorded_at == 0);
    REQUIRE(before_delivery.value().freshness.age_at_frontier == 0);

    REQUIRE(runtime.advance_time_to(10));
    REQUIRE(runtime.run_until_idle());
    const auto delivered = inspect_runtime(runtime);
    const auto delivered_frontier =
        delivered.journal_records.back().journal_sequence;

    PermittedPerspective second = first;
    second.id = PerspectiveId{"second"};
    second.facts = {
        TypedPayload::from_string(SchemaId{"text"}, "known-second")};
    second.valid_at = 10;
    REQUIRE(runtime.set_perspective(NodeId{"recorder"}, second));

    const auto stable_earlier_view = runtime.historical_perspective(
        NodeId{"recorder"}, accepted_frontier);
    REQUIRE(stable_earlier_view);
    REQUIRE(stable_earlier_view.value().perspective.id ==
            PerspectiveId{"first"});
    REQUIRE(stable_earlier_view.value().delivered_events.empty());

    const auto after_delivery = runtime.historical_perspective(
        NodeId{"recorder"}, delivered_frontier);
    REQUIRE(after_delivery);
    REQUIRE(after_delivery.value().perspective.id == PerspectiveId{"first"});
    REQUIRE(after_delivery.value().delivered_events.size() == 1);
    REQUIRE(after_delivery.value().freshness.perspective_recorded_at == 0);
    REQUIRE(after_delivery.value().freshness.age_at_frontier == 10);
    const RuntimeEventRef delivered_event{
        RuntimeInstanceId{"runtime-history"}, std::nullopt,
        EventId{"event-1"}, 1, TraceId{"trace-1"}};
    const auto& observed = after_delivery.value().delivered_events.front();
    REQUIRE(observed.valid());
    REQUIRE(observed.identity() == delivered_event.identity());
    REQUIRE(observed.same_evidence(delivered_event));

    const auto singleton_reconstruction = runtime.reconstruct_system(
        {NodeId{"recorder"}}, delivered_frontier);
    REQUIRE(singleton_reconstruction);
    REQUIRE(singleton_reconstruction.value().represented_nodes.size() == 1);
    require_same_historical_perspective(
        after_delivery.value(),
        singleton_reconstruction.value().represented_nodes.front());

    auto replica_enriched = delivered_event;
    replica_enriched.replica = ReplicaId{"replica-a"};
    REQUIRE(replica_enriched.valid());
    REQUIRE(replica_enriched.identity() == delivered_event.identity());
    REQUIRE(!replica_enriched.same_evidence(delivered_event));

    const auto current_frontier =
        inspect_runtime(runtime).journal_records.back().journal_sequence;
    const auto current = runtime.historical_perspective(
        NodeId{"recorder"}, current_frontier);
    REQUIRE(current);
    REQUIRE(current.value().perspective.id == PerspectiveId{"second"});
    REQUIRE(current.value().freshness.perspective_recorded_at == 10);
    REQUIRE(current.value().freshness.age_at_frontier == 0);
    REQUIRE(!runtime.historical_perspective(NodeId{"recorder"}, 0));
    REQUIRE(!runtime.historical_perspective(
        NodeId{"recorder"}, current_frontier + 1));
    REQUIRE(!runtime.historical_perspective(
        NodeId{"missing"}, current_frontier));
}

TEST_CASE("historical perspective rejects unrepresentable age") {
    auto clock = std::make_shared<ManualClock>(
        std::numeric_limits<LogicalTime>::max());
    auto definition = checked_definition(single_node_definition("extreme"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-extreme"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"extreme"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    PermittedPerspective perspective;
    perspective.id = PerspectiveId{"extreme"};
    perspective.owner = NodeId{"extreme"};
    perspective.accessible_nodes = {NodeId{"extreme"}};
    perspective.valid_at = 0;
    REQUIRE(runtime.set_perspective(NodeId{"extreme"}, perspective));
    const auto inspection = runtime.inspect();
    REQUIRE(inspection);
    const auto representable = runtime.historical_perspective(
        NodeId{"extreme"}, inspection.value().journal_records.back().journal_sequence);
    REQUIRE(representable);
    REQUIRE(representable.value().freshness.age_at_frontier ==
            std::numeric_limits<LogicalTime>::max());

    perspective.id = PerspectiveId{"unrepresentable"};
    perspective.valid_at = std::numeric_limits<LogicalTime>::min();
    REQUIRE(runtime.set_perspective(NodeId{"extreme"}, perspective));
    const auto latest = runtime.inspect();
    REQUIRE(latest);
    const auto projected = runtime.historical_perspective(
        NodeId{"extreme"}, latest.value().journal_records.back().journal_sequence);
    REQUIRE(!projected);
    REQUIRE(projected.error().code == FailureCode::validation_failed);
}

TEST_CASE("system reconstruction reports exact historical coverage") {
    auto definition = checked_definition(two_ingress_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-reconstruction"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"a"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"b"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    const auto before = inspect_runtime(runtime);
    REQUIRE(before.journal_records.size() == 2);

    const auto incomplete = runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"b"}}, 1);
    REQUIRE(incomplete);
    REQUIRE(incomplete.value().frontier.runtime_instance ==
            RuntimeInstanceId{"runtime-reconstruction"});
    REQUIRE(incomplete.value().frontier.through_journal_sequence == 1);
    const std::vector<NodeId> requested{NodeId{"a"}, NodeId{"b"}};
    REQUIRE(incomplete.value().requested_nodes == requested);
    REQUIRE(incomplete.value().coverage == ReconstructionCoverage::incomplete);
    REQUIRE(incomplete.value().consistency ==
            ReconstructionConsistency::not_assessed);
    REQUIRE(incomplete.value().confidence ==
            ReconstructionConfidence::not_assessed);
    REQUIRE(incomplete.value().represented_nodes.size() == 1);
    REQUIRE(incomplete.value().represented_nodes.front().node == NodeId{"a"});
    REQUIRE(incomplete.value().represented_nodes.front().frame_source ==
            ReconstructionFrameSource::runtime_journal);
    REQUIRE(incomplete.value().represented_nodes.front()
                .freshness.perspective_recorded_journal_sequence == 1);
    REQUIRE(incomplete.value().unreachable_nodes.size() == 1);
    REQUIRE(incomplete.value().unreachable_nodes.front().node == NodeId{"b"});
    REQUIRE(incomplete.value().unreachable_nodes.front().reason ==
            ReconstructionUnreachableReason::
                no_admissible_frame_at_frontier);

    const auto complete = runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"b"}}, 2);
    REQUIRE(complete);
    REQUIRE(complete.value().coverage == ReconstructionCoverage::complete);
    REQUIRE(complete.value().represented_nodes.size() == 2);
    REQUIRE(complete.value().represented_nodes[0].node == NodeId{"a"});
    REQUIRE(complete.value().represented_nodes[1].node == NodeId{"b"});
    REQUIRE(complete.value().unreachable_nodes.empty());

    const auto permuted = runtime.reconstruct_system(
        {NodeId{"b"}, NodeId{"a"}}, 2);
    REQUIRE(permuted);
    require_same_reconstruction(complete.value(), permuted.value());

    const auto empty_scope = runtime.reconstruct_system({}, 2);
    REQUIRE(!empty_scope);
    REQUIRE(empty_scope.error().code == FailureCode::validation_failed);
    const auto duplicate_scope = runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"a"}}, 2);
    REQUIRE(!duplicate_scope);
    REQUIRE(duplicate_scope.error().code == FailureCode::validation_failed);
    const auto unknown_scope = runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"missing"}}, 2);
    REQUIRE(!unknown_scope);
    REQUIRE(unknown_scope.error().code == FailureCode::not_found);
    REQUIRE(!runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"b"}}, 0));
    REQUIRE(!runtime.reconstruct_system(
        {NodeId{"a"}, NodeId{"b"}}, 3));

    const auto after = inspect_runtime(runtime);
    require_same_frame(before, after);
}

TEST_CASE("runtime requires the declared node state schema") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};

    const auto registration = runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"text"}, "wrong-state"));
    REQUIRE(!registration);
    REQUIRE(registration.error().code == FailureCode::schema_mismatch);
}

TEST_CASE("runtime rejects empty supplied signal identities") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    auto empty_trace = input_to("recorder", "trace");
    empty_trace.trace = TraceId{};
    REQUIRE(!runtime.submit(std::move(empty_trace)));

    auto empty_cause = input_to("recorder", "cause");
    empty_cause.cause = EventId{};
    REQUIRE(!runtime.submit(std::move(empty_cause)));

    auto future_cause = input_to("recorder", "future-cause");
    future_cause.cause = EventId{"event-2"};
    REQUIRE(!runtime.submit(std::move(future_cause)));

    const auto accepted = runtime.submit(input_to("recorder", "accepted"));
    REQUIRE(accepted);
    REQUIRE(accepted.value() == EventId{"event-1"});
}

TEST_CASE("runtime snapshots remain restorable after clock operations") {
    auto clock = std::make_shared<ManualClock>(10);
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(!runtime.advance_time(-5));
    REQUIRE(clock->now() == 10);
    REQUIRE(runtime.advance_time_to(15));
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(runtime.restore(snapshot.value()));
}

TEST_CASE("restore rejects forged or causally incomplete pending signals") {
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "pending", 0, "source-in")));
    REQUIRE(runtime.step());

    const auto internal_snapshot = runtime.snapshot();
    REQUIRE(internal_snapshot);
    REQUIRE(internal_snapshot.value().pending_signals.size() == 1);
    auto orphan = internal_snapshot.value();
    orphan.pending_signals.front().cause.reset();
    REQUIRE(!runtime.restore(orphan));
    REQUIRE(!runtime.replay(orphan, ReplayMode::playback));

    auto missing_origin = internal_snapshot.value();
    missing_origin.pending_signals.front().origin = NodeId{};
    REQUIRE(!runtime.replay(missing_origin, ReplayMode::playback));

    auto missing_source_port = internal_snapshot.value();
    missing_source_port.pending_signals.front().source_port = PortId{};
    REQUIRE(!runtime.replay(missing_source_port, ReplayMode::playback));

    auto forged = internal_snapshot.value();
    forged.pending_signals.front().event_id = EventId{"forged-id"};
    REQUIRE(!runtime.restore(forged));

    auto future_acceptance = internal_snapshot.value();
    future_acceptance.pending_signals.front().accepted_at =
        future_acceptance.logical_time + 1;
    REQUIRE(!runtime.restore(future_acceptance));
}

TEST_CASE("explicit logical delivery time zero is preserved") {
    auto clock = std::make_shared<ManualClock>(10);
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(runtime.submit(input_to("recorder", "at-five", 5)));
    REQUIRE(runtime.submit(input_to("recorder", "at-zero", 0)));
    REQUIRE(runtime.run_until_idle());
    REQUIRE(inspected_state(runtime, NodeId{"recorder"}).as_string() ==
            "at-zero,at-five");
}

TEST_CASE("runtime rejects oversized initial and restored state") {
    const std::string oversized(ExecutionBudget{}.max_state_bytes + 1, 'x');
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    const auto registration = runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, oversized));
    REQUIRE(!registration);
    REQUIRE(registration.error().code == FailureCode::budget_exceeded);

    auto restored_definition = checked_definition(single_node_definition("restored"));
    DeterministicRuntime restored_runtime{
        std::move(restored_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(restored_runtime.register_node(
        NodeRegistration{NodeId{"restored"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(restored_runtime);
    const auto snapshot = restored_runtime.snapshot();
    REQUIRE(snapshot);
    auto oversized_snapshot = snapshot.value();
    oversized_snapshot.node_states.front().state =
        TypedPayload::from_string(SchemaId{"state"}, oversized);
    REQUIRE(!restored_runtime.restore(oversized_snapshot));
}

TEST_CASE("configured large transition state survives snapshot resume") {
    ExecutionBudget budget;
    budget.max_state_bytes = 2097152;
    budget.max_signal_payload_bytes = 2097152;
    DeterministicRuntime source{
        checked_definition(single_node_definition("recorder")),
        RuntimeInstanceId{"runtime-state-budget"},
        std::make_shared<ManualClock>(17), budget};
    REQUIRE(source.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(source);
    REQUIRE(source.submit(input_to("recorder", std::string(1048577, 'x'))));
    const auto step = source.step();
    REQUIRE(step);
    REQUIRE(step.value().committed);
    REQUIRE(inspected_state(source, NodeId{"recorder"}).bytes.size() == 1048577);
    const auto checkpoint = source.snapshot();
    REQUIRE(checkpoint);

    DeterministicRuntime resumed{
        checked_definition(single_node_definition("recorder")),
        RuntimeInstanceId{"runtime-state-budget"},
        std::make_shared<ManualClock>(), budget};
    REQUIRE(resumed.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(resumed);
    REQUIRE(resumed.restore(checkpoint.value()));
    auto expected = inspect_runtime(source);
    expected.paused = true;
    require_same_frame(expected, inspect_runtime(resumed));
}

TEST_CASE("initial state admission uses the configured inclusive byte limit") {
    for (const std::size_t limit : {std::size_t{0}, std::size_t{8},
                                    std::size_t{2097152}}) {
        std::vector<std::size_t> sizes{limit, limit + 1};
        if (limit != 0) {
            sizes.push_back(limit - 1);
        }
        for (const auto size : sizes) {
            ExecutionBudget budget;
            budget.max_state_bytes = limit;
            DeterministicRuntime runtime{
                checked_definition(single_node_definition("recorder")),
                RuntimeInstanceId{"runtime-initial-budget"},
                std::make_shared<ManualClock>(), budget};
            const auto admitted = runtime.register_node(
                NodeRegistration{NodeId{"recorder"},
                                 std::make_unique<RecordingNode>()},
                TypedPayload::from_string(SchemaId{"state"},
                                          std::string(size, 'x')));
            if (size > limit) {
                REQUIRE(!admitted);
                REQUIRE(admitted.error().code == FailureCode::budget_exceeded);
                REQUIRE(runtime.register_node(
                    NodeRegistration{NodeId{"recorder"},
                                     std::make_unique<RecordingNode>()},
                    TypedPayload::from_string(SchemaId{"state"}, "")));
            } else {
                REQUIRE(admitted);
                REQUIRE(inspected_state(runtime, NodeId{"recorder"})
                            .bytes.size() == size);
            }
            seal_runtime(runtime);
            const auto checkpoint = runtime.snapshot();
            REQUIRE(checkpoint);
            REQUIRE(runtime.restore(checkpoint.value()));
        }
    }
}

TEST_CASE("transition state limits agree with restore and replay preparation") {
    for (const std::size_t limit : {std::size_t{0}, std::size_t{8},
                                    std::size_t{2097152}}) {
        std::vector<std::size_t> sizes{limit, limit + 1};
        if (limit != 0) {
            sizes.push_back(limit - 1);
        }
        for (const auto size : sizes) {
            ExecutionBudget budget;
            budget.max_state_bytes = limit;
            // Exercise state rejection independently of the ingress byte policy.
            budget.max_signal_payload_bytes = 2097153;
            DeterministicRuntime source{
                checked_definition(single_node_definition("recorder")),
                RuntimeInstanceId{"runtime-transition-budget"},
                std::make_shared<ManualClock>(17), budget};
            REQUIRE(source.register_node(
                NodeRegistration{NodeId{"recorder"},
                                 std::make_unique<RecordingNode>()},
                TypedPayload::from_string(SchemaId{"state"}, "")));
            seal_runtime(source);
            REQUIRE(source.submit(input_to("recorder", std::string(size, 'x'))));
            const auto step = source.step();
            REQUIRE(step);
            if (size > limit) {
                REQUIRE(!step.value().committed);
                REQUIRE(step.value().rejection);
                REQUIRE(step.value().rejection->code == FailureCode::budget_exceeded);
                REQUIRE(inspected_state(source, NodeId{"recorder"}).bytes.empty());
                REQUIRE(inspected_revision(source, NodeId{"recorder"}) == 0);
                continue;
            }
            REQUIRE(step.value().committed);
            REQUIRE(source.submit(input_to("recorder", "pending", 18)));
            const auto checkpoint = source.snapshot();
            REQUIRE(checkpoint);
            auto expected = inspect_runtime(source);
            expected.paused = true;

            for (const auto mode : {ReplayMode::playback,
                                    ReplayMode::deterministic_reexecution}) {
                DeterministicRuntime target{
                    checked_definition(single_node_definition("recorder")),
                    RuntimeInstanceId{"runtime-transition-budget"},
                    std::make_shared<ManualClock>(3), budget};
                REQUIRE(target.register_node(
                    NodeRegistration{NodeId{"recorder"},
                                     std::make_unique<RecordingNode>()},
                    TypedPayload::from_string(SchemaId{"state"}, "")));
                seal_runtime(target);
                const auto before = inspect_runtime(target);
                const auto replay = target.replay(checkpoint.value(), mode);
                REQUIRE(replay);
                require_same_frame(expected, replay.value().frame);
                if (mode == ReplayMode::playback) {
                    require_same_frame(before, inspect_runtime(target));
                    REQUIRE(target.restore(checkpoint.value()));
                }
                require_same_frame(expected, inspect_runtime(target));
            }

            if (size == 0) {
                continue;
            }
            budget.max_state_bytes = size - 1;
            DeterministicRuntime smaller{
                checked_definition(single_node_definition("recorder")),
                RuntimeInstanceId{"runtime-transition-budget"},
                std::make_shared<ManualClock>(3), budget};
            REQUIRE(smaller.register_node(
                NodeRegistration{NodeId{"recorder"},
                                 std::make_unique<RecordingNode>()},
                TypedPayload::from_string(SchemaId{"state"}, "")));
            seal_runtime(smaller);
            const auto before = inspect_runtime(smaller);
            const auto own_checkpoint = smaller.snapshot();
            REQUIRE(own_checkpoint);
            const auto rejected = smaller.restore(checkpoint.value());
            REQUIRE(!rejected);
            REQUIRE(rejected.error().code == FailureCode::budget_exceeded);
            require_same_frame(before, inspect_runtime(smaller));
            for (const auto mode : {ReplayMode::playback,
                                    ReplayMode::deterministic_reexecution}) {
                const auto replay = smaller.replay(checkpoint.value(), mode);
                REQUIRE(!replay);
                REQUIRE(replay.error().code == FailureCode::budget_exceeded);
                require_same_frame(before, inspect_runtime(smaller));
            }
            REQUIRE(smaller.restore(own_checkpoint.value()));
        }
    }
}

TEST_CASE("semantic journal encoding is not delimiter ambiguous") {
    JournalRecord first;
    first.journal_sequence = 1;
    first.event_id = EventId{"a|b"};
    first.trace_id = TraceId{"c"};
    first.node = NodeId{"node"};

    JournalRecord second = first;
    second.event_id = EventId{"a"};
    second.trace_id = TraceId{"b|c"};

    REQUIRE(semantic_journal({first}) != semantic_journal({second}));

    JournalRecord another_instance = first;
    first.runtime_instance = RuntimeInstanceId{"runtime-a"};
    another_instance.runtime_instance = RuntimeInstanceId{"runtime-b"};
    REQUIRE(semantic_journal({first}) != semantic_journal({another_instance}));
}

TEST_CASE("invalid transition output is rejected atomically") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("invalid"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"invalid"}, std::make_unique<InvalidOutputNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("invalid", "go")));
    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(step.value().progressed);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(inspected_state(runtime, NodeId{"invalid"}).as_string() ==
            "original");
    REQUIRE(inspected_revision(runtime, NodeId{"invalid"}) == 0);
}

TEST_CASE("state schema cannot change without an explicit migration") {
    auto clock = std::make_shared<ManualClock>();
    auto definition =
        checked_definition(single_node_definition("schema-changing"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"schema-changing"}, std::make_unique<SchemaChangingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("schema-changing", "go")));
    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(step.value().rejection->code == FailureCode::schema_mismatch);
    REQUIRE(inspected_state(runtime, NodeId{"schema-changing"}).as_string() ==
            "original");
}

TEST_CASE("snapshot resume rejects rewind and enables fresh reexecution") {
    auto clock = std::make_shared<ManualClock>(7);
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    const auto initial = runtime.snapshot();
    REQUIRE(initial);

    REQUIRE(runtime.submit(input_to("recorder", "a")));
    REQUIRE(runtime.submit(input_to("recorder", "b")));
    REQUIRE(runtime.run_until_idle());
    const auto first_state =
        inspected_state(runtime, NodeId{"recorder"}).as_string();
    const auto first_journal =
        semantic_journal(inspect_runtime(runtime).journal_records);

    const auto live_before = inspect_runtime(runtime);
    REQUIRE(!runtime.restore(initial.value()));
    REQUIRE(inspect_runtime(runtime).journal_records ==
            live_before.journal_records);
    const auto next = runtime.submit(input_to("recorder", "c"));
    REQUIRE(next);
    REQUIRE(next.value() == EventId{"event-3"});

    auto resumed_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime resumed{
        std::move(resumed_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>(7)};
    REQUIRE(resumed.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(resumed);
    REQUIRE(resumed.restore(initial.value()));
    resumed.resume();
    REQUIRE(resumed.submit(input_to("recorder", "a")));
    REQUIRE(resumed.submit(input_to("recorder", "b")));
    REQUIRE(resumed.run_until_idle());
    REQUIRE(inspected_state(resumed, NodeId{"recorder"}).as_string() ==
            first_state);
    REQUIRE(semantic_journal(inspect_runtime(resumed).journal_records) ==
            first_journal);
}

TEST_CASE("playback projects a validated snapshot without mutation") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-replay"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "recorded")));
    const auto checkpoint = runtime.snapshot();
    REQUIRE(checkpoint);
    REQUIRE(runtime.run_until_idle());
    const auto live_before = inspect_runtime(runtime);
    REQUIRE(inspected_state(runtime, NodeId{"recorder"}).as_string() ==
            "recorded");

    const auto playback =
        runtime.replay(checkpoint.value(), ReplayMode::playback);
    REQUIRE(playback);
    REQUIRE(playback.value().mode == ReplayMode::playback);
    REQUIRE(playback.value().frame.runtime_instance ==
            RuntimeInstanceId{"runtime-replay"});
    REQUIRE(playback.value().frame.paused);
    REQUIRE(playback.value().frame.pending_signals.size() == 1);
    REQUIRE(playback.value().frame.pending_signals.front().origin.empty());
    REQUIRE(playback.value().frame.pending_signals.front().source_port.empty());
    REQUIRE(playback.value().frame.node_states.front().state.as_string().empty());

    const auto live_after = inspect_runtime(runtime);
    REQUIRE(live_after.node_states.front().state ==
            live_before.node_states.front().state);
    REQUIRE(semantic_journal(live_after.journal_records) ==
            semantic_journal(live_before.journal_records));

    auto forged = checkpoint.value();
    forged.journal_records.front().runtime_instance =
        RuntimeInstanceId{"forged"};
    REQUIRE(!runtime.replay(forged, ReplayMode::playback));
    REQUIRE(inspected_state(runtime, NodeId{"recorder"}).as_string() ==
            "recorded");

    auto origin_only = checkpoint.value();
    origin_only.pending_signals.front().origin = NodeId{"recorder"};
    REQUIRE(!runtime.replay(origin_only, ReplayMode::playback));

    auto source_port_only = checkpoint.value();
    source_port_only.pending_signals.front().source_port =
        PortId{"recorder-out"};
    REQUIRE(!runtime.replay(source_port_only, ReplayMode::playback));
}

TEST_CASE("replay projects one canonical prepared snapshot") {
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-canonical-replay"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "source")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "sink")));
    seal_runtime(runtime);

    PermittedPerspective perspective;
    perspective.id = PerspectiveId{"source-view"};
    perspective.owner = NodeId{"source"};
    perspective.accessible_nodes = {NodeId{"source"}, NodeId{"sink"}};
    perspective.facts = {
        TypedPayload::from_string(SchemaId{"text"}, "zeta"),
        TypedPayload::from_string(SchemaId{"text"}, "alpha")};
    REQUIRE(runtime.set_perspective(NodeId{"source"}, perspective));
    REQUIRE(runtime.submit(input_to("source", "first", 0, "source-in")));
    REQUIRE(runtime.submit(input_to("source", "second", 0, "source-in")));

    const auto checkpoint = runtime.snapshot();
    REQUIRE(checkpoint);
    REQUIRE(checkpoint.value().node_states.size() == 2);
    REQUIRE(checkpoint.value().pending_signals.size() == 2);

    const auto canonical =
        runtime.replay(checkpoint.value(), ReplayMode::playback);
    REQUIRE(canonical);
    const auto live_before = inspect_runtime(runtime);

    auto reordered = checkpoint.value();
    std::reverse(reordered.node_states.begin(), reordered.node_states.end());
    std::reverse(reordered.pending_signals.begin(),
                 reordered.pending_signals.end());
    for (auto& state : reordered.node_states) {
        if (state.node == NodeId{"source"}) {
            REQUIRE(state.perspective.facts.size() == 2);
            std::swap(state.perspective.facts[0],
                      state.perspective.facts[1]);
            REQUIRE(state.perspective.accessible_nodes.size() == 2);
            std::swap(state.perspective.accessible_nodes[0],
                      state.perspective.accessible_nodes[1]);
        }
    }
    for (auto& record : reordered.journal_records) {
        if (record.kind == JournalKind::perspective_updated &&
            record.node == NodeId{"source"}) {
            REQUIRE(record.perspective);
            REQUIRE(record.perspective->facts.size() == 2);
            std::swap(record.perspective->facts[0],
                      record.perspective->facts[1]);
            REQUIRE(record.perspective->accessible_nodes.size() == 2);
            std::swap(record.perspective->accessible_nodes[0],
                      record.perspective->accessible_nodes[1]);
        }
    }

    const auto playback = runtime.replay(reordered, ReplayMode::playback);
    REQUIRE(playback);
    require_same_frame(canonical.value().frame, playback.value().frame);
    require_same_frame(live_before, inspect_runtime(runtime));

    auto replayed_definition = checked_definition(forwarding_definition());
    DeterministicRuntime replayed{
        std::move(replayed_definition),
        RuntimeInstanceId{"runtime-canonical-replay"},
        std::make_shared<ManualClock>()};
    REQUIRE(replayed.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "source")));
    REQUIRE(replayed.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "sink")));
    seal_runtime(replayed);

    const auto prepared = replayed.replay(
        reordered, ReplayMode::deterministic_reexecution);
    REQUIRE(prepared);
    require_same_frame(canonical.value().frame, prepared.value().frame);
    require_same_frame(prepared.value().frame, inspect_runtime(replayed));
}

TEST_CASE("playback does not require or mutate the target clock") {
    auto source_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime source{
        std::move(source_definition), RuntimeInstanceId{"runtime-replay"},
        std::make_shared<ManualClock>(7)};
    REQUIRE(source.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(source);
    const auto checkpoint = source.snapshot();
    REQUIRE(checkpoint);

    auto target_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime target{
        std::move(target_definition), RuntimeInstanceId{"runtime-replay"},
        std::make_shared<FixedClock>(99)};
    REQUIRE(target.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(target);

    const auto playback =
        target.replay(checkpoint.value(), ReplayMode::playback);
    REQUIRE(playback);
    REQUIRE(playback.value().frame.logical_time == 7);
    REQUIRE(inspect_runtime(target).logical_time == 99);

    const auto before_failed_prepare = inspect_runtime(target);
    REQUIRE(!target.replay(
        checkpoint.value(), ReplayMode::deterministic_reexecution));
    require_same_frame(before_failed_prepare, inspect_runtime(target));
}

TEST_CASE("deterministic replay prepares but does not run transitions") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-replay"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "recorded")));
    const auto checkpoint = runtime.snapshot();
    REQUIRE(checkpoint);
    REQUIRE(runtime.run_until_idle());

    const auto used_before = inspect_runtime(runtime);
    REQUIRE(!runtime.replay(
        checkpoint.value(), ReplayMode::deterministic_reexecution));
    require_same_frame(used_before, inspect_runtime(runtime));

    auto replayed_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime replayed{
        std::move(replayed_definition), RuntimeInstanceId{"runtime-replay"},
        std::make_shared<ManualClock>()};
    REQUIRE(replayed.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(replayed);

    const auto replay = replayed.replay(
        checkpoint.value(), ReplayMode::deterministic_reexecution);
    REQUIRE(replay);
    REQUIRE(replay.value().mode == ReplayMode::deterministic_reexecution);
    REQUIRE(replay.value().frame.paused);
    REQUIRE(replay.value().frame.pending_signals.size() == 1);
    REQUIRE(replay.value().frame.node_states.front().state.as_string().empty());

    const auto automatic = replayed.run_until_idle();
    REQUIRE(automatic);
    REQUIRE(automatic.value() == 0);
    const auto manual = replayed.step();
    REQUIRE(manual);
    REQUIRE(manual.value().committed);
    REQUIRE(inspected_state(replayed, NodeId{"recorder"}).as_string() ==
            "recorded");
}

TEST_CASE("replay rejects modes that could imply an external effect") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-replay"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    const auto checkpoint = runtime.snapshot();
    REQUIRE(checkpoint);
    const auto before = inspect_runtime(runtime);

    REQUIRE(!runtime.replay(
        checkpoint.value(), ReplayMode::reuse_recorded_external_result));
    REQUIRE(!runtime.replay(
        checkpoint.value(), ReplayMode::execute_external_effect));
    REQUIRE(!runtime.replay(checkpoint.value(), static_cast<ReplayMode>(999)));

    const auto after = inspect_runtime(runtime);
    REQUIRE(semantic_journal(after.journal_records) ==
            semantic_journal(before.journal_records));
}

TEST_CASE("recoverable snapshots require a manual clock") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{std::move(definition),
                                 RuntimeInstanceId{"runtime-test"},
                                 std::make_shared<FixedClock>(7)};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(!runtime.snapshot());
}

TEST_CASE("mid-execution snapshot restores its journal frontier") {
    auto clock = std::make_shared<ManualClock>(7);
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(runtime.submit(input_to("recorder", "a")));
    REQUIRE(runtime.step());
    const auto checkpoint = runtime.snapshot();
    REQUIRE(checkpoint);

    REQUIRE(runtime.submit(input_to("recorder", "b")));
    REQUIRE(runtime.step());
    const auto expected_journal =
        semantic_journal(inspect_runtime(runtime).journal_records);
    const auto expected_state =
        inspected_state(runtime, NodeId{"recorder"}).as_string();

    auto resumed_definition =
        checked_definition(single_node_definition("recorder"));
    DeterministicRuntime resumed{
        std::move(resumed_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>(7)};
    REQUIRE(resumed.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(resumed);
    REQUIRE(resumed.restore(checkpoint.value()));
    REQUIRE(resumed.submit(input_to("recorder", "b")));
    REQUIRE(resumed.step());
    REQUIRE(semantic_journal(inspect_runtime(resumed).journal_records) ==
            expected_journal);
    REQUIRE(inspected_state(resumed, NodeId{"recorder"}).as_string() ==
            expected_state);
}

TEST_CASE("transitions preserve perspective observation time") {
    auto clock = std::make_shared<ManualClock>(10);
    auto definition = checked_definition(single_node_definition("perspective-time"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(NodeRegistration{NodeId{"perspective-time"}, std::make_unique<PerspectiveTimeNode>()},
                                  TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    PermittedPerspective perspective;
    perspective.id = PerspectiveId{"perspective-time"};
    perspective.owner = NodeId{"perspective-time"};
    perspective.accessible_nodes = {NodeId{"perspective-time"}};
    perspective.valid_at = 10;
    REQUIRE(runtime.set_perspective(NodeId{"perspective-time"}, perspective));
    REQUIRE(runtime.advance_time(10));
    REQUIRE(runtime.submit(input_to("perspective-time", "go")));
    REQUIRE(runtime.step());
    REQUIRE(inspected_state(runtime, NodeId{"perspective-time"}).as_string() ==
            "10:20");
}

TEST_CASE("transition cannot reenter the runtime control boundary") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("reentrant"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(NodeRegistration{NodeId{"reentrant"}, std::make_unique<ReentrantNode>(&runtime)},
                                  TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("reentrant", "go")));
    REQUIRE(runtime.step());
    REQUIRE(inspected_state(runtime, NodeId{"reentrant"}).as_string() ==
            "blocked");
    REQUIRE(inspect_runtime(runtime).logical_time == 0);
}

TEST_CASE("bad allocation poisons the runtime after delivery begins") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("bad-alloc"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"bad-alloc"}, std::make_unique<BadAllocNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("bad-alloc", "go")));

    const auto step = runtime.step();
    REQUIRE(!step);
    REQUIRE(step.error().code == FailureCode::internal_error);
    REQUIRE(!runtime.inspect());
    REQUIRE(!runtime.pause());
    REQUIRE(!runtime.resume());
    REQUIRE(!runtime.snapshot());
    REQUIRE(!runtime.submit(input_to("bad-alloc", "again")));
}

TEST_CASE("restore rejects a causal frontier without event history") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    const auto baseline = runtime.snapshot();
    REQUIRE(baseline);
    auto advanced = baseline.value();
    advanced.next_event_number = 100;
    advanced.next_enqueue_sequence = 100;
    REQUIRE(!runtime.restore(advanced));
}

TEST_CASE("perspective contents are canonical sets for transitions and replay") {
    auto definition = checked_definition(single_node_definition("perspective-facts"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"perspective-facts"}, std::make_unique<PerspectiveFactOrderNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    PermittedPerspective perspective;
    perspective.id = PerspectiveId{"facts"};
    perspective.owner = NodeId{"perspective-facts"};
    perspective.accessible_nodes = {NodeId{"perspective-facts"}};
    perspective.facts = {
        TypedPayload::from_string(SchemaId{"text"}, "zeta"),
        TypedPayload::from_string(SchemaId{"text"}, "alpha")};
    REQUIRE(runtime.set_perspective(NodeId{"perspective-facts"}, perspective));

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto reordered = snapshot.value();
    std::swap(reordered.node_states.front().perspective.facts[0],
              reordered.node_states.front().perspective.facts[1]);
    auto restored_definition =
        checked_definition(single_node_definition("perspective-facts"));
    DeterministicRuntime restored{
        std::move(restored_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(restored.register_node(
        NodeRegistration{NodeId{"perspective-facts"}, std::make_unique<PerspectiveFactOrderNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(restored);
    REQUIRE(restored.restore(reordered));

    REQUIRE(restored.submit(input_to("perspective-facts", "go")));
    const auto step = restored.step();
    REQUIRE(step);
    REQUIRE(step.value().committed);
    REQUIRE(inspected_state(restored, NodeId{"perspective-facts"}).as_string() ==
            "alpha");

    auto duplicate = perspective;
    duplicate.facts.push_back(TypedPayload::from_string(SchemaId{"text"}, "zeta"));
    REQUIRE(!runtime.set_perspective(NodeId{"perspective-facts"}, duplicate));
}

TEST_CASE("perspective updates begin only after their seal provenance") {
    auto definition =
        checked_definition(single_node_definition("perspective-recorder"));
    auto clock = std::make_shared<ManualClock>();
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));

    PermittedPerspective perspective;
    perspective.id = PerspectiveId{"after-seal"};
    perspective.owner = NodeId{"perspective-recorder"};
    perspective.accessible_nodes = {NodeId{"perspective-recorder"}};
    REQUIRE(!runtime.set_perspective(NodeId{"perspective-recorder"}, perspective));
    REQUIRE(!runtime.advance_time(1));
    REQUIRE(!runtime.advance_time_to(1));
    REQUIRE(clock->now() == 0);

    seal_runtime(runtime);
    REQUIRE(runtime.set_perspective(NodeId{"perspective-recorder"}, perspective));
    REQUIRE(runtime.advance_time_to(1));
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto restored_definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime restored{
        std::move(restored_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(restored.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(restored);
    REQUIRE(restored.restore(snapshot.value()));
}

TEST_CASE("snapshot restores the permitted perspective") {
    auto clock = std::make_shared<ManualClock>();
    auto definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    PermittedPerspective initial;
    initial.id = PerspectiveId{"initial"};
    initial.owner = NodeId{"perspective-recorder"};
    initial.accessible_nodes = {NodeId{"perspective-recorder"}};
    REQUIRE(runtime.set_perspective(
        NodeId{"perspective-recorder"}, initial));
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);

    PermittedPerspective changed;
    changed.id = PerspectiveId{"changed"};
    changed.owner = NodeId{"perspective-recorder"};
    changed.accessible_nodes = {NodeId{"perspective-recorder"}};
    REQUIRE(runtime.set_perspective(
        NodeId{"perspective-recorder"}, changed));
    REQUIRE(!runtime.restore(snapshot.value()));

    auto resumed_definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime resumed{
        std::move(resumed_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(resumed.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(resumed);
    REQUIRE(resumed.restore(snapshot.value()));

    REQUIRE(resumed.submit(input_to("perspective-recorder", "message")));
    const auto step = resumed.step();
    REQUIRE(step);
    REQUIRE(step.value().committed);
    REQUIRE(inspected_state(resumed, NodeId{"perspective-recorder"}).as_string() ==
            "initial");
}

TEST_CASE("perspective updates have distinct semantic journal provenance") {
    auto first_clock = std::make_shared<ManualClock>();
    auto first_definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime first{
        std::move(first_definition), RuntimeInstanceId{"runtime-first"},
        first_clock};
    REQUIRE(first.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(first);

    PermittedPerspective initial;
    initial.id = PerspectiveId{"initial"};
    initial.owner = NodeId{"perspective-recorder"};
    initial.accessible_nodes = {NodeId{"perspective-recorder"}};
    REQUIRE(first.set_perspective(NodeId{"perspective-recorder"}, initial));

    auto second_definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime second{
        std::move(second_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(second.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(second);
    auto changed = initial;
    changed.id = PerspectiveId{"changed"};
    changed.facts.push_back(
        TypedPayload::from_string(SchemaId{"text"}, "different evidence"));
    REQUIRE(second.set_perspective(NodeId{"perspective-recorder"}, changed));

    REQUIRE(semantic_journal(inspect_runtime(first).journal_records) !=
            semantic_journal(inspect_runtime(second).journal_records));

    const auto snapshot = first.snapshot();
    REQUIRE(snapshot);
    auto mismatched = snapshot.value();
    mismatched.node_states.front().perspective = changed;
    REQUIRE(!first.restore(mismatched));
}

TEST_CASE("restore rejects a forged canonical initial perspective") {
    auto clock = std::make_shared<ManualClock>();
    auto definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto forged = snapshot.value();
    forged.node_states.front().perspective.id = PerspectiveId{"forged"};
    forged.node_states.front().perspective.facts.push_back(
        TypedPayload::from_string(SchemaId{"text"}, "injected"));
    for (auto& record : forged.journal_records) {
        if (record.kind == JournalKind::perspective_initialized) {
            record.perspective = forged.node_states.front().perspective;
        }
    }

    REQUIRE(!runtime.restore(forged));
}

TEST_CASE("perspective validation prevents unrestorable snapshots") {
    auto clock = std::make_shared<ManualClock>();
    auto definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    PermittedPerspective empty_id;
    empty_id.owner = NodeId{"perspective-recorder"};
    empty_id.accessible_nodes = {NodeId{"perspective-recorder"}};
    REQUIRE(!runtime.set_perspective(
        NodeId{"perspective-recorder"}, empty_id));

    PermittedPerspective duplicate_access;
    duplicate_access.id = PerspectiveId{"duplicate"};
    duplicate_access.owner = NodeId{"perspective-recorder"};
    duplicate_access.accessible_nodes = {
        NodeId{"perspective-recorder"}, NodeId{"perspective-recorder"}};
    REQUIRE(!runtime.set_perspective(
        NodeId{"perspective-recorder"}, duplicate_access));

    PermittedPerspective bad_fact;
    bad_fact.id = PerspectiveId{"bad-fact"};
    bad_fact.owner = NodeId{"perspective-recorder"};
    bad_fact.accessible_nodes = {NodeId{"perspective-recorder"}};
    bad_fact.facts.push_back(
        TypedPayload::from_string(SchemaId{"missing"}, "fact"));
    REQUIRE(!runtime.set_perspective(
        NodeId{"perspective-recorder"}, bad_fact));

    PermittedPerspective accepted;
    accepted.id = PerspectiveId{"accepted"};
    accepted.owner = NodeId{"perspective-recorder"};
    accepted.accessible_nodes = {NodeId{"perspective-recorder"}};
    accepted.facts.push_back(
        TypedPayload::from_string(SchemaId{"text"}, "fact"));
    REQUIRE(runtime.set_perspective(
        NodeId{"perspective-recorder"}, accepted));
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto restored_definition =
        checked_definition(single_node_definition("perspective-recorder"));
    DeterministicRuntime restored{
        std::move(restored_definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(restored.register_node(
        NodeRegistration{NodeId{"perspective-recorder"}, std::make_unique<PerspectiveRecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(restored);
    REQUIRE(restored.restore(snapshot.value()));
}

TEST_CASE("pause blocks run but explicit single step remains available") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "one")));
    runtime.pause();
    const auto run = runtime.run_until_idle();
    REQUIRE(run);
    REQUIRE(run.value() == 0);
    REQUIRE(inspect_runtime(runtime).pending_signals.size() == 1);
    REQUIRE(runtime.step().value().committed);
}

TEST_CASE("restore always leaves runtime paused") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    runtime.resume();
    REQUIRE(runtime.restore(snapshot.value()));
    REQUIRE(inspect_runtime(runtime).paused);
    REQUIRE(runtime.submit(input_to("recorder", "queued")));
    REQUIRE(runtime.run_until_idle().value() == 0);
    runtime.resume();
    REQUIRE(runtime.run_until_idle().value() == 1);
}

TEST_CASE("runtime enforces external ingress and preserves counters on reject") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    auto rejected = input_to("recorder", "bad");
    rejected.destination_port = PortId{"missing"};
    REQUIRE(!runtime.submit(rejected));

    const auto accepted = runtime.submit(input_to("recorder", "ok"));
    REQUIRE(accepted);
    REQUIRE(accepted.value() == EventId{"event-1"});
}

TEST_CASE("runtime requires seal before execution and snapshots") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));

    REQUIRE(!runtime.submit(input_to("recorder", "before-seal")));
    REQUIRE(!runtime.snapshot());
    seal_runtime(runtime);
    REQUIRE(!runtime.register_node(
        NodeRegistration{NodeId{"other"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.submit(input_to("recorder", "after-seal")));
}

TEST_CASE("seal requires every declared node to be registered") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));

    REQUIRE(!runtime.seal());
    REQUIRE(!runtime.sealed());
}

TEST_CASE("runtime enforces declared outgoing links") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(runtime.submit(input_to("source", "hello", 0, "source-in")));
    const auto source_step = runtime.step();
    REQUIRE(source_step);
    REQUIRE(source_step.value().committed);
    REQUIRE(inspect_runtime(runtime).pending_signals.size() == 1);
    const auto sink_step = runtime.step();
    REQUIRE(sink_step);
    REQUIRE(sink_step.value().committed);
    REQUIRE(inspected_state(runtime, NodeId{"sink"}).as_string() == "hello");
}

TEST_CASE("mailbox overflow is rejected before event allocation") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, ""), 1));
    seal_runtime(runtime);

    const auto first = runtime.submit(input_to("recorder", "one"));
    REQUIRE(first);
    REQUIRE(!runtime.submit(input_to("recorder", "two")));
    REQUIRE(runtime.step().value().committed);
    const auto second = runtime.submit(input_to("recorder", "three"));
    REQUIRE(second);
    REQUIRE(second.value() == EventId{"event-2"});
}

TEST_CASE("exceptions and unsupported drafts reject without commit") {
    auto clock = std::make_shared<ManualClock>();
    auto throwing_definition =
        checked_definition(single_node_definition("throwing"));
    DeterministicRuntime throwing_runtime{
        std::move(throwing_definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(throwing_runtime.register_node(
        NodeRegistration{NodeId{"throwing"}, std::make_unique<ThrowingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(throwing_runtime);
    REQUIRE(throwing_runtime.submit(input_to("throwing", "go")));
    const auto throwing_step = throwing_runtime.step();
    REQUIRE(throwing_step);
    REQUIRE(!throwing_step.value().committed);
    REQUIRE(inspected_state(throwing_runtime, NodeId{"throwing"}).as_string() ==
            "original");

    auto contribution_definition =
        checked_definition(single_node_definition("contributor"));
    DeterministicRuntime contribution_runtime{
        std::move(contribution_definition),
        RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(contribution_runtime.register_node(
        NodeRegistration{NodeId{"contributor"}, std::make_unique<ContributionNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(contribution_runtime);
    REQUIRE(contribution_runtime.submit(input_to("contributor", "go")));
    const auto contribution_step = contribution_runtime.step();
    REQUIRE(contribution_step);
    REQUIRE(!contribution_step.value().committed);
    REQUIRE(contribution_step.value().rejection.has_value());
    REQUIRE(inspected_state(contribution_runtime, NodeId{"contributor"}).as_string() ==
            "original");

    auto action_definition =
        checked_definition(single_node_definition("action-intent"));
    DeterministicRuntime action_runtime{
        std::move(action_definition),
        RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(action_runtime.register_node(
        NodeRegistration{NodeId{"action-intent"}, std::make_unique<ActionIntentNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(action_runtime);
    REQUIRE(action_runtime.submit(input_to("action-intent", "go")));
    const auto action_step = action_runtime.step();
    REQUIRE(action_step);
    REQUIRE(!action_step.value().committed);
    REQUIRE(action_step.value().rejection.has_value());
    REQUIRE(action_step.value().rejection->code ==
            FailureCode::validation_failed);
    REQUIRE(inspected_state(action_runtime, NodeId{"action-intent"}).as_string() ==
            "original");
}

TEST_CASE("malformed structured action intents fail before unsupported handling") {
    auto definition =
        checked_definition(single_node_definition("malformed-action-intent"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"malformed-action-intent"}, std::make_unique<MalformedActionIntentNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("malformed-action-intent", "go")));

    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(step.value().rejection->code == FailureCode::invalid_argument);
    REQUIRE(inspected_state(runtime, NodeId{"malformed-action-intent"})
                .as_string() == "original");
}

TEST_CASE("one transition cannot repeat a logical-effect idempotency key") {
    auto definition =
        checked_definition(single_node_definition("duplicate-action-intent"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"duplicate-action-intent"}, std::make_unique<DuplicateActionIntentNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("duplicate-action-intent", "go")));

    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(step.value().rejection->code == FailureCode::duplicate_id);
    REQUIRE(inspected_state(runtime, NodeId{"duplicate-action-intent"})
                .as_string() == "original");
}

TEST_CASE("action intent payloads remain bounded before unsupported handling") {
    auto definition =
        checked_definition(single_node_definition("oversized-action-intent"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"oversized-action-intent"}, std::make_unique<OversizedActionIntentNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("oversized-action-intent", "go")));

    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(step.value().rejection->code == FailureCode::budget_exceeded);
    REQUIRE(inspected_state(runtime, NodeId{"oversized-action-intent"})
                .as_string() == "original");
}

TEST_CASE("runtime rejects delimiter-colliding undeclared links") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(colliding_link_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<CollidingLinkNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    REQUIRE(runtime.submit(input_to("source", "go", 0, "source-in")));
    const auto step = runtime.step();
    REQUIRE(step);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection.has_value());
    REQUIRE(inspect_runtime(runtime).pending_signals.empty());
    REQUIRE(inspected_state(runtime, NodeId{"source"}).as_string() == "original");
}

TEST_CASE("restore rejects malformed snapshots atomically") {
    auto clock = std::make_shared<ManualClock>(3);
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto duplicate_state = snapshot.value();
    duplicate_state.node_states[1].node = duplicate_state.node_states[0].node;
    REQUIRE(!runtime.restore(duplicate_state));
    REQUIRE(inspected_state(runtime, NodeId{"sink"}).as_string() == "original");

    auto wrong_definition = snapshot.value();
    wrong_definition.definition_fingerprint = "different";
    REQUIRE(!runtime.restore(wrong_definition));
    REQUIRE(inspected_state(runtime, NodeId{"sink"}).as_string() == "original");
}

TEST_CASE("restore rejects structurally impossible journal records") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "pending")));

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);

    auto future_time = snapshot.value();
    future_time.journal_records.front().time = future_time.logical_time + 1;
    REQUIRE(!runtime.restore(future_time));

    auto unknown_node = snapshot.value();
    unknown_node.journal_records.front().node = NodeId{"unknown"};
    REQUIRE(!runtime.restore(unknown_node));

    auto invalid_event = snapshot.value();
    invalid_event.journal_records.front().event_id = EventId{"event-99"};
    REQUIRE(!runtime.restore(invalid_event));

    auto invalid_kind = snapshot.value();
    invalid_kind.journal_records.front().kind =
        static_cast<JournalKind>(999);
    REQUIRE(!runtime.restore(invalid_kind));

    REQUIRE(inspect_runtime(runtime).pending_signals.size() == 1);
}

TEST_CASE("restore requires one consistent journal and pending-event lifecycle") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "one")));
    REQUIRE(runtime.submit(input_to("recorder", "two")));

    const auto pending_snapshot = runtime.snapshot();
    REQUIRE(pending_snapshot);

    auto duplicate_enqueue = pending_snapshot.value();
    for (auto& record : duplicate_enqueue.journal_records) {
        if (record.event_sequence == 2) {
            record.enqueue_sequence = 1;
        }
    }
    REQUIRE(!runtime.restore(duplicate_enqueue));

    auto swapped_enqueue = pending_snapshot.value();
    for (auto& record : swapped_enqueue.journal_records) {
        if (record.event_sequence == 1) {
            record.enqueue_sequence = 2;
        } else if (record.event_sequence == 2) {
            record.enqueue_sequence = 1;
        }
    }
    for (auto& signal : swapped_enqueue.pending_signals) {
        signal.enqueue_sequence = signal.event_sequence == 1 ? 2 : 1;
    }
    REQUIRE(!runtime.restore(swapped_enqueue));

    auto missing_enqueue = pending_snapshot.value();
    missing_enqueue.journal_records.pop_back();
    missing_enqueue.next_journal_sequence =
        missing_enqueue.journal_records.size() + 1;
    REQUIRE(!runtime.restore(missing_enqueue));

    auto identity_mismatch = pending_snapshot.value();
    identity_mismatch.pending_signals.front().trace_id = TraceId{"other-trace"};
    REQUIRE(!runtime.restore(identity_mismatch));

    const auto delivered = inspect_runtime(runtime).pending_signals.front();
    REQUIRE(runtime.step());
    const auto completed_snapshot = runtime.snapshot();
    REQUIRE(completed_snapshot);
    auto delivered_but_pending = completed_snapshot.value();
    delivered_but_pending.pending_signals.push_back(delivered);
    REQUIRE(!runtime.restore(delivered_but_pending));
}

TEST_CASE("restore binds a pending internal signal to its journal provenance") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(alternate_forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "pending", 0, "source-in")));
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().pending_signals.size() == 1);

    auto altered_source = snapshot.value();
    altered_source.pending_signals.front().source_port =
        PortId{"source-out-alternate"};
    REQUIRE(!runtime.restore(altered_source));

    auto altered_trace = snapshot.value();
    altered_trace.pending_signals.front().trace_id = TraceId{"forged-trace"};
    REQUIRE(!runtime.restore(altered_trace));

    auto altered_cause = snapshot.value();
    altered_cause.pending_signals.front().cause = EventId{"event-0"};
    REQUIRE(!runtime.restore(altered_cause));
}

TEST_CASE("restore binds a consumed event lifecycle to its destination identity") {
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "go", 0, "source-in")));
    REQUIRE(runtime.step());
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().pending_signals.empty());
    auto rerouted = snapshot.value();
    for (auto& record : rerouted.journal_records) {
        if (record.event_sequence != 2) {
            continue;
        }
        switch (record.kind) {
            case JournalKind::signal_enqueued:
            case JournalKind::signal_delivered:
                record.node = NodeId{"source"};
                record.detail = "source-in";
                record.state_revision = 1;
                break;
            case JournalKind::transition_completed:
                record.node = NodeId{"source"};
                record.state_revision = 1;
                break;
            case JournalKind::state_committed:
                record.node = NodeId{"source"};
                record.state_revision = 2;
                break;
            default:
                break;
        }
    }
    for (auto& state : rerouted.node_states) {
        if (state.node == NodeId{"source"}) {
            state.revision = 2;
        } else if (state.node == NodeId{"sink"}) {
            state.revision = 0;
        }
    }

    REQUIRE(!runtime.restore(rerouted));
}

TEST_CASE("restore preserves event allocation and child-emission chronology") {
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "parent", 0, "source-in")));
    REQUIRE(runtime.step());
    REQUIRE(runtime.submit(input_to("source", "later", 0, "source-in")));

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto reordered = snapshot.value();
    std::vector<JournalRecord> records;
    for (const auto& record : reordered.journal_records) {
        if (record.event_sequence != 2 && record.event_sequence != 3) {
            records.push_back(record);
        }
    }
    for (const auto& record : reordered.journal_records) {
        if (record.event_sequence == 3) {
            records.push_back(record);
        }
    }
    for (const auto& record : reordered.journal_records) {
        if (record.event_sequence == 2) {
            records.push_back(record);
        }
    }
    for (std::size_t index = 0; index < records.size(); ++index) {
        records[index].journal_sequence = index + 1;
    }
    reordered.journal_records = std::move(records);

    REQUIRE(!runtime.restore(reordered));
}

TEST_CASE("restore validates the declared ingress route of consumed events") {
    auto unvalidated_definition = forwarding_definition();
    unvalidated_definition.ports.push_back(
        {PortId{"source-private-in"}, NodeId{"source"},
         PortDirection::input, SchemaId{"text"}, 1, false, false, false,
         false, false});
    auto definition = checked_definition(std::move(unvalidated_definition));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "consumed", 0, "source-in")));
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().pending_signals.empty());

    for (const auto& replacement :
         std::vector<PortId>{PortId{"bogus"}, PortId{"source-private-in"},
                             PortId{"source-out"}, PortId{"sink-in"}}) {
        auto tampered = snapshot.value();
        for (auto& record : tampered.journal_records) {
            if (record.event_sequence == 1) {
                record.destination_port = replacement;
                record.detail = replacement.value();
            }
        }
        REQUIRE(!runtime.restore(tampered));
    }
}

TEST_CASE("restore requires a canonical seal perspective prefix") {
    auto definition = checked_definition(two_ingress_definition());
    auto clock = std::make_shared<ManualClock>();
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"a"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"b"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    PermittedPerspective updated;
    updated.id = PerspectiveId{"a-updated"};
    updated.owner = NodeId{"a"};
    updated.accessible_nodes = {NodeId{"a"}};
    REQUIRE(runtime.set_perspective(NodeId{"a"}, updated));

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);

    auto update_inside_prefix = snapshot.value();
    std::swap(update_inside_prefix.journal_records[1],
              update_inside_prefix.journal_records[2]);
    renumber_journal(update_inside_prefix.journal_records);
    REQUIRE(!runtime.restore(update_inside_prefix));

    auto reversed_initialization = snapshot.value();
    std::swap(reversed_initialization.journal_records[0],
              reversed_initialization.journal_records[1]);
    renumber_journal(reversed_initialization.journal_records);
    REQUIRE(!runtime.restore(reversed_initialization));

    auto split_seal_time = snapshot.value();
    split_seal_time.logical_time = 1;
    split_seal_time.journal_records[1].time = 1;
    split_seal_time.journal_records[1].perspective->valid_at = 1;
    REQUIRE(!runtime.restore(split_seal_time));
}

TEST_CASE("restore replays the scheduler order and transition timestamps") {
    auto definition = checked_definition(two_ingress_definition());
    auto clock = std::make_shared<ManualClock>();
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"a"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"b"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("a", "first", 0, "a-in")));
    REQUIRE(runtime.submit(input_to("b", "second", 0, "b-in")));
    REQUIRE(runtime.step());
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);

    auto interleaved_submit = snapshot.value();
    std::vector<JournalRecord> interleaved_records;
    const auto append_submission_record = [&](Sequence event_sequence,
                                              JournalKind kind) {
        for (const auto& record : interleaved_submit.journal_records) {
            if (record.event_sequence == event_sequence && record.kind == kind) {
                interleaved_records.push_back(record);
                return;
            }
        }
    };
    for (const auto& record : interleaved_submit.journal_records) {
        if (record.event_sequence == 0) {
            interleaved_records.push_back(record);
        }
    }
    append_submission_record(1, JournalKind::signal_accepted);
    append_submission_record(2, JournalKind::signal_accepted);
    append_submission_record(1, JournalKind::signal_enqueued);
    append_submission_record(2, JournalKind::signal_enqueued);
    for (const auto& record : interleaved_submit.journal_records) {
        if (record.event_sequence != 0 &&
            record.kind != JournalKind::signal_accepted &&
            record.kind != JournalKind::signal_enqueued) {
            interleaved_records.push_back(record);
        }
    }
    renumber_journal(interleaved_records);
    interleaved_submit.journal_records = std::move(interleaved_records);
    REQUIRE(!runtime.restore(interleaved_submit));

    auto overlapping_transition = snapshot.value();
    std::vector<JournalRecord> overlapping_records;
    for (const auto& record : overlapping_transition.journal_records) {
        if (record.event_sequence == 0 ||
            record.kind == JournalKind::signal_accepted ||
            record.kind == JournalKind::signal_enqueued ||
            (record.event_sequence == 1 && record.kind == JournalKind::signal_delivered)) {
            overlapping_records.push_back(record);
        }
    }
    for (const auto& record : overlapping_transition.journal_records) {
        if (record.event_sequence == 2 &&
            record.kind != JournalKind::signal_accepted &&
            record.kind != JournalKind::signal_enqueued) {
            overlapping_records.push_back(record);
        }
    }
    for (const auto& record : overlapping_transition.journal_records) {
        if (record.event_sequence == 1 &&
            record.kind != JournalKind::signal_accepted &&
            record.kind != JournalKind::signal_enqueued &&
            record.kind != JournalKind::signal_delivered) {
            overlapping_records.push_back(record);
        }
    }
    renumber_journal(overlapping_records);
    overlapping_transition.journal_records = std::move(overlapping_records);
    REQUIRE(!runtime.restore(overlapping_transition));

    auto swapped_delivery = snapshot.value();
    std::vector<JournalRecord> reordered;
    for (const auto& record : swapped_delivery.journal_records) {
        const auto is_enqueue = record.kind == JournalKind::signal_accepted ||
            record.kind == JournalKind::signal_enqueued;
        if (record.event_sequence == 0 || is_enqueue) {
            reordered.push_back(record);
        }
    }
    for (const auto& record : swapped_delivery.journal_records) {
        const auto is_enqueue = record.kind == JournalKind::signal_accepted ||
            record.kind == JournalKind::signal_enqueued;
        if (record.event_sequence == 2 && !is_enqueue) {
            reordered.push_back(record);
        }
    }
    for (const auto& record : swapped_delivery.journal_records) {
        const auto is_enqueue = record.kind == JournalKind::signal_accepted ||
            record.kind == JournalKind::signal_enqueued;
        if (record.event_sequence == 1 && !is_enqueue) {
            reordered.push_back(record);
        }
    }
    renumber_journal(reordered);
    swapped_delivery.journal_records = std::move(reordered);
    REQUIRE(!runtime.restore(swapped_delivery));

    auto split_submit_time = snapshot.value();
    split_submit_time.logical_time = 1;
    for (auto& record : split_submit_time.journal_records) {
        if (record.event_sequence == 1 &&
            record.kind == JournalKind::signal_enqueued) {
            record.time = 1;
        }
    }
    REQUIRE(!runtime.restore(split_submit_time));

    auto split_transition_time = snapshot.value();
    split_transition_time.logical_time = 1;
    for (auto& record : split_transition_time.journal_records) {
        if (record.event_sequence == 1 &&
            record.kind == JournalKind::state_committed) {
            record.time = 1;
        }
    }
    REQUIRE(!runtime.restore(split_transition_time));
}

TEST_CASE("restore keeps child emission at its parent transition time") {
    auto definition = checked_definition(forwarding_definition());
    auto clock = std::make_shared<ManualClock>();
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "parent", 0, "source-in")));
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto delayed_child = snapshot.value();
    delayed_child.logical_time = 1;
    for (auto& record : delayed_child.journal_records) {
        if (record.event_sequence != 2) {
            continue;
        }
        record.accepted_at = 1;
        if (record.kind == JournalKind::outgoing_signal_created ||
            record.kind == JournalKind::signal_enqueued) {
            record.time = 1;
        }
    }
    delayed_child.pending_signals.front().accepted_at = 1;
    REQUIRE(!runtime.restore(delayed_child));
}

TEST_CASE("playback closes the child emission window on unrelated ingress") {
    auto definition = checked_definition(forwarding_definition());
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"source"}, std::make_unique<ForwardingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"sink"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("source", "parent", 0, "source-in")));
    REQUIRE(runtime.step());
    REQUIRE(runtime.submit(input_to("source", "later", 0, "source-in")));
    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(runtime.replay(snapshot.value(), ReplayMode::playback));

    auto delayed_child = snapshot.value();
    const auto exchange_child_and_ingress = [](auto& value) {
        if (value.event_sequence == 2) {
            value.event_sequence = 3;
            value.enqueue_sequence = 3;
            value.event_id = EventId{"event-3"};
        } else if (value.event_sequence == 3) {
            value.event_sequence = 2;
            value.enqueue_sequence = 2;
            value.event_id = EventId{"event-2"};
        }
    };
    std::vector<JournalRecord> records;
    for (const auto& record : snapshot.value().journal_records) {
        if (record.event_sequence != 2) {
            auto copy = record;
            exchange_child_and_ingress(copy);
            records.push_back(std::move(copy));
        }
    }
    for (const auto& record : snapshot.value().journal_records) {
        if (record.event_sequence == 2) {
            auto copy = record;
            exchange_child_and_ingress(copy);
            records.push_back(std::move(copy));
        }
    }
    renumber_journal(records);
    delayed_child.journal_records = std::move(records);
    for (auto& signal : delayed_child.pending_signals) {
        exchange_child_and_ingress(signal);
    }
    const auto playback = runtime.replay(delayed_child, ReplayMode::playback);
    REQUIRE(!playback);
    REQUIRE(playback.error().code == FailureCode::validation_failed);
    REQUIRE(playback.error().message ==
            "snapshot journal emits a child outside its parent transition window");
}

TEST_CASE("restore cannot roll event frontier behind journal history") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "consumed")));
    REQUIRE(runtime.step());

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().pending_signals.empty());
    auto rewound = snapshot.value();
    rewound.next_event_number = 1;
    REQUIRE(!runtime.restore(rewound));

    const auto next = runtime.submit(input_to("recorder", "next"));
    REQUIRE(next);
    REQUIRE(next.value() == EventId{"event-2"});
}

TEST_CASE("restore rejects non-monotonic pending signal counters") {
    auto clock = std::make_shared<ManualClock>();
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"}, clock};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);
    REQUIRE(runtime.submit(input_to("recorder", "pending")));

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto corrupted = snapshot.value();
    corrupted.next_event_number = 1;
    REQUIRE(!runtime.restore(corrupted));
    REQUIRE(inspect_runtime(runtime).pending_signals.size() == 1);
}

TEST_CASE("restore rejects inflated signal counter frontiers") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(runtime);

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);

    auto mismatched_frontiers = snapshot.value();
    mismatched_frontiers.next_enqueue_sequence =
        mismatched_frontiers.next_event_number + 1;
    REQUIRE(!runtime.restore(mismatched_frontiers));

    auto inflated = snapshot.value();
    inflated.next_event_number = std::numeric_limits<Sequence>::max();
    inflated.next_enqueue_sequence = std::numeric_limits<Sequence>::max();
    REQUIRE(!runtime.restore(inflated));
}

TEST_CASE("restore rejects exhausted node revisions") {
    auto definition = checked_definition(single_node_definition("recorder"));
    DeterministicRuntime runtime{
        std::move(definition), RuntimeInstanceId{"runtime-test"},
        std::make_shared<ManualClock>()};
    REQUIRE(runtime.register_node(
        NodeRegistration{NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "original")));
    seal_runtime(runtime);

    const auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto exhausted = snapshot.value();
    exhausted.node_states.front().revision = std::numeric_limits<Revision>::max();
    REQUIRE(!runtime.restore(exhausted));
    REQUIRE(inspected_revision(runtime, NodeId{"recorder"}) == 0);
}


TEST_CASE("ingress factory preserves aggregate initialization layout and explicit values") {
    struct OriginalDraftLayout {
        NodeId origin;
        PortId source_port;
        NodeId destination;
        PortId destination_port;
        TypedPayload payload;
        std::optional<LogicalTime> deliver_at;
        std::optional<EventId> cause;
        std::optional<TraceId> trace;
    };
    static_assert(std::is_aggregate_v<SignalDraft>);
    static_assert(sizeof(SignalDraft) == sizeof(OriginalDraftLayout));
    static_assert(alignof(SignalDraft) == alignof(OriginalDraftLayout));
    SignalDraft aggregate{{}, {}, NodeId{"node"}, PortId{"port"},
        TypedPayload::from_string(SchemaId{"text"}, "value"), LogicalTime{0}, {}, {}};
    const auto made = SignalDraft::for_ingress(aggregate.destination,
        aggregate.destination_port, aggregate.payload, 0);
    REQUIRE(made.origin.empty() && made.source_port.empty());
    REQUIRE(!made.cause && !made.trace);
    REQUIRE(made.destination == aggregate.destination);
    REQUIRE(made.destination_port == aggregate.destination_port);
    REQUIRE(made.payload == aggregate.payload);
    REQUIRE(made.deliver_at == aggregate.deliver_at);
    aggregate.payload.bytes.clear();
    REQUIRE(made.payload.as_string() == "value");
    const auto immediate = SignalDraft::for_ingress(NodeId{}, PortId{}, TypedPayload{});
    REQUIRE(!immediate.deliver_at);
    REQUIRE(immediate.destination.empty()); // Construction does not infer or validate endpoints.
}

TEST_CASE("ingress factory matches manual runtime journal for absent zero and delayed time") {
    for (const auto time : {std::optional<LogicalTime>{}, std::optional<LogicalTime>{0},
                            std::optional<LogicalTime>{20}}) {
        auto manual = clock_runtime("ingress-equal", std::make_shared<ManualClock>(10));
        auto convenience = clock_runtime("ingress-equal", std::make_shared<ManualClock>(10));
        const auto draft = SignalDraft::for_ingress(NodeId{"recorder"}, PortId{"in"},
            TypedPayload::from_string(SchemaId{"text"}, "value"), time);
        REQUIRE(draft.deliver_at == time);
        const auto first = manual.submit(input_to("recorder", "value", time));
        const auto second = convenience.submit(draft);
        REQUIRE(first && second && first.value() == second.value());
        const auto frame = inspect_runtime(convenience);
        REQUIRE(frame.pending_signals.front().accepted_at == 10);
        REQUIRE(frame.pending_signals.front().deliver_at == time.value_or(10));
        require_same_frame(inspect_runtime(manual), frame);
        const auto a = manual.run();
        const auto b = convenience.run();
        REQUIRE(a.committed == b.committed);
        REQUIRE(a.committed == (time && *time == 20 ? 0U : 1U));
        require_same_frame(inspect_runtime(manual), inspect_runtime(convenience));
        REQUIRE(manual.advance_time_to(20));
        REQUIRE(convenience.advance_time_to(20));
        REQUIRE(manual.run().committed == convenience.run().committed);
        require_same_frame(inspect_runtime(manual), inspect_runtime(convenience));
        REQUIRE(inspected_state(convenience, NodeId{"recorder"}).as_string() == "value");
    }
}

TEST_CASE("ingress factory leaves endpoint schema and mailbox admission to submit") {
    auto runtime = clock_runtime("ingress-errors", std::make_shared<ManualClock>(0));
    const auto before = inspect_runtime(runtime);
    for (const int invalid : {0, 1, 2, 3}) {
        auto payload = TypedPayload::from_string(SchemaId{invalid == 2 ? "unknown" : "text"}, "value");
        if (invalid == 3) ++payload.version;
        const auto rejected = runtime.submit(SignalDraft::for_ingress(
            NodeId{invalid == 0 ? "unknown" : "recorder"},
            PortId{invalid == 1 ? "unknown" : "in"}, std::move(payload)));
        REQUIRE(!rejected);
        require_same_frame(before, inspect_runtime(runtime));
    }
    auto definition = single_node_definition("recorder");
    definition.ports.front().external_ingress = false;
    DeterministicRuntime internal(checked_definition(std::move(definition)),
        RuntimeInstanceId{"internal-only"}, std::make_shared<ManualClock>(0));
    REQUIRE(internal.register_node({NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, "")));
    seal_runtime(internal);
    const auto internal_before = inspect_runtime(internal);
    REQUIRE(!internal.submit(SignalDraft::for_ingress(NodeId{"recorder"}, PortId{"in"},
        TypedPayload::from_string(SchemaId{"text"}, "value"))));
    require_same_frame(internal_before, inspect_runtime(internal));

    DeterministicRuntime limited(checked_definition(single_node_definition("recorder")),
        RuntimeInstanceId{"mailbox-one"}, std::make_shared<ManualClock>(0));
    REQUIRE(limited.register_node({NodeId{"recorder"}, std::make_unique<RecordingNode>()},
        TypedPayload::from_string(SchemaId{"state"}, ""), 1U));
    seal_runtime(limited);
    REQUIRE(limited.submit(SignalDraft::for_ingress(NodeId{"recorder"}, PortId{"in"},
        TypedPayload::from_string(SchemaId{"text"}, "first"))));
    const auto full = inspect_runtime(limited);
    const auto refused = limited.submit(SignalDraft::for_ingress(NodeId{"recorder"}, PortId{"in"},
        TypedPayload::from_string(SchemaId{"text"}, "second")));
    REQUIRE(!refused && refused.error().code == FailureCode::mailbox_full);
    require_same_frame(full, inspect_runtime(limited));
}

int main() { return adelia::test::run_all(); }
