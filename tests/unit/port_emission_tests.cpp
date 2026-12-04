#include "test.hpp"

#include <adelia/runtime.hpp>
#include <adelia/standard_nodes.hpp>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

using namespace adelia;

namespace {
thread_local bool fail_next_allocation = false;
}

#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    // Ignore debug-iterator proxies in noexcept transport; target a draft buffer.
    if (fail_next_allocation && size >= sizeof(SignalDraft)) {
        fail_next_allocation = false;
        throw std::bad_alloc{};
    }
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
// Keep STL nothrow temporary buffers in the same allocation family.
ADELIA_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new(size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new[](size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void operator delete(void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete[](void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
#undef ADELIA_TEST_NOINLINE

namespace {

TypedPayload text(std::string value = {}) {
    return TypedPayload::from_string(SchemaId{"text"}, std::move(value));
}

class EmitNode final : public INodeBehavior {
public:
    explicit EmitNode(std::string key = "result", std::size_t count = 1,
                      bool wrong_schema = false, bool mixed = false)
        : m_key(std::move(key)), m_count(count), m_wrong_schema(wrong_schema), m_mixed(mixed) {}

    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = text("committed");
        for (std::size_t i = 0; i < m_count; ++i) {
            auto payload = input.delivered_messages.front().payload;
            if (m_wrong_schema) payload.version = 2;
            output.emit(m_key, std::move(payload));
        }
        if (m_mixed) output.outgoing.push_back({});
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    std::string m_key;
    std::size_t m_count;
    bool m_wrong_schema;
    bool m_mixed;
};

class Sink final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class AllocationFaultNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.emit("result", input.delivered_messages.front().payload);
        // The next draft-buffer allocation is runtime-owned route expansion.
        fail_next_allocation = true;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

SystemDefinition graph(std::vector<std::string> targets = {"b", "c"}) {
    SystemDefinition d;
    d.schemas.push_back({SchemaId{"text"}, 1});
    for (const auto& name : {"a", "b", "c"}) {
        d.nodes.push_back({NodeId{name}, "test", std::nullopt, SchemaId{"text"}, 1});
        d.ports.push_back({PortId{std::string{name} + ".in"}, NodeId{name}, PortDirection::input,
                           SchemaId{"text"}, 1, false, false, false, false, true});
        d.ports.push_back({PortId{std::string{name} + ".out"}, NodeId{name}, PortDirection::output,
                           SchemaId{"text"}, 1});
    }
    for (const auto& target : targets) {
        d.links.push_back({LinkId{"a-" + target}, PortId{"a.out"}, PortId{target + ".in"}});
    }
    return d;
}

DeterministicRuntime runtime(SystemDefinition d, NodeBehaviorPtr source,
                             ExecutionBudget budget = {}, std::size_t capacity = 64,
                             bool allow_unconnected = false) {
    auto valid = GraphValidator{}.validate_definition(std::move(d));
    REQUIRE(valid);
    DeterministicRuntime r{valid.take_value(), RuntimeInstanceId{"emission-test"},
                           std::make_shared<ManualClock>(), budget};
    REQUIRE(r.register_node({NodeId{"a"}, std::move(source), {{"result", PortId{"a.out"}, allow_unconnected}}}, text()));
    REQUIRE(r.register_node({NodeId{"b"}, std::make_unique<Sink>(), {{"result", PortId{"b.out"}, true}}}, text(), capacity));
    REQUIRE(r.register_node({NodeId{"c"}, std::make_unique<Sink>(), {{"result", PortId{"c.out"}, true}}}, text()));
    REQUIRE(r.seal());
    return r;
}

void submit(DeterministicRuntime& r, std::string target = "a") {
    REQUIRE(r.submit({{}, {}, NodeId{target}, PortId{target + ".in"}, text("value"),
                       std::nullopt, std::nullopt, TraceId{"test-trace"}}));
}

RuntimeSnapshot snapshot(const DeterministicRuntime& r) {
    auto result = r.snapshot();
    REQUIRE(result);
    return result.take_value();
}

void require_rejected(DeterministicRuntime& r, FailureCode code) {
    submit(r);
    auto step = r.step();
    REQUIRE(step);
    REQUIRE(step.value().progressed);
    REQUIRE(!step.value().committed);
    REQUIRE(step.value().rejection);
    REQUIRE(step.value().rejection->code == code);
    const auto s = snapshot(r);
    const auto a = std::find_if(s.node_states.begin(), s.node_states.end(),
                              [](const NodeStateSnapshot& state) { return state.node == NodeId{"a"}; });
    REQUIRE(a != s.node_states.end());
    REQUIRE(a->revision == 0);
    REQUIRE(a->state == text());
    REQUIRE(s.pending_signals.empty());
}

}  // namespace

TEST_CASE("one unchanged behavior routes to different topologies") {
    for (const auto& target : {"b", "c"}) {
        auto r = runtime(graph({target}), std::make_unique<EmitNode>());
        submit(r);
        REQUIRE(r.step().value().committed);
        const auto s = snapshot(r);
        REQUIRE(s.pending_signals.size() == 1);
        REQUIRE(s.pending_signals.front().destination == NodeId{target});
        REQUIRE(s.pending_signals.front().origin == NodeId{"a"});
        REQUIRE(s.pending_signals.front().cause == EventId{"event-1"});
        REQUIRE(s.pending_signals.front().trace_id == TraceId{"test-trace"});
    }
}

TEST_CASE("fan-out order is independent of graph insertion and replay keeps addressed deliveries") {
    auto d = graph();
    auto reversed = d;
    std::reverse(reversed.links.begin(), reversed.links.end());
    std::reverse(reversed.ports.begin(), reversed.ports.end());
    auto first = runtime(d, std::make_unique<EmitNode>("result", 2));
    auto second = runtime(reversed, std::make_unique<EmitNode>("result", 2));
    submit(first);
    submit(second);
    REQUIRE(first.step().value().committed);
    REQUIRE(second.step().value().committed);
    const auto saved = snapshot(first);
    REQUIRE(saved.pending_signals.size() == 4);
    REQUIRE(saved.pending_signals[0].destination == NodeId{"b"});
    REQUIRE(saved.pending_signals[1].destination == NodeId{"c"});
    REQUIRE(saved.pending_signals[2].destination == NodeId{"b"});
    REQUIRE(semantic_journal(saved.journal_records) == semantic_journal(snapshot(second).journal_records));
    auto restored = runtime(reversed, std::make_unique<EmitNode>("different-behavior"));
    REQUIRE(restored.restore(saved));
    REQUIRE(restored.resume());
    REQUIRE(restored.run_until_idle().value() == 4);
    REQUIRE(first.run_until_idle().value() == 4);
    REQUIRE(semantic_journal(snapshot(first).journal_records) == semantic_journal(snapshot(restored).journal_records));
}

TEST_CASE("unconnected output requires explicit host sink disposition") {
    auto required = runtime(graph({}), std::make_unique<EmitNode>());
    require_rejected(required, FailureCode::invalid_argument);
    auto optional = runtime(graph({}), std::make_unique<EmitNode>(), {}, 64, true);
    submit(optional);
    REQUIRE(optional.step().value().committed);
    REQUIRE(snapshot(optional).pending_signals.empty());
}

TEST_CASE("unknown key wrong revision mixed modes and expanded output limit reject atomically") {
    auto unknown = runtime(graph(), std::make_unique<EmitNode>("foreign"));
    require_rejected(unknown, FailureCode::invalid_argument);
    auto schema = runtime(graph(), std::make_unique<EmitNode>("result", 1, true));
    require_rejected(schema, FailureCode::schema_mismatch);
    auto mixed = runtime(graph(), std::make_unique<EmitNode>("result", 1, false, true));
    require_rejected(mixed, FailureCode::invalid_argument);
    ExecutionBudget budget;
    budget.max_outgoing_signals = 1;
    auto limited = runtime(graph(), std::make_unique<EmitNode>(), budget);
    require_rejected(limited, FailureCode::budget_exceeded);
}

TEST_CASE("one full fan-out mailbox prevents all output and source state publication") {
    // Use future ingress so it occupies capacity without becoming eligible.
    auto fresh = runtime(graph(), std::make_unique<EmitNode>(), {}, 1);
    REQUIRE(fresh.submit({{}, {}, NodeId{"b"}, PortId{"b.in"}, text("future"), 100,
                          std::nullopt, std::nullopt}));
    submit(fresh);
    auto step = fresh.step();
    REQUIRE(step);
    REQUIRE(step.value().rejection->code == FailureCode::mailbox_full);
    const auto s = snapshot(fresh);
    REQUIRE(s.pending_signals.size() == 1);
    REQUIRE(s.pending_signals.front().payload == text("future"));
    REQUIRE(s.node_states.front().revision == 0);
}

TEST_CASE("aggregate admission counts repeated emissions into an empty mailbox") {
    auto r = runtime(graph({"b"}), std::make_unique<EmitNode>("result", 2), {}, 1);
    require_rejected(r, FailureCode::mailbox_full);
}

TEST_CASE("self-link frees the consumed mailbox slot before fan-out admission") {
    auto r = runtime(graph({"a"}), std::make_unique<EmitNode>());
    submit(r);
    REQUIRE(r.step().value().committed);
    REQUIRE(snapshot(r).pending_signals.size() == 1);
}

TEST_CASE("local output keys are instance-scoped and foreign global ports cannot bind") {
    auto valid = GraphValidator{}.validate_definition(graph());
    REQUIRE(valid);
    DeterministicRuntime r{valid.take_value(), RuntimeInstanceId{"bindings"}, std::make_shared<ManualClock>()};
    REQUIRE(!r.register_node({NodeId{"a"}, std::make_unique<EmitNode>(), {{"result", PortId{"b.out"}}}}, text()));
    REQUIRE(!r.register_node({NodeId{"a"}, std::make_unique<EmitNode>(), {{"result", PortId{"a.in"}}}}, text()));
    REQUIRE(!r.register_node({NodeId{"a"}, std::make_unique<EmitNode>(), {{"result", PortId{"a.out"}}, {"result", PortId{"a.out"}}}}, text()));
    REQUIRE(r.register_node({NodeId{"a"}, std::make_unique<EmitNode>(), {{"result", PortId{"a.out"}}}}, text()));
    REQUIRE(r.register_node({NodeId{"b"}, std::make_unique<EmitNode>(), {{"result", PortId{"b.out"}, true}}}, text()));
}

TEST_CASE("local function adapter emits without a destination configuration") {
    standard_nodes::LocalFunctionAdapterConfig config;
    config.node = NodeId{"a"};
    config.input_port = PortId{"a.in"};
    config.output_key = "result";
    config.state_schema = config.input_schema = config.output_schema = {SchemaId{"text"}, 1};
    config.function = [](const TypedPayload& value) { return Result<TypedPayload>::success(value); };
    auto adapter = standard_nodes::make_local_function_adapter(std::move(config));
    REQUIRE(adapter);
    auto r = runtime(graph(), adapter.take_value());
    submit(r);
    REQUIRE(r.step().value().committed);
    REQUIRE(snapshot(r).pending_signals.size() == 2);
}

TEST_CASE("allocation failure while expanding a route preserves the poison policy") {
    auto r = runtime(graph(), std::make_unique<AllocationFaultNode>());
    submit(r);
    const auto step = r.step();
    REQUIRE(!step);
    REQUIRE(!fail_next_allocation);
    REQUIRE(step.error().code == FailureCode::internal_error);
    REQUIRE(!r.step());
    REQUIRE(!r.snapshot());
}

TEST_CASE("optional sink emissions charge zero expanded deliveries for raw and standard behaviors") {
    ExecutionBudget budget;
    budget.max_outgoing_signals = 0;
    auto raw = runtime(graph({}), std::make_unique<EmitNode>(), budget, 64, true);
    submit(raw);
    REQUIRE(raw.step().value().committed);
    standard_nodes::LocalFunctionAdapterConfig config;
    config.node = NodeId{"a"};
    config.input_port = PortId{"a.in"};
    config.output_key = "result";
    config.state_schema = config.input_schema = config.output_schema = {SchemaId{"text"}, 1};
    config.function = [](const TypedPayload& value) { return Result<TypedPayload>::success(value); };
    auto adapter = standard_nodes::make_local_function_adapter(std::move(config));
    REQUIRE(adapter);
    auto standard = runtime(graph({}), adapter.take_value(), budget, 64, true);
    submit(standard);
    REQUIRE(standard.step().value().committed);
    REQUIRE(snapshot(standard).pending_signals.empty());
}

TEST_CASE("signal payload policy applies before ingress and optional-sink publication") {
    ExecutionBudget budget;
    budget.max_signal_payload_bytes = 4;
    auto r = runtime(graph(), std::make_unique<EmitNode>(), budget);
    REQUIRE(!r.submit({{}, {}, NodeId{"a"}, PortId{"a.in"}, text("oversized"),
                        std::nullopt, std::nullopt, std::nullopt}));
    REQUIRE(snapshot(r).pending_signals.empty());
    standard_nodes::LocalFunctionAdapterConfig config;
    config.node = NodeId{"a"};
    config.input_port = PortId{"a.in"};
    config.output_key = "result";
    config.state_schema = config.input_schema = config.output_schema = {SchemaId{"text"}, 1};
    config.function = [](const TypedPayload&) { return Result<TypedPayload>::success(text("oversized")); };
    auto adapter = standard_nodes::make_local_function_adapter(std::move(config));
    REQUIRE(adapter);
    auto optional = runtime(graph({}), adapter.take_value(), budget, 64, true);
    REQUIRE(optional.submit({{}, {}, NodeId{"a"}, PortId{"a.in"}, text("tiny"),
                              std::nullopt, std::nullopt, std::nullopt}));
    const auto rejected = optional.step();
    REQUIRE(rejected);
    REQUIRE(rejected.value().rejection->code == FailureCode::budget_exceeded);
    REQUIRE(snapshot(optional).node_states.front().revision == 0);
    auto source = runtime(graph(), std::make_unique<EmitNode>());
    submit(source);
    const auto saved = snapshot(source);
    const auto restore = r.restore(saved);
    REQUIRE(!restore);
    REQUIRE(restore.error().code == FailureCode::budget_exceeded);
}

int main() { return adelia::test::run_all(); }
