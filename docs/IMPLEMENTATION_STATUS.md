# Implementation Status

This is the canonical current-state view for the implementation. The
machine-readable source is `IMPLEMENTATION_STATUS.cmake`;
the docs-contract checker validates its schema and milestone coverage. Roadmap
scope and prerequisite edges remain owned by the repository roadmap files.

## Status vocabulary

- **implemented** — a maintained implementation exists in the named target;
- **partial** — a maintained subset exists, with material scope still absent;
- **contract-only** — contracts/validation/docs exist, but the runtime feature
  is intentionally fail-closed or not yet wired;
- **deferred** — accepted future work with no current implementation claim.

Profiles qualify the claim. `deterministic-local` describes the current
single-process reference profile; it does not imply distributed durability,
physical execution, or universal provider support.

The following annotations are a checked rendering of the machine-readable
entries. They are intentionally kept as comments so prose remains readable;
docs-contract fails if this rendering diverges from the canonical source.

<!-- adelia-implementation-status:A0|implemented|baseline|docs|canonical architecture and contracts -->
<!-- adelia-implementation-status:A1|implemented|baseline|adelia_core|typed values and graph validation -->
<!-- adelia-implementation-status:A2|implemented|deterministic-local|adelia_runtime|static deterministic runtime -->
<!-- adelia-implementation-status:A3|implemented|deterministic-local|adelia_runtime|intent and replay contracts -->
<!-- adelia-implementation-status:A4|implemented|deterministic-local|adelia_runtime|perspective and reconstruction contracts -->
<!-- adelia-implementation-status:A5|implemented|deterministic-local|adelia_authority|authority ledger and evidence contracts, full enforcement remains governed -->
<!-- adelia-implementation-status:A5b|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:D0|partial|deterministic-local|adelia_core,adelia_runtime,adelia_authority|qualified canonical bytes/digests and golden/equivalence/distinct/negative vectors for definition, perspective, semantic journal, prepared runtime state, ActionIntentDraft and authority evidence profiles, durable identity coverage remains incomplete -->
<!-- adelia-implementation-status:D1|partial|deterministic-local|adelia_durable,adelia_integration|backend-neutral durable protocol, in-memory conformance store, bounded local append-only file adapter and deterministic fixed-plan paired owner session with process-restart recovery, while power-loss durability, compaction, distributed recovery and general workflow Resume admission remain unimplemented -->
<!-- adelia-implementation-status:D2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:A6a|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:A6b|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:A7|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:A8-core|partial|deterministic-local|adelia_workflow,adelia_integration|typed workflow definition and immutable plan-revision IR, bounded single-process coordinator, deterministic fixed-plan session recovery and exact-membership A8 Join J0 projection pinned to one frontier snapshot with fixed epoch, required/optional members and TerminalAny release/outcome classification, while dynamic joins, recurrence and live durable frontiers remain unimplemented -->
<!-- adelia-implementation-status:A8-memory|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:A8-scenario|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:A10|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:G0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:A9|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:C0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:C1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:C2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:C3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:C4a|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:C4b|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:I0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:I1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:I2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:I3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:I4|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:X0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:X1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:X2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:X3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:S0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:S1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:S2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:S3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:S4|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:S5|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:E1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E4a|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E4b|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E5|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E6|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:E7|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:V1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V4|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V5|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V6|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:V7|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:R1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R4|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R5|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R6|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R7|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:R8|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L0|contract-only|future|none|not implemented -->
<!-- adelia-implementation-status:L1|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L2|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L3|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L4|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L5|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L6|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:L7|deferred|future|none|not implemented -->
<!-- adelia-implementation-status:Q0|contract-only|future|none|inquiry contracts and benchmark -->
<!-- adelia-implementation-status:Q1|deferred|future|none|deterministic research audits -->
<!-- adelia-implementation-status:Q2|deferred|future|none|generative inquiry producers -->
<!-- adelia-implementation-status:Q3|deferred|future|none|bounded inquiry search and selection -->
<!-- adelia-implementation-status:Q4|deferred|future|none|evidence-backed inquiry verification -->
<!-- adelia-implementation-status:Q5|deferred|future|none|offline inquiry-policy learning -->

## Current baseline

| Milestone | Status | Profile | Implementation target |
| --- | --- | --- | --- |
| A0 | implemented | baseline | docs |
| A1 | implemented | baseline | adelia_core |
| A2 | implemented | deterministic-local | adelia_runtime |
| A3 | implemented | deterministic-local | adelia_runtime |
| A4 | implemented | deterministic-local | adelia_runtime |
| A5 | implemented | deterministic-local | adelia_authority |
| A5b | contract-only | future | none |
| D0 | partial | deterministic-local | adelia_core,adelia_runtime,adelia_authority |
| D1 | partial | deterministic-local | adelia_durable,adelia_integration |
| D2 | deferred | future | none |
| A6a | contract-only | future | none |
| A6b | deferred | future | none |
| A7 | contract-only | future | none |
| A8-core | partial | deterministic-local | adelia_workflow,adelia_integration |
| A8-memory | deferred | future | none |
| A8-scenario | deferred | future | none |
| A10 | contract-only | future | none |

## Next implementation gates

The deterministic-local runtime rejects a `ManualClock` already bound to
another live runtime. Clock replacement by assignment is disabled; destruction
or failed runtime construction releases its binding, and runtime movement
transfers it. Distinct clocks preserve independent snapshot/restore time.
Other clock implementations and same-runtime synchronization remain host-owned.

The bounded A8-core/IR slice, exact-membership A8 Join J0 projection pinned to
one frontier snapshot, first
bounded D1-2 local durable adapter and bounded single-process coordinator slice
are implemented at their declared scope while the broader milestones retain
their current statuses. J0 does not claim dynamic membership, alternative
release policies, recurrence, durable recovery or provider/effect execution.
D1 remains
`partial`: power-loss durability,
compaction/retention, distributed recovery and general workflow Resume admission are
not claimed. The next implementation frontier is the A8 join/recurrence
sequence, followed by A5b (governed execution) and the first real
A6a adapter vertical. D1-1 (backend-neutral protocol and in-memory
conformance) and the first D1-2 adapter are completed local slices preceding
this frontier.
D1-1 prepares successful append receipts before memory publication. D1-2
invalidates the adapter and rethrows exceptions from memory append through
acknowledgement; successful recovery is required before further operations.
This preserves the ready memory/file projection within the existing
flush/process-restart profile without expanding D1's durability scope.

The separate `adelia::integration` target now composes native runtime and
fixed-plan workflow checkpoints with one D1 batch. Its bounded deterministic
session persists exact input at Begin, privately prepares pure work at Continue
and restores the latest paired cut on reopen without rerunning Completed work.
It admits one InFlight attempt, pins original policy/accounting and freezes on
publication uncertainty. This supported process-restart profile does not add
general workflow Resume, live durable frontiers, effect recovery, dynamic joins,
recurrence or power-loss durability. See
the bounded workflow session contract.

Reopen also verifies the exact initial-anchor and paired-cut D1 transaction
membership and unchanged node-state bytes when no new commit exists. These
checks preserve the D1 v1 wire format and do not execute callbacks or establish
cryptographic authenticity against complete journal replacement.

This is a scheduling order,
not a second dependency graph: direct prerequisites remain owned by
`ROADMAP_DEPENDENCIES.cmake`. In particular, A6a is dependency-eligible after
A3/A4 but is intentionally scheduled after the durability/execution foundation.
A6b remains gated by D1. CI/branch protection and required-check configuration
are operational follow-ups and are not represented as local implementation
claims.

The embedded graph-configuration v0.1 codec is an independent library surface
(`adelia::graph_config`) built on `adelia::core`. It provides bounded source
decode/encode, existing graph validation, deterministic identities and a small
host-side kind/version registry. The separate `adelia::embedded_host` target
adds a cold-start reference host with host-owned factories, generation fencing,
bounded synthetic streaming, a managed-transition adapter and a host-only
streaming preparation path. This host slice does not change the A8 milestone
status or claim workflow coordination, durable recovery, provider authority,
exactly-once delivery or physical effect execution.
Host-owned `advance_time_to` and `run_pending` expose manual-time advancement
and bounded execution of admitted runtime work without a new ingress or a
mutable runtime pointer. Rich StepLimit reports permit explicit continuation;
legacy `deliver` retains budget-failure shutdown.
The `adelia_mgc_integration_demo` example exercises this surface with an
MGC-like graph-editor export, bounded synthetic managed samples and an
observable threshold result; it does not add an MGC dependency or expand the
bounded A8-core implementation beyond its declared `partial` status.

The typed-function convenience `standard_nodes::register_typed_transform`
derives graph-owned output bindings, checks graph/runtime compatibility and
delegates to the existing adapter and runtime registration. Initial state,
bounds and mailbox capacity remain explicit/configurable. Existing construction
and registration APIs remain supported; no transition or recovery format changes.

The additive `GraphBuilder::add_external_input` and `add_required_input`
name the existing input flags without changing validation. `SignalDraft::for_ingress`
preserves aggregate layout and absent/explicit-zero time; `submit` still owns
admission. Prefer `register_typed_transform` for ordinary typed functions,
`make_typed_transform` for explicit behavior construction and `register_node`
for general custom behavior. Registration performs no automatic seal/run and
keeps adapter and runtime state budgets independent.
