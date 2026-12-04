# Bounded starter components

```text
lifecycle: active
scope: contract
owner: SDK, workflow and host-boundary maintainers
last_reviewed: 2026-11-29
review_when: starter API, A8 join semantics, provider boundaries or effect admission change
related: STANDARD_NODE_LIBRARY_REFERENCE.md, STANDARD_NODE_LIBRARY_EVALUATION.md, CAPABILITY_PROVIDER_CONTRACT.md, FAN_IN_AND_COMPLETION_COORDINATION.md, RESULT_AND_EXCEPTION_POLICY.md
```

The starter layer provides small deterministic helpers for common application
shapes. It reduces setup code while keeping runtime, workflow, provider,
storage and effect ownership with their existing owners.

The current slice is pure and bounded:

| Helper | Owns | Does not own |
| --- | --- | --- |
| `RuleRouter` | A closed key-to-route lookup and an explicit unknown result; the overload with `max_rules` bounds the rule set | dispatch, scheduling, authority or a model route |
| `PredicateRouter<Input, Predicate>` | A typed pure boolean predicate over one borrowed input; the caller binds the branch to existing graph ports/adapters | graph dispatch, state, approval, authority or effects |
| `OrderedReducer` | Declared membership, order and one bounded reduction call | A8 Join J0, epochs, worker completion or durable history |
| `HoldGate` | Matching an application decision to one request generation | human identity, approval authority or effect execution |
| `RetryPolicy` | A finite local backoff calculation from a recorded outcome | provider calls, automatic redispatch or unknown-effect reconciliation |
| retrieval envelope | Request/response identity, frontier, rank and byte/count bounds; `empty` and `unavailable` responses contain no items | storage, indexing, embeddings or truth certification |
| effect batch validator | Request identity, generation and duplicate checks before host admission; `shape_valid` is only structural validation | transport, capability authorization or physical effects |

Every helper returns structured dispositions for expected incomplete, stale,
unknown, duplicate and exhausted cases. Invalid configuration and resource
exhaustion encountered while validating or evaluating return `Result` failures.
The byte bound applies to the identity and payload strings accepted by the
envelope helpers; `max_rules`, `max_items`, `max_results` and `max_requests`
bound their respective container sizes. Allocations needed to materialize the
caller-owned arguments occur before a function can establish its `Result`
boundary. Callable exceptions remain operation failures; no helper creates a
scheduler, worker, registry or hidden network client.

`PredicateRouter` owns a copy of its const-invocable callable, including
copy-only callables and function/member pointers. Null function/member pointers
are rejected by `create()` with `invalid_argument` before evaluation.

The pure value helpers use `ResourceBounds.max_payload_bytes` as a per-string
limit. Adapter-specific input/output/state overrides do not apply: these helpers
have no typed payload channel or retained adapter state. Detected allocation
failures return `internal_error` with an empty diagnostic, so handling exhausted
memory does not require another message allocation. Argument construction and
copies by the caller retain the standard-library exception behavior. Instances
are unchanged by failed evaluations; a callback's external effects cannot be
rolled back. Callers must serialize access to shared mutable callable captures.

`OrderedReducer` is deliberately not a join implementation. It receives one
already bounded batch and orders it against its declared member list. A8 owns
membership epochs, release and completion. `RetryPolicy` computes a policy
only; an application must obtain a fresh host decision before any continuation,
and an unknown physical outcome never authorizes blind retry.

The retrieval and effect helpers are envelopes and validators. A successful
validation proves shape and binding conformance only. It does not prove that a
provider ran, that a retrieval result is true, or that an external effect was
performed. Retrieval dispositions are checked before frontier normalization:
`complete` may carry items, `empty` and `unavailable` must not, and a response
below the requested frontier is reported as `stale`. Unknown disposition values
are rejected. Equal ranks are retained in caller order; callers that require a
total order must provide a tie-breaker in the item identity.

`HoldGate` is intentionally stateless. Re-evaluating the same request and
approval is allowed to return the same pure result. A host that needs one-use
approval must bind immutable request content and consume the approval in its
existing node or workflow state owner. `EffectBatchResult::accepted` means the
validated prefix length within this one batch; `shape_valid` does not authorize
the capability and duplicate detection does not persist across calls.

## Use the bounded helpers

The executable [starter_components.cpp](../examples/developer_guide/starter_components.cpp)
checks the pure helpers and a small typed graph consumer without a provider or network. Build target
`adelia_starter_components` and run CTest `adelia.guide.starter_components` in a
repository checkout. The extracted SDK's public conformance profile names the
same test `adelia.sdk.example.starter_components`. With either tree configured
in `.build/guide`, run
`ctest --test-dir .build/guide --no-tests=error -R "^adelia[.](guide|sdk[.]example)[.]starter_components$"`.
It prints:

```text
route=verify reduced=A:B approval=released retry=2 retrieval=complete effect=shape-valid graph=accepted
```

| Application code before the helpers | Helper used by the example |
| --- | --- |
| Repeated key comparisons and ad hoc fallthrough | Fixed router rules with an explicit unknown disposition |
| Repeated typed branch predicates | `PredicateRouter<Input, Predicate>`; bind its boolean result to existing graph ports |
| Member lookup, duplicate tracking and manual canonical ordering | One bounded reducer batch in declared member order |
| Comparing request/generation before releasing a value | Hold gate with pending, denied, stale and released outcomes |
| Handwritten delay multiplication and retry exhaustion | Saturating backoff; Unknown stops instead of authorizing retry |
| Repeated response binding/rank/count validation | Retrieval envelope validation without storing or querying data |
| Repeated request-ID, duplicate and generation checks | Effect batch validation before separate host authorization |

The implementation uses linear or map-bounded scans over the configured
limits. It stores no unbounded history and performs no graph traversal. The
current acceptance fixture is `tests/unit/starter_nodes_tests.cpp`; it covers
positive results, missing/duplicate/out-of-order membership, stale generations,
unknown routes, bounded retry, stale retrieval and duplicate effect requests.
The package is an additive beta candidate and remains subject to independent
review before release or SDK publication.
