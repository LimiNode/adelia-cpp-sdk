# 8. From computational graphs to agents

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](07-replay-and-storage.md) · [Contents](README.md) · [Русский](../ru/08-agents-and-authority.md) · [Next](09-api-reference.md)


## 8.1. An agent as a group of nodes

An agent loop can combine task input, planning, memory and response.
[static_dialogue_replay](../../../examples/static_dialogue_replay/main.cpp) defines
five components in [scenario.hpp](../../../examples/static_dialogue_replay/scenario.hpp).
They execute in one runtime:

```mermaid
flowchart TB
  H[Host input] --> F[AgentFacadeNode]
  F --> U[UserInputNode]
  U --> P[PlannerStubNode]
  P --> M[FakeMemoryNode]
  M --> P
  P --> R[ResponseNode]
  R --> F
```

Excerpt from `register_dialogue_nodes` (runtime already exists; inside
`namespace adelia::example`):

```cpp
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
```

`AgentFacadeConfig` supplies public input, internal output, result input and
the internal entry address. Forwarding preserves facade state; a returned
payload is retained. The facade creates neither a separate runtime nor a
universal agent, and grants no authority. This older example uses explicit
directed drafts checked against graph links.

`FakeMemoryNode` is example behavior with strings in local state.
`IMemoryBackend` / `FakeMemoryBackend` in chapter 6 are a separate host-side
interface and RAM backend, not this node. The planner is a stub and calls no LLM.

## 8.2. Give a node a bounded perspective

Complete program with `graph_support.hpp` beside it:

```cpp
#include "graph_support.hpp"

int main() {
    using namespace adelia;
    auto graph = guide::make_text_runtime("perspective-example");
    PermittedPerspective view;
    view.id = PerspectiveId{"sensor-view"};
    view.owner = graph.sink_node_id;
    view.accessible_nodes = {graph.sink_node_id};
    view.facts = {guide::text("observed:22 C")};
    view.valid_at = 0;
    guide::checked(graph.runtime->set_perspective(graph.sink_node_id, view));
    const auto node = guide::checked(graph.runtime->inspect_node(graph.sink_node_id));
    const auto historical = guide::checked(graph.runtime->historical_perspective(
        graph.sink_node_id, node.through_journal_sequence));
    const auto system = guide::checked(graph.runtime->reconstruct_system(
        {graph.sink_node_id}, node.through_journal_sequence));
    guide::require(node.state.perspective == view, "perspective not retained");
    guide::require(historical.perspective == view, "historical perspective differs");
    guide::require(system.represented_nodes.size() == 1U &&
        system.represented_nodes.front().perspective == view, "system projection differs");
}
```

The callback receives a copy of `input.perspective`: facts and accessible node
references selected by the application. Inclusion does not prove truth.
`accessible_nodes` does not allow arbitrary reads of neighbors' state.
`set_perspective` runs on a sealed runtime between transitions and is journaled.
`historical_perspective` and `reconstruct_system` are operator observations at
an inclusive journal frontier; behavior does not automatically receive them.

## 8.3. Build your own coding-agent loop

[coding_agent.cpp](../../../examples/developer_guide/coding_agent.cpp) fixes
`calculator.py` and verifies the result. The following types and excerpts live
in that file's anonymous namespace; the full executable supplies their context.

```cpp
struct State {
    char phase{'I'}; // Initial, Model, Tool, Done or Stopped.
    unsigned decisions{0};
    bool tests_passed{false};
    char pending{'-'};
    std::string context;
};
```

`I` is initial, `M` awaits a model decision, `T` awaits a tool result, `D` is
done and `S` stopped. Decisions are bounded by eight and context by 16384 bytes.
An edit clears `tests_passed`; `pending` distinguishes read, write and test.
State, incoming event and outgoing command have separate schemas.

```mermaid
%%{init: {"sequence": {"actorMargin":20,"width":90,"diagramMarginX":8}}}%%
sequenceDiagram
  participant H as Host
  participant C as Controller
  participant O as Outbox
  H->>C: event
  C->>O: request
  O-->>H: committed request
  H->>C: recorded result
```

At the end of `Controller::transition`:

```cpp
NodeTransitionOutput output;
output.next_state = payload(encode(next), state_schema_ref);
output.emit("request", payload(std::move(command), command_schema_ref));
return Result<NodeTransitionOutput>::success(std::move(output));
```

The controller proposes state and a message through local `request`; it calls
neither model nor tools. `Loop` connects that output to `outbox.in`, registered
with `TextSink`. `send` submits an event, requires two commits (controller and
outbox), then reads the committed request. Committing it in the runtime does
not grant permission for an external effect; the host checks authority before
calling a tool.

In `recorded()` the application supplies five decisions instead of a live model:

```cpp
Loop loop;
FakeTools tools;
const std::vector<Proposal> model{
    {"read_file", "calculator.py", "", ""}, {"run_tests", "", "", ""},
    {"replace_text", "calculator.py", "return a - b", "return a + b"},
    {"run_tests", "", "", ""}, {"finish", "", "", "fixed and tested"}};
auto command = loop.send("START");
for (const auto& chosen : model) {
    require(command.rfind("MODEL ", 0) == 0U, "expected another model request");
    command = loop.send(frame("DECISION", chosen));
    if (chosen.action != "finish") {
        require(command == frame("TOOL", chosen), "authorized proposal changed");
        command = loop.send(tools.invoke(chosen));
    }
}
```

The complete `Loop` class from the same file shows port setup, the `request`
binding, outbox registration and event ingress. `Controller`, `State`, `payload`
and schema refs are defined earlier in the full source:

```cpp
class Loop {
public:
    Loop() {
        using namespace adelia;
        GraphBuilder graph;
        const auto event_schema = checked(graph.add_schema({event_schema_ref.id, event_schema_ref.version}));
        const auto state_schema = checked(graph.add_schema({state_schema_ref.id, state_schema_ref.version}));
        const auto command_schema = checked(graph.add_schema({command_schema_ref.id, command_schema_ref.version}));
        const auto controller_node = checked(graph.add_node(NodeId{"controller"}, {"coding-loop", state_schema}));
        const auto outbox_node = checked(graph.add_node(NodeId{"outbox"}, {"host-request", command_schema}));
        m_controller_node_id = controller_node.id();
        m_outbox_node_id = outbox_node.id();
        m_controller_event_in_id = checked(graph.add_external_input(controller_node, "event", event_schema)).id();
        const auto controller_request_out = checked(graph.add_output(controller_node, "request", command_schema));
        const auto outbox_in = checked(graph.add_input(outbox_node, "in", command_schema));
        checked(graph.connect(LinkId{"controller-host"}, controller_request_out, outbox_in));
        m_runtime = std::make_unique<DeterministicRuntime>(checked(graph.build()),
            RuntimeInstanceId{"coding-agent"}, std::make_shared<ManualClock>(0));
        checked(m_runtime->register_node({controller_node.id(), std::make_unique<Controller>(),
            {{controller_request_out.local_key(), controller_request_out.id(), false}}}, payload(encode({}), state_schema_ref)));
        checked(m_runtime->register_node({outbox_node.id(), std::make_unique<guide::TextSink>()},
            payload("", command_schema_ref)));
        checked(m_runtime->seal());
    }
    std::string send(std::string event) {
        checked(m_runtime->submit(adelia::SignalDraft::for_ingress(
            m_controller_node_id, m_controller_event_in_id, payload(std::move(event), event_schema_ref))));
        const auto result = m_runtime->run(4);
        require(result.committed == 2U && result.rejected == 0U &&
            result.stop_reason == adelia::RunStopReason::Idle, "loop event refused");
        return checked(m_runtime->inspect_node(m_outbox_node_id)).state.state.as_string();
    }
    std::uint64_t revision() const {
        return checked(m_runtime->inspect_node(m_controller_node_id)).state.revision;
    }
private:
    std::unique_ptr<adelia::DeterministicRuntime> m_runtime;
    adelia::NodeId m_controller_node_id;
    adelia::NodeId m_outbox_node_id;
    adelia::PortId m_controller_event_in_id;
};
```

Read → failing test → edit → retest → finish. `FakeTools` checks the proposal
and returns a `RESULT` observation. `ProviderAttempt` binds one local response
without authorizing the operation. The controller checks the event against
the current phase, allowed tools/paths, decision count and field/context bounds.
Premature finish and exhausted budgets stop the loop; a `RESULT` outside the
waiting-tool phase is rejected.

The tutorial host exchanges requests and results sequentially. The `RESULT`
protocol carries no request or attempt ID: a late result from an earlier tool
can be indistinguishable from the current result during a later waiting-tool
phase. Asynchronous tools need explicit request/attempt correlation at the
host boundary and in the result protocol. Phase checking alone cannot provide it.

```text
recorded model calls=5; fake tool calls=4; network calls=0
```

Use chapter 1's CTest selector with `coding_agent`. The default uses fake tools
without network. `--stdio` accepts an external host through the
[protocol](../../../examples/developer_guide/README.md#external-host-protocol).
To replace the decision provider, the host translates its model response into
`DECISION`, checks allowed operations and returns `RESULT`; the C++ controller
stays unchanged. This bounded example policy is not an OS sandbox or general
A5/A5b effect enforcement.

### Running with Bonsai 2

The [Python host](../../../examples/developer_guide/run_bonsai_coding_agent.py)
checks the local server's /v1/models, submits proposals to the C++ controller
through --stdio and operates on its own two fixture files. replace_text changes
one fragment and run_tests checks addition. The permitted arithmetic AST
rejects arbitrary imports and calls. Configuration stays in
.adelia-local/model-providers.json, which is not exported. The configured
model ID must match server discovery.

Python 3.10+ and an existing loopback OpenAI-compatible server are required
only for the optional live run. Unavailable settings/server mean
Unavailable/Skipped, not runtime failure. See the
[launch commands](../../../examples/developer_guide/README.md#optional-bonsai-2-run).
Receipts keep binding identity, hashes, latency and usage rather than raw
model output. Ordinary CTest is offline.


## 8.4. Check authority before an external operation

A model proposal, local admission and actual execution are separate steps. This
complete program uses the constructs exercised in `authority_tests.cpp`: epoch-1
lease, renewal to 2, stale-request rejection, partition and revocation. Put
`graph_support.hpp` beside it; link `adelia::standard_nodes` and `adelia::authority`.

```cpp
#include "graph_support.hpp"
#include <adelia/authority.hpp>

int main() {
    using namespace adelia;
    using guide::checked;
    using guide::require;
    const AuthorityId authority_id{"deploy"};
    const AuthorityOperationId operation_id{"deploy"};
    const FaultDomainId control_domain{"control"}, worker_domain{"worker"};
    AuthorityLedger ledger{AuthorityLedgerId{"ledger-example"}};
    checked(ledger.register_authority({authority_id, operation_id, control_domain}, AuthorityTime{0}));
    PartitionSimulator topology{PartitionTopologyId{"topology-example"}};
    checked(topology.register_domain({control_domain, std::nullopt}, AuthorityTime{0}));
    checked(topology.register_domain({worker_domain, control_domain}, AuthorityTime{0}));
    checked(topology.connect(control_domain, worker_domain, AuthorityTime{1}));
    const auto first = checked(ledger.grant_lease({authority_id, AuthorityHolderId{"session"},
        worker_domain, AuthorityScopeId{"service"}, 0, AuthorityTime{10}, AuthorityTime{30}}, AuthorityTime{10}));
    auto request = [&](const AuthorityLease& lease, const char* id) {
        return AuthorityPermissionRequest{AuthorityRequestId{id}, 1, lease.ledger, lease.authority,
            operation_id, lease.holder, lease.holder_fault_domain, lease.id, lease.epoch, lease.scope};
    };
    const auto allowed = checked(ledger.evaluate(request(first, "first"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{10}))));
    require(allowed.admitted() && first.epoch == 1, "initial lease failed");
    const auto second = checked(ledger.grant_lease({authority_id, first.holder, worker_domain,
        first.scope, first.epoch, AuthorityTime{12}, AuthorityTime{40}}, AuthorityTime{12}));
    require(second.epoch == 2, "renewal did not rotate epoch");
    const auto stale = checked(ledger.evaluate(request(first, "old"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{13}))));
    require(stale.reason == AuthorityRejectionReason::stale_epoch, "old epoch admitted");
    require(checked(ledger.evaluate(request(second, "current"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{13})))).admitted(), "current lease rejected");
    checked(topology.disconnect(control_domain, worker_domain, AuthorityTime{14}));
    const auto partitioned = checked(ledger.evaluate(request(second, "partition"),
        checked(topology.observe_reachability(worker_domain, AuthorityTime{14}))));
    require(partitioned.reason == AuthorityRejectionReason::authority_domain_unreachable, "partition ignored");
    checked(ledger.revoke_lease(authority_id, second.epoch, AuthorityTime{15}));
    require(!ledger.current_lease(authority_id), "revoked lease retained");
}
```

The program exits 0 without output. `AuthorityTime` is a distinct type with a
clock-interpretation profile, not runtime `LogicalTime`. The ledger stores local
definitions, leases, epochs and evidence. The simulator models domain reachability;
it is neither a real-network observation nor an authority source. `admitted()`
does not execute an action. An application must separately govern the effect
path, freshness, fencing and reconciliation. General physical-effect enforcement,
distributed consensus and exactly-once are outside beta.1.

## 8.5. Further research

The current foundation already supports custom agent loops. Circuit-Flow,
local contexts and governed architecture evolution remain research directions
in the [SDK README](../../../README.md). They are not
required to execute this teaching loop.
