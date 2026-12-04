# 2. Your first graph: messages, state and results

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](01-introduction.md) · [Contents](README.md) · [Русский](../ru/02-first-graph.md) · [Next](03-ports-and-payload.md)

The task is to turn `hello adelia` into `HELLO ADELIA`. Two nodes, `upper`
and `second`, reuse the same ASCII uppercase function and send their results
to one sink. The function converts only ASCII `a`–`z`; it does not perform
Unicode case conversion. The second instance changes the recipient from
`display` to `alarm`, keeping the same graph shape and transformation.

### First instance: display

```mermaid
flowchart TB
  I["host ingress"] --> U["upper.in → uppercase → upper.result"]
  I --> S["second.in → uppercase → second.result"]
  U --> D["display.in"]
  S --> D
```

### Second instance: alarm

```mermaid
flowchart TB
  I["host ingress"] --> U["upper.in → uppercase → upper.result"]
  I --> S["second.in → uppercase → second.result"]
  U --> D["alarm.in"]
  S --> D
```

## 2.1. Complete working program

Save this beside [graph_support.hpp](../../../examples/developer_guide/graph_support.hpp).
It matches [hello_graph.cpp](../../../examples/developer_guide/hello_graph.cpp).
`demonstrate` builds a fresh instance for each recipient. `checked` extracts a
`Result` value or throws, `require` checks an example condition, `text` constructs
the example's string payload, and `TextSink` retains the last input. These are
example helpers, not installed API.

```cpp
#include "graph_support.hpp"

#include <iostream>

namespace {

std::string uppercase(const std::string& input) {
    auto result = input;
    for (auto& character : result) if (character >= 'a' && character <= 'z') {
        character = static_cast<char>(character - 'a' + 'A');
    }
    return result;
}

void demonstrate(const char* recipient) {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const GraphNodeSpec operation{"uppercase", text_schema};
    const auto upper_node = checked(graph.add_node(NodeId{"upper"}, operation));
    const auto second_node = checked(graph.add_node(NodeId{"second"}, operation));
    const auto sink_node = checked(graph.add_node(NodeId{recipient}, {"sink", text_schema}));
    const auto upper_in = checked(graph.add_external_input(upper_node, "in", text_schema));
    const auto second_in = checked(graph.add_external_input(second_node, "in", text_schema));
    const auto upper_result_out = checked(graph.add_output(upper_node, "result", text_schema));
    const auto second_result_out = checked(graph.add_output(second_node, "result", text_schema));
    const auto sink_in = checked(graph.add_required_input(sink_node, "in", text_schema));
    checked(graph.connect(LinkId{"first-sink"}, upper_result_out, sink_in));
    checked(graph.connect(LinkId{"second-sink"}, second_result_out, sink_in));
    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"hello"},
                                 std::make_shared<ManualClock>(0));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, upper_in, upper_result_out, uppercase, guide::text("")));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, second_in, second_result_out, uppercase, guide::text("")));
    checked(runtime.register_node({sink_node.id(), std::make_unique<guide::TextSink>()}, guide::text("")));
    checked(runtime.seal());
    for (const auto& endpoint : {std::make_pair(upper_node.id(), upper_in.id()),
                                 std::make_pair(second_node.id(), second_in.id())}) {
        checked(runtime.submit(SignalDraft::for_ingress(
            endpoint.first, endpoint.second, guide::text("hello adelia"))));
    }
    const auto report = runtime.run();
    guide::require(report.committed == 4U && report.rejected == 0U, "graph did not commit four steps");
    const auto result = checked(runtime.inspect_node(sink_node.id()));
    guide::require(result.state.state.as_string() == "HELLO ADELIA", "unexpected sink result");
    guide::require(upper_result_out.id() != second_result_out.id(), "local keys collided");
    auto wrong_payload = guide::text("wrong revision");
    wrong_payload.version = 2;
    guide::require(!decode_payload<std::string>(wrong_payload, {text_schema.id, text_schema.version}), "wrong codec revision accepted");
    std::cout << recipient << ": " << result.state.state.as_string() << "; committed=4\n";
}

}  // namespace

int main() try {
    demonstrate("display");
    demonstrate("alarm");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Expected output:

```text
display: HELLO ADELIA; committed=4
alarm: HELLO ADELIA; committed=4
```

The submit loop sends **two** messages. Each transform commits once and emits
one result; the sink commits twice. That makes four commits. Both outputs use
local key `result` but have different global `PortId` values. `uppercase` knows
neither recipient. The second graph changes the recipient's identity while
keeping two transform nodes connected to one sink and reusing the function.

`add_external_input` permits host ingress; `add_required_input` requires an
internal link. Handles belong to their builder. `register_typed_transform`
checks the full fingerprint and ports, then transfers the adapter and explicit
initial state through `register_node`. It does not seal or run the graph and
retains no builder. After seal, the host submits inputs; omitted time selects
the current logical clock. An explicit `0` remains zero.

Names follow the [Graph Naming Convention](../typed-graph-api.md#graph-object-naming-conventions).
See the [typed API guide](../typed-graph-api.md) for explicit registration and
configuration cost.

## 2.2. What happens

1. SystemDefinition describes topology without executors; GraphValidator produces a ValidatedSystemDefinition with a fingerprint.
2. Registration supplies owned behavior and initial state. Seal checks readiness; adding arbitrary nodes after sealing is not permitted.
3. Submit checks ingress and admits an ordered signal. Admission is not transition success.
4. Runtime calls transition for a ready message. Behavior returns a proposal without directly mutating a neighbor.
5. Runtime checks schema, routing, mailbox capacity and budgets before commit.
6. Inspect_node returns an owned operator observation, including the node's queue. Behavior is not given arbitrary access to other nodes.

RunReport distinguishes processed, committed and rejected steps. Four commits
in this example represent two transformations and two sink operations.
The compatibility `run_until_idle` count includes rejections; use `run()`
and inspect its report in new code.

## 2.3. Why propose rather than mutate?

Suppose a behavior increments a counter and then discovers that a recipient's
mailbox is full. Arbitrary user mutations cannot generally be rolled back.
Instead, behavior receives local state and returns `next_state` and outgoing
message proposals. Runtime controls their commit. C++ callbacks are not
sandboxed: a file write or HTTP call inside one is not undone by rejection.

## 2.4. Rejection and unfinished work

[run_report.cpp](../../../examples/developer_guide/run_report.cpp) admits a
normal, rejected and future input. After two steps it reports processed=2,
committed=1, rejected=1 and FuturePending. Future work is not ready before
t=1000; pause prevents execution even after advancing the clock.

The example checks `run(0)` and the step limit. If the last allowed step
empties the queue, the stop reason is Idle, not StepLimit. On
OperationalFailure inspect `operational_failure` and `current_step_uncertain`;
the report does not guarantee rollback of the current step.
