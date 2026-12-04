# Developer guide programs

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-11-30
review_when: public APIs, example behavior or package targets change
related: ../../docs/guides/ru/README.md
```

These C++17 programs accompany the [Russian guide](../../docs/guides/ru/README.md).
They use virtual time, recorded inputs and fake providers. They need no model,
database, network, sensor hardware or wall-clock sleep. A failed self-check
prints a diagnostic and returns a nonzero exit status, including Release builds.
The coding-agent program also has an optional external-host mode; its default
test remains fully recorded and does not contact a model.

## Build and run

Run from the repository or exported SDK root with CMake 3.20+ and a C++17 compiler:

```sh
cmake -S . -B .build/guide -DCMAKE_BUILD_TYPE=Release -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/guide --parallel
ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]" --output-on-failure
```

Each row below has target `adelia_<name>` and, in a repository checkout, CTest
name `adelia.guide.<name>`, except `observability`: its target is
`adelia_observability_demo` because `adelia_observability` names the library.
Its checkout CTest name remains `adelia.guide.observability`. The curated SDK
uses the separate public conformance profile, whose example tests are named
`adelia.sdk.example.<name>`. For example, run the complete output and
assertions of `hello_graph` in either tree with:

```sh
cmake --build .build/guide --target adelia_hello_graph
ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_graph$" -V
```

The selectors cover both profiles and fail if the selected example is absent.

For a single-configuration Windows generator, direct execution is
`.build/guide/adelia_hello_graph.exe` from PowerShell; on Linux it is
`./.build/guide/adelia_hello_graph`. A Visual Studio generator uses
`.build/guide/Release/adelia_hello_graph.exe`; add `--config Release` to build
and install, and `-C Release` to CTest. CTest avoids executable-path differences.
Substitute any row's name in these commands to run that program.

## Route and dependencies

| Program | Purpose and checked property | Required public targets |
| --- | --- | --- |
| [hello_world](hello_world.cpp) | Named inputs, typed registration and ingress factory; one greeting and sink, exact output after two commits | `adelia::standard_nodes` |
| [hello_graph](hello_graph.cpp) | Two instances share a local output key; changing the sink changes only graph configuration; codec revision error is rejected | `adelia::standard_nodes` |
| [temperature_sensor](temperature_sensor.cpp) | Three readings fan out to display and threshold; no early delivery, one alert, bad range rejected | `adelia::standard_nodes` |
| [logical_time](logical_time.cpp) | Heartbeat at 1000 and completion at 5000; no result at 4999 | `adelia::standard_nodes` |
| [run_report](run_report.cpp) | Admission differs from completion; committed/rejected counts, StepLimit, FuturePending, pause/resume and exact final limit | `adelia::standard_nodes` |
| [observability](observability.cpp) | Bounded graph DOT/JSON, run report and trace projection; no runtime mutation or persistence | `adelia::observability` |
| [workflow_definition_plan](workflow_definition_plan.cpp) | One definition, two distinct run/plan/work sets; real invalid-plan rejection | `adelia::workflow`, `adelia::standard_nodes` |
| [workflow_coordinator](workflow_coordinator.cpp) | Independent work gates aggregate; blocked, stale and duplicate operations do not publish | `adelia::workflow`, `adelia::standard_nodes` |
| [fake_http](fake_http.cpp) | Fake success/timeout, late response rejection; restore recorded pending ingress without provider redispatch | `adelia::integration`, `adelia::standard_nodes` |
| [memory_recall](memory_recall.cpp) | Match/empty/unavailable observations; recorded replay does not search again | `adelia::agent`, `adelia::standard_nodes` |
| [memory_maintenance](memory_maintenance.cpp) | Host-owned reindex leaves recall and heartbeat ready; exact attempts, stale and cancelled completion rejection | `adelia::agent`, `adelia::workflow`, `adelia::standard_nodes` |
| [snapshot_replay](snapshot_replay.cpp) | Playback runs no callbacks, semantic traces agree, future queue resumes once | `adelia::standard_nodes` |
| [durable_workflow](durable_workflow.cpp) | Read a verified record; reopen Completed and InFlight state, explicitly continue; rejected private state remains unaccepted | `adelia::integration`, `adelia::standard_nodes` |
| [coding_agent](coding_agent.cpp) | Ordinary bounded model/tool loop; file-read, failing check, proposed edit, passing check and verified finish; forbidden tools/paths, phase errors and budgets refuse | `adelia::integration`, `adelia::standard_nodes` |
| [starter_components](starter_components.cpp) | Runnable low-level typed factory/manual output binding and registration; pure router, reducer, approval, retry, retrieval and effect boundaries | `adelia::standard_nodes` |

The beginner route separates graph declaration (`add_external_input` /
`add_required_input`), behavior registration (`register_typed_transform`),
explicit `seal()`, admission (`SignalDraft::for_ingress` followed by `submit`)
and execution/report inspection (`run`). The ingress factory preserves omitted
versus explicit-zero delivery time. `starter_components` deliberately keeps
`make_typed_transform` plus manual binding and `register_node` as an executable
advanced path; use direct `register_node` for general custom behavior.

`graph_support.hpp` contains checked Result extraction, self-checks and a small
text sink. `workflow_support.hpp` adds one validated definition/plan and a RAM
publication boundary. `temperature.hpp` owns the example's explicit eight-byte
DTO codec. `provider_support.hpp` owns fake request bindings and recorded ingress.
These are example sources, not library headers installed under `include/`.
They avoid repeating setup; they do not replace a library contract or conceal
an unimplemented API. Copy the headers used by a selected example beside it.

## Expected standard output

`hello_world`:

```text
Hello, ADELIA!
```

`coding_agent`:

```text
task -> model -> read_file -> failing tests -> replace_text -> passing tests -> finish
recorded model calls=5; fake tool calls=4; network calls=0
tool/path/phase/finish refusals and decision budget checked
```

`hello_graph`:

```text
display: HELLO ADELIA; committed=4
alarm: HELLO ADELIA; committed=4
```

`temperature_sensor`:

```text
t=0: 21.0 C OK
t=1000: 22.5 C OK
t=2000: 29.0 C ALERT
```

`logical_time`:

```text
t=0: job submitted
t=1000: heartbeat processed
t=4999: search still pending
t=5000: search result accepted
```

`run_report`:

```text
processed=2 committed=1 rejected=1 stop=FuturePending
future committed after resume; admission was not completion
```

`workflow_definition_plan`:

```text
one definition; two runs; distinct plan/work identities; invalid plan rejected
```

`workflow_coordinator`:

```text
two independent works -> aggregate; blocked/stale/duplicate rejected
```

`fake_http`:

```text
t=150 req-1: 200, temperature=23.5
t=1000 req-2: timeout; t=5000 late response rejected
recorded ingress resumed; provider dispatches=2; network calls=0
```

`memory_recall`:

```text
t=100 matches: temperature: 22 C
t=200 no_matches
t=300 backend_unavailable
recorded ingress replayed; backend searches=3
```

`memory_maintenance`:

```text
t=200 recall: current index
t=1000 heartbeat; maintenance pending
t=5000 reindex completed; stale/old/duplicate attempts rejected
cancelled attempt: late completion rejected
```

`snapshot_replay`:

```text
playback callbacks=0; semantic traces equal; future queue resumed
```

`durable_workflow`:

```text
verified committed record; restart callbacks=0; exact InFlight continued
rejected candidate kept InFlight; external effects=0
```

The durable example creates unique logs below `.temp/developer-guide` relative
to its working directory. It removes its two files only after success. Failure
retains them for inspection. Restart is modeled by destroying every session
owner, reading storage, then constructing fresh owners. The callback counter is
diagnostic instrumentation; it never changes the computation. The example does
not deliberately corrupt storage or inject a lost acknowledgement. Library
regressions cover those faults; an actual uncertain outcome stops this program
and retains the log for verified reopen.

## A separate application using an installation

First install the same revision you built:

```sh
cmake --install .build/guide --prefix .build/guide/install
```

Create a separate app directory. Copy `hello_graph.cpp` as `main.cpp` and copy
`graph_support.hpp` beside it. Use this complete `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

From the app directory, replace the absolute prefix below with your installation:

```sh
cmake -S . -B .build/app -DCMAKE_PREFIX_PATH=/absolute/path/to/adelia/.build/guide/install
cmake --build .build/app
```

Run `.build/app/my_app.exe` on Windows, `./.build/app/my_app` on Linux, or
`.build/app/Release/my_app.exe` with a Visual Studio Release build. The output
must equal `hello_graph` above. The library does not add the example source or
its support header to installed headers.

## A separate application using add_subdirectory

Put an exported SDK checkout at `external/adelia` relative to the app directory,
with the same copied `main.cpp` and support header. Use this alternative complete
`CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_app LANGUAGES CXX)
set(ADELIA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ADELIA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(external/adelia)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE adelia::standard_nodes)
```

```sh
cmake -S . -B .build/app
cmake --build .build/app
```

Use the same executable paths and expected output as for the installed app.
Do not combine headers and archives from different revisions.

## Documentation fragments and limits

The only C++ fence in chapters 01–09 is the graph-configuration fragment in
[chapter 2](../../docs/guides/ru/02-first-graph.md). It is an exact contiguous
fragment of `hello_graph.cpp`, inside `demonstrate`; its surrounding setup and
checked calls are in that compiled source. Other chapters link complete `.cpp`
files and explicitly named shared headers. There is no proposed API disguised
as a compilable file. Chapter 1's `find_package` CMake fence is the installed
consumer above; the alternative `add_subdirectory` consumer is specified here.

The examples demonstrate one serialized host and deterministic local runtime.
Logical overlap is not multithreaded execution. Provider work happens outside
transitions. Fake timeout does not cancel a real external effect. Playback does
not execute callbacks. Bounded session recovery supports one fixed plan, one
InFlight pure attempt and local process restart after a successful flush; it
does not promise power-loss durability, general Resume, external-effect retry,
exactly-once callbacks, distributed scheduling, a sandbox or stable ABI.
Result accessors are checked, but allocation and user-code exceptions can still
escape under the documented policy. Publication and release remain separately
approved operations.

## Conventional coding-agent loop

The task is to fix a tiny `calculator.py` fixture. A model proposes one action
at a time. The application checks that proposal before dispatch, feeds the tool
observation back into the graph, then asks the model for the next action. A
successful model answer alone cannot finish: `run_tests` must have passed after
the most recent edit.

```text
task -> controller -> model request -> host calls model
     -> proposal -> application policy -> tool request -> host calls tool
     -> recorded observation -> controller -> next model request or finish
```

`Controller::transition` only computes state and publishes a local `request`
output. The runtime routes that output to an outbox node. The host reads the
committed outbox and performs the external call; no model, filesystem or test
process runs inside a transition. The example uses existing GraphBuilder,
schema-bound payloads, local output ports and runtime observations. Its small
application state/protocol is not a new public library API.

The default executable supplies five recorded proposals and an in-memory fake
tool fixture. It additionally checks unknown tools, forbidden paths, premature
finish, stale results, malformed/oversized proposals, an edit invalidating a
previous passing result, and exhaustion of the eight-decision budget. It
demonstrates the control flow without claiming to be a model-quality benchmark.

### External host protocol

Run `adelia_coding_agent --stdio`. Standard output contains one flushed request
line; standard input supplies its response. Read/write each line as ASCII.
Strings use lowercase hexadecimal UTF-8 bytes; `-` represents an empty string.
There is no shell escaping or command evaluation. The protocol is serialized,
with exactly one outstanding model or tool request.

| Direction | Frame | Meaning |
| --- | --- | --- |
| C++ -> host | `MODEL <context_hex>` | Invoke the configured model with the task and accumulated observations |
| host -> C++ | `DECISION <action> <path_hex> <old_hex> <new_hex>` | Submit a parsed model proposal; exactly five fields |
| C++ -> host | `TOOL <action> <path_hex> <old_hex> <new_hex>` | Dispatch only this admitted application-tool request |
| host -> C++ | `RESULT <0_or_1> <observation_hex>` | Report tool failure/success and bounded observation; exactly three fields |
| C++ -> host | `DONE <summary_hex>` | Verified finish; process exits zero |
| C++ -> host | `STOP <reason>` | Denied or exhausted; process exits 2 |

Actions and application policy:

- `read_file`: path is exactly `calculator.py` or `test_calculator.py`; old/new
  fields are empty.
- `replace_text`: only `calculator.py`, nonempty old text and different new
  text. The host must require exactly one old-text occurrence before writing.
- `run_tests`: all three argument fields are empty. The host maps this to its
  fixed fixture check, never to a model-supplied shell command.
- `finish`: path/old are empty; new contains the summary. The controller checks
  the latest host-reported test status. An edit invalidates that status.

All fields are at most 4096 bytes, tool observations at most 8192 bytes and the
accumulated context at most 16384 bytes. At most eight model decisions are
admitted, including finish; the eighth tool result cannot trigger a ninth
model call. An out-of-phase input fails instead of redispatching a previous
outbox. Unexpected input/EOF is a nonzero process failure. External hosts must
also bound HTTP calls, subprocess lifetime, file size and tool dispatch.

This is an explicit application allowlist for an owned synthetic fixture. It
is neither an OS sandbox nor implementation of the future A5/A5b physical
effect protocol. There is no durable replay, automatic retry of an uncertain
write or general shell/production-repository access. Replacing recorded
observations with a live model does not make model output authoritative.

### Optional Bonsai 2 run

The [Python host](run_bonsai_coding_agent.py) uses Python 3.10+ standard-library
modules and an already running loopback OpenAI-compatible server. Configure
`.adelia-local/model-providers.json` as described in the source repository's
local-provider evaluation guide; it is ignored and is never exported. A minimal
configuration has `providers` with `id`, `base_url`, `model` and positive
`binding_generation`. The default provider id is `bonsai2-local`; set `model`
to the server's advertised id. Optional request/response byte limits and timeout
are bounded again by the host. It checks `/v1/models` before requesting a completion.

From the checkout or SDK root, after building the example:

```sh
python examples/developer_guide/run_bonsai_coding_agent.py --executable .build/guide/adelia_coding_agent --workspace .temp/coding-agent-demo --receipt .temp/coding-agent-demo-receipt.json
```

On Windows add `.exe` to the executable path; multi-configuration generators
also add the configuration directory. Use `--config <path>` for another local
configuration location. The workspace must be new: the host creates its own
two-file fixture and never opens a production project. There is no shell tool.
The fixture permits exactly one `add(a, b)` function returning `a + b` or
`a - b`; AST checks refuse imports, calls, decorators and other code before
execution. This deliberately small arithmetic task demonstrates editing and
test feedback, not general Python execution or an OS sandbox.

Missing configuration or an unavailable server reports `Unavailable/Skipped`.
An invalid proposal, denied tool, exhausted bound or unsuccessful completion
fails the run. Normal CTest never contacts the server. Receipts contain model
identity digests (server ids may contain local paths), binding generation,
request/response digests, disposition, latency and returned usage; raw model
payloads are not written. The final fixture and receipt stay under `.temp/`.

Offline host checks, including denied syntax/paths and HTTP bounds/redirects:

```sh
python examples/developer_guide/test_coding_agent_host.py --test-root .temp/coding-agent-host-tests
```
