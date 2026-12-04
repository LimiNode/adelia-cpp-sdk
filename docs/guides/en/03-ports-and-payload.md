# 3. Ports, payloads and reusable nodes

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](02-first-graph.md) · [Contents](README.md) · [Русский](../ru/03-ports-and-payload.md) · [Next](04-time-and-sensors.md)


## 3.1. From a value to its recipient

Behavior publishes through a local output. Registration binds that key to a
global port, and graph links select recipients. One filter can serve a display,
an alarm or both without changing its algorithm. Fan-out creates ordered
deliveries, not worker threads.

```mermaid
flowchart TB
  V["C++ value"] --> C["PayloadCodec / encode_payload"]
  C --> P["TypedPayload: schema, revision, bytes"]
  P --> E["emit: local output key"]
  E --> B["OutputPortBinding: global output"]
  B --> L["Graph links → recipient input"]
  L --> D["decode_payload → C++ value"]
```

## 3.2. Building and validating a graph

Excerpt from `main` in [temperature_sensor.cpp](../../../examples/developer_guide/temperature_sensor.cpp),
after `using namespace adelia; using namespace adelia::standard_nodes; using guide::checked;`:

```cpp
GraphBuilder graph;
const auto temperature_schema = checked(graph.add_schema({SchemaId{"guide.temperature-milli-celsius"}, 1}));
const auto count_schema = checked(graph.add_schema({SchemaId{"guide.count"}, 1}));
const auto sensor_node = checked(graph.add_node(NodeId{"sensor"}, {"sensor", count_schema}));
const auto display_node = checked(graph.add_node(NodeId{"display"}, {"display", count_schema}));
const auto alarm_node = checked(graph.add_node(NodeId{"alarm"}, {"threshold", count_schema}));
const auto sensor_in = checked(graph.add_external_input(sensor_node, "in", temperature_schema));
const auto sensor_sample_out = checked(graph.add_output(sensor_node, "sample", temperature_schema));
const auto display_in = checked(graph.add_input(display_node, "in", temperature_schema));
const auto alarm_in = checked(graph.add_input(alarm_node, "in", temperature_schema));
checked(graph.connect(LinkId{"display"}, sensor_sample_out, display_in));
checked(graph.connect(LinkId{"alarm"}, sensor_sample_out, alarm_in));
```

`add_schema` returns a `SchemaDescriptor`: identity and revision. `SchemaRef`
passes that pair to a codec. `_schema` and `_schema_ref` distinguish the roles.
`NodeId` and `PortId` are distinct strong types. The local `sample` key is
resolved within one registration; `sensor_sample_out.id()` is the graph's global
output identity.

`GraphBuilder` constructs a `SystemDefinition`; `build` returns the validated
graph and fingerprint, without creating executors. This separate negative
exercise needs `graph_support.hpp` and `using namespace adelia;` inside `main`:

```cpp
GraphBuilder graph;
const auto text_schema = guide::checked(graph.add_schema({SchemaId{"text"}, 1}));
const auto count_schema = guide::checked(graph.add_schema({SchemaId{"count"}, 1}));
const auto source_node = guide::checked(graph.add_node(NodeId{"source"}, {"source", text_schema}));
const auto sink_node = guide::checked(graph.add_node(NodeId{"sink"}, {"sink", count_schema}));
const auto source_out = guide::checked(graph.add_output(source_node, "out", text_schema));
const auto sink_in = guide::checked(graph.add_input(sink_node, "in", count_schema));
guide::require(!graph.connect(LinkId{"incompatible"}, source_out, sink_in), "incompatible ports connected");
```

## 3.3. Encoding, decoding and failures

This complete small program uses the example's `graph_support.hpp` and
[temperature.hpp](../../../examples/developer_guide/temperature.hpp) beside `main.cpp`.
It exits 0 without output when the roundtrips succeed and wrong schema,
revision, range and bounds are rejected.

```cpp
#include "graph_support.hpp"
#include "temperature.hpp"

int main() {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    const SchemaRef text_schema_ref{SchemaId{"guide.text"}, 1};
    const auto text_payload = guide::checked(encode_payload(std::string{"hello"}, text_schema_ref, 32));
    guide::require(guide::checked(decode_payload<std::string>(text_payload, text_schema_ref, 32)) == "hello", "text roundtrip");
    const SchemaRef temperature_schema_ref{SchemaId{"guide.temperature-milli-celsius"}, 1};
    const auto sample_payload = guide::checked(encode_payload(guide::Temperature{22500}, temperature_schema_ref, 8));
    guide::require(guide::checked(decode_payload<guide::Temperature>(sample_payload, temperature_schema_ref, 8)).milli_celsius == 22500, "temperature roundtrip");
    guide::require(!decode_payload<guide::Temperature>(sample_payload, {temperature_schema_ref.id, 2}, 8), "wrong revision accepted");
    guide::require(!decode_payload<guide::Temperature>(sample_payload, {SchemaId{"other"}, 1}, 8), "wrong schema accepted");
    guide::require(!encode_payload(guide::Temperature{-273151}, temperature_schema_ref, 8), "invalid range accepted");
    guide::require(!encode_payload(guide::Temperature{22500}, temperature_schema_ref, 7), "short bound accepted");
}
```

The wrappers check schema, revision and size. The codec checks content. The
built-in string codec stores arbitrary bytes without UTF-8 validation; int64
uses eight big-endian bytes. Naming a schema does not validate arbitrary bytes.

## 3.4. A custom DTO

Complete `temperature.hpp` (an example type, not library API):

```cpp
#pragma once

#include <adelia/typed_nodes.hpp>

namespace guide {

struct Temperature {
    std::int64_t milli_celsius;
};

}  // namespace guide

namespace adelia::standard_nodes {

template <>
struct PayloadCodec<guide::Temperature> {
    static Result<std::vector<std::uint8_t>> encode(const guide::Temperature& sample, std::size_t bound) {
        if (sample.milli_celsius < -273150 || sample.milli_celsius > 1000000) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return PayloadCodec<std::int64_t>::encode(sample.milli_celsius, bound);
    }
    static Result<guide::Temperature> decode(const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        auto decoded = PayloadCodec<std::int64_t>::decode(bytes, bound);
        if (!decoded) return Result<guide::Temperature>::failure(decoded.error());
        if (decoded.value() < -273150 || decoded.value() > 1000000) {
            return Result<guide::Temperature>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return Result<guide::Temperature>::success({decoded.value()});
    }
};

}  // namespace adelia::standard_nodes
```

The range is −273150 to 1000000 milli-Celsius, at 0.001°C precision. Exactly eight
bytes are required, so trailing bytes fail. Native struct memory is not a portable
wire format: padding and endianness may differ between ABIs.

## 3.5. Behavior and publication

Complete class from `temperature_sensor.cpp`, after including both example headers:

```cpp
class TemperatureNode final : public adelia::INodeBehavior {
public:
    TemperatureNode(bool publish, bool alert) : m_publish(publish), m_alert(alert) {}
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        using namespace adelia;
        using namespace adelia::standard_nodes;
        if (input.delivered_messages.size() != 1U) return Result<NodeTransitionOutput>::failure(
            {FailureCode::invalid_argument, "one temperature required", false});
        auto sample = decode_payload<guide::Temperature>(input.delivered_messages.front().payload,
            {SchemaId{"guide.temperature-milli-celsius"}, 1}, 8);
        if (!sample) return Result<NodeTransitionOutput>::failure(sample.error());
        auto count = decode_payload<std::int64_t>(input.local_state, {SchemaId{"guide.count"}, 1}, 8);
        if (!count) return Result<NodeTransitionOutput>::failure(count.error());
        NodeTransitionOutput output;
        output.next_state = guide::checked(encode_payload(
            count.value() + (!m_alert || sample.value().milli_celsius > 28000 ? 1 : 0),
            {SchemaId{"guide.count"}, 1}, 8));
        if (m_publish) output.emit("sample", input.delivered_messages.front().payload);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    bool m_publish;
    bool m_alert;
};
```

`input` is borrowed for the synchronous callback. The node decodes one message
and its counter state, proposes new state and calls `emit` with key `sample`.
Returning success does not commit the proposal.

In `main`, after runtime construction, registration supplies the output binding:

```cpp
const auto count_state = checked(encode_payload(std::int64_t{0}, {count_schema.id, 1}, 8));
checked(runtime.register_node({sensor_node.id(), std::make_unique<TemperatureNode>(true, false),
    {{"sample", sensor_sample_out.id(), false}}}, count_state));
```

The third `OutputPortBinding` field disallows an unconnected output. Runtime
checks port ownership, schema, links, mailbox capacity and budgets. Directed
drafts are a separate low-level route; they cannot mix with emissions in one
proposal.

## 3.6. External input and function adapters

After registering all three behaviors and sealing, the same `main` submits readings:

```cpp
const std::array<std::int64_t, 3> samples{{21000, 22500, 29000}};
for (std::size_t index = 0; index < samples.size(); ++index) {
    checked(runtime.submit(SignalDraft::for_ingress(sensor_node.id(), sensor_in.id(),
        checked(encode_payload(guide::Temperature{samples[index]}, {temperature_schema.id, 1}, 8)),
        static_cast<LogicalTime>(index) * 1000)));
}
```

`SignalDraft::for_ingress` constructs a record; `submit` owns admission and event
identity. Omitted time selects the current clock; explicit `0` remains zero.
Declarations do not replace ingress validation.

For ordinary functions use `register_typed_transform<In, Out>` or
`make_typed_transform` with explicit registration. A callable returns `Out` or
`Result<Out>` and must be copyable under `std::function`; move-only DTOs are
supported. The adapter runs decode/call/encode and checks bounds, without
bounding the function's internal allocations or interrupting it by wall-clock.
Direct codec/factory calls can throw; a callback is not a sandbox.

See the [typed API](../typed-graph-api.md),
[starter components](../../../examples/developer_guide/starter_components.cpp) and
[standard node consumer](../../../examples/standard_node_consumer/main.cpp).
