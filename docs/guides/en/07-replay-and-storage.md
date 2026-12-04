# 7. Inspection, history and persistence

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](06-host-and-providers.md) · [Contents](README.md) · [Русский](../ru/07-replay-and-storage.md) · [Next](08-agents-and-authority.md)

## 7.1. Inspect without mutation

[snapshot_replay.cpp](../../../examples/developer_guide/snapshot_replay.cpp)
uses inspect_node and read_journal(from_sequence, limit). The cursor is
inclusive; the next page starts at next_sequence. Limit is 1–4096 with a
page byte bound. Returned data is owned. Multiple pages are not automatically
one snapshot if the host appends between queries; retention is not provided.

The journal includes acceptance, delivery, transition completion/rejection,
state commit and outgoing signal events, identities, time, ordering and
causality. Its textual semantic view is not a complete serialization of all
state and input/output bytes. Snapshot stores additional required data,
including pending signals. Full inspect() is a diagnostic copy of the system;
narrow projections need not copy the whole journal. Operator inspection is
between transitions, not a behavior's access to other nodes.

## 7.2. Snapshots and replay

The example keeps the callback counter and live state unchanged during
playback and checks equal semantic traces. After destroying the old continuing
runtime, a compatible instance restores the checkpoint and resumes its
single future input at t=5000.

```text
playback callbacks=0; semantic traces equal; future queue resumed
```

Playback verifies and projects a snapshot without invoking behavior or
mutating live runtime. deterministic_reexecution prepares state for subsequent
execution; it does not automatically invoke callbacks. Restore validates
fingerprint, runtime identity, schemas, bounds, journal and sequence counters.
A restored runtime is paused until explicit resume. Use compatible registered
behaviors and a separate ManualClock, then restore, resume and run. Do not
rewind the identities of an already continuing history.

Record the actual provider input and provenance; a message saying
"HTTP succeeded" is not sufficient to reproduce an arbitrary external call.

## 7.3. Durable publication

D1 stores validated append records with stream head, sequence and predecessor
digest. A batch checks expected heads and publishes linked records.
LocalFileDurableStore requires recovery before read/append. A digest checks
bytes, not owner semantics.

Runtime, coordinator and storage have different states. A C++ memory image
is not a portable checkpoint. The bounded fixed-plan profile uses versioned
owner codecs, runtime restore, workflow replay and exact identity binding.
Completed publication must refer to confirmed durable data.

## 7.4. A bounded recoverable workflow

[durable_workflow.cpp](../../../examples/developer_guide/durable_workflow.cpp)
uses adelia::integration::BoundedWorkflowSession. The session owns runtime,
coordinator and D1 adapter. The host specifies fixed graph/plan, initial state,
bounds and fresh behavior factory. Mutable owners are not exposed; inspection
returns separate owned data.

```text
load: Begin → continue → durable Completed
check: Begin → close session
        → reopen and verify records → explicit continue → durable Completed
aggregate: Begin → continue → durable Completed
```

begin_work persists exact ingress and attempt without invoking behavior.
continue_work computes privately. candidate_run describes that provisional
work; only coordinator Committed accepts the paired runtime/workflow
checkpoint. A local candidate commit is not durable completion. Rejected,
future or step-limited work preserves the accepted InFlight cut.

After closing, the example reads a committed record and reopens the session
with owner-semantic validation. Completed load is not executed again.
Recovered check requires explicit continuation with an owned current_attempt
from inspect_work and new plan/frontier observation. This is process restart
after successful local flush, simulated by destroying and recreating owners.

Recovery checks the separate initial-anchor transaction and exact paired
runtime/workflow record membership, transaction identity and positions.
Between cuts, unchanged node-state bytes, schema and revision are required
without a new state_committed. This does not execute callbacks or prove
authenticity of a completely replaced file or correctness of arbitrary C++.

```text
verified committed record; restart callbacks=0; exact InFlight continued
rejected candidate kept InFlight; external effects=0
```

Only deterministic effect-free computation, fixed plan and one InFlight
attempt are supported. The host asserts behavior/codec compatibility via
behavior_profile; the library cannot prove C++ purity. An uncommitted pure
attempt may be rerun on explicit continue. This is neither exactly-once
callbacks nor general workflow Resume. Complete checkpoint history is bounded
but can grow quadratically; compaction and retention are absent.

After an unknown append result, destroy the session, reopen and verify the
actual cut before retrying or continuing. Check recovery_required() after an
exception. Do not blindly remove a journal after initialization failure.
Keep ambiguous damaged tails for explicit repair. A supported deployment uses
one linked implementation registry and one log-namespace owner. No power-loss
durability, cross-process writers, distributed consensus or exactly-once
external effects are promised. A storage receipt neither proves a physical
effect nor grants general Resume.

## 7.5. Check playback and resume the queue

Two successive excerpts from `main` in [snapshot_replay.cpp](../../../examples/developer_guide/snapshot_replay.cpp).
Before them, `original = guide::make_text_runtime("snapshot", false, &calls)` is
created, `hello` and future input at t=5000 are admitted, and the first transition
runs; `calls` counts callbacks. `using namespace adelia;` is in scope.

```cpp
const auto checkpoint = guide::checked(original.runtime->snapshot());
const auto before = guide::checked(original.runtime->inspect());
const auto played = guide::checked(original.runtime->replay(checkpoint, ReplayMode::playback));
guide::require(calls == 1U, "playback invoked callback");
guide::require(semantic_journal(before.journal_records) == semantic_journal(played.frame.journal_records),
               "playback semantic trace differs");
guide::require(guide::state(original) == "hello", "playback mutated live state");
```

Between these excerpts the program verifies journal pagination. It then releases
the old owner of the continuing history and creates a compatible runtime with
a **separate ManualClock**, matching graph, identity and behavior:

```cpp
original.runtime.reset(); // Transfer continuing ownership; never run both histories.
auto restored = guide::make_text_runtime("snapshot", false, &calls);
guide::checked(restored.runtime->restore(checkpoint));
guide::require(restored.runtime->run().stop_reason == RunStopReason::Paused, "restore must remain paused");
const auto restored_frame = guide::checked(restored.runtime->inspect());
guide::require(semantic_journal(restored_frame.journal_records) == semantic_journal(played.frame.journal_records),
               "restored trace differs from playback");
guide::require(restored_frame.pending_signals.size() == 1U, "future queue lost on restore");
guide::checked(restored.runtime->resume());
guide::checked(restored.runtime->advance_time_to(4999));
guide::require(restored.runtime->run().processed == 0U, "restored future delivered early");
guide::checked(restored.runtime->advance_time_to(5000));
guide::require(restored.runtime->run().committed == 1U && guide::state(restored) == "future", "restore did not continue");
guide::require(calls == 2U, "completed callback repeated during restore");
```

Playback invokes no behavior. Restore adopts state but leaves run paused until
explicit `resume`. A snapshot is not already a portable file: use
`encode_runtime_checkpoint` / `decode_runtime_checkpoint` for a byte format.
Persistence and confirmed publication remain the separate profile in 7.3–7.4.
