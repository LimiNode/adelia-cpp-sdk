# 9. API reference

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](08-agents-and-authority.md) · [Contents](README.md) · [Русский](../ru/09-api-reference.md)


## 9.1. Choosing an interface

The source coding-agent SDK contains 54 headers; 47 are installed. Seven
detail/test-support headers serve internal builds and tests, not the public
include API. Eleven CMake targets are exported. `<adelia.hpp>` and domain
umbrella headers are navigation entry points; the concrete families follow.

Each table connects purpose and constraints to types, operations and an example.
Observations may be owned or borrowed: check declaration-side comments.
Serialize mutable-owner access and do not retain pointers across mutations.
Doxygen supplies signatures alongside this guide; known declaration-comment
gaps are not considered fixed by this reference. A declaration mapped to a
section is an inventory entry, not proof that all of its semantics are documented.

## 9.2. Core

CMake target: `adelia::core`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/core/ids.hpp>`<br>`StrongId` | Distinct identity domains; tags carry no data. StrongId owns a string; comparison grants no authority.<br>`value, empty, comparison, hash` | [hello_world](../../../examples/developer_guide/hello_world.cpp) |
| `<adelia/core/result.hpp>`<br>`Failure`, `Result`, `Result< void >` | Operation success/failure; read only the active alternative. take_value borrows an rvalue; exceptions remain possible.<br>`success, failure, value, take_value, error, FailureCode` | [run_report](../../../examples/developer_guide/run_report.cpp) |
| `<adelia/core/payload.hpp>`<br>`TypedPayload` | Owned bytes with schema/revision; codecs validate content and format.<br>`from_string, as_string` | [temperature_sensor](../../../examples/developer_guide/temperature_sensor.cpp) |
| `<adelia/core/budget.hpp>`<br>`ExecutionBudget` | State/message/logical-deadline bounds; not a wall-clock watchdog.<br>`ExecutionBudget fields` | [run_report](../../../examples/developer_guide/run_report.cpp) |
| `<adelia/core/time.hpp>`<br>`IClock`, `ManualClock`, `SystemClock` | Host-serialized access; one mutable ManualClock per continuing runtime. Runtime cannot advance SystemClock.<br>`IClock::now, ManualClock, SystemClock` | [logical_time](../../../examples/developer_guide/logical_time.cpp) |
| `<adelia/core/graph.hpp>`<br>`GraphIssue`, `GraphValidator`, `LinkRecord`, `NodeDescriptor`, `PortDescriptor`, `SchemaDescriptor`, `SystemDefinition`, `ValidatedSystemDefinition` | Topology declarations and validated fingerprint; validation creates no executors.<br>`GraphValidator::validate, GraphValidator::validate_definition, descriptors, ports, links` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp) |
| `<adelia/core/signal.hpp>`<br>`SignalDraft`, `SignalEnvelope` | Ingress drafts assign no event identity; envelopes carry runtime identity and causality.<br>`SignalDraft::for_ingress, SignalEnvelope fields` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp) |
| `<adelia/core/runtime_event.hpp>`<br>`RuntimeEventIdentity`, `RuntimeEventRef` | Event identity is runtime/replica scoped; a reference proves neither freshness nor truth.<br>`RuntimeEventIdentity, RuntimeEventRef validation` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/core/digest.hpp>`<br>`CanonicalDigestProfile`, `QualifiedDigest` | Profiles qualify digests; matching bytes do not authenticate a source.<br>`digest_canonical_bytes, QualifiedDigest, CanonicalDigestProfile` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

`digest_canonical_bytes(profile, bytes)` hashes bytes already canonicalized by
the caller and returns `Result<QualifiedDigest>`. The current algorithm is sha-256/v1;
the profile identifies the normalization rules. The function does not choose
those rules or authenticate the source.

## 9.3. GraphBuilder

CMake target: `adelia::core`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/GraphBuilder.hpp>`<br>`GraphBuilder`, `GraphBuilder::NodeHandle`, `GraphBuilder::PortHandle`, `GraphNodeSpec` | Handles belong to their builder; foreign/moved-from handles reject. build validates topology.<br>`add_schema, add_node, add_input, add_output, add_external_input, add_required_input, connect, owns, build` | [hello_graph](../../../examples/developer_guide/hello_graph.cpp); [contract](../../guides/typed-graph-api.md) |

## 9.4. Runtime

CMake target: `adelia::runtime`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/runtime/node.hpp>`<br>`INodeBehavior`, `NodeRegistration`, `NodeTransitionInput`, `NodeTransitionOutput`, `OutputPortBinding`, `PermittedPerspective`, `PortEmission` | Callbacks receive copied local inputs and propose state/messages. Registration transfers behavior ownership.<br>`transition, emit, OutputPortBinding, NodeRegistration, PermittedPerspective` | [temperature_sensor](../../../examples/developer_guide/temperature_sensor.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/runtime/DeterministicRuntime.hpp>`<br>`DeterministicRuntime`, `FailureObservation`, `JournalPage`, `NodeInspection`, `ReplayResult`, `RunReport`, `RuntimeInspectionSnapshot`, `StepResult` | Serialized state owner; seal before ingress. Reports separate rejection from operational uncertainty.<br>`register_node, seal, submit, step, run, pause, resume, advance_time, advance_time_to, inspect, inspect_node, read_journal, set_perspective, snapshot, restore, replay, historical_perspective, reconstruct_system` | [run_report](../../../examples/developer_guide/run_report.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/runtime/journal.hpp>`<br>`InMemoryJournal`, `JournalRecord` | Ordered observation history; semantic_journal does not serialize every payload.<br>`JournalRecord, JournalEventKind, InMemoryJournal, semantic_journal` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/snapshot.hpp>`<br>`NodeStateSnapshot`, `RuntimeSnapshot` | Snapshots own state/queues; restoration needs a compatible pristine target and ManualClock.<br>`RuntimeSnapshot, NodeStateSnapshot, ReplayMode` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/checkpoint_codec.hpp>`<br>`RuntimeCheckpointLimits` | Versioned bounded snapshot encoding; decode invokes no callbacks and does not prove owner semantics.<br>`encode_runtime_checkpoint, decode_runtime_checkpoint, RuntimeCheckpointLimits` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/runtime/reconstruction.hpp>`<br>`HistoricalPerspectiveView`, `PerspectiveFreshness`, `ReconstructionFrontier`, `ReconstructionUnreachableNode`, `SystemReconstruction` | Operator history projections at an inclusive frontier, with explicit missing coverage and freshness.<br>`HistoricalPerspectiveView, ReconstructionFrontier, SystemReconstruction` | [snapshot_replay](../../../examples/developer_guide/snapshot_replay.cpp) |
| `<adelia/runtime/action_intent.hpp>`<br>`ActionIntent`, `ActionIntentDraft` | Structured effect proposals; nonempty drafts fail closed in the current runtime.<br>`ActionIntent, ActionIntentDraft` | [coding_agent](../../../examples/developer_guide/coding_agent.cpp) |

## 9.5. Typed and standard nodes

CMake target: `adelia::standard_nodes`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/standard_nodes.hpp>`<br>`LocalFunctionAdapter`, `LocalFunctionAdapterConfig`, `ResourceBounds`, `SchemaRef` | Trusted synchronous bounded adapter, not a sandbox; local output keys are not recipient addresses.<br>`schema_compatibility_check, typed_transform, predicate_gate, artifact_compare, make_local_function_adapter` | [starter_components](../../../examples/developer_guide/starter_components.cpp); [contract](../../guides/typed-graph-api.md) |
| `<adelia/typed_nodes.hpp>`<br>`PayloadCodec`, `PayloadCodec< std::int64_t >`, `PayloadCodec< std::string >` | Codecs bind exact schema/version. Callables are copyable; initial state and budgets stay explicit.<br>`PayloadCodec, encode_payload, decode_payload, make_typed_transform, register_typed_transform` | [hello_world](../../../examples/developer_guide/hello_world.cpp); [contract](../../guides/typed-graph-api.md) |

## 9.6. Starter nodes

CMake target: `adelia::standard_nodes`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/starter_nodes.hpp>`<br>`ApprovalDecision`, `EffectBatchResult`, `EffectRequest`, `HoldGate`, `HoldRequest`, `HoldResult`, `OrderedReducer`, `PredicateRouter`, `ReducerInput`, `ReducerResult`, `RetrievalItem`, `RetrievalRequest`, `RetrievalResponse`, `RetryDecision`, `RetryPolicy`, `RouterDecision`, `RouterRule`, `RuleRouter` | Pure bounded policies dispatch no tools, retrieval or effects; host supplies reducer order.<br>`RuleRouter, PredicateRouter, OrderedReducer, HoldGate, RetryPolicy, validate_retrieval, validate_effect_batch` | [starter_components](../../../examples/developer_guide/starter_components.cpp); [contract](../../STARTER_COMPONENTS.md) |

`RuleRouter::evaluate` / `PredicateRouter::evaluate` select routes without changing
the graph. `OrderedReducer::reduce` distinguishes incomplete, duplicate, unknown
and out-of-order input. `HoldGate` checks a human decision and exact binding;
`RetryPolicy` does not automatically retry unknown external effects.
`validate_retrieval` checks response binding/freshness without searching;
`validate_effect_batch` checks a bounded batch without executing it.

## 9.7. Graph config

CMake target: `adelia::graph_config`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/graph_config.hpp>`<br>`ConfigurationDiagnostic`, `DecodeLimits`, `DefinitionIdentity`, `ExternalBinding`, `FormatVersion`, `GraphConfigurationDocument`, `NodeConfiguration`, `NodeImplementationDescriptor`, `NodeImplementationRegistry`, `ResolvedNodeImplementation` | JSON configuration and allowlisted implementation tokens; host supplies C++ factories.<br>`decode, validate, encode, topology_fingerprint, host_configuration_fingerprint, NodeImplementationRegistry::register_implementation, NodeImplementationRegistry::resolve` | [main](../../../examples/developer_guide/../embedded_graph_consumer/main.cpp) |

Both fingerprint functions validate the configuration. `topology_fingerprint`
returns `Result<std::string>` whose successful value contains the validated
graph's canonical structural bytes. `host_configuration_fingerprint` returns
`Result<QualifiedDigest>` whose successful value covers that
topology, definition identity, node configuration references and external
bindings. Equal topology does not establish equal host configuration.

## 9.8. Embedded host

CMake target: `adelia::embedded_host`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/embedded_host.hpp>`<br>`DeliveryReport`, `EmbeddedGraphHost`, `HostFactory`, `IStreamComponent`, `StreamBindingDeclaration`, `SyntheticSample` | Host owns lifecycle/resources; serialized nonreentrant calls, binding generations and queue bounds.<br>`prepare, start, deliver, deliver_report, drain, run_pending, advance_time_to, stop, shutdown, HostFactory, IStreamComponent` | [main](../../../examples/developer_guide/../embedded_graph_host/main.cpp) |

## 9.9. Workflow and Join

CMake target: `adelia::workflow`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/workflow/ir.hpp>`<br>`ExecutionFrontierRef`, `ExecutionPlanDraft`, `ExecutionPlanPreconditions`, `ExecutionPlanRef`, `ExecutionPlanRevision`, `ExecutionPlanValidation`, `InputCardinalityConstraint`, `LogicalDependency`, `LogicalWork`, `PlanCycleConstraint`, `WorkflowCycleConstraint`, `WorkflowDefinition`, `WorkflowDefinitionDraft`, `WorkflowDefinitionRef`, `WorkflowDefinitionValidation`, `WorkflowDiagnostic`, `WorkflowIrValidator`, `WorkflowLinkRecord`, `WorkflowNodeDescriptor`, `WorkflowPortDescriptor` | Validated immutable definition/plan revisions; logical work and attempts have distinct identities.<br>`WorkflowDefinitionDraft, ExecutionPlanDraft, WorkflowIrValidator::validate_definition, WorkflowIrValidator::validate_plan, WorkflowIrValidator::validate_preconditions, *Ref, preconditions, diagnostics` | [workflow_definition_plan](../../../examples/developer_guide/workflow_definition_plan.cpp) |
| `<adelia/workflow/coordinator.hpp>`<br>`CoordinatorBounds`, `CoordinatorEligibleWork`, `CoordinatorOperationResult`, `CoordinatorPlanAdmission`, `CoordinatorPublicationBoundary`, `CoordinatorPublicationResult`, `CoordinatorReplayProjection`, `CoordinatorReplayResult`, `CoordinatorTransitionRecord`, `CoordinatorWakeupObligation`, `CoordinatorWorkAttemptRef`, `CoordinatorWorkState`, `FixedPlanCoordinatorCheckpoint`, `LocalWorkflowCoordinator` | Checks dependencies/publication; a RAM boundary is not durable. Borrowed state expires before mutation.<br>`current_plan, current_frontier_ref, eligible_work, begin_work, current_attempt, find_work_state, observe_preconditions, resolve_work, register_wakeup, deliver_wakeup, replay, checkpoint_fixed_plan, recover_fixed_plan` | [workflow_coordinator](../../../examples/developer_guide/workflow_coordinator.cpp) |
| `<adelia/workflow/checkpoint_limits.hpp>`<br>`FixedPlanCheckpointLimits` | Explicit fixed-plan codec limits; distinct from runtime snapshot format.<br>`FixedPlanCheckpointLimits` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/workflow/join.hpp>`<br>`JoinBounds`, `JoinEvaluationResult`, `JoinEvaluator`, `JoinMember`, `JoinMemberObservation`, `JoinMemberProjection`, `JoinObservationBatch`, `JoinProjection`, `JoinScopeRef` | Pure J0 projection of one pinned frontier/epoch; Released/Indeterminate is not success.<br>`JoinEvaluator::evaluate, JoinScopeRef, members, observation batch, projection, bounds` | [5.4](05-workflows.md#54-ending-the-wait-versus-succeeding) |
| `<adelia/workflow/checkpoint_codec.hpp>` | Versioned bounded fixed-plan codec with exact initial-plan binding; executes no work.<br>`encode_fixed_plan_checkpoint, decode_fixed_plan_checkpoint` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

`WorkflowIrValidator::validate_plan` checks a draft against one exact immutable
workflow definition. `validate_preconditions` checks that the proposed plan and
frontier references are internally consistent; it reads no live head and
performs no CAS. The coordinator checks the expected references during mutation.

`LocalWorkflowCoordinator::current_plan` and `current_frontier_ref` return
borrowed observations. Copy needed identities before a mutation attempt, even
one that fails. `observe_preconditions` copies both committed references in one
host-serialized call; the copy survives mutation but does not refresh itself.

## 9.10. Durable

CMake target: `adelia::durable`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/durable/protocol.hpp>`<br>`DurableBatch`, `DurableBatchMembership`, `DurableRecordEnvelope`, `DurableStreamHead`, `ExpectedStreamHead`, `InMemoryConformanceStore`, `MutationReceipt`, `PayloadInterpretation`, `PayloadProfilePolicy`, `ReadRequest`, `ReadResult` | Head/sequence CAS; unknown appends cannot be blindly retried. Digests do not replace owner validation.<br>`DurableBatch, DurableRecordEnvelope, ExpectedStreamHead, MutationReceipt, InMemoryConformanceStore, read, append` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |
| `<adelia/durable/file_store.hpp>`<br>`LocalFileDurableStore`, `LocalFileRecoveryReport`, `LocalFileStoreOptions` | Recover before read/append; one log owner and linked registry. No power-loss or multi-process guarantees.<br>`LocalFileDurableStore, LocalFileStoreOptions, LocalFileRecoveryReport` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp) |

## 9.11. Integration

CMake target: `adelia::integration`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/integration/BoundedWorkflowSession.hpp>`<br>`BoundedWorkflowSession`, `SessionConfiguration`, `SessionInput`, `SessionNode`, `SessionOperationResult` | Fixed effect-free plan, one InFlight. Only confirmed paired publication accepts candidate state.<br>`open, begin_work, continue_work, inspect_work, observe_preconditions, recovery_required, configuration/results` | [durable_workflow](../../../examples/developer_guide/durable_workflow.cpp); [contract](../../BOUNDED_WORKFLOW_SESSION.md) |
| `<adelia/integration/ProviderAttempt.hpp>`<br>`ProviderAttempt`, `ProviderAttemptAcceptance`, `ProviderAttemptCompletion`, `ProviderAttemptLimits`, `ProviderAttemptRequest` | Host-side binding/retained response; hook rejection permits delivery retry, exceptions make it uncertain without a second hook.<br>`create, accept, deliver, cancel, expire, request, state, delivery_state, retained_completion` | [coding_agent](../../../examples/developer_guide/coding_agent.cpp); [contract](../../PROVIDER_ATTEMPT.md) |

## 9.12. Agent and memory

CMake target: `adelia::agent`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/agent/AgentFacadeNode.hpp>`<br>`AgentFacadeConfig`, `AgentFacadeNode` | Routes public input and retains a result; creates neither nested runtime nor authority.<br>`AgentFacadeConfig, AgentFacadeNode::transition, AgentFacadeNode::initial_state` | [main](../../../examples/developer_guide/../static_dialogue_replay/main.cpp) |
| `<adelia/agent/memory.hpp>`<br>`FakeMemoryBackend`, `IMemoryBackend`, `MemoryRecallRequest`, `MemoryRecallResult`, `MemoryRecord`, `MemoryWriteRequest`, `MemoryWriteResult` | Host-side write/recall; fake stores RAM and searches byte substrings, separating empty results from unavailability.<br>`IMemoryBackend, FakeMemoryBackend, MemoryWriteRequest/Result, MemoryRecallRequest/Result, MemoryRecord` | [memory_recall](../../../examples/developer_guide/memory_recall.cpp) |
| `<adelia/agent/types.hpp>`<br>`AgentDefinition`, `AgentProjection` | Agent membership/view descriptions, not cognition or a memory backend implementation.<br>`AgentDefinition, AgentProjection` | [main](../../../examples/developer_guide/../static_dialogue_replay/main.cpp) |

## 9.13. Authority

CMake target: `adelia::authority`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/authority/time.hpp>`<br>`AuthorityTime` | Strong authority-time type; its profile defines comparability, separate from runtime clocks.<br>`AuthorityTime arithmetic/comparison` | [8.4](08-agents-and-authority.md#84-check-authority-before-an-external-operation) |
| `<adelia/authority/types.hpp>`<br>`AuthorityClockProfileRef`, `AuthorityDecision`, `AuthorityDefinition`, `AuthorityEvaluationContext`, `AuthorityEvidenceRecord`, `AuthorityEvidenceSourceProfileRef`, `AuthorityLease`, `AuthorityLeaseGrant`, `AuthorityPermissionRequest`, `ReachabilityProviderProfileRef` | Definition, lease, request, context, decision and evidence are distinct records; admission dispatches no action.<br>`AuthorityDefinition, AuthorityLeaseGrant/Lease, AuthorityPermissionRequest, AuthorityEvaluationContext, AuthorityDecision, rejection/profile types` | [8.4](08-agents-and-authority.md#84-check-authority-before-an-external-operation) |
| `<adelia/authority/AuthorityLedger.hpp>`<br>`AuthorityLedger` | Local immovable lease/evidence owner; requires expected epochs and monotonic time.<br>`register_authority, grant_lease, evaluate, revoke_lease, current_epoch, current_lease, evidence` | [8.4](08-agents-and-authority.md#84-check-authority-before-an-external-operation) |
| `<adelia/authority/PartitionSimulator.hpp>`<br>`FaultDomainDefinition`, `PartitionEvidenceRecord`, `PartitionSimulator` | Test reachability topology, not a network, consensus mechanism or authority source.<br>`register_domain, connect, disconnect, can_reach, observe_reachability, evidence` | [8.4](08-agents-and-authority.md#84-check-authority-before-an-external-operation) |

## 9.14. Observability

CMake target: `adelia::observability`.

| Header and family | Purpose, operations and constraints | Checked route |
| --- | --- | --- |
| `<adelia/observability.hpp>`<br>`ExportLimits`, `ReviewerBundle` | Bounded read-only projections; explicit redaction, no runtime mutation and no checkpoint semantics.<br>`export_graph_dot, export_graph_json, export_run_report_json, export_trace_json, make_reviewer_bundle, ExportLimits` | [observability](../../../examples/developer_guide/observability.cpp); [contract](../../OBSERVABILITY.md) |

## 9.15. Interpret the result at its own layer

| Situation | Meaning |
| --- | --- |
| `Result<T>` success | This operation returned a value; not necessarily overall task success |
| `Result<T>` failure | This operation reported failure; inspect code/message/retryable. Not necessarily a runtime operational failure or proof of no side effects |
| RunReport | processed = committed + rejected; stop_reason is separate; an operational failure can leave current_step_uncertain |
| Host run_pending(max_steps) | Process admitted ready work without fresh ingress; StepLimit keeps the queue |
| Host advance_time_to(t) | Advance the bound ManualClock; not available for SystemClock/custom IClock |
| Legacy deliver at StepLimit | budget_exceeded and host stop; use a rich report for explicit continuation |
| StepResult.progressed | Input processed; inspect committed and rejection |
| Coordinator Stale | CAS observation is outdated; reevaluate the exact attempt |
| Coordinator PublicationUnknown | Publication may have happened; further mutation freezes |
| Durable Conflict | Identity/head/record check refuses the proposed update |
| Durable failed/exceptional acknowledgement | Append outcome may be unknown; recover and verify, do not blindly repeat |
| Join Released | Wait ended in this profile; outcome is separate |
| Recall no_matches | Successful observation of no match, not unavailable storage |

value()/take_value() are for success, error() for failure; invalid access
throws std::logic_error. take_value() returns an rvalue reference into the
Result, which must not survive its owner. Not all allocation or user-code
exceptions become Failure. Result retains a valid active alternative after
an assignment throws. When assignment keeps the same alternative, its payload
may change according to that type's own contract.

## 9.16. Common errors

- Hardwiring recipient addresses in a node: prefer port publication where appropriate.
- Calling unrecorded HTTP or memory from transition and repeating the call during re-execution: perform provider I/O in the host and record results.
- Sharing one ManualClock between continuing runtimes: use independent clocks; copy creates an unbound value and assignment is disabled.
- Treating run_until_idle count as workflow success: inspect actual reports and dispositions.
- Dereferencing find_work_state without a check or keeping a borrowed view across mutation: copy exact attempt/ref, then reacquire observations.
- Refreshing CAS to force a stale result through: validate run/plan/attempt binding.
- Linking independent D1 copies into DLLs that write one log: use one linked registry image and log owner.
- Treating an in-memory snapshot or semantic journal as a durable wire format: use a versioned codec and recovery validation.

## 9.17. Further reading

The [typed graph API](../typed-graph-api.md) defines the helpers' contracts.
The [executable examples](../../../examples/developer_guide/README.md) contain
the complete programs and tests.

The maintainer's source repository also holds invariant, exception, adaptive
execution, durable execution and API documentation policy contracts. Those
internal references may not be included in the public SDK. A class name,
research plan or roadmap entry alone does not establish implementation.
