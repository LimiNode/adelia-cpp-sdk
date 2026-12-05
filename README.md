# ADELIA C++ SDK

<p align="center">
  <img src="docs/adelia-logo.png" alt="ADELIA" width="640">
</p>

ADELIA is an embeddable C++17 library for typed graphs and deterministic local execution. Build computational and agent systems from components with their own state, explicit connections and inspectable event history.

Language: **EN** · [RU](README-RU.md)

Introduction: [EN](docs/INTRODUCTION.md) · [RU](docs/INTRODUCTION-RU.md)

[Features](#beta1-features) · [Installation](#installation) · [Quickstart](#quickstart) · [Documentation](#documentation) · [Support the project](#support-the-project)

**Status:** beta.1 candidate.

## Why ADELIA?

ADELIA is an embeddable computational graph runtime. It lets developers assemble their own agent environment, event-driven system or simulator of event-driven systems in which processes, controllers and agents exchange messages under controlled logical time. In an application with a language model, the graph can implement an agent loop. The same library also executes ordinary C++ algorithms without an LLM.

Consider an assistant that analyzes documents, checks claims and builds a report. You can define which operations run ordinary code, which use a model, where intermediate results live and when a result may be accepted. ADELIA is designed for building systems with that level of control.

### How agent harnesses are organized

An agent harness connects a model to context, memory, tools and an execution environment. Many agents use a loop in which the model selects an action, the application calls a tool and its observation returns to context.

```mermaid
flowchart TB
    U["Task"] --> L["Model"]
    L --> D{"Next action"}
    D -->|Tool| T["Tool call"]
    T --> O["Result / context"]
    O --> L
    D -->|Done| R["Answer"]
```

Modern projects extend this pattern in different directions. [Deep Agents](https://github.com/langchain-ai/deepagents), for example, adds planning, filesystem context, subagents and tools, including MCP. The following diagrams illustrate representative mechanisms; the linked documentation provides further detail.

**[LangGraph](https://docs.langchain.com/oss/python/langgraph/graph-api)** — a graph of steps using a state schema and control-flow edges. Conditional edges, Send and Command support choosing work at runtime.

```mermaid
flowchart TB
    S["Shared state: State"]
    S --> A["Node: analyze"]
    A -->|Update| S
    S --> B["Node: verify"]
    B -->|Update| S
    A -.->|Control edge| B
    B -.-> C["Next work"]
```

**[DeepSeek Harness](https://github.com/deepseek-ai/deepseek-harness/blob/master/docs/architecture.md)** — a composition of plugins and services built on Cordis. Model adapters, tools, session history and the agent loop can be contributed separately. The diagram shows service composition, not task execution flow.

```mermaid
flowchart TB
    P["Application profile"] --> C["Cordis: service composition"]
    C --> M["Model adapter"]
    C --> T["Tools"]
    C --> H["Session history"]
    C --> L["Agent loop"]
```

**[Harness²](https://arxiv.org/abs/2610.14224)** — research on recursive harness refinement. At task level, edits are proposed and probed; across tasks, lessons inform later refinement. [HarnessFlow](https://arxiv.org/abs/2611.06254) explores candidate architectures through an MCTS-guided refinement tree. Both study harness changes rather than merely tool selection.

```mermaid
flowchart TB
    A["Base harness"] --> P["Propose"]
    P --> V["Probe"]
    V --> C["Compose"]
    C --> R["Refined harness"]
    V -.-> E["Experience and evidence"]
    E -.-> I["Improvement harness"]
    I -.->|Next task| P
```

### ADELIA's computational components

In the document assistant, claim extraction, verification and report assembly can be separate nodes. When a node needs search or a model, the host performs the external request and submits its observation to the graph.

```mermaid
flowchart TB
    U["Document"] --> X["Extract claims"]
    X -->|Claims| A["Check facts and rules"]
    X -->|Questions| B["Prepare query"]
    B --> Q["Host request"]
    Q -.-> H["External search / model"]
    H -.-> I["Graph ingress: request result"]
    I --> V["Assess evidence"]
    A -->|Findings| R["Assemble report"]
    V -->|Evidence| R
    R --> O["Report"]
```

This is an application design using the existing beta.1 mechanisms, not a bundled document analyzer. The assembly node must explicitly track which results it has received. A central agent need not select every subsequent action when links and local rules define the necessary behavior.

An ADELIA graph represents a computational component as a node with local state and registered behavior. When invoked, the behavior receives its state and messages delivered through declared inputs. When a component publishes through its own output port, graph links determine the recipients. For example, the same verifier can be connected to two different report assemblers without changing its algorithm. At configuration time, a different behavior implementation can also be registered when ports, schemas and state remain compatible. This does not imply live behavior replacement. Replacing an external model with recorded responses retains graph interfaces and checkable transitions.

Four properties are useful for this application and form a foundation for more elaborate computational systems:

- **Flexible composition.** Combine ordinary C++ algorithms, controllers and external model adapters; components need not be LLM instances. This gives us a basis for future comparisons of architectures with different allocations of ordinary and model-backed computation.
- **Replaceability.** Connections, behavior and instance state are separate, supporting reuse and focused testing. Future configurations could be constructed as separate candidates while preserving checked interfaces.
- **Reproducibility.** Time, queues, journals and snapshots support checking event order and investigating state changes. Recorded observations and configuration identity are important for future comparative experiments.
- **Host control.** The native runtime checks schemas and admissible transitions. The host owns network calls and actions; recorded results can be replayed without another call. A run-specific work plan differs from graph configuration: refining work does not rebuild the executing graph. Governed configuration replacement is a separate development direction.

**ADELIA's longer-term goal is systems that can change the organization of their own computation.** Imagine an assistant that investigates only the areas where problems emerge, builds context from local views and gradually discovers more effective computation paths. This is why we separate graph structure, behavior, work plans and history. See [From programming graphs to studying architectures](#from-programming-graphs-to-studying-architectures).

If you'd like to see ADELIA grow, you can [support the project](#support-the-project) and help me devote more time to development and research.

### One example: shared state and message passing

ADELIA and LangGraph can both connect ordinary functions. A greeting illustrates what travels between them. In LangGraph, nodes read state defined by the graph's schema and return updates to individual fields:

```python
from typing import TypedDict
from langgraph.graph import START, END, StateGraph

class State(TypedDict, total=False):
    name: str
    greeting: str
    displayed: str

def greet(state: State):
    return {"greeting": f"Hello, {state['name']}!"}

def display(state: State):
    return {"displayed": state["greeting"]}

graph = StateGraph(State)
graph.add_node("hello", greet)
graph.add_node("display", display)
graph.add_edge(START, "hello")
graph.add_edge("hello", "display")
graph.add_edge("display", END)
result = graph.compile().invoke({"name": "ADELIA"})
print(result["displayed"])
```

In ADELIA, the same task starts with a message schema, ports and a link. The function `greet(const std::string&)` works with a string. `TextSink` stores the received message in its own state. Neither implementation contains the other node's identity:

```cpp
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
```

This excerpt comes from [hello_world.cpp](examples/developer_guide/hello_world.cpp). The complete program with `greet`, example helpers, `seal()`, `submit()` and `run()` appears in the Quickstart. The Python example illustrates the ordinary StateGraph API; it is not part of the SDK and is not required to build it.

Both versions allow connections to change without rewriting functions. ADELIA's distinctive design uses typed ports, independent node states and explicit registration into a runtime instance with logical time. This is useful when an operation must run in several graphs and events and state must be replayed independently of external calls.

### From programming graphs to studying architectures

Imagine a system asked to review a new version of a large library. It must inspect interfaces, identify possible contract violations, reproduce failures and verify fixes. Source code, documentation and logs may be much larger than a single model's context window. It is not clear in advance which parts of the task will be difficult or require further investigation.

We want such a system to change both its plan and the organization of the computations that solve it. Its structure could grow where additional work is useful and simplify when that work is complete. The following research directions describe our target architecture. Beta.1 supplies the graph construction and execution foundation on which we intend to develop it.

#### Four Circuit-Flow responsibilities

Circuit-Flow is a research approach to organizing computation as interacting functional contours. Each contour may be a dynamic network of ordinary algorithms, models and retrieval components. Beta.1 does not implement these networks.

##### Why separate four responsibilities

Fixing a bug requires both completing the repair and discovering the cause. The earlier task-control contour combined these responsibilities. We separate them because progress toward a result and selection of an informative check use different criteria: completed work may leave an uncertainty unresolved, while a useful experiment may not directly advance the repair. Goal achievement owns the plan and resources; uncertainty reduction selects questions and investigations.

Generating possible explanations and preparing information also need distinct responsibilities. A hypothesis alone does not determine the most useful test. Context preparation should answer a request while preserving sources and gaps, without independently selecting the research goal.

| Contour | Responsibility | Example |
| --- | --- | --- |
| Representation | Select and transform information on request; build projections and context packages. | Summarize documentation or find sentences containing “cat”. |
| Goal achievement | Track goals, decomposition, plans, resources and completion checks. | Bring a bug fix to a verified result. |
| Uncertainty reduction | Select questions, investigations and informative experiments. | Choose a test that distinguishes possible causes of a failure. |
| Creative | Generate alternative hypotheses, methods, representations and architecture candidates. | Propose five explanations and several possible fixes. |

##### What each contour does

**Representation.** Receives an information request, selects sources and constructs a view. For a failure, it might assemble the relevant contracts and source excerpts. It may expose a contradiction in those records; choosing to investigate it belongs to uncertainty reduction.

**Goal achievement.** Maintains obligations, work decomposition, the plan and budget. During a repair it uses results to choose subsequent work and check whether completion conditions hold.

**Uncertainty reduction.** Selects questions and investigations likely to provide useful information within the budget. It might propose a test that distinguishes two plausible causes of a failure. The proposal still needs the ordinary admission and execution path.

**Creative contour.** Proposes hypotheses, methods and solution candidates. It could produce five explanations and several possible fixes for one failure. Experiment selection, result verification and action permission belong to other mechanisms.

The diagram shows networks and their exchanges. Arrows carry requests and data; they do not prescribe an execution order. A task may need only some of these interactions.

```mermaid
%%{init: {"flowchart": {"subGraphTitleMargin": {"top": 8, "bottom": 28}}}}%%
flowchart TB
    subgraph GOAL["Goal achievement"]
        G["Goals and obligations"] --> P["Plan and resources"]
        P --> D["Completion checks"]
        D -->|Remaining work| G
    end
    subgraph CREATIVE["Creative contour"]
        C["Alternative search"] --> H["Hypotheses and methods"]
    end
    subgraph INQUIRY["Uncertainty reduction"]
        U["Gaps and questions"] --> T["Investigation selection"]
    end
    subgraph REPRESENTATION["Representation"]
        S["Requested source selection"] --> R["Projections and context"]
    end
    P -->|Request alternatives| C
    H -->|Solution candidates| P
    H -->|Hypotheses to distinguish| U
    G -->|Task unknowns| U
    T -->|Proposed checks| P
    T -->|Request information| S
    P -->|Request a view| S
    R -->|Context| T
    R -->|Current view| P
```

##### One interaction example

In this scenario the creative contour proposes five hypotheses about a failure. Uncertainty reduction selects distinguishing tests, and representation supplies the requested source, contracts and observations. The host checks admission and performs the checks. After independent verification of the observations, goal achievement refines the main task; unresolved questions may trigger another investigation.

```mermaid
flowchart TB
    G["Goal: fix a failure"] --> C["Creative contour:<br/>five hypotheses"]
    C --> U["Uncertainty reduction:<br/>select distinguishing tests"]
    U --> R["Representation:<br/>source, contracts, observations"]
    R --> H["Host: admit<br/>and perform checks"]
    H --> V["Independent verification<br/>of resulting observations"]
    V --> P["Goal achievement:<br/>refine the repair plan"]
    P -.->|Questions remain| U
```

##### Responsibility boundaries

Independent evidence verification and external-action admission remain separate mechanisms outside the four contours. Completion checks in a plan do not replace the independent verifier. Generating a hypothesis, selecting an investigation or constructing context grants no permission to act. The contours require neither four global agents nor an omniscient coordinator.

We plan to compare monolithic coordination, composite coordination and interacting networks under matched models, tools and budgets.

#### Reverse pyramid: context on demand

Another principle is to begin with a compact task overview and expand only where information is insufficient. Suppose interface and documentation checks are satisfactory, but restart-recovery tests reveal a discrepancy. That branch receives additional nodes, subtasks and context. Neighboring branches need not expand to the same level of detail.

```mermaid
flowchart TB
    R["Compact task overview"] --> A["A: interfaces<br/>Checked"]
    R --> B["B: recovery<br/>Expand detail"]
    R --> C["C: documentation<br/>Checked"]
    A --> E["Revised shared view"]
    C --> E
    B <-.->|Results / refine decomposition| E
    classDef focus stroke:#b7791f,stroke-width:2px
    class B focus
```

Branch B expands below. Its results return to the same shared view; checked branches A and C remain compact.

```mermaid
flowchart TB
    B["B: recovery"]
    B --> B1["B1: append<br/>Checked"]
    B --> B2["B2: restart"]
    B2 --> J["B2.1: journal"]
    B2 --> W["B2.2: unfinished work"]
    J --> J1["Local records<br/>and recovery code"]
    W --> W1["Work attempts<br/>and observations"]
    J1 --> E["Revised shared view:<br/>findings, evidence, questions"]
    W1 --> E
    B1 --> E
    B <-.->|Results / refine decomposition| E
    classDef focus stroke:#b7791f,stroke-width:2px
    class B,B2,J,W focus
```

At lower levels, small components work with local source, documentation and observations. Findings, evidence references and open questions travel upward. If a finding is doubtful, the system can revisit detail, request missing data or change the decomposition. In the proposed architecture the network grows in selected areas and contracts when work is complete.

This could let the system work with material substantially larger than one LLM call's context window. The window itself remains bounded. We need to evaluate how much information summaries lose, whether relevant details can be recovered, what coordination costs and whether relationships across subtasks are preserved.

#### An architecture that can improve itself

If graph structure is represented separately from node behavior, it can become a candidate for search and evaluation. We want to study whether a system can discover effective organizations of its own computation: replace components, add branches, split complex operations or combine a tested composition into a reusable block.

```mermaid
%%{init: {"flowchart": {"subGraphTitleMargin": {"top": 8, "bottom": 28}}}}%%
flowchart TB
    subgraph OUTER["Rule search: F"]
        A["Development-result archive"] --> S["Vary and compare rules F"]
        S --> F["Candidate rule F"]
    end
    subgraph INNER["Graph development: G"]
        T["Task and finite budget"] --> D["Apply F"]
        G0["Baseline graph G₀"] --> D
        D --> G1["Graph candidate G₁"]
        D --> G2["Graph candidate G₂"]
    end
    F --> D
    G1 --> V["Validate candidate structure<br/>and obligations"]
    G2 --> V
    V -->|Admissible candidates| E["Compare with G₀:<br/>same task, model and budget"]
    G0 --> E
    V -->|Refused| N["Reject candidate;<br/>retain result"]
    E -->|Unsuccessful variant| N
    N --> A
    E -->|Development evidence| A
    E -->|Selection| K["Freeze F and selected G"]
```

Selection is followed by a separate evaluation. Its tasks, criteria and evaluator are outside candidate control; holdout results do not feed the same search cycle.

```mermaid
flowchart TB
    K["Frozen F and G"] --> H["Independent evaluation<br/>on new holdout tasks"]
    H --> E{"Acceptance conditions met?"}
    E -->|Yes| A["Separate version<br/>admission decision"]
    A -->|Admitted| P["New revision"]
    A -->|Refused| N["Retain previous revision<br/>and evaluation evidence"]
    E -->|No| N
```

For example, earlier task histories may reveal that certain findings are often accepted without sufficient verification. One candidate inserts an independent verifier; another changes the search route. Both are compared with the original architecture under matched conditions. A useful result may enter the next version; if no gain is established, the original architecture remains.

We distinguish adapting a plan within one task from improving the rules that build architectures for new tasks. In the latter direction, Evolvability Lab, both finished graphs and their development rules become search candidates. A candidate must not change its own evaluation criteria or grant itself activation authority.

Harness² studies refinement of an agent harness, while HarnessFlow explores executable harness candidates. We want to pursue this idea at the level of a general computation environment: study how graph structure, task decomposition, local representations and resource allocation can evolve together. A system could improve not only model instructions or tool-call routes but also the organization of ordinary and model-backed computations. Validated graphs, explicit states and execution history provide a foundation for this work.

ADELIA's long-term direction includes manually building custom agent loops and other computational systems, researching Circuit-Flow, and transferring tested solutions into applications through one library. We intend to compare candidates under matched conditions, freeze the selected configuration and test it on independent new tasks. If the approach proves useful, developers could obtain an architecture that adapts how it computes to the task. Dynamic contours, automatic subgraph creation and architecture search are not yet part of beta.1; their advantages require experimental evidence.

## Comparison with other projects

| Project | Primary approach | ADELIA's focus |
| --- | --- | --- |
| [LangChain / Deep Agents](https://github.com/langchain-ai/deepagents) | Model and tool integrations, planning and subagents | Native computation graph for application-specific harness design; no required model loop. |
| [LangGraph](https://docs.langchain.com/oss/python/langgraph/graph-api) | StateGraph, state updates, control flow and persistence | Local state, message schemas, ports and logical time in an embedded C++ runtime. |
| [DeepSeek Harness](https://github.com/deepseek-ai/deepseek-harness) | Cordis service/plugin composition and agent execution | Computation graph distinct from service lifecycle; application-defined execution and I/O. |
| [Harness²](https://arxiv.org/abs/2610.14224) | Recursive harness refinement across and within tasks | Future architecture search over checked graph/plan candidates is a research goal, not a shipped optimizer. |
| [HarnessFlow](https://arxiv.org/abs/2611.06254) | MCTS-guided executable harness search | ADELIA provides a graph execution substrate; candidate search remains future work. |
| [Temporal](https://docs.temporal.io/durable-execution) | Durable workflows and service-managed recovery | In-process C++ execution; bounded local restart recovery. |
| [C++ Actor Framework](https://www.actor-framework.org/) | Concurrent and distributed message-passing actors | Explicit graph validation, deterministic local transitions and replay. |
| [Taskflow](https://taskflow.github.io/taskflow/) | Task dependency graphs and parallel execution | Stateful event processing and logical time rather than a general parallel scheduler in beta.1. |
| [oneTBB Flow Graph](https://uxlfoundation.github.io/oneTBB/main/reference/source/flow_graph.html) | Dataflow graphs and parallel computation | Explicit runtime state, recorded observations and local replay. |
| [BehaviorTree.CPP](https://www.behaviortree.dev/docs/intro/) | Behavior trees and reactive action control | Typed node connections, including feedback, without a prescribed tree formalism. |

The table compares project scope and architecture, not measured speed or answer quality. Such claims require comparative experiments. Research frameworks are not treated as equivalent to a production runtime.

## Beta.1 features

Beta.1 implements the following mechanisms. A simple computation graph needs only the basic domains; other domains can be added as needed.

| Area | Implemented capability |
| --- | --- |
| Graph and typed data | Node/port/schema IDs, validated graph definitions, schema versions, typed payload codecs and explicit link routing; canonical identities and digests for supported formats. |
| Node behavior and execution | Ordinary functions and custom behavior, local state, bounded queues and resource checks, transition proposals and commits, execution reports. |
| Time and lifecycle | Manual/system clocks, delayed ingress, bounded stepping, pause/resume, embedded host lifecycle, generation fencing and bounded host-managed streaming. |
| History and inspection | Paged journal, node inspection, snapshots, recorded-history playback and compatible restoration; bounded DOT/JSON graph and trace projections. |
| Configuration | JSON graph configuration codec, validation, implementation registry and host-owned behavior factories. |
| Work coordination | Typed workflow definitions and plan revisions, exact work attempts, bounded local coordinator and fixed-membership completion checks (Join J0). |
| Persistence | Backend-neutral append protocol, in-memory conformance store, local append-only file adapter and bounded fixed-plan process-restart recovery. |
| External providers | ProviderAttempt: identity/generation/deadline validation, retained completion, retry of known local delivery rejection and uncertainty handling. |
| Perspectives, agents and memory | Local perspectives with scoped access, historical reconstruction of observable views, agent-facing subgraph facade, memory backend interface and in-memory test implementation. |
| Authority and reusable helpers | Local authority/lease decisions, typed action intents, evidence and partition simulation; pure routing, reduction, approval, retry, retrieval and effect-envelope checks. |

See [beta.1 limitations](docs/BETA1_DX_LIMITATIONS.md) for supported scenario boundaries and [implementation status](docs/IMPLEMENTATION_STATUS.md) for the full milestone disposition.

## Architecture

Consider how the Hello World application turns a graph definition into an executing system. The developer declares two nodes, the greeting function hello and receiving node display, and connects their ports. At this stage the graph has a structural definition but no bound behavior instances or current states.

### Define and start a graph

```mermaid
flowchart TB
    H["Application code"] --> B["GraphBuilder:<br/>nodes, ports, links"]
    B --> D["SystemDefinition"]
    D --> V{"GraphValidator:<br/>compatible ports and schemas?"}
    V -->|Yes| S["ValidatedSystemDefinition:<br/>validated definition + fingerprint"]
    V -->|No| E["Configuration error"]
    S --> R["DeterministicRuntime:<br/>graph, instance ID, clock"]
    H --> I["Behavior implementations<br/>and initial states"]
    I --> N["Runtime registration:<br/>register_node / register_typed_transform"]
    R --> N
    N --> K["seal(): readiness check"]
    K --> W["submit() / run(): events and execution"]
```

`GraphBuilder::build()` uses `GraphValidator` to check, for example, connected port schemas and required links. Success produces `ValidatedSystemDefinition`, the already-validated graph definition and its fingerprint. This is the output of validation, not another validation step. The same definition can be used for independent runtime instances. Its fingerprint identifies structure; it does not prove a user's function computes the correct result.

The host creates `DeterministicRuntime` with the validated definition and clock, then registers each node's behavior and initial state. Hello World uses the `greet` function, a `TextSink` and empty strings as initial states. Once `seal()` checks instance readiness, the application can submit messages with `submit()` and process them with `run()`. Graphs may also be loaded from JSON through `graph_config`; behavior code still belongs to the host.

### Work coordination — an optional layer

A larger task may need to track completed work as well as messages. For example, document-processing results may be combined only after loading and checking the document. Workflow definitions and the local coordinator support this kind of coordination.

```mermaid
flowchart TB
    W["Template: load and check, then aggregate<br/>WorkflowDefinition"]
    W --> P["Plan for document A: load-A, check-A, aggregate-A<br/>ExecutionPlanRevision"]
    P --> C["Which work is ready? Which attempt is active?<br/>LocalWorkflowCoordinator"]
    C -->|eligible_work| H["Host selects work"]
    H -->|begin_work| A["Admit the exact attempt"]
    A -->|Admitted| R["Host executes work<br/>e.g. submit / run"]
    R --> X["Result and attempt identity"]
    X -->|resolve_work| C
```

A workflow definition specifies a dependency template, a plan describes work for a specific document, and the coordinator tracks readiness and attempts. The host requests eligible work, admits a specific attempt through `begin_work()`, executes it and reports the result through `resolve_work()`. Readiness is distinct from admission; late or duplicate results require checking the exact attempt identity and current plan state. The coordinator does not start threads or call external services on its own.

| Layer | Responsibility |
| --- | --- |
| System definition | `SystemDefinition` declares nodes, schemas, ports and links. `GraphBuilder` constructs it and `GraphValidator` checks it. |
| Validated graph | `ValidatedSystemDefinition` is the result of successful validation: the definition and its structural fingerprint. |
| Behavior | An ordinary function, typed adapter or `INodeBehavior` defines computation. The host registers behavior and initial state for each node. |
| Runtime instance | `DeterministicRuntime` owns state, queues, time and the journal and validates and commits admissible transitions. |
| Workflow and plan | `WorkflowDefinition` describes permitted work and dependencies; `ExecutionPlanRevision` describes work in a particular run. The coordinator checks readiness and attempt identity. |
| External operations | The host owns lifecycle, performs I/O and submits observed results. |
| Inspection and persistence | Journals, snapshots and projections expose execution; a bounded recovery session connects checkpoints to local storage. |

### What happens during execution

During execution, nodes receive messages and propose state changes. The runtime validates these proposals before commit. When an external operation is needed, the host reads the request and returns its observed result as another ingress event. The following sequence illustrates an admitted transition that produces an external request.

```mermaid
sequenceDiagram
    participant H as Host
    participant R as Runtime
    participant B as Node behavior
    participant P as External service
    H->>R: submit(), then run()
    R->>B: transition(): state and delivered messages
    B-->>R: Proposed state and outgoing messages
    Note over R: Validate proposal and commit an admissible transition
    R-->>H: RunReport
    H->>R: inspect_node(): read outbox
    R-->>H: Committed request
    H->>P: Admitted external operation
    P-->>H: Observed result
    H->>R: submit(): new ingress event
```

The host connects the coordinator to the runtime; feedback links carry messages and do not imply multiple threads. The computation graph defines node interaction, workflow defines work dependencies, and the plan describes one run. Journals and snapshots expose what has already happened.

When playing back a recorded HTTP or LLM result, no new external call is necessary. Transition computation can therefore be tested independently of external-provider execution.

## Use cases

| Area | What you can build |
| --- | --- |
| Data and sensor processing | Normalization, filtering, thresholds, measurement routing and analytics pipelines |
| Simulation and testing | Models of interacting processes, virtual time and reproducible scenarios |
| Trading analytics | Indicator and signal components, quote-sequence replay; broker integration and risk controls remain application responsibilities |
| Automation | Local event-driven applications, task controllers and bounded workflows |
| Agent applications | Custom assistants, interacting agents and model/tool/memory loops with explicit external-execution boundaries |
| Document and knowledge processing | Extracting and checking information, processing incoming messages and preparing material for external storage |
| Software engineering and verification | Controllers for implementation, source analysis, testing and review; the host supplies tools |
| Research and experiments | Comparing computation architectures, algorithms and agent strategies with matched inputs, simulating interactions, replaying observations and investigating discrepancies |
| Device control | Component-based event processing, controller state and interaction simulation; the host owns drivers and physical control |

The SDK can support prototypes of these systems. Complete vertical integrations, a general-purpose agent and hard real-time guarantees are outside the current profile.

## Installation

A C++17 compiler (GCC, Clang or MSVC) and CMake 3.20+ are required. The commands below use Ninja. Building and running the ordinary examples needs no network, LLM or database.

From the source SDK root:

```sh
cmake -S . -B .build/intro -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/intro --parallel
ctest --test-dir .build/intro --no-tests=error \
  -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V
cmake --install .build/intro --prefix .build/intro/install
```

For Visual Studio, omit `-G Ninja` and `CMAKE_BUILD_TYPE`, add `--config Release` to build/install and `-C Release` to CTest. For the full available test suite, use `ctest --test-dir .build/intro --output-on-failure` (with `-C Release` for multi-configuration generators).

## Quickstart

The complete [hello_world.cpp](examples/developer_guide/hello_world.cpp) registers an ordinary `greet` function, connects its output to a sink and runs the graph after a single external message.

```mermaid
%%{init: {"flowchart": {"subGraphTitleMargin": {"top": 8, "bottom": 28}}}}%%
flowchart TB
    subgraph DEFINITION["Graph definition"]
        HS["hello: in → result"] -->|Link result → in| DS["display: in"]
    end
    CODE["Application code:<br/>greet, TextSink, initial states"] --> REG["Behavior registration"]
    subgraph INSTANCE["Runtime instance"]
        HR["hello: greet<br/>own state"] -->|Route through graph link| DR["display: TextSink<br/>own state"]
    end
    DEFINITION -.->|Validated definition| INSTANCE
    REG --> HR
    REG --> DR
    IN["Host: submit ADELIA"] -->|hello.in| HR
    DR -->|Host reads state| OUT["Hello, ADELIA!"]
```

First declare nodes and their connection, then create a runtime instance, register implementations and initial states. After `seal()`, the host submits a message and runs ready work.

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

Result:

```text
Hello, ADELIA!
```

The example helpers and `TextSink` are defined in [graph_support.hpp](examples/developer_guide/graph_support.hpp), which must accompany the example. They are not installed public APIs.

For a separate application, copy these two files into its directory and rename `hello_world.cpp` to `main.cpp`. With an installed library, use:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/absolute/path/to/sdk/.build/intro/install
cmake --build build --parallel
```

Alternatively, place the SDK in `vendor/adelia` and include it in the build:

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

Detailed commands and explanations: Quickstart [RU](docs/QUICKSTART-RU.md) / [EN](docs/QUICKSTART.md).

## A larger example: processing measurements

In [temperature_sensor.cpp](examples/developer_guide/temperature_sensor.cpp), a source publishes each measurement to two recipients. One counts readings and the other counts readings above 28 °C. Each node has its own state. The example uses logical milliseconds, without real sensor hardware or sleeping callbacks.

```mermaid
%%{init: {"flowchart": {"subGraphTitleMargin": {"top": 8, "bottom": 28}}}}%%
flowchart TB
    H["Host:<br/>measurements at t = 0, 1000, 2000"]
    H -.->|advance_time_to| C["Runtime clock: ManualClock"]
    subgraph SENSOR["sensor node"]
        SI["Input in"] --> S["Behavior and state"]
        S --> SO["Output sample"]
    end
    subgraph DISPLAY["display node"]
        DI["Input in"] --> D["Reading count"]
    end
    subgraph ALARM["alarm node"]
        AI["Input in"] --> A["28 °C threshold;<br/>alert count"]
    end
    H -->|submit| SI
    SO -->|sensor.sample → display.in| DI
    SO -->|sensor.sample → alarm.in| AI
    D -->|inspect_node| O["Host reads states:<br/>3 readings, 1 alert"]
    A -->|inspect_node| O
```

### Graph definition

The following three excerpts come from the complete example. They use its `TemperatureNode` class, the codec in [temperature.hpp](examples/developer_guide/temperature.hpp) and helpers from `graph_support.hpp`. They are parts of `main()`, not standalone programs.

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

### Behavior registration

All three nodes use one behavior class with different parameters. The host binds the source output to the local key `sample` and supplies initial states.

```cpp
DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"temperature"},
                             std::make_shared<ManualClock>(0));
const auto count_state = checked(encode_payload(std::int64_t{0}, {count_schema.id, 1}, 8));
checked(runtime.register_node({sensor_node.id(), std::make_unique<TemperatureNode>(true, false),
    {{"sample", sensor_sample_out.id(), false}}}, count_state));
checked(runtime.register_node({display_node.id(), std::make_unique<TemperatureNode>(false, false)}, count_state));
checked(runtime.register_node({alarm_node.id(), std::make_unique<TemperatureNode>(false, true)}, count_state));
checked(runtime.seal());
```

### Event delivery and execution

Three readings are submitted with different delivery times. Before advancing to the next reading, the example checks that no event was delivered early.

```cpp
const std::array<std::int64_t, 3> samples{{21000, 22500, 29000}};
for (std::size_t index = 0; index < samples.size(); ++index) {
    checked(runtime.submit(SignalDraft::for_ingress(sensor_node.id(), sensor_in.id(),
        checked(encode_payload(guide::Temperature{samples[index]}, {temperature_schema.id, 1}, 8)),
        static_cast<LogicalTime>(index) * 1000)));
}
for (LogicalTime now : {0, 1000, 2000}) {
    if (now != 0) {
        checked(runtime.advance_time_to(now - 1));
        guide::require(runtime.run().processed == 0U, "temperature arrived early");
    }
    checked(runtime.advance_time_to(now));
    const auto report = runtime.run();
    guide::require(report.committed == 3U && report.rejected == 0U, "fan-out was not committed");
    std::cout << "t=" << now << ": " << (now == 2000 ? "29.0 C ALERT" : now == 1000 ? "22.5 C OK" : "21.0 C OK") << '\n';
}
```

```text
t=0: 21.0 C OK
t=1000: 22.5 C OK
t=2000: 29.0 C ALERT
```

The full program also checks that display state records three readings, alarm state records one alert, and the codec rejects an invalid measurement. It demonstrates routing, local state, a custom codec and controlled time.

```sh
cmake --build .build/intro --target adelia_temperature_sensor
ctest --test-dir .build/intro --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]temperature_sensor$" -V
```

For more, [fake_http.cpp](examples/developer_guide/fake_http.cpp) demonstrates provider deadlines, late results and recorded ingress; [workflow_coordinator.cpp](examples/developer_guide/workflow_coordinator.cpp) demonstrates independent work and aggregation.

## Using ADELIA from Python

The beta.1 SDK contains a C++ library. A direct Python interface is planned for later versions. Python can already drive a native application built with ADELIA through an external process; a pip package is not yet available. The examples below use Python 3.10+ standard-library modules and the programs built in the previous sections.

### 1. Run a simple graph

Save this snippet as `run_graph.py` and pass the path to the built `adelia_hello_world`. Add `.exe` on Windows and the configuration directory for Visual Studio.

```python
import subprocess
import sys
from pathlib import Path

program = Path(sys.argv[1]).resolve()
result = subprocess.run(
    [str(program)], check=True, capture_output=True, text=True, timeout=30
)
print(result.stdout.strip())
```

```sh
python run_graph.py .build/intro/adelia_hello_world
```

### 2. Process a larger graph's output

Python can consume the native computation result instead of repeating it. This snippet parses the thermometer's tutorial output; define a versioned machine protocol such as JSON Lines for your own application. Save it as `read_measurements.py`.

```python
import re
import subprocess
import sys
from pathlib import Path

program = Path(sys.argv[1]).resolve()
result = subprocess.run(
    [str(program)], check=True, capture_output=True, text=True, timeout=30
)
readings = []
for line in result.stdout.splitlines():
    match = re.fullmatch(r"t=(\d+): ([\d.]+) C (OK|ALERT)", line)
    if match is None:
        raise ValueError(f"Unexpected output: {line!r}")
    readings.append((int(match[1]), float(match[2]), match[3]))

alerts = [reading for reading in readings if reading[2] == "ALERT"]
if len(readings) != 3 or len(alerts) != 1:
    raise ValueError("Unexpected reading/alert count")
print(alerts)
```

```sh
python read_measurements.py .build/intro/adelia_temperature_sensor
```

Expected result:

```text
[(2000, 29.0, 'ALERT')]
```

### 3. Bidirectional model/tool interaction

In [coding_agent.cpp](examples/developer_guide/coding_agent.cpp), the C++ controller owns task phases and state and publishes model/tool requests. The Python host performs external operations and returns results through a serialized standard-I/O protocol.

```mermaid
%%{init: {"flowchart": {"subGraphTitleMargin": {"top": 8, "bottom": 28}}}}%%
flowchart TB
    subgraph CPP["C++ / ADELIA"]
        C["controller:<br/>state and requests"] -->|request| O["outbox:<br/>committed requests"]
        I["controller.event ingress"] --> C
    end
    subgraph PYTHON["External application: Python"]
        P["Parse and validate request"] -->|MODEL| M["Model"]
        P -->|TOOL| A{"Tool permitted?"}
        A -->|Yes| T["Execute tool"]
        A -->|No| F["Refuse / stop"]
        M --> D["Parse model proposal"]
        T --> R["Observed result"]
        D -->|DECISION: proposal| S["Reply through stdin"]
        R -->|RESULT: observation| S
    end
    O -->|stdout: MODEL / TOOL| P
    S -->|New event| I
```

By default the program uses recorded proposals and fake tools. For a live experiment, the supplied [Python host](examples/developer_guide/run_bonsai_coding_agent.py) connects to a local OpenAI-compatible Bonsai 2 server. It checks the model identity, creates a small test project and permits only a limited set of tools.

```sh
python examples/developer_guide/run_bonsai_coding_agent.py --executable .build/intro/adelia_coding_agent --workspace .temp/coding-agent-demo --receipt .temp/coding-agent-demo-receipt.json
```

Prepare a local server, provider configuration and a new workspace as described in the [launch instructions](examples/developer_guide/README.md#optional-bonsai-2-run). The [protocol](examples/developer_guide/README.md#external-host-protocol) is documented alongside the example. This is a bounded demonstration of bidirectional integration, not a general agent or Python API.

Graph variables follow the [ADELIA Graph Naming Convention](docs/guides/typed-graph-api.md#graph-object-naming-conventions): `text_schema`, `hello_node`, `hello_in`, `hello_result_out`. These C++ names are independent of graph string identities.

## Documentation

Start with the introduction to understand the concepts, or Quickstart to build a first graph immediately.

| Document | RU | EN |
| --- | --- | --- |
| Introduction | [RU](docs/INTRODUCTION-RU.md) | [EN](docs/INTRODUCTION.md) |
| Quickstart | [RU](docs/QUICKSTART-RU.md) | [EN](docs/QUICKSTART.md) |
| SDK index | [RU](docs/INDEX-RU.md) | [EN](docs/INDEX.md) |
| Developer guide (9 chapters) | [RU](docs/guides/ru/README.md) | [EN](docs/guides/en/README.md) |
| Typed graph API | — | [EN](docs/guides/typed-graph-api.md) |
| Executable example catalogue | — | [EN](examples/developer_guide/README.md) |
| Beta.1 limitations | — | [EN](docs/BETA1_DX_LIMITATIONS.md) |
| Implementation status | — | [EN](docs/IMPLEMENTATION_STATUS.md) |

The introduction, Quickstart, index and nine-chapter developer guide are available in Russian and English. The remaining materials are maintained in English.

## Examples

| Example | What it demonstrates |
| --- | --- |
| [hello_world](examples/developer_guide/hello_world.cpp) | Minimal graph: a function and a receiving node |
| [hello_graph](examples/developer_guide/hello_graph.cpp) | Routing and reusing a component with different connections |
| [temperature_sensor](examples/developer_guide/temperature_sensor.cpp) | Sensor fan-out, thresholds and virtual time |
| [logical_time](examples/developer_guide/logical_time.cpp) | Delayed delivery and manual time |
| [run_report](examples/developer_guide/run_report.cpp) | Execution reports, budgets and continuation |
| [snapshot_replay](examples/developer_guide/snapshot_replay.cpp) | Snapshots, replay and restore |
| [workflow_coordinator](examples/developer_guide/workflow_coordinator.cpp) | Bounded task coordination |
| [durable_workflow](examples/developer_guide/durable_workflow.cpp) | Fixed-plan local process-restart recovery |
| [fake_http](examples/developer_guide/fake_http.cpp) | Provider deadlines and recorded ingress |
| [memory_recall](examples/developer_guide/memory_recall.cpp) | Host-owned memory and explicit recall outcomes |
| [coding_agent](examples/developer_guide/coding_agent.cpp) | Bounded model/tool loop with recorded proposals |
| [starter_components](examples/developer_guide/starter_components.cpp) | Routing, reduction, retry and explicit registration |
| [observability](examples/developer_guide/observability.cpp) | Graph and trace projections |

The examples use virtual time, recorded inputs and simulated external services by default. Ordinary examples require no model, network or database.

[All examples and run commands](examples/developer_guide/README.md).

## Public modules

| CMake target | Headers | Responsibility |
| --- | --- | --- |
| `adelia::core` | `<adelia/core.hpp>`, `<adelia/GraphBuilder.hpp>` | Graph definitions, types, signals and validation |
| `adelia::graph_config` | `<adelia/graph_config.hpp>` | Declarative graph configuration codec |
| `adelia::runtime` | `<adelia/runtime.hpp>` | Deterministic local execution, state and replay |
| `adelia::embedded_host` | `<adelia/embedded_host.hpp>` | Host lifecycle, ingress and managed transitions |
| `adelia::standard_nodes` | `<adelia/standard_nodes.hpp>`, `<adelia/typed_nodes.hpp>`, `<adelia/starter_nodes.hpp>` | Typed adapters, codecs and bounded helpers |
| `adelia::workflow` | `<adelia/workflow.hpp>` | Workflow definitions, plan revisions and bounded coordination |
| `adelia::durable` | `<adelia/durable.hpp>` | Storage contracts and bounded local persistence |
| `adelia::integration` | `<adelia/integration.hpp>` | ProviderAttempt and bounded workflow session |
| `adelia::authority` | `<adelia/authority.hpp>` | Authority and evidence contracts |
| `adelia::agent` | `<adelia/agent.hpp>` | Agent-facing contracts and memory backend interface |
| `adelia::observability` | `<adelia/observability.hpp>` | Read-only DOT/JSON projections |

Custom data schemas use `PayloadCodec<T>`. Use `register_typed_transform()` for an ordinary function, `make_typed_transform()` for explicit adapter construction, or `register_node()` for custom behavior. Registration does not automatically call `seal()` or `run()`; initial state and adapter/runtime bounds stay explicit.

Link only the targets you need. See the SDK index [RU](docs/INDEX-RU.md) / [EN](docs/INDEX.md).

## Current status and limitations

API and ABI may change. Use matching headers and libraries and rebuild consumers after public interface or representation changes.

Beta.1 provides a deterministic local runtime with serialized host access. Determinism requires the same inputs, configuration, state, time and deterministic node behavior. The library does not sandbox arbitrary C++ functions or guarantee interruption of a hung callback.

The current durable-session profile is restricted to a fixed graph and initial plan, one owner, one InFlight attempt, and recovery after successful local flush. It does not provide general distributed coordination, general workflow Resume, power-loss durability or exactly-once external effects.

For large node batches, the convenient `register_typed_transform()` path can be expensive: a pinned measurement for 1000 nodes took 6.62–7.26 s versus 14.49–15.55 ms for explicit registration. This measures setup, not transition execution. Use explicit registration for large graphs; see the [typed API guide](docs/guides/typed-graph-api.md#measured-cold-registration-cost).

See [beta.1 limitations](docs/BETA1_DX_LIMITATIONS.md) and [implementation status](docs/IMPLEMENTATION_STATUS.md). Exact compiler, platform and test evidence belongs to a specific release and its qualification manifest.

## Development directions

Future work will build on beta.1's separation of definitions, state, execution contracts and history.

| Direction | Motivation and architectural basis |
| --- | --- |
| Reusable subgraphs and declarative descriptions | Compose large systems from checked components with explicit interfaces; graph definitions are already separate from registered code. |
| Dynamic plans and governed structural changes | Refine decomposition from intermediate observations, add branches and replace components after validation. Graphs, plans, state and generations have distinct identities. |
| Parallel and distributed execution | Execute independent work concurrently and reconcile observations. Local state and typed messaging provide a starting point; commit ordering, consistency and cost still need qualification. |
| Local coordination and reconnection | Study systems without a mandatory central agent, where components have limited access to information. Reconnection requires explicit reconciliation and authority rules. |
| Adaptive agent architectures | Compare fixed and adaptive workflows, attention allocation, decomposition and alternative computation paths under equal budgets. Useful configurations could be retained as validated candidates. |
| Model, memory and external-effect integration | Extend providers, long-term memory and checked handling of external effects. Recovery and reconciliation require their own contracts. |

Comparative experiments with pinned starting conditions and budgets are planned for these directions. Release dates have not been set; more complex architectures still need to demonstrate their value. Direct Python bindings will also require separate design and qualification.

## Support the project

ADELIA is developed at the independent LimiNode Lab. If the project interests you, try the library, star the repository or tell us about a problem you would like to solve with it. Feedback helps guide development priorities.

- Development and research updates: [Telegram — LimiNode Lab](https://t.me/LimiNodeLab).
- Contact the lab: [Telegram bot](https://t.me/LimiNodeContactBot).

If you'd like to see ADELIA grow, you can support its continued development and research at LimiNode Lab.

[Support the lab — donation options](https://liminode.github.io/support/)

## License

ADELIA is distributed under the [MIT license](LICENSE). See also [third-party notices](THIRD_PARTY_NOTICES.md).
