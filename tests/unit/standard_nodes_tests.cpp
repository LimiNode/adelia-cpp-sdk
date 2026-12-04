#include "test.hpp"

#include <adelia/standard_nodes.hpp>

#include <algorithm>
#include <cctype>
#include <string>

using namespace adelia;
using namespace adelia::standard_nodes;

namespace {

SchemaRef text_in() { return {SchemaId{"text"}, 1}; }
SchemaRef text_out() { return {SchemaId{"upper"}, 1}; }

TypedPayload payload(SchemaRef schema, std::string value) {
    return TypedPayload::from_string(schema.id, std::move(value), schema.version);
}

}  // namespace

TEST_CASE("schema compatibility checks identity but not bytes") {
    REQUIRE(schema_compatibility_check(payload(text_in(), "not-json"), text_in()));
    const auto mismatch_result = schema_compatibility_check(
        payload(text_in(), "x"), SchemaRef{SchemaId{"other"}, 1});
    REQUIRE(!mismatch_result);
    REQUIRE(mismatch_result.error().code == FailureCode::schema_mismatch);
}

TEST_CASE("typed transform is deterministic and bounded") {
    const auto transformed = typed_transform(
        payload(text_in(), "Ada"), text_in(), text_out(),
        [](const TypedPayload& input) {
            auto output = payload(text_out(), input.as_string());
            std::transform(output.bytes.begin(), output.bytes.end(), output.bytes.begin(),
                           [](std::uint8_t value) { return static_cast<std::uint8_t>(std::toupper(value)); });
            return Result<TypedPayload>::success(std::move(output));
        });
    REQUIRE(transformed);
    REQUIRE(transformed.value().as_string() == "ADA");

    const auto too_large = typed_transform(
        payload(text_in(), "Ada"), text_in(), text_out(),
        [](const TypedPayload& input) { return Result<TypedPayload>::success(payload(text_out(), input.as_string())); },
        ResourceBounds{2});
    REQUIRE(!too_large);
    REQUIRE(too_large.error().code == FailureCode::budget_exceeded);
}

TEST_CASE("predicate and artifact compare expose bounded dispositions") {
    const auto accepted = predicate_gate(
        payload(text_in(), "ok"), text_in(),
        [](const TypedPayload& input) { return Result<bool>::success(input.as_string() == "ok"); });
    REQUIRE(accepted);
    REQUIRE(accepted.value());

    const auto equal = artifact_compare(payload(text_in(), "same"), payload(text_in(), "same"));
    REQUIRE(equal);
    REQUIRE(equal.value() == ArtifactComparison::equal);
    const auto different = artifact_compare(payload(text_in(), "a"), payload(text_in(), "b"));
    REQUIRE(different.value() == ArtifactComparison::different);
    const auto incompatible = artifact_compare(payload(text_in(), "a"), payload(text_out(), "a"));
    REQUIRE(!incompatible);

    TypedPayload invalid = payload(text_in(), "invalid");
    invalid.version = 0;
    REQUIRE(!artifact_compare(invalid, invalid));
}

TEST_CASE("local function adapter preserves state and emits one typed signal") {
    LocalFunctionAdapterConfig config;
    config.node = NodeId{"transform"};
    config.output_port = PortId{"transform-out"};
    config.input_port = PortId{"transform-in"};
    config.destination = NodeId{"sink"};
    config.destination_port = PortId{"sink-in"};
    config.state_schema = {SchemaId{"state"}, 1};
    config.input_schema = text_in();
    config.output_schema = text_out();
    config.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string() + "!"));
    };
    const auto expected_node = config.node;
    const auto expected_input_port = config.input_port;

    auto adapter = LocalFunctionAdapter::create(std::move(config));
    REQUIRE(adapter);
    NodeTransitionInput input;
    input.local_state = payload({SchemaId{"state"}, 1}, "state");
    SignalEnvelope message;
    message.event_id = EventId{"event-1"};
    message.trace_id = TraceId{"trace-1"};
    message.destination = expected_node;
    message.destination_port = expected_input_port;
    message.payload = payload(text_in(), "hello");
    input.delivered_messages.push_back(message);
    auto output = adapter.value()->transition(input);
    REQUIRE(output);
    REQUIRE(output.value().next_state == input.local_state);
    REQUIRE(output.value().outgoing.size() == 1U);
    REQUIRE(output.value().outgoing.front().payload.as_string() == "hello!");

    input.delivered_messages.push_back(message);
    REQUIRE(!adapter.value()->transition(input));
}

TEST_CASE("local function adapter rejects a message for another destination") {
    LocalFunctionAdapterConfig config;
    config.node = NodeId{"transform"};
    config.output_port = PortId{"transform-out"};
    config.input_port = PortId{"transform-in"};
    config.destination = NodeId{"sink"};
    config.destination_port = PortId{"sink-in"};
    config.state_schema = {SchemaId{"state"}, 1};
    config.input_schema = text_in();
    config.output_schema = text_out();
    config.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string()));
    };
    auto adapter = LocalFunctionAdapter::create(std::move(config));
    REQUIRE(adapter);
    NodeTransitionInput input;
    input.local_state = payload({SchemaId{"state"}, 1}, "state");
    SignalEnvelope message;
    message.destination = NodeId{"other"};
    message.destination_port = PortId{"transform-in"};
    message.payload = payload(text_in(), "hello");
    input.delivered_messages.push_back(message);
    REQUIRE(!adapter.value()->transition(input));
}

TEST_CASE("local function adapter enforces state and execution bounds") {
    LocalFunctionAdapterConfig config;
    config.node = NodeId{"transform"};
    config.output_port = PortId{"transform-out"};
    config.input_port = PortId{"transform-in"};
    config.destination = NodeId{"sink"};
    config.destination_port = PortId{"sink-in"};
    config.state_schema = {SchemaId{"state"}, 1};
    config.input_schema = text_in();
    config.output_schema = text_out();
    config.bounds = ResourceBounds{1024, 1024, 1024, 2};
    config.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string()));
    };
    auto adapter = LocalFunctionAdapter::create(std::move(config));
    REQUIRE(adapter);
    NodeTransitionInput input;
    input.local_state = payload({SchemaId{"state"}, 1}, "state");
    SignalEnvelope message;
    message.destination = NodeId{"transform"};
    message.destination_port = PortId{"transform-in"};
    message.payload = payload(text_in(), "ok");
    input.delivered_messages.push_back(message);
    REQUIRE(!adapter.value()->transition(input));
    input.local_state = payload({SchemaId{"state"}, 1}, "x");
    input.budget.max_state_bytes = 0;
    REQUIRE(!adapter.value()->transition(input));
}

TEST_CASE("local function adapter validates effective resource bounds") {
    LocalFunctionAdapterConfig config;
    config.node = NodeId{"transform"};
    config.output_port = PortId{"transform-out"};
    config.input_port = PortId{"transform-in"};
    config.destination = NodeId{"sink"};
    config.destination_port = PortId{"sink-in"};
    config.state_schema = {SchemaId{"state"}, 1};
    config.input_schema = text_in();
    config.output_schema = text_out();
    config.bounds = ResourceBounds{0, 64, 64, 64};
    config.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string()));
    };
    REQUIRE(LocalFunctionAdapter::create(std::move(config)));

    LocalFunctionAdapterConfig invalid;
    invalid.node = NodeId{"transform"};
    invalid.output_port = PortId{"transform-out"};
    invalid.input_port = PortId{"transform-in"};
    invalid.destination = NodeId{"sink"};
    invalid.destination_port = PortId{"sink-in"};
    invalid.state_schema = {SchemaId{"state"}, 1};
    invalid.input_schema = text_in();
    invalid.output_schema = text_out();
    invalid.bounds = ResourceBounds{0, 0, 64, 64};
    invalid.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string()));
    };
    REQUIRE(!LocalFunctionAdapter::create(std::move(invalid)));
}

TEST_CASE("local function adapter rejects unsupported message batches") {
    LocalFunctionAdapterConfig config;
    config.node = NodeId{"transform"};
    config.output_port = PortId{"transform-out"};
    config.input_port = PortId{"transform-in"};
    config.destination = NodeId{"sink"};
    config.destination_port = PortId{"sink-in"};
    config.state_schema = {SchemaId{"state"}, 1};
    config.input_schema = text_in();
    config.output_schema = text_out();
    config.function = [](const TypedPayload& input) {
        return Result<TypedPayload>::success(payload(text_out(), input.as_string()));
    };
    auto adapter = LocalFunctionAdapter::create(std::move(config));
    REQUIRE(adapter);
    NodeTransitionInput input;
    input.local_state = payload({SchemaId{"state"}, 1}, "state");
    input.budget.max_messages = 2;
    SignalEnvelope message;
    message.destination = NodeId{"transform"};
    message.destination_port = PortId{"transform-in"};
    message.payload = payload(text_in(), "hello");
    input.delivered_messages.push_back(std::move(message));
    REQUIRE(!adapter.value()->transition(input));
}

int main() { return adelia::test::run_all(); }
