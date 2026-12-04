# Introduction to ADELIA: applications built from interacting components

```text
lifecycle: draft
scope: operations
owner: SDK and documentation maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, SDK profile or implementation limits change
related: INTRODUCTION-RU.md, QUICKSTART.md, INDEX.md, BETA1_DX_LIMITATIONS.md
```

[Русская версия](INTRODUCTION-RU.md)

## When ADELIA is useful

ADELIA is an embeddable C++17 library for building custom agent systems and
other applications from interacting components. An application can combine
language models with ordinary code, tools and memory, organize multi-stage
tasks, or simulate interacting processes and events with controlled logical
time. It can also run without a model, network or database.

Consider an assistant asked to find and fix a bug in a software project.
It needs source excerpts, a task plan, hypotheses, test results and a record of
what changed. A model can propose a cause; ordinary code can locate references
and run checks. The host decides whether to permit a tool call. Results return
as observations before the next decision. If the task fails, you need to know
which input, state and external result led to that decision.

```text
task -> controller -> request for source or a test
                         -> host checks permission and runs the tool
                         -> observed result enters the graph
                         -> controller updates the next step
```

ADELIA supplies graph definitions, local execution, explicit state and history
for such an application. You supply its algorithms, model clients, storage and
action policy. [coding_agent.cpp](../examples/developer_guide/coding_agent.cpp)
is a bounded demonstration with recorded model proposals and simulated tools;
it is not a ready-made general coding assistant. The wider architecture and
Circuit-Flow research directions are described in the [SDK README](../README.md), supplied at the package root.
The source repository also keeps the public text in
`tools/public-sdk/README-CODING-AGENT.md`.

These mechanisms address concrete development problems:

| Situation | What the application can use |
| --- | --- |
| A delayed response must not be handled before its scheduled time. | Logical time and ordered queues; tests advance time without sleeping. |
| A failure depends on a particular tool response. | Recorded observations and a journal separate local computation from a new external call. |
| One computation should feed a display and a checker. | Output ports and graph links select recipients without changing the computation. |
| A response belongs to an old request or runtime generation. | Host-owned provider binding and admission checks reject stale observations. |

For a few independent operations, ordinary function calls are usually enough.
A graph is useful when event order, local state and component boundaries need
explicit control. The implemented beta.1 candidate is described here; its
[limitations](BETA1_DX_LIMITATIONS.md) are separate from research plans.

## What makes up a graph

### A node and its local state

A **node** identifies a component such as a filter, counter or task controller.
Its runtime instance has local state. A counter might store `10`; an assistant
controller might store its current phase. Another node does not mutate that
state directly. Executable behavior is registered separately from the graph
declaration.

### Input and output ports

A **port** is a named input or output belonging to a node. Inputs distinguish
the kinds of message it accepts; outputs distinguish the results it publishes.
A parser could have `parser_text_in` and `parser_error_out`. The graph setup
names follow the [ADELIA Graph Naming Convention](guides/typed-graph-api.md#graph-object-naming-conventions).

### Links and routing

A **link** connects an output to an input. An output can feed several recipients.
The behavior publishes under a local output key; graph links choose the
recipients. The same behavior can therefore be reused in a graph with a different
display or checker, without hard-coding their identities.

```mermaid
flowchart TB
    I["Input port: sample"] --> N["Sensor node<br/>Local state + behavior"]
    N --> O["Output port: result"]
    O --> D["Display input"]
    O --> A["Alarm input"]
```

As a small teaching example, a temperature processor can publish one normalized
measurement to a display and a threshold checker. The same mechanism carries
test observations between the components of a software assistant.

### Message schemas and codecs

Each port has a **schema**: a format identifier and version. State has its own
schema too. The graph checks compatibility between connected ports. A **codec**
encodes a C++ value into bytes and decodes and validates those bytes. Schema
compatibility alone does not establish that arbitrary bytes are meaningful or
that a factual claim is true.

### Behavior and a state transition

`INodeBehavior::transition()` receives a `NodeTransitionInput`: current local
state and delivered messages. The current runtime delivers **one message per
transition**. Behavior returns a `NodeTransitionOutput` proposing next state
and outgoing messages. It does not directly commit either of them.

```mermaid
flowchart TB
    I["Delivered input + current state"] --> P["Behavior proposes next state and messages"]
    P --> V{"Runtime validates proposal"}
    V -->|Accepted| C["Commit state and outgoing messages"]
    V -->|Rejected| R["Keep state; publish no proposed messages<br/>Journal refusal; input already consumed"]
```

For example, a counter currently holds `10` and proposes `11`, publishing the
result to two recipients:

| Validation outcome | Counter state | Outgoing messages | Delivered input |
| --- | --- | --- | --- |
| Both recipient mailboxes have room. | `11` | Committed to both recipients. | Consumed. |
| One recipient mailbox is full: normal rejection. | `10` | Neither proposed delivery is committed. | Already consumed; refusal is journaled. |

This proposal/validation/commit boundary is not universal transactional rollback.
Input delivery and its journal record precede the callback. Operational failures
have separate semantics; `RunReport` can report an uncertain current step.
An external side effect performed by user code is not undone by rejection.

### Graph definition and runtime instance

`GraphBuilder` describes schemas, nodes, ports and links. Its `build()` validates
the definition; it does not execute functions. `DeterministicRuntime` owns live
state, queues and the journal and invokes registered behavior. Independent
instances can use the same validated definition. The host registers behavior
and initial state, then calls `seal()` to finish configuration.

## Your first graph

The program accepts a name, calls an ordinary `greet` function and stores the
greeting in a receiving node:

```text
host input -> hello.in -> greet -> hello.result -> display.in
```

The complete source is
[hello_world.cpp](../examples/developer_guide/hello_world.cpp).
Building it requires that file and
[graph_support.hpp](../examples/developer_guide/graph_support.hpp) beside it.
`guide::checked`, `guide::require`, `guide::text` and `guide::TextSink` are
defined in this example support header. They are not installed public APIs.

```cpp
#include "graph_support.hpp"

#include <iostream>

std::string greet(const std::string& name) { return "Hello, " + name + "!"; }

int main() try {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const auto hello_node = checked(graph.add_node(NodeId{"hello"}, {"greet", text_schema}));
    const auto display_node = checked(graph.add_node(NodeId{"display"}, {"sink", text_schema}));
    const auto hello_in = checked(graph.add_external_input(hello_node, "in", text_schema));
    const auto hello_result_out = checked(graph.add_output(hello_node, "result", text_schema));
    const auto display_in = checked(graph.add_input(display_node, "in", text_schema));
    checked(graph.connect(LinkId{"hello-display"}, hello_result_out, display_in));

    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"hello-world"},
                                 std::make_shared<ManualClock>(0));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, hello_in, hello_result_out, greet, guide::text("")));
    checked(runtime.register_node({display_node.id(), std::make_unique<guide::TextSink>()}, guide::text("")));
    checked(runtime.seal());
    checked(runtime.submit(SignalDraft::for_ingress(
        hello_node.id(), hello_in.id(), guide::text("ADELIA"))));
    const auto report = runtime.run();
    guide::require(report.committed == 2U && report.stop_reason == RunStopReason::Idle,
                   "hello world did not complete");
    const auto result = checked(runtime.inspect_node(display_node.id())).state.state.as_string();
    guide::require(result == "Hello, ADELIA!", "unexpected greeting");
    std::cout << result << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

Expected output:

```text
Hello, ADELIA!
```

The example uses schema `guide.text`, version 1, for strings and state. The
`greet` and `sink` strings in node declarations identify component kinds; code
is attached when behavior is registered.

### Read the setup in execution order

1. `add_schema()` and `add_node()` declare format descriptors and node identities.
2. Port declarations and `connect()` describe ingress and routing.
3. `graph.build()` validates that structure; the runtime receives it, an instance ID and a clock.
4. `register_typed_transform()` attaches `greet` to the hello node. `register_node()` attaches the sink. Both receive explicit initial states.
5. `seal()` checks readiness. `submit()` then admits an input; admission does not yet mean a transition succeeded.
6. `run()` executes ready work. The two commits are the greeting and the sink update; `inspect_node()` reads the stored result.

### The example support helpers

| Helper from `graph_support.hpp` | What it does |
| --- | --- |
| `guide::checked` | Extracts a `Result<T>` value, or throws `runtime_error` with the failure message; the `Result<void>` overload checks success. |
| `guide::require` | Throws `runtime_error` when a demonstration's condition is false. |
| `guide::text` | Builds a `TypedPayload` of raw string bytes under `guide.text`, revision 1. |
| `guide::TextSink` | Requires one delivered message and proposes its payload as the next local state. |

These are example support, not installed public APIs. An application can handle
`Result` failures without throwing. Argument construction and trusted user code
can still throw; `Result` is not a universal exception boundary.

### What the typed registration helper supplies

`register_typed_transform<std::string, std::string>()` receives the builder and
its port handles. A handle carries an identity and its owning builder token.
The helper checks the graph fingerprint against the runtime, handle ownership,
port directions and common node, then reuses the existing adapter and
`register_node()`. It retains no reference to the builder. Initial state is
explicit. Optional `ResourceBounds` and mailbox capacity follow it; a mailbox
is the node's incoming-message queue.

Use `register_node()` for general behavior or `make_typed_transform()` to
construct typed behavior separately. The latter is useful for manual output
bindings or large registration batches; see
[starter_components.cpp](../examples/developer_guide/starter_components.cpp).
Details are in the [typed API guide](guides/typed-graph-api.md).

## Host inputs

### Input admission

`add_external_input()` declares an input that accepts host ingress.
`add_required_input()` declares an internal input that must have a connection.
Plain `add_input()` still defaults to an optional internal input. The named
helpers delegate to it with flags `(true, false)` and `(false, true)`
respectively.

`SignalDraft::for_ingress()` only constructs an addressed draft and payload;
it neither validates a graph nor reserves queue capacity. `submit()` is the
admission boundary: it checks the address, ingress permission, schema and
available capacity. Omitting delivery time uses current logical time. Explicit
`0` stays zero even after the clock has advanced.

### Encoding and decoding values

`TypedPayload` stores bytes with a schema identifier and version.
`<adelia/typed_nodes.hpp>` provides `encode_payload()`, `decode_payload<T>()`
and `PayloadCodec<T>` in `adelia::standard_nodes`. Built-in codecs support
`std::string` and `std::int64_t`. The string codec preserves every byte without
UTF-8 validation; the integer codec uses eight big-endian bytes.

Custom structures need a `PayloadCodec<T>` specialization. The application
defines the representation, validates lengths and ranges and manages format
versions. Copying native structure memory does not create a portable message.
An explicit codec example is in
[temperature.hpp](../examples/developer_guide/temperature.hpp).

## Custom behavior and state

A typed transform converts input and publishes output while preserving the
node's existing state. Implement `INodeBehavior` for a counter, multiple inputs
or custom transition logic.

The following excerpt defines a complete class, not a program with `main()`.
To register it, use the complete Hello World setup above and replace
`guide::TextSink` with this class. It copies the received message into next
state; input and state schemas match in that graph.

```cpp
#include <adelia/runtime.hpp>
#include <utility>

class TextSink final : public adelia::INodeBehavior {
public:
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        using namespace adelia;
        if (input.delivered_messages.size() != 1U) {
            return Result<NodeTransitionOutput>::failure({
                FailureCode::invalid_argument, "Expected one message", false});
        }
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};
```

`NodeTransitionInput` exposes current state and delivered messages.
`NodeTransitionOutput` owns the proposed next state and outgoing messages.
The runtime checks the result and budgets before committing it.

User C++ code runs with the process's privileges. It must terminate and meet
determinism requirements itself. Network calls, file writes or reading system
time inside a transition can make re-execution unsafe. The host performs
external actions and returns observed results to the graph as messages.

## Logical time

### Schedule and advance

`ManualClock` lets tests exercise delays without waiting. The host advances
time through `advance_time_to()`, and `run()` processes ready messages. The
application chooses the units of logical time.

Run this contextual excerpt after the first `run()` in Hello World, while
`runtime`, `hello_node`, `hello_in` and the example helpers remain alive:

```cpp
checked(runtime.submit(SignalDraft::for_ingress(
    hello_node.id(), hello_in.id(), guide::text("Future event"), LogicalTime{5000})));
checked(runtime.advance_time_to(4999));
const auto before = runtime.run();
checked(runtime.advance_time_to(5000));
const auto after = runtime.run();
```

The new message is not ready in `before`; it can be processed in `after`.

### Read the execution report

The complete [logical_time.cpp](../examples/developer_guide/logical_time.cpp)
and [run_report.cpp](../examples/developer_guide/run_report.cpp) check delays,
step limits, pause and continuation. Inspect `RunReport` fields including
`committed`, `rejected` and `stop_reason`; a budget stop requires an explicit
host decision about further work.

Reproducibility requires the same initial data, state, configuration, input
observation order and time, together with deterministic callbacks. Unrecorded
network results and random numbers fall outside that condition.

## Workflow: coordinating a multi-stage task

The bug-fix assistant needs more than message routing: reproduce a failure,
prepare a patch, then verify the result. Those are work items with dependencies
and explicit completion conditions.

| Concept | What it describes |
| --- | --- |
| Computation graph | Nodes, ports and links used to process messages. |
| `WorkflowDefinition` | Work identities, dependencies and declared workflow structure. |
| `ExecutionPlanRevision` | An immutable plan revision for a particular run. |
| Work/attempt state | What has been selected, started and completed in that run. |

[workflow_definition_plan.cpp](../examples/developer_guide/workflow_definition_plan.cpp)
constructs and validates the definition and plan.
[workflow_coordinator.cpp](../examples/developer_guide/workflow_coordinator.cpp)
demonstrates the bounded local coordinator and its selection/completion path.
The application connects work decisions to runtime execution; graph links do
not themselves establish that a workflow goal has been achieved.

This implemented slice is bounded and local. It is not a universal scheduler,
dynamic graph reconstruction or general workflow Resume. Changing a run plan
does not imply replacing the active graph configuration.

## Journal, snapshots and recovery

### Inspect the journal

`read_journal()` reads admission, delivery and transition history in pages.
Use it to understand why work was accepted or refused. A journal entry is a
record of execution, not permission to repeat an external action.

### Capture a snapshot

`snapshot()` creates a `RuntimeSnapshot` containing state, pending messages,
logical time and execution history. The current restorable snapshot profile
requires **`ManualClock`**, an idle sealed runtime and supported snapshot
contents. It does not save that object to disk for you.

### Play back recorded history

`replay(snapshot, ReplayMode::playback)` reads recorded history without invoking
node behavior or changing the live runtime. Playback is different from
re-executing callbacks. Re-execution requires deterministic behavior and the
same inputs, configuration and observations.

### Restore and explicitly continue

`restore()` needs a compatible prepared instance with its own `ManualClock`,
matching graph identity, registrations and budgets. The restored runtime stays
paused until `resume()`. Only one owner should continue the history: do not run
both the old and restored instances as independent continuations.
[snapshot_replay.cpp](../examples/developer_guide/snapshot_replay.cpp) contains
the full procedure and future-message queue checks. This is local runtime
continuation, not general workflow Resume.

### Persist a bounded workflow session

`adelia::integration::BoundedWorkflowSession` coordinates runtime and workflow
checkpoints through the local file adapter. Its profile has a fixed graph and
initial plan, one serialized owner and one InFlight attempt. Consistently
recorded Completed work is not executed again during recovery; unfinished pure
computation may run again after explicit continuation. See the
[session contract](BOUNDED_WORKFLOW_SESSION.md) and
[durable_workflow.cpp](../examples/developer_guide/durable_workflow.cpp).

This profile provides no power-loss durability or distributed recovery.
Restoring internal state does not undo an email, payment or request sent to an
external system. Unknown external outcomes require application reconciliation.

## External providers

To call a server, the host creates a request, sends it through its own client
and offers the result to `adelia::integration::ProviderAttempt`:

```text
request with ID, generation and deadline
  -> host client -> observed response
  -> ProviderAttempt::accept() -> local delivery -> runtime ingress
```

`ProviderAttempt` checks response binding, generation and deadline. It retains
an admitted completion even after known local delivery rejection. The host may
retry `deliver()` without calling the server again. If a callback throws after
a possible action, delivery becomes uncertain and is not retried automatically.
The host must reconcile the outcome.

This class owns no network, worker threads, timers or permission to perform an
external action. Calls on one instance require serialization. Deadline expiry
closes local admission; it does not prove that the server stopped. See
[ProviderAttempt](PROVIDER_ATTEMPT.md) and the runnable
[fake_http.cpp](../examples/developer_guide/fake_http.cpp), which simulates
responses without a network. Replay uses a recorded result without dispatching
the request again.

## Application memory

For memory, `IMemoryBackend` is available through `<adelia/agent.hpp>`. The
host can implement storage in SQLite or another database and return results
through the graph. `MemoryRecallStatus` distinguishes `matches`, `no_matches`
and `backend_unavailable`: missing information differs from unavailable
storage. `FakeMemoryBackend` keeps records in RAM for tests. It provides no
durable storage, embeddings or automatic knowledge management.
[memory_recall.cpp](../examples/developer_guide/memory_recall.cpp) demonstrates
these outcomes and replay without another search. Call the backend from host
code, outside deterministic transitions.

## Connecting a language model

A language model uses the same host-client boundary.
[coding_agent.cpp](../examples/developer_guide/coding_agent.cpp) demonstrates
a bounded loop: task → model → proposal check → tool → result. By default,
model responses are recorded and tools are simulated. An optional external
Python host supports a bounded experiment with a local OpenAI-compatible
server; instructions are in the
[example catalogue](../examples/developer_guide/README.md).

A general-purpose agent needs application tools, context management and access
restrictions. A model proposal does not authorize an action. Access decisions
and accounting for uncertain external results remain host responsibilities.

## Reusable helpers

`<adelia/starter_nodes.hpp>` contains small pure helpers in
`adelia::starter_nodes`. They belong to target `adelia::standard_nodes`.

| Helper | Responsibility |
| --- | --- |
| `RuleRouter`, `PredicateRouter` | Select a route by key or evaluate a condition |
| `OrderedReducer` | Reduce one bounded batch in declared order |
| `HoldGate` | Match a decision to a request and its generation |
| `RetryPolicy` | Calculate retry eligibility and delay |
| `validate_retrieval()` | Check retrieval binding, disposition and bounds |
| `validate_effect_batch()` | Check request shape and duplicates within a batch |

These helpers do not execute nodes, call the network or grant authority.
`OrderedReducer` does not track background work completion. `HoldGate` does not
record approval consumption; host state must enforce one-use approval.
`RetryPolicy` computes policy, and an unknown physical outcome does not permit
blind retry. Effect-batch validation proves structure, not action permission.
See the [contracts and example](STARTER_COMPONENTS.md).

## Diagnostics

For diagnostics, `<adelia/observability.hpp>` and target `adelia::observability`
provide bounded DOT/JSON projections of the graph, reports and trace. These
are read-only views; they do not mutate the runtime or replace a checkpoint.
The complete example is
[observability.cpp](../examples/developer_guide/observability.cpp), with its
contract in [OBSERVABILITY.md](OBSERVABILITY.md).

## Application scenarios and choosing a tool

Sensor processing naturally separates into normalization, display and threshold
checks. In [temperature_sensor.cpp](../examples/developer_guide/temperature_sensor.cpp),
virtual measurements reach two recipients at scheduled times. A real sensor
needs an application driver.

An analytics application can keep rolling indicators in nodes and check trading
signals against recorded quotes. Broker access, risk controls and reconciliation
of uncertain orders need separate implementations. Suitability for
high-frequency trading has not been established by measurements.

Other projects address different sets of requirements:

| Project | Main comparison area |
| --- | --- |
| [LangGraph](https://docs.langchain.com/oss/python/langgraph/overview) | Model-application graphs, state persistence and human participation |
| [Temporal](https://docs.temporal.io/durable-execution) | Long-running durable workflows with server infrastructure |
| [C++ Actor Framework](https://www.actor-framework.org/) | Interacting actors and concurrent execution |
| [Taskflow](https://taskflow.github.io/) | Task graphs and parallel computation |
| [BehaviorTree.CPP](https://www.behaviortree.dev/) | Behavior trees and action flow control |

ADELIA focuses on a local deterministic runtime embedded in a C++17 application,
with explicit state, time and external observations. Distributed workflow
recovery and ready-made model integrations require other mechanisms. The table
helps compare the libraries' scope; it is not a performance benchmark and does
not imply that they are interchangeable.

## Building and consuming the SDK

### Build and install the SDK

From the extracted SDK root, with CMake 3.20+, Ninja and a C++17 compiler:

```sh
cmake -S . -B .build/intro -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/intro --parallel
ctest --test-dir .build/intro --no-tests=error \
  -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V
cmake --install .build/intro --prefix .build/intro/install
```

For Visual Studio, omit `-G Ninja` and `CMAKE_BUILD_TYPE`, add `--config Release`
to build/install and `-C Release` to CTest. The selector accounts for different
test names in the source repository and SDK and requires a matching test.

### Consume the installed package

Create a separate application directory. Copy `hello_world.cpp` there as
`main.cpp`, together with the example's `graph_support.hpp`. For an installed
package, the complete `CMakeLists.txt` is:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

Pass the absolute installation path:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/absolute/path/to/sdk/.build/intro/install
cmake --build build --parallel
```

### Build the SDK as a subdirectory

Alternatively, place the extracted SDK in `vendor/adelia` inside the application.
Use this complete `CMakeLists.txt` instead of the previous one:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
set(ADELIA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ADELIA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/adelia)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

This path needs no `CMAKE_PREFIX_PATH`. Add `adelia::integration` for provider
attempts, `adelia::agent` for memory, or `adelia::observability` for DOT/JSON.
The [index](INDEX.md) contains the full target map. Headers and libraries must
come from the same revision; beta has no stable ABI promise. Rebuild consumers
after public layout changes.

The extracted SDK also installs this documentation under `share/doc/adelia/`,
with `docs/`, example sources and the cited test fixtures retaining their relative
paths. A custom `CMAKE_INSTALL_DOCDIR` changes that location. Example support
headers stay documentation sources, outside the installed public include set.

## Beta.1 limitations and where to go next

### Configuration cost

Every `register_typed_transform()` call rebuilds and validates the graph during
configuration. In the pinned Windows/GCC 16.1 measurement, registering 1000
nodes took 6.62–7.26 seconds, compared with 14.49–15.55 milliseconds for the
explicit path. This measures setup without timing transition execution.
Use explicit registration for large batches; the workload and source revision
are recorded in the [typed guide](guides/typed-graph-api.md#measured-cold-registration-cost).

### Execution, recovery and qualification

| Area | Boundary |
| --- | --- |
| User C++ execution | Message/state/step budgets bound checked runtime resources. They do not sandbox callbacks, interrupt hung code or control all allocations. |
| Scheduling and recovery | No general distributed scheduler, workflow Resume or power-loss durability. The fixed-plan local session has its own bounded contract. |
| External actions and storage | No exactly-once effect guarantee; fake providers and an in-memory backend are demonstrations, not persistent services. |
| Platform qualification | Consult the selected SDK's manifest. Source-tree builds and export composition checks do not prove an external consumer can build and run the extracted package. |

## Where to go next

After Hello World, try time and sensor examples, then choose a provider,
workflow or agent route. The table keeps the source and exported SDK paths
identical; RU and EN columns select the reading language.

| Purpose | RU | EN |
| --- | --- | --- |
| Short build and first-run path | [Quickstart](QUICKSTART-RU.md) | [Quickstart](QUICKSTART.md) |
| SDK target map and documentation index | [Index](INDEX-RU.md) | [Index](INDEX.md) |
| Sequential developer chapters | [Guide](guides/ru/README.md) | [Guide](guides/en/README.md) |
| Runnable examples and launch commands | — | [Catalogue](../examples/developer_guide/README.md) |
| Typed API and graph object naming | — | [Typed guide](guides/typed-graph-api.md) |

ADELIA is distributed under the [MIT license](../LICENSE).
