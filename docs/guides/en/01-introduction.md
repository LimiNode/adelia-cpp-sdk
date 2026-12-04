# 1. Why ADELIA?

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Contents](README.md) · [Русский](../ru/01-introduction.md) · [Next](02-first-graph.md)

## 1.1. Building applications and agent loops

Consider an assistant fixing a software bug: it reads source, requests a model
decision, runs tests, checks a proposed change and selects the next step. An
existing agent harness may supply that loop. ADELIA lets a C++17 application
define its own component states, interaction rules and inspectable execution
steps. The application connects models, tools and memory; nodes receive the
observations selected for them.

Computation graphs are established tools in numerical libraries and agent
frameworks. ADELIA supplies an embeddable environment with component-local
state, typed message boundaries, controlled time and transition history. It can
support applications and experiments comparing agent architectures. The public
SDK README covers positioning and research in more detail: [EN](../../../README.md),
[RU](../../../README-RU.md). The source repository keeps those public texts in
`tools/public-sdk/README-CODING-AGENT.md` and `README-CODING-AGENT-RU.md`.

A weather station is a small teaching problem. A sensor supplies a reading, a
behavior validates it, a display retains it and a threshold component counts
alerts. The same boundaries can later carry model responses, tool results and
the state of a multi-stage task.

```mermaid
flowchart TB
  S[Sensor: reading] --> F[Value validation]
  F --> D[Display]
  F --> A[Threshold: alert]
```

A **node** has local state and behavior. **Ports** declare inputs and outputs;
**links** select routes. The **graph** describes components and routes; the
**runtime** admits messages and validates transition proposals. Normal rejection
commits neither the proposed state nor its outgoing messages. The input has
already been delivered and the rejection is journaled; arbitrary C++ effects
are not rolled back.

## 1.2. What beta.1 provides

| Area | Implemented scope |
| --- | --- |
| Core / runtime | Identities, schemas, graph validation, local transitions, logical time, snapshots, journal and replay |
| Graph configuration / embedded host | JSON configuration, registered implementations and host lifecycle |
| Standard nodes | Function adapters and payload operations |
| Workflow | Typed definitions and plans, bounded local coordinator, Join J0 projection |
| Durable | Backend-neutral append protocol and a bounded local append-only file profile |
| Authority | Local authority/lease decisions and partition simulation |
| Agent | Subgraph facade, memory interface and deterministic fake |

Typed codecs, port publication, GraphBuilder, execution reports and bounded
coordinator observations support this path. Full inference/memory integration,
Onto4 execution, self-adaptation, governed physical effects and distributed
scheduling remain separate work.

## 1.3. Build and connect the library

Use a C++17 compiler and CMake 3.20+. The qualification manifest records the
actual tested versions. Ninja is convenient but optional. From the SDK root:

```sh
cmake -S . -B .build/guide -DCMAKE_BUILD_TYPE=Release -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/guide --parallel
ctest --test-dir .build/guide --output-on-failure
cmake --install .build/guide --prefix .build/guide/install
```

With Visual Studio, add `--config Release` to build/install and `-C Release`
to CTest. For the smallest example, choose
[hello_world.cpp](../../../examples/developer_guide/hello_world.cpp).
Target `adelia_hello_world` prints `Hello, ADELIA!`. Run it with
`ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V`.
The selector covers source and SDK test names and fails if the test is absent.

Target `adelia_hello_graph` prints `display: HELLO ADELIA; committed=4` and
`alarm: HELLO ADELIA; committed=4`. Use the same selector with `hello_graph`.
On single-config Windows the executable is
`.build/guide/adelia_hello_graph.exe`; Linux omits `.exe`. Visual Studio adds
the `Release` directory.

For a separate application, copy
[hello_graph.cpp](../../../examples/developer_guide/hello_graph.cpp) as
`main.cpp` and put
[graph_support.hpp](../../../examples/developer_guide/graph_support.hpp)
beside it. These are example sources, not installed headers. CMakeLists.txt:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

```sh
cmake -S . -B .build/app -DCMAKE_PREFIX_PATH=/absolute/path/to/adelia/.build/guide/install
cmake --build .build/app
```

Replace the absolute prefix with your installation path. See the
[example catalogue](../../../examples/developer_guide/README.md) for
`add_subdirectory` and platform-specific commands. Do not mix revisions of
headers and libraries. `<adelia.hpp>` includes the public domains; the example
uses `<adelia/GraphBuilder.hpp>` and `<adelia/typed_nodes.hpp>` through its
support header. `<adelia/runtime.hpp>` alone does not declare those helpers.

## 1.4. What to move into the graph

In a market-data application, network input, protocol decoding and per-tick
indicator calculations can stay in specialized C++ code. After aggregation,
the application submits a candle, signal, position change or external-operation
result to ADELIA. Nodes check the event, update local state and propose a next
request; the application checks admission and performs the external operation.

```mermaid
flowchart TB
  N[Network and decoding] --> T[Per-tick processing and indicators]
  T --> E[Selected event]
  E --> G[Graph ingress: signal and state]
  G --> H[Application: admission and external operation]
  H --> E
```

This is one possible component boundary, not a trading system. Individual ticks
may also enter the graph. Choose using the workload, latency and reproducibility
requirements and measurements of your application; HFT suitability is not
established here. The [embedded host](../../../examples/embedded_graph_host/main.cpp)
and [MGC integration](../../../examples/mgc_integration_demo/main.cpp) examples
separate application I/O, data streams and graph execution.
