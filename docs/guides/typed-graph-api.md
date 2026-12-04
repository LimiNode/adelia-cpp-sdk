# Typed functions and graph construction

```text
lifecycle: active
scope: contract
owner: core graph and standard-node API maintainers
last_reviewed: 2026-12-02
review_when: codec bytes, typed callable ownership, builder identities or graph validation change
related: ../INVARIANTS.md, ../STANDARD_NODE_LIBRARY_REFERENCE.md, ../RESULT_AND_EXCEPTION_POLICY.md, ../adr/0027-local-port-publication.md
```

A reusable computation should accept an ordinary value and publish its result
on its own output. It should not select the graph's recipients. The existing
runtime still validates the resulting addressed deliveries before committing.
The SDK adds two configuration conveniences without replacing that contract:

```text
application value -> explicit codec/schema -> TypedPayload
    -> LocalFunctionAdapter -> local output publication
    -> runtime binding and validated links -> addressed deliveries

GraphBuilder -> SystemDefinition -> GraphValidator
    -> explicit runtime registration and seal
```

## Codecs preserve the byte transport

Before writing a graph, see the recommended
[graph object naming conventions](#graph-object-naming-conventions).

`<adelia/typed_nodes.hpp>` provides `PayloadCodec<T>`, `encode_payload` and
`decode_payload<T>` in `adelia::standard_nodes`. Every encode/decode call names
an explicit `SchemaRef`; there is no RTTI identity, global registry, implicit
revision migration or native-structure serialization. The application owns the
association between that schema/revision and the selected codec.

A specialization defines `encode(const T&, size_t)` returning
`Result<vector<uint8_t>>` and `decode(const vector<uint8_t>&, size_t)` returning
`Result<T>`. It must validate lengths, ranges and the whole representation,
including trailing data, before accepting a value; untrusted length fields must
be bounded before allocation. The wrapper validates schema/revision and positive
size limits, and checks encoded output size. It cannot sandbox a custom codec's
allocations or prove the value true.

The two built-in formats are deliberately small:

| C++ type | Byte contract |
| --- | --- |
| `std::string` | All octets, including embedded zero, with no terminator/prefix. No UTF-8 validation is claimed; every bounded byte sequence is valid. |
| `std::int64_t` | Exactly eight big-endian octets in signed two's-complement representation, independent of host byte order and native memory layout. Every value has one encoding. |

The integer encoding uses unsigned arithmetic and an in-range conversion for
negative values; it does not rely on out-of-range unsigned-to-signed conversion.
Fixed-point temperature and Quote DTO specializations in
[`typed_nodes_tests.cpp`](../../tests/unit/typed_nodes_tests.cpp) demonstrate
range validation and composition. Temperature uses milli-Celsius, so precision
and finite range are explicit without NaN/float representation dependencies.
Quote/spread is arithmetic only and performs no trading effect.

Direct codec calls propagate allocation, codec and value-move exceptions. A
returned failure describes rejected input or bounds; it is not a universal
exception boundary. Inputs are borrowed for the synchronous call only; results
own their bytes/value. Move-only DTOs are supported.

## Typed functions reuse the existing adapter

`make_typed_transform<In, Out>(config, callable)` constructs the existing
`LocalFunctionAdapter` around decode/call/encode. The callable accepts `const In&`
and returns exactly `Out` or `Result<Out>`. It is const-invocable and
copy-constructible, following the existing `PayloadTransform`/`std::function`
ownership policy; a move-only callable or mismatched signature is rejected at
compile time. A move-only DTO needs no copy. Do not retain the borrowed argument.

The configuration supplies explicit input/output/state schemas and bounds,
the instance's own node/input port and a nonempty `output_key`. The typed factory
requires local emission mode; directed destination fields must be empty under
the existing adapter validation. The runtime registration separately binds that
local key to the instance's output `PortId`. The same callable therefore works
when only graph links or instance identities change. A pre-filled raw
`config.function` is rejected rather than silently replaced; null function
pointers are rejected. No second routing or transition engine is introduced.

Decode/call/encode errors reject the proposal. During transition, the existing
adapter maps `bad_alloc` to `internal_error` and other callable/codec exceptions
to `transition_rejected` where its failure diagnostic can be constructed.
Factory/callable construction exceptions may propagate. The callable is trusted,
synchronous, deterministic and effect-free: this API supplies no sandbox,
preemption, wall-clock timer, autonomous retry or authority.

When a graph is already being built with checked handles, the additive overload
`make_typed_transform<In, Out>(graph, input_port, output_port, callable)` derives
the node, state schema, port schemas and local output key from those declarations.
It rejects foreign or moved-from handles, wrong directions and handles from
different nodes before capturing the callable. Input and output schemas may
differ; the codec still binds each C++ value to the schema selected by the
builder. The overload only constructs the existing adapter. It does not add a
node, link, runtime or scheduler, and the explicit configuration overload
remains available for advanced or manually authored graphs.
An optional ResourceBounds argument remains available after the callable and
is passed to the existing adapter unchanged. The handle lookup scans the
bounded declaration vectors on this cold setup path; it adds no runtime lookup,
cache or per-transition work.

## Graph object naming conventions

The **ADELIA Graph Naming Convention** is recommended for maintained examples
and application graph setup. A name should show an object's role when read
outside its declaration: `sensor_sample_out` is a port, while `sensor_node` is
its node. This is a source-level convention, not a requirement of the API,
graph identity format or schema protocol.

| Suffix | Object | Example |
| --- | --- | --- |
| `_schema` | `SchemaDescriptor` returned by `add_schema()` | `temperature_schema`, `count_schema` |
| `_node` | Node declaration or builder `NodeHandle` | `sensor_node` |
| `_in`, `_out` | Input/output port handle or declaration | `sensor_sample_out`, `display_in`, `parser_text_in`, `parser_error_out` |
| `_link` | Separate link declaration, when one is stored | `sensor_display_link` |
| `_state`, `_payload` | Initial/current state and message payload | `count_state`, `sample_payload` |
| `_schema_ref` | `SchemaRef` rather than a descriptor | `temperature_schema_ref` |
| `_node_id`, `_schema_id`, `_link_id` | Strong identity values | `sensor_node_id`, `temperature_schema_id`, `sensor_display_link_id` |
| `_in_id`, `_out_id` | Strong `PortId` values | `display_in_id`, `sensor_sample_out_id` |

`connect()` returns `Result<void>`; it does not produce a link handle. Do not
invent a `_link` variable for that call. Give ports their semantic role when a
node has several: `parser_text_in` and `parser_error_out` are clearer than
numbered inputs/outputs. For one unambiguous input, `display_in` is sufficient.

Avoid bare setup names such as `text`, `sensor`, `input` or `output` when they
hide whether a value is a schema, node, port or payload. This convention does
not encode every C++ type in every variable name: ordinary algorithm values,
`graph`, `runtime`, callback parameters and short local loop variables can use
their natural names. In particular, a transition's `input` parameter is not a
builder port. Existing string IDs, local port keys, revisions and wire bytes
are independent of these C++ identifiers.

The complete [Hello World](../../examples/developer_guide/hello_world.cpp) and
[temperature example](../../examples/developer_guide/temperature_sensor.cpp)
show the convention in graph setup. This recommendation concerns graph roles;
the general file and C++ naming policy remains unchanged.

## Register an ordinary function with graph-owned bindings

For ordinary typed functions, prefer the additive registration helper after
constructing the runtime from the finished graph:

The registration calls below use the setup from the complete
[Hello World](../../examples/developer_guide/hello_world.cpp), which defines
`runtime`, `graph`, `hello_node`, `hello_in`, `hello_result_out`, `greet`, `checked` and
`guide::text`. These are contextual excerpts, not standalone programs.

```cpp
checked(register_typed_transform<std::string, std::string>(
    runtime, graph, hello_in, hello_result_out, greet, guide::text("")));
```

It returns `Result<void>`. Initial state is explicit; optional `ResourceBounds`
and mailbox capacity follow it (defaults `{}` and 64). The helper derives node,
local output key and global output port, creates the existing typed adapter,
and calls `register_node`. It never seals or executes. Unconnected publication
is not permitted by the generated binding. The builder, handles and callable
argument are borrowed only during construction; the runtime owns the resulting
adapter, its captured callable and initial state. They remain usable after the
builder is destroyed. Serialize configuration calls and follow the existing
copyable, const-invocable, deterministic/effect-free callable contract.

Before capturing the callable, `graph.build()` must succeed and its complete
canonical fingerprint must match `runtime.definition_fingerprint()`. Equivalent
definitions with different insertion order are accepted; overlapping IDs alone
are insufficient. Changes to schemas, flags, nodes or links cause rejection.
The runtime accessor borrows immutable identity, invalidated by move assignment
or destruction; it does not allocate or expose live state. Do not query a
moved-from runtime. No graph identity, validation rule or fingerprint format changes.

Factory/handle/bounds errors and ordinary runtime registration errors are
returned unchanged, including state schema mismatch, duplicate registration,
zero mailbox capacity and registration after seal. Ordinary rejection publishes
no registration. Pre-registration allocation/copy/validation exceptions may
propagate; user constructors are trusted code. Once `register_node` is entered,
its existing allocation-failure poisoning policy applies. No callback or
external-effect rollback is added. Callable execution exceptions still belong
to the existing adapter transition boundary.

### Explicit construction remains available

For custom multiport behavior, manually authored graphs or avoiding repeated
full validation on large configuration batches, retain the two-stage API:

```cpp
auto behavior = checked(make_typed_transform<std::string, std::string>(
    graph, hello_in, hello_result_out, greet));
checked(runtime.register_node(
    {hello_node.id(), std::move(behavior),
     {{hello_result_out.local_key(), hello_result_out.id(), false}}}, guide::text("")));
```

Here the caller owns the consistency of node/behavior/binding identities and
the choice to permit any unconnected output. A custom `INodeBehavior` can use
multiple ports and state rather than a single typed function. Neither the
new helper nor `GraphBuilder` owns runtime execution or a provider.

### Independent state budgets

`ResourceBounds::max_state_bytes` belongs to the adapter's transition validation.
`ExecutionBudget::max_state_bytes` belongs to runtime initial-state admission
and transition publication. The helper passes both policies through unchanged.
For example, runtime admission can accept an initial state larger than the
adapter limit; the adapter then rejects its transition before calling the
function. A smaller runtime limit can instead reject registration immediately.
Changing one budget does not change the other or move the rejection boundary.

## Build the existing graph with checked handles

`<adelia/GraphBuilder.hpp>` adds `GraphBuilder` and reusable `GraphNodeSpec`.
Register schemas first, instantiate node specs, add input/output ports, connect
output/input handles, then `build()`. A spec contains kind/state schema rather
than node identity or behavior. Behavior ownership and initial state are still
passed explicitly to runtime registration.

`NodeHandle` and `PortHandle` own their identities and an opaque builder token.
Cross-builder handles fail even if identities match or the original builder was
destroyed; retaining a handle does not retain the builder. Copy/move of the
builder is disabled, while handles may be copied. Port handles expose `id()` and
`local_key()` so registration can explicitly declare
`OutputPortBinding{output.local_key(), output.id(), false}`. An allowed
unconnected sink remains an explicit runtime binding decision.

For a host-facing input, use `add_external_input(node, key, schema)`; it calls
`add_input(node, key, schema, true, false)`. A required internally connected
input uses `add_required_input(node, key, schema)`, equivalent to
`add_input(node, key, schema, false, true)`. These names change no validation or
fingerprint rules. Plain `add_input(node, key, schema)` remains optional and
internal; its existing signature and defaults remain supported.

Generated global port identities are `n<node-byte-length>:<node>:i:<key>` for
inputs and `n<node-byte-length>:<node>:o:<key>` for outputs. The length prefix
makes the mapping injective even when a node/key contains separators. The same
key on two instances and an input/output pair with the same key do not collide.
This is the builder's current identity convention, not a change to graph
canonicalization. Changing it later changes identities of graphs built by that
convention and requires explicit migration.

Duplicate schema/node/port/link identities, duplicate link endpoint pairs,
foreign handles and incompatible schema versions fail before mutation. A
rejection or allocation exception leaves declarations unchanged. Owned results
are staged before publication and moved without a potentially throwing copy,
including when optional copy elision is disabled. No runtime state is involved.
Calls require host serialization; references from `definition()` are borrowed
until the next successful mutator or destruction and should be copied before
further construction.

`build()` copies the declarations into `GraphValidator::validate_definition`;
`validate()` exposes its complete `GraphIssue` list. There is no alternate
validator or hidden graph. Canonical bytes/fingerprint equal those of an
equivalent manually authored `SystemDefinition`, independent of declaration
insertion order. Required inputs, self-links, cycles and ingress preserve the
existing graph rules. A self-link enqueues work rather than recursively calling
a behavior.

The complete builder/typed-function/topology-swap fixture is
[`graph_builder_tests.cpp`](../../tests/unit/graph_builder_tests.cpp). The
guide/examples batch provides the beginner-facing complete program on the same
API. The existing raw adapter and manual IR remain supported advanced paths.

## Construct external ingress without admitting it

`SignalDraft::for_ingress(destination, destination_port, payload, deliver_at)`
returns an owned draft with origin, source port, cause and trace unset. The
destination node is explicit, never inferred from a port. Omitting the optional
time leaves it absent: `submit()` uses its current logical time. An explicit
`0` stays time zero, and a future time stays future. Construction does not
validate a graph, reserve mailbox space, create event identity or execute work.

`SignalDraft` remains a C++17 aggregate with the same eight fields and layout;
existing aggregate/manual construction remains supported. The static factory
adds no constructor or state. Value copying/allocation can throw under the
existing construction policy. `submit()` remains the runtime admission boundary.
The beginner examples use the factory; equivalence regressions compare complete
runtime frames and semantic journals with manually constructed drafts, including
absent, explicit-zero and future time and ordinary admission rejection.

## Cost and compatibility

Encoding/decoding costs O(payload bytes) and materializes one owned result.
Custom codecs own their additional costs. The typed wrapper does not retain
decoded values across calls. The existing `std::function` may allocate/copy the
callable during cold adapter construction.

Builder operations scan the existing declaration vectors for duplicates/schema
ownership (O(schemas + nodes + ports + links) as applicable); configuration is a
cold path. `build()` copies and invokes existing validation/canonical sorting.
Handles add one shared ownership token reference per handle; the token carries
no graph state. No hot-path lookup index, performance claim or runtime cache is
introduced. The allocation fault fixture covers each mutator's staging boundary.

Each `register_typed_transform` performs one complete `build()` before the
existing O(nodes + ports) handle lookup. For K registrations its configuration
cost repeats K builds, including declaration copying, GraphValidator work,
canonical sorting and temporary canonical bytes. This deliberately reuses the
existing validator without cache invalidation or a second comparator. It adds
no per-transition work; large-graph hosts can use explicit registration to avoid
the repeated builds.

### Measured cold registration cost

The following measurement characterizes setup, not transition throughput.
Implementation commit `e688fac5ef2e168460976d82d6407707a2165316`, tree
`b1fd13f3f0cc9c2106f2fcd44278c835ef962254`, was measured on Windows x64 with
GCC 16.1, C++17, `-O3 -DNDEBUG -Wall -Wextra -Werror -fno-elide-constructors`.
The benchmark source is `tools/benchmarks/typed_registration.cpp` in that
source revision (not part of the curated SDK). It uses `steady_clock`, one
discarded 8-node warmup and three fresh-runtime samples per path, alternating
order. Each ring has one schema, two ports and one link per node. The same
identity callable and empty initial state are used in both paths. Declaration
construction, initial build, runtime construction, inspection and destruction
are outside the timer; no execution is timed. Milliseconds below cover the
whole batch, with median and full observed range:

| Nodes | Registration helper, ms | Explicit factory + registration, ms |
| --- | --- | --- |
| 16 | 1.627 (1.444–1.652) | 0.0524 (0.0488–0.0529) |
| 128 | 129.272 (127.592–131.897) | 0.4968 (0.4796–0.6379) |
| 1000 | 6837.636 (6619.934–7262.695) | 15.204 (14.487–15.546) |

Use explicit construction for large registration batches that already own the
validated definition/bindings. This observation does not justify a runtime
throughput claim or a new cache/ownership mechanism. Raw samples, commands,
compiler/machine identity and source hashes accompany the PR evidence package.

These APIs add headers/types/functions and one core implementation file. Existing
raw APIs and graph canonical format v4 remain unchanged. Built-in codec bytes
are newly opted-in schema formats; existing payloads are not silently recoded.
Consumers of the concurrent pre-beta runtime emission changes must rebuild as
described by the routing migration decision. Publication and hosted-CI decisions
belong to the new exact candidate, not historical C1 evidence.
