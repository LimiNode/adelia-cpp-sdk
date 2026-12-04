# ADELIA C++17 SDK Quickstart

[Русский](QUICKSTART-RU.md) · [SDK index](INDEX.md)

This package-local page is the shortest path to a deterministic first graph.
The complete source is [examples/developer_guide/hello_world.cpp](../examples/developer_guide/hello_world.cpp).

## Build and run

```sh
cmake -S . -B .build/quickstart -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DADELIA_BUILD_EXAMPLES=ON -DADELIA_BUILD_TESTS=ON
cmake --build .build/quickstart --parallel
ctest --test-dir .build/quickstart --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]hello_world$" -V
```

For Visual Studio, omit `-G Ninja` and `CMAKE_BUILD_TYPE`, add `--config Release` to build/install and `-C Release` to CTest.

The `adelia_hello_world` example prints `Hello, ADELIA!`. It builds a graph,
registers a typed transform and sink, submits one signal and runs the
deterministic runtime. The callable is synchronous and should be deterministic
and effect-free for replay.

## Register an ordinary function

The following calls are excerpts from the complete
[Hello World](../examples/developer_guide/hello_world.cpp), which defines
`runtime`, `graph`, `hello_node`, `hello_in`, `hello_result_out`, `greet`, `checked` and
`guide::text`. These fragments are not standalone programs.

```cpp
checked(register_typed_transform<std::string, std::string>(
    runtime, graph, hello_in, hello_result_out, greet, guide::text("")));
```

Initial state is explicit. Optional ResourceBounds and mailbox capacity follow
it. The helper checks the complete graph/runtime fingerprint, validates handle
ownership, directions and same-node membership, then reuses the existing
adapter and `register_node`. It does not seal or execute, and its output binding
does not permit unconnected publication. The runtime owns the resulting behavior;
no reference to the builder is retained.

Each call rebuilds and validates the graph during configuration. The
[typed API guide](guides/typed-graph-api.md#explicit-construction-remains-available)
shows the lower-level factory and explicit bindings for custom behavior or large
registration batches. The complete [Hello World](../examples/developer_guide/hello_world.cpp)
shows runtime construction, explicit state and error handling together.

Choose a registration level:

1. `register_typed_transform()` registers an ordinary typed function with graph-owned bindings.
2. `make_typed_transform()` constructs behavior for explicit binding and registration.
3. `register_node()` accepts general custom behavior and explicit output policy.

The runnable [starter example](../examples/developer_guide/starter_components.cpp)
retains the second path. None of these calls seals or executes the runtime.

## Declare inputs and submit ingress

Declare host-facing inputs with `graph.add_external_input(node, "in", schema)`.
Use `graph.add_required_input(node, "in", schema)` for a required internally
connected input. These forward to `add_input` with `(true, false)` and
`(false, true)` respectively; the original optional internal `add_input` defaults
remain available. Graph validation and canonical identity are unchanged.

After registering all behavior and calling `seal()`, the same complete example
submits an owned draft:

```cpp
checked(runtime.submit(SignalDraft::for_ingress(
    hello_node.id(), hello_in.id(), guide::text("ADELIA"))));
```

`for_ingress` only constructs the existing aggregate; `submit` still validates
destination, ingress permission, schema and mailbox capacity and assigns event
identity. Origin, source port, cause and trace remain unset. Omitted delivery
time means the runtime's current logical time; an explicit fourth argument `0`
is time zero, even when the clock is later. Pass a future logical time to defer
delivery. Admission does not execute a transition: call `run()` and inspect its
report separately.

## Install and consume

```sh
cmake --install .build/quickstart --prefix .build/quickstart/install
```

```cmake
find_package(adelia 0.1 CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_compile_features(my_app PRIVATE cxx_std_17)
target_link_libraries(my_app PRIVATE
  adelia::standard_nodes
  adelia::integration
  adelia::observability)
```

`adelia::integration` contains the host-owned `ProviderAttempt` adapter. It
retains accepted completions and allows a known local delivery rejection to be
retried without redispatching an external provider. `adelia::observability`
contains bounded deterministic DOT/JSON projections. Both APIs are optional;
external I/O and lifecycle ownership remain with the host.

See the [introduction](INTRODUCTION.md) for complete `find_package` and
`add_subdirectory` CMakeLists.txt files. Also see [current limitations](BETA1_DX_LIMITATIONS.md),
[implementation status](IMPLEMENTATION_STATUS.md), and the
[typed graph guide](guides/typed-graph-api.md) before selecting a profile.
