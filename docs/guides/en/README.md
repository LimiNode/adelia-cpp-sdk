# ADELIA: C++ developer guide

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-11-25
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Русский](../ru/README.md)

This guide uses the implemented C++17 API and the small programs in the
[example catalogue](../../../examples/developer_guide/README.md). It explains
how to use the current library; it does not introduce new contracts or promise
the availability of all planned subsystems. Release qualification is tied to
the selected artifact.

ADELIA provides a common execution model for components with local state,
typed messages, logical time and inspectable history. You do not need to study
the project's internal research or agent theory to build your first program.

## Reading route

| Chapter | What you will learn |
| --- | --- |
| [1. Why ADELIA?](01-introduction.md) | Understand the library and add it to an application |
| [2. Your first graph](02-first-graph.md) | Send a message through nodes and inspect the result |
| [3. Ports, types and functions](03-ports-and-payload.md) | Reuse behavior, route messages and define codecs |
| [4. Time, sensors and delays](04-time-and-sensors.md) | Simulate measurements and a five-second operation |
| [5. Workflows and coordination](05-workflows.md) | Separate definitions, plans and individual work attempts |
| [6. Hosts, HTTP and memory](06-host-and-providers.md) | Keep external operations outside deterministic transitions |
| [7. Journal, replay and storage](07-replay-and-storage.md) | Inspect history and recover a bounded local session |
| [8. Agents and authority](08-agents-and-authority.md) | Build a model/tool loop and distinguish proposals from permissions |
| [9. API reference](09-api-reference.md) | Choose headers, interpret results and avoid common errors |

Start with [hello_world.cpp](../../../examples/developer_guide/hello_world.cpp):
one ordinary function and one receiving node. Chapters 1–4 cover the core path.
Workflow, persistence and agent modules are optional. The
[coding-agent example](../../../examples/developer_guide/coding_agent.cpp)
combines several mechanisms in a bounded application.

Examples use milliseconds as their chosen logical-time unit. `LogicalTime`
itself is a signed integer; units and epoch are part of the application
contract. `SystemClock` uses steady-clock milliseconds with an
implementation-defined epoch. `ManualClock` does not advance on its own.
