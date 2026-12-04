#include "test.hpp"

#include <adelia/GraphBuilder.hpp>
#include <adelia/typed_nodes.hpp>
#include <adelia/runtime/checkpoint_codec.hpp>

#include <array>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>

using namespace adelia;
using namespace adelia::standard_nodes;

namespace {

template <typename T>
T checked(Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return result.take_value();
}

struct TemperatureSample {
    std::int64_t milli_celsius;
};

struct Quote {
    std::int64_t bid;
    std::int64_t ask;
};

struct MoveOnlyReading {
    std::unique_ptr<std::int64_t> value;
};

struct ThrowingValue {};
struct OversizedValue {};

SchemaRef integer_schema() { return {SchemaId{"test.int64-be"}, 1}; }
SchemaRef temperature_schema() { return {SchemaId{"test.temperature-milli-celsius"}, 1}; }

LocalFunctionAdapterConfig config(SchemaRef input, SchemaRef output) {
    LocalFunctionAdapterConfig value;
    value.node = NodeId{"transform"};
    value.input_port = PortId{"input"};
    value.output_key = "result";
    value.state_schema = {SchemaId{"state"}, 1};
    value.input_schema = std::move(input);
    value.output_schema = std::move(output);
    return value;
}

NodeTransitionInput transition_input(TypedPayload payload) {
    NodeTransitionInput input;
    input.local_state = TypedPayload::from_string(SchemaId{"state"}, "unchanged");
    SignalEnvelope envelope;
    envelope.destination = NodeId{"transform"};
    envelope.destination_port = PortId{"input"};
    envelope.payload = std::move(payload);
    input.delivered_messages.push_back(std::move(envelope));
    return input;
}

struct RightFunction {
    std::int64_t operator()(const std::int64_t& value) const { return value; }
};
std::int64_t increment(const std::int64_t& value) { return value + 1; }
struct WrongFunction {
    std::string operator()(const std::int64_t&) const { return {}; }
};
struct MoveOnlyFunction {
    std::unique_ptr<int> state;
    std::int64_t operator()(const std::int64_t& value) const { return value; }
};
struct MutableFunction {
    std::int64_t operator()(const std::int64_t& value) { return value; }
};

template <typename Function, typename = void>
struct HasTypedFactory : std::false_type {};
template <typename Function>
struct HasTypedFactory<Function, std::void_t<decltype(
    make_typed_transform<std::int64_t, std::int64_t>(
        std::declval<LocalFunctionAdapterConfig>(), std::declval<Function>()))>> : std::true_type {};

static_assert(HasTypedFactory<RightFunction>::value);
static_assert(!HasTypedFactory<WrongFunction>::value);
static_assert(!HasTypedFactory<MoveOnlyFunction>::value);
static_assert(!HasTypedFactory<MutableFunction>::value);

}  // namespace

namespace adelia::standard_nodes {

template <>
struct PayloadCodec<TemperatureSample> {
    static Result<std::vector<std::uint8_t>> encode(
        const TemperatureSample& value, std::size_t bound) {
        if (value.milli_celsius < -273150 || value.milli_celsius > 1000000000) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::invalid_argument, "temperature outside declared range", false});
        }
        return PayloadCodec<std::int64_t>::encode(value.milli_celsius, bound);
    }
    static Result<TemperatureSample> decode(
        const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        auto value = PayloadCodec<std::int64_t>::decode(bytes, bound);
        if (!value) return Result<TemperatureSample>::failure(value.error());
        if (value.value() < -273150 || value.value() > 1000000000) {
            return Result<TemperatureSample>::failure(
                {FailureCode::invalid_argument, "temperature outside declared range", false});
        }
        return Result<TemperatureSample>::success({value.value()});
    }
};

template <>
struct PayloadCodec<Quote> {
    static Result<std::vector<std::uint8_t>> encode(const Quote& value, std::size_t bound) {
        if (bound < 16U) return Result<std::vector<std::uint8_t>>::failure(
            {FailureCode::budget_exceeded, "quote requires sixteen bytes", false});
        if (value.bid < 0 || value.ask < value.bid) return Result<std::vector<std::uint8_t>>::failure(
            {FailureCode::invalid_argument, "invalid quote range", false});
        auto bid = PayloadCodec<std::int64_t>::encode(value.bid, 8U);
        auto ask = PayloadCodec<std::int64_t>::encode(value.ask, 8U);
        if (!bid) return bid;
        if (!ask) return ask;
        auto bytes = bid.take_value();
        bytes.insert(bytes.end(), ask.value().begin(), ask.value().end());
        return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
    }
    static Result<Quote> decode(const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        if (bytes.size() > bound || bound < 16U) return Result<Quote>::failure(
            {FailureCode::budget_exceeded, "quote exceeds codec bound", false});
        if (bytes.size() != 16U) return Result<Quote>::failure(
            {FailureCode::invalid_argument, "quote requires exactly sixteen bytes", false});
        auto bid = PayloadCodec<std::int64_t>::decode({bytes.begin(), bytes.begin() + 8}, 8U);
        auto ask = PayloadCodec<std::int64_t>::decode({bytes.begin() + 8, bytes.end()}, 8U);
        if (!bid) return Result<Quote>::failure(bid.error());
        if (!ask) return Result<Quote>::failure(ask.error());
        if (bid.value() < 0 || ask.value() < bid.value()) return Result<Quote>::failure(
            {FailureCode::invalid_argument, "invalid quote range", false});
        return Result<Quote>::success({bid.value(), ask.value()});
    }
};

template <>
struct PayloadCodec<MoveOnlyReading> {
    static Result<std::vector<std::uint8_t>> encode(const MoveOnlyReading& value, std::size_t bound) {
        if (!value.value) return Result<std::vector<std::uint8_t>>::failure(
            {FailureCode::invalid_argument, "reading has no value", false});
        return PayloadCodec<std::int64_t>::encode(*value.value, bound);
    }
    static Result<MoveOnlyReading> decode(const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        auto value = PayloadCodec<std::int64_t>::decode(bytes, bound);
        if (!value) return Result<MoveOnlyReading>::failure(value.error());
        return Result<MoveOnlyReading>::success({std::make_unique<std::int64_t>(value.value())});
    }
};

template <>
struct PayloadCodec<ThrowingValue> {
    static Result<std::vector<std::uint8_t>> encode(const ThrowingValue&, std::size_t) {
        throw std::runtime_error("codec threw");
    }
    static Result<ThrowingValue> decode(const std::vector<std::uint8_t>&, std::size_t) {
        throw std::runtime_error("codec threw");
    }
};

template <>
struct PayloadCodec<OversizedValue> {
    static Result<std::vector<std::uint8_t>> encode(const OversizedValue&, std::size_t) {
        return Result<std::vector<std::uint8_t>>::success({1, 2, 3});
    }
};

}  // namespace adelia::standard_nodes

TEST_CASE("string codec preserves raw octets and explicit schema revision") {
    const SchemaRef schema{SchemaId{"bytes"}, 7};
    const std::string text{"a\0\xffz", 4};
    auto encoded = encode_payload(text, schema, 4);
    REQUIRE(encoded);
    REQUIRE(encoded.value().schema == schema.id);
    REQUIRE(encoded.value().version == 7);
    REQUIRE((encoded.value().bytes == std::vector<std::uint8_t>{0x61, 0, 0xff, 0x7a}));
    auto decoded = decode_payload<std::string>(encoded.value(), schema, 4);
    REQUIRE(decoded);
    REQUIRE(decoded.value() == text);
    REQUIRE(encode_payload(std::string{}, schema, 1));
    REQUIRE(!encode_payload(text, schema, 3));
    REQUIRE(!decode_payload<std::string>(encoded.value(), schema, 3));
}

TEST_CASE("int64 codec golden vectors cover sign and host independent byte order") {
    struct Vector { std::int64_t value; std::array<std::uint8_t, 8> bytes; };
    const std::array<Vector, 5> vectors{{
        {0, {0, 0, 0, 0, 0, 0, 0, 0}},
        {0x0102030405060708LL, {1, 2, 3, 4, 5, 6, 7, 8}},
        {-1, {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}},
        {std::numeric_limits<std::int64_t>::max(), {0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}},
        {std::numeric_limits<std::int64_t>::min(), {0x80, 0, 0, 0, 0, 0, 0, 0}}
    }};
    for (const auto& vector : vectors) {
        const auto encoded = encode_payload(vector.value, integer_schema(), 8);
        REQUIRE(encoded);
        REQUIRE(encoded.value().bytes == std::vector<std::uint8_t>(vector.bytes.begin(), vector.bytes.end()));
        const auto decoded = decode_payload<std::int64_t>(encoded.value(), integer_schema(), 8);
        REQUIRE(decoded);
        REQUIRE(decoded.value() == vector.value);
    }
}

TEST_CASE("codec wrappers reject wrong schema revision malformed length and bounds") {
    auto payload = encode_payload(std::int64_t{7}, integer_schema()).take_value();
    auto wrong_schema = decode_payload<std::int64_t>(payload, {SchemaId{"other"}, 1});
    REQUIRE(!wrong_schema);
    REQUIRE(wrong_schema.error().code == FailureCode::schema_mismatch);
    REQUIRE(!decode_payload<std::int64_t>(payload, {integer_schema().id, 2}));
    REQUIRE(!decode_payload<std::int64_t>(payload, integer_schema(), 0));
    REQUIRE(!encode_payload(std::int64_t{1}, integer_schema(), 7));
    REQUIRE(!encode_payload(std::int64_t{1}, {SchemaId{}, 1}));
    REQUIRE(!encode_payload(std::int64_t{1}, {SchemaId{"x"}, 0}));
    const auto oversized = encode_payload(OversizedValue{}, integer_schema(), 2);
    REQUIRE(!oversized);
    REQUIRE(oversized.error().code == FailureCode::budget_exceeded);
    payload.bytes.pop_back();
    REQUIRE(!decode_payload<std::int64_t>(payload, integer_schema()));
    payload.bytes.push_back(0);
    payload.bytes.push_back(0);
    auto trailing = decode_payload<std::int64_t>(payload, integer_schema());
    REQUIRE(!trailing);
    REQUIRE(trailing.error().code == FailureCode::invalid_argument);
}

TEST_CASE("custom fixed precision temperature codec validates range before transform") {
    auto input = encode_payload(TemperatureSample{22500}, temperature_schema(), 8);
    REQUIRE(input);
    const auto decoded = decode_payload<TemperatureSample>(input.value(), temperature_schema(), 8);
    REQUIRE(decoded);
    REQUIRE(decoded.value().milli_celsius == 22500);
    REQUIRE(!encode_payload(TemperatureSample{-273151}, temperature_schema(), 8));
    auto malformed = encode_payload(std::int64_t{-273151}, temperature_schema(), 8);
    REQUIRE(malformed);
    REQUIRE(!decode_payload<TemperatureSample>(malformed.value(), temperature_schema(), 8));
    auto adapter = make_typed_transform<TemperatureSample, std::int64_t>(
        config(temperature_schema(), integer_schema()), [](const TemperatureSample& value) {
            return value.milli_celsius * 9 / 5 + 32000;
        });
    REQUIRE(adapter);
    auto output = adapter.value()->transition(transition_input(input.take_value()));
    REQUIRE(output);
    REQUIRE(output.value().outgoing.empty());
    REQUIRE(output.value().emissions.front().output_key == "result");
    const auto fahrenheit = decode_payload<std::int64_t>(output.value().emissions.front().payload, integer_schema());
    REQUIRE(fahrenheit);
    REQUIRE(fahrenheit.value() == 72500);
}

TEST_CASE("quote typed transform interoperates with raw payload without trading effects") {
    const SchemaRef quote_schema{SchemaId{"test.quote-micro-units"}, 1};
    auto quote = encode_payload(Quote{1000000, 1000125}, quote_schema, 16);
    REQUIRE(quote);
    auto adapter = make_typed_transform<Quote, std::int64_t>(config(quote_schema, integer_schema()),
        [](const Quote& value) { return Result<std::int64_t>::success(value.ask - value.bid); });
    REQUIRE(adapter);
    auto output = adapter.value()->transition(transition_input(quote.take_value()));
    REQUIRE(output);
    auto spread = decode_payload<std::int64_t>(output.value().emissions.front().payload, integer_schema());
    REQUIRE(spread);
    REQUIRE(spread.value() == 125);
    REQUIRE(!encode_payload(Quote{10, 9}, quote_schema));
    auto trailing = encode_payload(Quote{10, 11}, quote_schema).take_value();
    trailing.bytes.push_back(0);
    REQUIRE(!decode_payload<Quote>(trailing, quote_schema));
}

TEST_CASE("typed adapter accepts move only DTOs without retaining borrowed values") {
    const SchemaRef schema{SchemaId{"test.move-only-reading"}, 1};
    auto input = encode_payload(MoveOnlyReading{std::make_unique<std::int64_t>(42)}, schema);
    REQUIRE(input);
    auto adapter = make_typed_transform<MoveOnlyReading, MoveOnlyReading>(config(schema, schema),
        [](const MoveOnlyReading& reading) { return MoveOnlyReading{
            std::make_unique<std::int64_t>(*reading.value + 1)}; });
    REQUIRE(adapter);
    auto output = adapter.value()->transition(transition_input(input.take_value()));
    REQUIRE(output);
    auto decoded = decode_payload<MoveOnlyReading>(output.value().emissions.front().payload, schema);
    REQUIRE(decoded);
    REQUIRE(*decoded.value().value == 43);
}

TEST_CASE("typed adapter accepts ordinary functions and nonnull function pointers") {
    for (const auto& adapter : {
             make_typed_transform<std::int64_t, std::int64_t>(
                 config(integer_schema(), integer_schema()), increment),
             make_typed_transform<std::int64_t, std::int64_t>(
                 config(integer_schema(), integer_schema()), &increment)}) {
        REQUIRE(adapter);
        auto output = adapter.value()->transition(
            transition_input(encode_payload(std::int64_t{41}, integer_schema()).take_value()));
        REQUIRE(output);
        const auto decoded = decode_payload<std::int64_t>(
            output.value().emissions.front().payload, integer_schema());
        REQUIRE(decoded);
        REQUIRE(decoded.value() == 42);
    }
}

TEST_CASE("typed adapter refuses bad decoding before invoking callable") {
    int calls = 0;
    auto adapter = make_typed_transform<std::int64_t, std::int64_t>(
        config(integer_schema(), integer_schema()), [&](const std::int64_t& value) {
            ++calls; return value;
        });
    REQUIRE(adapter);
    auto input = transition_input({integer_schema().id, 1, {1, 2, 3}});
    REQUIRE(!adapter.value()->transition(input));
    REQUIRE(calls == 0);
    input.delivered_messages.front().payload.version = 2;
    REQUIRE(!adapter.value()->transition(input));
    REQUIRE(calls == 0);
}

TEST_CASE("typed adapter preserves result failures and existing callable exception contract") {
    auto input = transition_input(encode_payload(std::int64_t{1}, integer_schema()).take_value());
    auto refusing = make_typed_transform<std::int64_t, std::int64_t>(config(integer_schema(), integer_schema()),
        [](const std::int64_t&) { return Result<std::int64_t>::failure(
            {FailureCode::validation_failed, "deliberate refusal", false}); });
    REQUIRE(refusing);
    auto refused = refusing.value()->transition(input);
    REQUIRE(!refused);
    REQUIRE(refused.error().code == FailureCode::validation_failed);
    auto throwing = make_typed_transform<std::int64_t, std::int64_t>(config(integer_schema(), integer_schema()),
        [](const std::int64_t&) -> std::int64_t { throw std::runtime_error("call threw"); });
    REQUIRE(throwing);
    auto failed = throwing.value()->transition(input);
    REQUIRE(!failed);
    REQUIRE(failed.error().code == FailureCode::transition_rejected);
    auto allocation = make_typed_transform<std::int64_t, std::int64_t>(config(integer_schema(), integer_schema()),
        [](const std::int64_t&) -> std::int64_t { throw std::bad_alloc{}; });
    REQUIRE(allocation);
    auto no_memory = allocation.value()->transition(input);
    REQUIRE(!no_memory);
    REQUIRE(no_memory.error().code == FailureCode::internal_error);
}

TEST_CASE("codec exceptions propagate directly and reject through adapter boundary") {
    bool thrown = false;
    try { (void)encode_payload(ThrowingValue{}, integer_schema()); }
    catch (const std::runtime_error&) { thrown = true; }
    REQUIRE(thrown);
    auto decoding = make_typed_transform<ThrowingValue, std::int64_t>(config(integer_schema(), integer_schema()),
        [](const ThrowingValue&) { return std::int64_t{1}; });
    REQUIRE(decoding);
    auto input = transition_input(encode_payload(std::int64_t{1}, integer_schema()).take_value());
    auto failed_decode = decoding.value()->transition(input);
    REQUIRE(!failed_decode);
    REQUIRE(failed_decode.error().code == FailureCode::transition_rejected);
    auto encoding = make_typed_transform<std::int64_t, ThrowingValue>(config(integer_schema(), integer_schema()),
        [](const std::int64_t&) { return ThrowingValue{}; });
    REQUIRE(encoding);
    auto failed_encode = encoding.value()->transition(input);
    REQUIRE(!failed_encode);
    REQUIRE(failed_encode.error().code == FailureCode::transition_rejected);
}

TEST_CASE("typed adapter validates configuration and output bounds") {
    auto no_emission = config(integer_schema(), integer_schema());
    no_emission.output_key.clear();
    REQUIRE((!make_typed_transform<std::int64_t, std::int64_t>(std::move(no_emission), RightFunction{})));
    auto existing = config(integer_schema(), integer_schema());
    existing.function = [](const TypedPayload& value) { return Result<TypedPayload>::success(value); };
    REQUIRE((!make_typed_transform<std::int64_t, std::int64_t>(std::move(existing), RightFunction{})));
    using Function = std::int64_t (*)(const std::int64_t&);
    REQUIRE((!make_typed_transform<std::int64_t, std::int64_t>(config(integer_schema(), integer_schema()),
                                                           static_cast<Function>(nullptr))));
    auto bounded = config(integer_schema(), integer_schema());
    bounded.bounds.max_output_payload_bytes = 7;
    auto adapter = make_typed_transform<std::int64_t, std::int64_t>(bounded, RightFunction{});
    REQUIRE(adapter);
    auto output = adapter.value()->transition(
        transition_input(encode_payload(std::int64_t{1}, integer_schema()).take_value()));
    REQUIRE(!output);
    REQUIRE(output.error().code == FailureCode::budget_exceeded);
}

TEST_CASE("handle-aware typed transform infers the existing graph contract") {
    GraphBuilder graph;
    const auto text = graph.add_schema({SchemaId{"test.handle-text"}, 3});
    REQUIRE(text);
    const auto node = graph.add_node(NodeId{"handle-transform"}, {"transform", text.value()});
    REQUIRE(node);
    const auto input = graph.add_input(node.value(), "in", text.value(), true);
    const auto output = graph.add_output(node.value(), "result", text.value());
    REQUIRE(input);
    REQUIRE(output);
    const auto nodes_before = graph.definition().nodes.size();
    const auto ports_before = graph.definition().ports.size();
    const auto links_before = graph.definition().links.size();
    auto adapter = make_typed_transform<std::string, std::string>(
        graph, input.value(), output.value(),
        [](const std::string& value) { return value + "!"; });
    REQUIRE(adapter);
    REQUIRE(graph.definition().nodes.size() == nodes_before);
    REQUIRE(graph.definition().ports.size() == ports_before);
    REQUIRE(graph.definition().links.size() == links_before);

    NodeTransitionInput transition;
    transition.local_state = TypedPayload::from_string(
        text.value().id, "state", text.value().version);
    SignalEnvelope message;
    message.destination = node.value().id();
    message.destination_port = input.value().id();
    message.payload = encode_payload(std::string{"hello"}, {text.value().id, text.value().version}).take_value();
    transition.delivered_messages.push_back(std::move(message));
    const auto result = adapter.value()->transition(transition);
    REQUIRE(result);
    REQUIRE(result.value().emissions.size() == 1U);
    REQUIRE(result.value().emissions.front().output_key == "result");
    const auto emitted = decode_payload<std::string>(
        result.value().emissions.front().payload, {text.value().id, text.value().version});
    REQUIRE(emitted);
    REQUIRE(emitted.value() == "hello!");

    ResourceBounds bounds;
    bounds.max_output_payload_bytes = 1U;
    auto limited = make_typed_transform<std::string, std::string>(
        graph, input.value(), output.value(),
        [](const std::string& value) { return value + "!"; }, bounds);
    REQUIRE(limited);
    REQUIRE(!limited.value()->transition(transition));

    transition.delivered_messages.front().payload.version = text.value().version + 1U;
    REQUIRE(!adapter.value()->transition(transition));
}

TEST_CASE("handle-aware typed transform rejects foreign moved and wrong handles") {
    GraphBuilder graph;
    const auto text = checked(graph.add_schema({SchemaId{"test.handle-errors"}, 1}));
    const auto node = checked(graph.add_node(NodeId{"transform"}, {"transform", text}));
    auto input = checked(graph.add_input(node, "in", text));
    const auto output = checked(graph.add_output(node, "result", text));

    GraphBuilder foreign_graph;
    const auto foreign_text = checked(foreign_graph.add_schema({SchemaId{"test.handle-errors"}, 1}));
    const auto foreign_node = checked(foreign_graph.add_node(NodeId{"transform"}, {"transform", foreign_text}));
    const auto foreign_input = checked(foreign_graph.add_input(foreign_node, "in", foreign_text));
    const auto foreign_output = checked(foreign_graph.add_output(foreign_node, "result", foreign_text));
    REQUIRE((!make_typed_transform<std::string, std::string>(
        graph, foreign_input, output, [](const std::string& value) { return value; })));
    REQUIRE((!make_typed_transform<std::string, std::string>(
        graph, input, foreign_output, [](const std::string& value) { return value; })));

    REQUIRE((!make_typed_transform<std::string, std::string>(
        graph, output, input, [](const std::string& value) { return value; })));

    auto moved_input = std::move(input);
    REQUIRE(graph.owns(moved_input));
    REQUIRE(!graph.owns(input));
    REQUIRE((!make_typed_transform<std::string, std::string>(
        graph, input, output, [](const std::string& value) { return value; })));

    const auto other_node = checked(graph.add_node(NodeId{"other"}, {"transform", text}));
    const auto other_output = checked(graph.add_output(other_node, "result", text));
    REQUIRE((!make_typed_transform<std::string, std::string>(
        graph, moved_input, other_output, [](const std::string& value) { return value; })));
}

namespace {

struct RegistrationGraph {
    GraphBuilder graph;
    SchemaDescriptor state = checked(graph.add_schema({SchemaId{"registration.state"}, 3}));
    SchemaDescriptor input_schema = checked(graph.add_schema({SchemaId{"registration.input"}, 2}));
    SchemaDescriptor output_schema = checked(graph.add_schema({SchemaId{"registration.output"}, 4}));
    GraphBuilder::NodeHandle transform = checked(graph.add_node(NodeId{"transform"}, {"typed", state}));
    GraphBuilder::NodeHandle first = checked(graph.add_node(NodeId{"first"}, {"sink", output_schema}));
    GraphBuilder::NodeHandle second = checked(graph.add_node(NodeId{"second"}, {"sink", output_schema}));
    GraphBuilder::PortHandle input = checked(graph.add_input(transform, "in", input_schema, true));
    GraphBuilder::PortHandle output = checked(graph.add_output(transform, "result", output_schema));
    GraphBuilder::PortHandle first_in = checked(graph.add_input(first, "in", output_schema));
    GraphBuilder::PortHandle second_in = checked(graph.add_input(second, "in", output_schema));

    RegistrationGraph() {
        REQUIRE(graph.connect(LinkId{"first"}, output, first_in));
        REQUIRE(graph.connect(LinkId{"second"}, output, second_in));
    }
    TypedPayload initial_state() const {
        return TypedPayload::from_string(state.id, "unchanged", state.version);
    }
    SignalDraft message(std::int64_t value = 7) const {
        SignalDraft draft;
        draft.destination = transform.id();
        draft.destination_port = input.id();
        draft.payload = checked(encode_payload(value, {input_schema.id, input_schema.version}));
        return draft;
    }
};

class RegistrationSink final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        NodeTransitionOutput result;
        result.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(result));
    }
};

void register_sinks(DeterministicRuntime& runtime, const RegistrationGraph& graph) {
    for (const auto& node : {graph.first.id(), graph.second.id()}) {
        REQUIRE(runtime.register_node({node, std::make_unique<RegistrationSink>()},
            checked(encode_payload(std::int64_t{0}, {graph.output_schema.id, graph.output_schema.version}))));
    }
}

void require_unregistered(const DeterministicRuntime& runtime) {
    const auto frame = checked(runtime.inspect());
    REQUIRE(frame.node_states.empty());
    REQUIRE(frame.pending_signals.empty());
    REQUIRE(frame.journal_records.empty());
    REQUIRE(frame.next_event_number == 1U);
    REQUIRE(frame.next_enqueue_sequence == 1U);
    REQUIRE(frame.next_journal_sequence == 1U);
    REQUIRE(!runtime.sealed());
}

struct CopyObserved {
    int* copies;
    explicit CopyObserved(int& value) : copies(&value) {}
    CopyObserved(const CopyObserved& other) : copies(other.copies) { ++*copies; }
    std::int64_t operator()(const std::int64_t& value) const { return value + 1; }
};

}  // namespace

TEST_CASE("typed registration matches the explicit path including fanout checkpoint bytes") {
    RegistrationGraph graph;
    const auto definition = checked(graph.graph.build());
    std::string explicit_bytes;
    for (const bool convenience : {false, true}) {
        DeterministicRuntime runtime(definition, RuntimeInstanceId{"equivalent"}, std::make_shared<ManualClock>(0));
        REQUIRE(runtime.definition_fingerprint() == definition.fingerprint());
        if (convenience) {
            REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime,
                graph.graph, graph.input, graph.output, increment, graph.initial_state())));
        } else {
            auto behavior = checked(make_typed_transform<std::int64_t, std::int64_t>(
                graph.graph, graph.input, graph.output, increment));
            REQUIRE(runtime.register_node({graph.transform.id(), std::move(behavior),
                {{graph.output.local_key(), graph.output.id(), false}}}, graph.initial_state()));
        }
        REQUIRE(!runtime.sealed());
        REQUIRE(checked(runtime.inspect()).journal_records.empty());
        register_sinks(runtime, graph);
        REQUIRE(runtime.seal());
        REQUIRE(runtime.submit(graph.message()));
        const auto report = runtime.run();
        REQUIRE(report.committed == 3U);
        REQUIRE(report.rejected == 0U);
        REQUIRE(report.stop_reason == RunStopReason::Idle);
        for (const auto& node : {graph.first.id(), graph.second.id()}) {
            const auto view = checked(runtime.inspect_node(node));
            REQUIRE(checked(decode_payload<std::int64_t>(view.state.state,
                {graph.output_schema.id, graph.output_schema.version})) == 8);
        }
        REQUIRE(checked(runtime.inspect_node(graph.transform.id())).state.state.as_string() == "unchanged");
        const auto bytes = checked(encode_runtime_checkpoint(checked(runtime.snapshot())));
        if (!convenience) explicit_bytes = bytes;
        else REQUIRE(bytes == explicit_bytes);
    }
}

TEST_CASE("typed registration supports named const temporary and copy only callables") {
    struct CopyOnly {
        CopyOnly() = default;
        CopyOnly(const CopyOnly&) = default;
        CopyOnly(CopyOnly&&) = delete;
        std::int64_t operator()(const std::int64_t& value) const { return value; }
    };
    RegistrationGraph graph;
    const auto definition = checked(graph.graph.build());
    const auto run = [&](auto&& callable) {
        DeterministicRuntime runtime(definition, RuntimeInstanceId{"callables"}, std::make_shared<ManualClock>(0));
        REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
            graph.input, graph.output, std::forward<decltype(callable)>(callable), graph.initial_state())));
        register_sinks(runtime, graph);
        REQUIRE(runtime.seal());
        REQUIRE(runtime.submit(graph.message()));
        REQUIRE(runtime.run().committed == 3U);
    };
    RightFunction named;
    const RightFunction constant;
    CopyOnly copy_only;
    const CopyOnly constant_copy_only;
    auto explicit_adapter = checked(make_typed_transform<std::int64_t, std::int64_t>(
        config(integer_schema(), integer_schema()), copy_only));
    REQUIRE(explicit_adapter->transition(transition_input(
        checked(encode_payload(std::int64_t{7}, integer_schema())))));
    run(named);
    run(constant);
    run(RightFunction{});
    run(copy_only);
    run(constant_copy_only);
    run([](const std::int64_t& value) { return Result<std::int64_t>::success(value); });
}

TEST_CASE("typed registration accepts equivalent declaration order across independent runtimes") {
    RegistrationGraph graph;
    auto reordered = graph.graph.definition();
    std::reverse(reordered.schemas.begin(), reordered.schemas.end());
    std::reverse(reordered.nodes.begin(), reordered.nodes.end());
    std::reverse(reordered.ports.begin(), reordered.ports.end());
    std::reverse(reordered.links.begin(), reordered.links.end());
    const auto definition = checked(GraphValidator{}.validate_definition(std::move(reordered)));
    REQUIRE(definition.fingerprint() == checked(graph.graph.build()).fingerprint());
    for (const auto* id : {"first-runtime", "second-runtime"}) {
        DeterministicRuntime runtime(definition, RuntimeInstanceId{id}, std::make_shared<ManualClock>(0));
        REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
            graph.input, graph.output, increment, graph.initial_state())));
        register_sinks(runtime, graph);
        REQUIRE(runtime.seal());
        REQUIRE(runtime.submit(graph.message()));
        REQUIRE(runtime.run().committed == 3U);
    }
}

TEST_CASE("typed registration rejects invalid handles without capturing callable or changing runtime") {
    RegistrationGraph graph;
    RegistrationGraph foreign;
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"handles"},
                                 std::make_shared<ManualClock>(0));
    int copies = 0;
    const CopyObserved callable(copies);
    const auto reject = [&](const auto& input, const auto& output) {
        const auto result = register_typed_transform<std::int64_t, std::int64_t>(runtime,
            graph.graph, input, output, callable, graph.initial_state());
        REQUIRE(!result);
        REQUIRE(result.error().code == FailureCode::invalid_argument);
        REQUIRE(copies == 0);
        require_unregistered(runtime);
    };
    reject(foreign.input, graph.output);
    reject(graph.input, foreign.output);
    reject(graph.output, graph.input);
    reject(graph.first_in, graph.output);
    auto moved = std::move(graph.input);
    reject(graph.input, graph.output);
    graph.input = std::move(moved);
    auto moved_output = std::move(graph.output);
    reject(graph.input, graph.output);
    graph.output = std::move(moved_output);
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, callable, graph.initial_state())));
}

TEST_CASE("typed registration checks complete graph compatibility before callable capture") {
    RegistrationGraph graph;
    const auto original = checked(graph.graph.build());
    for (const bool change_links : {false, true}) {
        auto different = graph.graph.definition();
        if (change_links) different.links.pop_back();
        else {
            different.ports.front().schema = graph.state.id;
            different.ports.front().schema_version = graph.state.version;
        }
        DeterministicRuntime runtime(checked(GraphValidator{}.validate_definition(std::move(different))),
            RuntimeInstanceId{"overlap"}, std::make_shared<ManualClock>(0));
        int copies = 0;
        const auto result = register_typed_transform<std::int64_t, std::int64_t>(runtime,
            graph.graph, graph.input, graph.output, CopyObserved(copies), graph.initial_state());
        REQUIRE(!result);
        REQUIRE(result.error().code == FailureCode::validation_failed);
        REQUIRE(copies == 0);
        require_unregistered(runtime);
        REQUIRE(runtime.definition_fingerprint() != original.fingerprint());
    }
}

TEST_CASE("typed registration rejects bad state bounds mailbox duplicate and sealed runtime") {
    RegistrationGraph graph;
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"reject"},
                                 std::make_shared<ManualClock>(0));
    auto wrong_state = graph.initial_state();
    ++wrong_state.version;
    auto state = register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, wrong_state);
    REQUIRE(!state);
    REQUIRE(state.error().code == FailureCode::schema_mismatch);
    require_unregistered(runtime);
    ResourceBounds invalid;
    invalid.max_payload_bytes = 0;
    REQUIRE((!register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state(), invalid)));
    require_unregistered(runtime);
    REQUIRE((!register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state(), {}, 0U)));
    require_unregistered(runtime);
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state(), {}, 1U)));
    const auto duplicate = register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state());
    REQUIRE(!duplicate);
    REQUIRE(duplicate.error().code == FailureCode::duplicate_id);
    REQUIRE(checked(runtime.inspect()).node_states.size() == 1U);
    register_sinks(runtime, graph);
    REQUIRE(runtime.seal());
    const auto before = checked(encode_runtime_checkpoint(checked(runtime.snapshot())));
    REQUIRE((!register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state())));
    REQUIRE(checked(encode_runtime_checkpoint(checked(runtime.snapshot()))) == before);
    REQUIRE(runtime.submit(graph.message()));
    const auto full = runtime.submit(graph.message(9));
    REQUIRE(!full);
    REQUIRE(runtime.run().committed == 3U);
}

TEST_CASE("typed registration retains unconnected publication refusal and callable exception policy") {
    RegistrationGraph graph;
    auto disconnected = checked(graph.graph.add_output(graph.transform, "unconnected", graph.output_schema));
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"unconnected"},
                                 std::make_shared<ManualClock>(0));
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, disconnected, increment, graph.initial_state())));
    register_sinks(runtime, graph);
    REQUIRE(runtime.seal());
    REQUIRE(runtime.submit(graph.message()));
    REQUIRE(runtime.run().rejected == 1U);
    REQUIRE(checked(runtime.inspect_node(graph.transform.id())).state.revision == 0U);

    for (const bool allocation : {false, true}) {
        DeterministicRuntime throwing(checked(graph.graph.build()), RuntimeInstanceId{"throws"},
                                     std::make_shared<ManualClock>(0));
        REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(throwing, graph.graph,
            graph.input, graph.output, [allocation](const std::int64_t&) -> std::int64_t {
                if (allocation) throw std::bad_alloc{};
                throw std::runtime_error("typed function threw");
            }, graph.initial_state())));
        register_sinks(throwing, graph);
        REQUIRE(throwing.seal());
        REQUIRE(throwing.submit(graph.message()));
        REQUIRE(throwing.run().rejected == 1U);
    }
}

TEST_CASE("typed registration construction exceptions and runtime state budget retain their boundaries") {
    struct ThrowingCopy {
        ThrowingCopy() = default;
        ThrowingCopy(const ThrowingCopy&) {
            // MSVC Release must retain a reachable path after callable capture.
            volatile bool fail_copy = true;
            if (fail_copy) throw std::bad_alloc{};
        }
        std::int64_t operator()(const std::int64_t& value) const { return value; }
    };
    RegistrationGraph graph;
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"copy-failure"},
                                 std::make_shared<ManualClock>(0));
    const ThrowingCopy callable;
    bool threw = false;
    try {
        (void)register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
            graph.input, graph.output, callable, graph.initial_state());
    } catch (const std::bad_alloc&) { threw = true; }
    REQUIRE(threw);
    require_unregistered(runtime);
    ResourceBounds bounds;
    bounds.max_output_payload_bytes = 7U;
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, increment, graph.initial_state(), bounds)));
    register_sinks(runtime, graph);
    REQUIRE(runtime.seal());
    REQUIRE(runtime.submit(graph.message()));
    REQUIRE(runtime.run().rejected == 1U);

    ExecutionBudget budget;
    budget.max_state_bytes = 1U;
    DeterministicRuntime limited(checked(graph.graph.build()), RuntimeInstanceId{"state-bound"},
                                 std::make_shared<ManualClock>(0), budget);
    const auto rejected = register_typed_transform<std::int64_t, std::int64_t>(limited,
        graph.graph, graph.input, graph.output, increment, graph.initial_state());
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::budget_exceeded);
    require_unregistered(limited);
}

TEST_CASE("typed registration owns its configuration after the builder is destroyed") {
    std::unique_ptr<DeterministicRuntime> runtime;
    SignalDraft ingress;
    {
        RegistrationGraph graph;
        runtime = std::make_unique<DeterministicRuntime>(checked(graph.graph.build()),
            RuntimeInstanceId{"owned-config"}, std::make_shared<ManualClock>(0));
        REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(*runtime, graph.graph,
            graph.input, graph.output, increment, graph.initial_state())));
        register_sinks(*runtime, graph);
        REQUIRE(runtime->seal());
        ingress = graph.message();
    }
    REQUIRE(runtime->submit(std::move(ingress)));
    REQUIRE(runtime->run().committed == 3U);
}


TEST_CASE("typed registration rejects a builder changed after runtime construction") {
    RegistrationGraph graph;
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"changed-builder"},
                                 std::make_shared<ManualClock>(0));
    checked(graph.graph.add_output(graph.transform, "added-later", graph.output_schema));
    int copies = 0;
    const CopyObserved callable(copies);
    const auto rejected = register_typed_transform<std::int64_t, std::int64_t>(runtime,
        graph.graph, graph.input, graph.output, callable, graph.initial_state());
    REQUIRE(!rejected && rejected.error().code == FailureCode::validation_failed);
    REQUIRE(copies == 0);
    require_unregistered(runtime);
}

TEST_CASE("typed registration stages bindings before callable copying can destroy handles") {
    struct DestroyBuilderOnCopy {
        std::unique_ptr<RegistrationGraph>* graph;
        explicit DestroyBuilderOnCopy(std::unique_ptr<RegistrationGraph>& owner) : graph(&owner) {}
        DestroyBuilderOnCopy(const DestroyBuilderOnCopy& other) : graph(other.graph) { graph->reset(); }
        std::int64_t operator()(const std::int64_t& value) const { return value + 1; }
    };
    auto graph = std::make_unique<RegistrationGraph>();
    DeterministicRuntime runtime(checked(graph->graph.build()), RuntimeInstanceId{"staged-binding"},
                                 std::make_shared<ManualClock>(0));
    register_sinks(runtime, *graph);
    const auto ingress = graph->message();
    const DestroyBuilderOnCopy callable(graph);
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime,
        graph->graph, graph->input, graph->output, callable, graph->initial_state())));
    REQUIRE(!graph);
    REQUIRE(runtime.seal());
    REQUIRE(runtime.submit(ingress));
    REQUIRE(runtime.run().committed == 3U);
    REQUIRE(checked(runtime.inspect_node(NodeId{"first"})).state.state.bytes ==
        checked(encode_payload(std::int64_t{8}, {SchemaId{"registration.output"}, 4})).bytes);
}

TEST_CASE("typed registration keeps adapter state bounds distinct from runtime admission") {
    RegistrationGraph graph;
    ResourceBounds adapter;
    adapter.max_state_bytes = 2U;
    ExecutionBudget budget;
    budget.max_state_bytes = 100U;
    DeterministicRuntime runtime(checked(graph.graph.build()), RuntimeInstanceId{"adapter-state"},
                                 std::make_shared<ManualClock>(0), budget);
    int calls = 0;
    REQUIRE((register_typed_transform<std::int64_t, std::int64_t>(runtime, graph.graph,
        graph.input, graph.output, [&calls](const std::int64_t& value) { ++calls; return value; },
        graph.initial_state(), adapter)));
    register_sinks(runtime, graph);
    REQUIRE(runtime.seal());
    REQUIRE(runtime.submit(graph.message()));
    REQUIRE(runtime.run().rejected == 1U);
    REQUIRE(calls == 0);
    REQUIRE(checked(runtime.inspect_node(graph.transform.id())).state.state.as_string() == "unchanged");

    adapter.max_state_bytes = 100U;
    budget.max_state_bytes = 2U;
    DeterministicRuntime admission(checked(graph.graph.build()), RuntimeInstanceId{"runtime-state"},
                                   std::make_shared<ManualClock>(0), budget);
    const auto rejected = register_typed_transform<std::int64_t, std::int64_t>(admission, graph.graph,
        graph.input, graph.output, increment, graph.initial_state(), adapter);
    REQUIRE(!rejected && rejected.error().code == FailureCode::budget_exceeded);
    require_unregistered(admission);
}

int main() { return adelia::test::run_all(); }
