# ADELIA C++ public SDK index

[Русский](INDEX-RU.md) · [Quickstart](QUICKSTART.md)

Start with the introduction [EN](INTRODUCTION.md) / [RU](INTRODUCTION-RU.md)
for concepts, a complete graph and current boundaries, or the Quickstart
[EN](QUICKSTART.md) / [RU](QUICKSTART-RU.md) to build your first graph.

This index covers the coding-agent SDK archive. Contributor instructions,
research plans and historical reviews remain outside this profile.

## Consumer routes

| Goal | Start here | Then use |
| --- | --- | --- |
| Compile the first graph | Quickstart [RU](QUICKSTART-RU.md) / [EN](QUICKSTART.md) | [hello_world](../examples/developer_guide/hello_world.cpp) |
| Study the library chapter by chapter | Developer guide [RU](guides/ru/README.md) / [EN](guides/en/README.md) | [Example catalogue](../examples/developer_guide/README.md) |
| Use typed graph adapters | [Typed graph API](guides/typed-graph-api.md) | [starter example](../examples/developer_guide/starter_components.cpp) |
| Build an agent application | [Coding-agent example](../examples/developer_guide/coding_agent.cpp) | [Provider attempt](PROVIDER_ATTEMPT.md), [example catalogue](../examples/developer_guide/README.md) |
| Use bounded workflow recovery | [Workflow recovery](BOUNDED_WORKFLOW_SESSION.md) | [durable example](../examples/developer_guide/durable_workflow.cpp) |
| Inspect deterministic evidence | [Observability contract](OBSERVABILITY.md) | [observability example](../examples/developer_guide/observability.cpp) |
| Compose bounded helpers | [Starter components](STARTER_COMPONENTS.md) | `<adelia/starter_nodes.hpp>` |
| Check current limits | [Beta limitations](BETA1_DX_LIMITATIONS.md) | the examples and public headers |

## Exported targets

The package exports the static targets `adelia::core`,
`adelia::graph_config`, `adelia::durable`, `adelia::workflow`,
`adelia::authority`, `adelia::runtime`, `adelia::embedded_host`,
`adelia::standard_nodes`, `adelia::agent`, `adelia::integration` and
`adelia::observability`. Link the target that owns the headers used by your
application; no target starts a scheduler or takes ownership of external I/O.

The profile contains source files and tests needed for reproducible consumer
qualification. Installed headers and CMake targets are the supported consumer
surface.

## Typed graph API map

`<adelia/GraphBuilder.hpp>` (`adelia::core`) owns named external/required inputs.
`<adelia/core.hpp>` owns the aggregate `SignalDraft::for_ingress` factory.
`<adelia/typed_nodes.hpp>` (`adelia::standard_nodes`) offers ordinary typed
registration, explicit behavior construction and codecs; `<adelia/runtime.hpp>`
owns general `register_node`, seal, submit and run. The
[typed guide](guides/typed-graph-api.md) explains the three registration levels,
independent state budgets, timing and measured setup cost. The
[starter example](../examples/developer_guide/starter_components.cpp) retains
the runnable explicit construction/binding path.
