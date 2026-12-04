# Bounded observability exports

```text
lifecycle: active
scope: operations
owner: runtime and SDK maintainers
last_reviewed: 2026-11-29
review_when: diagnostic formats, graph configuration, journal projections or release evidence change
related: INVARIANTS.md, RESULT_AND_EXCEPTION_POLICY.md, EMBEDDED_GRAPH_CONFIGURATION.md
```

The runtime owns execution state and its journal. Reviewers and operators often
need a small, deterministic description of a graph and one observed run without
granting a diagnostic exporter authority over that runtime. The observability
surface therefore accepts borrowed graph, report and journal projections and
returns owned text. It never starts a runtime, writes a file, invokes a node or
claims that its inputs were captured atomically.

The supported path is:

```text
GraphConfigurationDocument -> graph_config validation/encoding -> graph.json and graph.dot
RunReport -------------------------------> adelia.run-report v1 JSON
JournalPage -----------------------------> adelia.trace-page v1 JSON
the four owned files --------------------> reviewer-bundle manifest and byte digests
```

## Public surface

Link an application to `adelia::observability` and include
`<adelia/observability.hpp>`:

```cpp
adelia::observability::ExportLimits limits;
auto bundle = adelia::observability::make_reviewer_bundle(
    configuration, report, page, "source-revision", limits);
if (!bundle) {
    // Inspect bundle.error(); no partial bundle is published.
}
```

`export_graph_json()` delegates to the existing normalized graph-configuration
v1 encoder. It is not a second graph wire format. `export_graph_dot()` emits
only topology nodes and declared links; ownership or host-configuration
relationships are not execution edges. Node and link order is sorted by stable
identities. Labels are escaped for DOT and do not execute Graphviz.

`export_run_report_json()` emits scalar counters, stop disposition and bounded
failure observations as `adelia.run-report` version 1. It does not imply causal
completion, rollback or certainty of a step that the runtime marked uncertain.
`export_trace_json()` emits ordered journal metadata and explicit frontier
coverage as `adelia.trace-page` version 1. Payloads and perspectives are
intentionally omitted, so this projection cannot drive replay or authorize an
effect. A page must have one runtime namespace, contiguous journal sequences
and a valid cursor; gaps, duplicates and mixed namespaces fail closed.

Diagnostic text uses the `bytewise-u00` convention. ASCII JSON control bytes,
non-ASCII bytes and incomplete UTF-8 are represented as reversible `\\u00XX`
escapes. Consumers must treat these values as diagnostic bytes, not as a claim
that the source was valid Unicode.

## Bounds and failure behavior

`ExportLimits` bounds returned bytes, individual source strings, graph record
count and trace record count. Limits are inclusive: output exactly at the byte
limit is accepted and one byte over it fails with `budget_exceeded`; zero limits
are invalid. Graph and trace inputs are preflighted before their encoders run.
The existing graph JSON encoder may allocate intermediate storage proportional
to bounded input, so `max_output_bytes` is not an RSS or allocator cap.

Allocation exceptions propagate according to the normal Result/exception policy;
the exporter does not turn them into a false success. Borrowed inputs and live
runtime state are unchanged. `ReviewerBundle` stores five owned strings in
memory. Its manifest records a caller-supplied source label, per-file byte
lengths and SHA-256 content digests under the named diagnostic profile. The
digests identify bytes only: they do not authenticate provenance, authority,
freshness or atomic capture. The host decides whether and where to persist or
disclose these files.

The checked example is [`observability.cpp`](../examples/developer_guide/observability.cpp),
and the focused contract tests are `tests/unit/observability_tests.cpp`.
