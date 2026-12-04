#include "test.hpp"

#include <adelia/GraphBuilder.hpp>
#include <adelia/runtime.hpp>
#include <adelia/typed_nodes.hpp>

#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <string>

using namespace adelia;
using namespace adelia::standard_nodes;

namespace {

thread_local bool allocation_armed = false;
thread_local bool allocation_injected = false;
thread_local std::size_t allocation_remaining = 0;

struct AllocationFailure final {
    explicit AllocationFailure(std::size_t nth) {
        allocation_injected = false;
        allocation_remaining = nth;
        allocation_armed = true;
    }
    ~AllocationFailure() { allocation_armed = false; }
};

template <typename T>
T checked(Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return result.take_value();
}
void checked(Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}

std::string fingerprint(const GraphBuilder& builder) {
    return checked(builder.build()).fingerprint();
}

class Sink final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U) return Result<NodeTransitionOutput>::failure(
            {FailureCode::invalid_argument, "sink expects one message", false});
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

}  // namespace

#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    // Small MSVC Debug iterator proxies can be allocated inside noexcept moves.
    if (allocation_armed && size >= 128U) {
        if (allocation_remaining == 0U) {
            allocation_armed = false;
            allocation_injected = true;
            throw std::bad_alloc{};
        }
        --allocation_remaining;
    }
    if (auto* pointer = std::malloc(size == 0U ? 1U : size)) return pointer;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete(void* pointer) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete[](void* pointer) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }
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

TEST_CASE("builder produces the same validated IR fingerprint as manual declarations") {
    GraphBuilder builder;
    const auto text = checked(builder.add_schema({SchemaId{"text"}, 2}));
    const GraphNodeSpec spec{"transform", text};
    const auto a = checked(builder.add_node(NodeId{"A"}, spec));
    const auto b = checked(builder.add_node(NodeId{"B"}, {"sink", text}, a));
    const auto ingress = checked(builder.add_input(a, "in", text, true));
    const auto output = checked(builder.add_output(a, "result", text));
    const auto input = checked(builder.add_input(b, "in", text, false, true));
    checked(builder.connect(LinkId{"A-B"}, output, input));
    REQUIRE(builder.validate().empty());
    SystemDefinition manual;
    manual.schemas = {{text.id, 2}};
    manual.nodes = {{a.id(), "transform", std::nullopt, text.id, 2},
                    {b.id(), "sink", a.id(), text.id, 2}};
    manual.ports = {{ingress.id(), a.id(), PortDirection::input, text.id, 2,
                     false, false, false, false, true},
                    {output.id(), a.id(), PortDirection::output, text.id, 2},
                    {input.id(), b.id(), PortDirection::input, text.id, 2, true}};
    manual.links = {{LinkId{"A-B"}, output.id(), input.id()}};
    const auto validated = checked(builder.build());
    REQUIRE(validated.fingerprint() == checked(GraphValidator{}.validate_definition(manual)).fingerprint());
    REQUIRE(builder.definition().nodes.size() == 2U);
    REQUIRE(builder.definition().ports.size() == 3U);
}

TEST_CASE("builder reuses node specs and local keys without global ID collisions") {
    GraphBuilder builder;
    const auto text = checked(builder.add_schema({SchemaId{"text"}, 1}));
    const GraphNodeSpec spec{"transform", text};
    const auto a = checked(builder.add_node(NodeId{"a:i:key"}, spec));
    const auto b = checked(builder.add_node(NodeId{"a"}, spec));
    const auto a_out = checked(builder.add_output(a, "result", text));
    const auto b_out = checked(builder.add_output(b, "result", text));
    const auto tricky_out = checked(builder.add_output(b, "i:key:o:result", text));
    REQUIRE(a_out.id() != b_out.id());
    REQUIRE(a_out.id() != tricky_out.id());
    REQUIRE(a_out.local_key() == b_out.local_key());
    const auto a_in = checked(builder.add_input(a, "result", text));
    REQUIRE(a_in.id() != a_out.id());
    checked(builder.connect(LinkId{"self"}, a_out, a_in));
    REQUIRE(builder.build());
    REQUIRE(builder.definition().nodes.front().state_schema == text.id);
}

TEST_CASE("builder rejects duplicate and malformed declarations without changing IR") {
    GraphBuilder builder;
    const auto text = checked(builder.add_schema({SchemaId{"text"}, 1}));
    const auto a = checked(builder.add_node(NodeId{"a"}, {"kind", text}));
    const auto output = checked(builder.add_output(a, "out", text));
    const auto input = checked(builder.add_input(a, "in", text));
    checked(builder.connect(LinkId{"link"}, output, input));
    const auto before = fingerprint(builder);
    REQUIRE(!builder.add_schema(text));
    REQUIRE(!builder.add_schema({SchemaId{}, 1}));
    REQUIRE(!builder.add_schema({SchemaId{"zero"}, 0}));
    REQUIRE(!builder.add_node(a.id(), {"kind", text}));
    REQUIRE(!builder.add_node(NodeId{}, {"kind", text}));
    REQUIRE(!builder.add_node(NodeId{"empty-kind"}, {"", text}));
    REQUIRE(!builder.add_node(NodeId{"wrong-state"}, {"kind", {text.id, 2}}));
    REQUIRE(!builder.add_output(a, "out", text));
    REQUIRE(!builder.add_input(a, "", text));
    REQUIRE(!builder.add_input(a, "bad-version", {text.id, 2}));
    REQUIRE(!builder.connect(LinkId{"link"}, output, input));
    REQUIRE(!builder.connect(LinkId{"other"}, output, input));
    REQUIRE(!builder.connect(LinkId{}, output, input));
    REQUIRE(!builder.connect(LinkId{"wrong-direction"}, input, output));
    REQUIRE(fingerprint(builder) == before);
}

TEST_CASE("builder rejects foreign handles even after their original builder is destroyed") {
    std::optional<GraphBuilder::NodeHandle> old_node;
    std::optional<GraphBuilder::PortHandle> old_port;
    {
        GraphBuilder original;
        const auto schema = checked(original.add_schema({SchemaId{"text"}, 1}));
        old_node = checked(original.add_node(NodeId{"same"}, {"kind", schema}));
        old_port = checked(original.add_output(*old_node, "out", schema));
    }
    GraphBuilder builder;
    const auto schema = checked(builder.add_schema({SchemaId{"text"}, 1}));
    const auto node = checked(builder.add_node(NodeId{"same"}, {"kind", schema}));
    const auto input = checked(builder.add_input(node, "in", schema));
    const auto before = fingerprint(builder);
    REQUIRE(!builder.add_input(*old_node, "foreign", schema));
    REQUIRE(!builder.add_node(NodeId{"child"}, {"kind", schema}, old_node));
    REQUIRE(!builder.connect(LinkId{"foreign"}, *old_port, input));
    REQUIRE(fingerprint(builder) == before);
}

TEST_CASE("builder surfaces existing validator diagnostics and rejects schema incompatible links") {
    GraphBuilder builder;
    const auto text = checked(builder.add_schema({SchemaId{"text"}, 1}));
    const auto integer = checked(builder.add_schema({SchemaId{"integer"}, 1}));
    const auto node = checked(builder.add_node(NodeId{"node"}, {"kind", text}));
    const auto output = checked(builder.add_output(node, "out", integer));
    const auto input = checked(builder.add_input(node, "in", text, false, true));
    const auto issues = builder.validate();
    REQUIRE(issues.size() == 1U);
    REQUIRE(issues.front().code == GraphIssueCode::required_input_unbound);
    REQUIRE(!builder.build());
    auto link = builder.connect(LinkId{"mismatch"}, output, input);
    REQUIRE(!link);
    REQUIRE(link.error().code == FailureCode::schema_mismatch);
    REQUIRE(builder.definition().links.empty());
}

TEST_CASE("builder canonical identity ignores declaration insertion order") {
    GraphBuilder first;
    GraphBuilder second;
    const auto text = checked(first.add_schema({SchemaId{"text"}, 1}));
    checked(second.add_schema(text));
    const auto a1 = checked(first.add_node(NodeId{"A"}, {"kind", text}));
    const auto b1 = checked(first.add_node(NodeId{"B"}, {"kind", text}));
    const auto b2 = checked(second.add_node(NodeId{"B"}, {"kind", text}));
    const auto a2 = checked(second.add_node(NodeId{"A"}, {"kind", text}));
    auto out1 = checked(first.add_output(a1, "out", text));
    auto in1 = checked(first.add_input(b1, "in", text));
    auto in2 = checked(second.add_input(b2, "in", text));
    auto out2 = checked(second.add_output(a2, "out", text));
    checked(first.connect(LinkId{"A-B"}, out1, in1));
    checked(second.connect(LinkId{"A-B"}, out2, in2));
    REQUIRE(fingerprint(first) == fingerprint(second));
}

TEST_CASE("handle throwing copy assignment retains the matching owner and identity") {
    GraphBuilder first;
    GraphBuilder second;
    const auto schema = checked(first.add_schema({SchemaId{"text"}, 1}));
    checked(second.add_schema(schema));
    auto target_node = checked(first.add_node(NodeId{std::string(160, 'a')}, {"kind", schema}));
    const auto source_node = checked(second.add_node(NodeId{std::string(160, 'b')}, {"kind", schema}));
    const auto target_id = target_node.id();
    bool node_threw = false;
    {
        AllocationFailure fail(0);
        try { target_node = source_node; }
        catch (const std::bad_alloc&) { node_threw = true; }
    }
    REQUIRE(node_threw);
    REQUIRE(allocation_injected);
    REQUIRE(target_node.id() == target_id);
    REQUIRE(!second.add_input(target_node, "foreign", schema));
    const auto input = checked(first.add_input(target_node, "in", schema));
    auto target_port = checked(first.add_output(target_node, "out", schema));
    const auto source_port = checked(second.add_output(source_node, "out", schema));
    const auto port_id = target_port.id();
    bool port_threw = false;
    {
        AllocationFailure fail(0);
        try { target_port = source_port; }
        catch (const std::bad_alloc&) { port_threw = true; }
    }
    REQUIRE(port_threw);
    REQUIRE(allocation_injected);
    REQUIRE(target_port.id() == port_id);
    REQUIRE(target_port.local_key() == "out");
    checked(first.connect(LinkId{"retained-owner"}, target_port, input));
    auto* node_alias = &target_node;
    auto* port_alias = &target_port;
    target_node = std::move(*node_alias);
    target_port = std::move(*port_alias);
    REQUIRE(target_node.id() == target_id);
    REQUIRE(target_port.id() == port_id);
}

TEST_CASE("builder stages all throwing result copies before declaration publication") {
    const std::string long_id(160, 'x');
    std::size_t faults = 0;
    for (std::size_t operation = 0; operation < 4U; ++operation) {
        bool completed = false;
        std::size_t operation_faults = 0;
        for (std::size_t nth = 0; nth < 40U; ++nth) {
            GraphBuilder builder;
            const auto schema = checked(builder.add_schema({SchemaId{"base"}, 1}));
            const auto node = checked(builder.add_node(NodeId{"node"}, {"kind", schema}));
            const auto output = checked(builder.add_output(node, "out", schema));
            const auto input = checked(builder.add_input(node, "in", schema));
            const auto before = fingerprint(builder);
            bool threw = false;
            {
                AllocationFailure fail(nth);
                try {
                    if (operation == 0U) checked(builder.add_schema({SchemaId{long_id}, 1}));
                    if (operation == 1U) checked(builder.add_node(NodeId{long_id}, {long_id, schema}));
                    if (operation == 2U) checked(builder.add_output(node, long_id, schema));
                    if (operation == 3U) checked(builder.connect(LinkId{long_id}, output, input));
                } catch (const std::bad_alloc&) { threw = true; }
            }
            if (threw) {
                REQUIRE(allocation_injected);
                REQUIRE(fingerprint(builder) == before);
                ++faults;
                ++operation_faults;
            } else {
                REQUIRE(!allocation_injected);
                completed = true;
                break;
            }
        }
        REQUIRE(completed);
        std::cout << "builder mutator " << operation << " allocation faults: " << operation_faults << '\n';
        REQUIRE(operation_faults != 0U);
    }
    std::cout << "builder allocation boundaries checked: " << faults << '\n';
}

TEST_CASE("builder graph typed transform and local output binding run end to end") {
    for (const auto* sink_name : {"display", "alarm"}) {
        GraphBuilder builder;
        const auto text = checked(builder.add_schema({SchemaId{"text"}, 1}));
        const auto transform = checked(builder.add_node(NodeId{"upper"}, {"upper", text}));
        const auto sink = checked(builder.add_node(NodeId{sink_name}, {"sink", text}));
        const auto input = checked(builder.add_input(transform, "in", text, true));
        const auto output = checked(builder.add_output(transform, "result", text));
        const auto target = checked(builder.add_input(sink, "in", text, false, true));
        checked(builder.connect(LinkId{"route"}, output, target));
        DeterministicRuntime runtime(checked(builder.build()), RuntimeInstanceId{"builder-demo"},
                                     std::make_shared<ManualClock>(0));
        LocalFunctionAdapterConfig config;
        config.node = transform.id();
        config.input_port = input.id();
        config.output_key = output.local_key();
        config.state_schema = config.input_schema = config.output_schema = {text.id, text.version};
        auto behavior = checked(make_typed_transform<std::string, std::string>(std::move(config),
            [](const std::string& input_text) {
                auto result = input_text;
                for (auto& character : result) if (character >= 'a' && character <= 'z') {
                    character = static_cast<char>(character - 'a' + 'A');
                }
                return result;
            }));
        checked(runtime.register_node({transform.id(), std::move(behavior),
            {{output.local_key(), output.id(), false}}}, TypedPayload::from_string(text.id, "")));
        checked(runtime.register_node({sink.id(), std::make_unique<Sink>()}, TypedPayload::from_string(text.id, "")));
        checked(runtime.seal());
        SignalDraft draft;
        draft.destination = transform.id();
        draft.destination_port = input.id();
        draft.payload = checked(encode_payload(std::string{"hello adelia"}, {text.id, text.version}));
        checked(runtime.submit(std::move(draft)));
        REQUIRE(checked(runtime.run_until_idle()) == 2U);
        const auto frame = checked(runtime.inspect());
        const auto* state = frame.find_node(sink.id());
        REQUIRE(state != nullptr);
        REQUIRE(state->state.as_string() == "HELLO ADELIA");
    }
}


TEST_CASE("named inputs preserve explicit descriptors validation and canonical identity") {
    GraphBuilder named;
    GraphBuilder explicit_flags;
    for (GraphBuilder* b : {&named, &explicit_flags}) {
        const auto schema = checked(b->add_schema({SchemaId{"named.text"}, 2}));
        const auto source = checked(b->add_node(NodeId{"source"}, {"source", schema}));
        const auto sink = checked(b->add_node(NodeId{"sink"}, {"sink", schema}));
        const auto ingress = b == &named
            ? checked(b->add_external_input(source, "in", schema))
            : checked(b->add_input(source, "in", schema, true, false));
        const auto required = b == &named
            ? checked(b->add_required_input(sink, "in", schema))
            : checked(b->add_input(sink, "in", schema, false, true));
        const auto output = checked(b->add_output(source, "out", schema));
        const auto& ports = b->definition().ports;
        REQUIRE(ports[0].external_ingress && !ports[0].required);
        REQUIRE(!ports[1].external_ingress && ports[1].required);
        REQUIRE(ingress.direction() == PortDirection::input);
        REQUIRE(required.local_key() == "in");
        const auto issues = b->validate();
        REQUIRE(issues.size() == 1U);
        REQUIRE(issues.front().code == GraphIssueCode::required_input_unbound);
        REQUIRE(!b->build());
        checked(b->connect(LinkId{"producer"}, output, required));
        REQUIRE(b->validate().empty());
    }
    REQUIRE(fingerprint(named) == fingerprint(explicit_flags));
}

TEST_CASE("named inputs share existing rejection and mutation guarantees") {
    for (const bool required : {false, true}) {
        GraphBuilder builder;
        GraphBuilder foreign;
        const auto schema = checked(builder.add_schema({SchemaId{"named.errors"}, 1}));
        checked(foreign.add_schema(schema));
        auto node = checked(builder.add_node(NodeId{"same"}, {"node", schema}));
        const auto other = checked(foreign.add_node(NodeId{"same"}, {"node", schema}));
        const auto declare = [&](const auto& owner, std::string key, SchemaDescriptor type, bool named) {
            if (!named) return builder.add_input(owner, std::move(key), std::move(type), !required, required);
            return required ? builder.add_required_input(owner, std::move(key), std::move(type))
                            : builder.add_external_input(owner, std::move(key), std::move(type));
        };
        checked(declare(node, "exists", schema, true));
        const auto reject = [&](const auto& owner, const std::string& key, SchemaDescriptor type) {
            const auto count = builder.definition().ports.size();
            const auto named = declare(owner, key, type, true);
            const auto explicit_flags = declare(owner, key, type, false);
            REQUIRE(!named && !explicit_flags);
            REQUIRE(named.error().code == explicit_flags.error().code);
            REQUIRE(named.error().message == explicit_flags.error().message);
            REQUIRE(builder.definition().ports.size() == count);
            REQUIRE(builder.definition().ports.front().id == PortId{"n4:same:i:exists"});
        };
        reject(other, "foreign", schema);
        reject(node, "", schema);
        reject(node, "exists", schema);
        reject(node, "version", {schema.id, 2});
        auto moved = std::move(node);
        reject(node, "moved", schema);
        REQUIRE(builder.owns(moved));
        checked(builder.add_input(moved, "ordinary", schema));
        REQUIRE(!builder.definition().ports.back().required);
        REQUIRE(!builder.definition().ports.back().external_ingress);
    }
}

int main() { return adelia::test::run_all(); }
