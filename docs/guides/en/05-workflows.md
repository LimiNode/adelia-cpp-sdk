# 5. Workflows and the local coordinator

```text
lifecycle: active
scope: operations
owner: SDK and example maintainers
last_reviewed: 2026-12-03
review_when: public APIs, examples, build instructions or supported profiles change
related: README.md, ../typed-graph-api.md
```

[Previous](04-time-and-sensors.md) · [Contents](README.md) · [Русский](../ru/05-workflows.md) · [Next](06-host-and-providers.md)


## 5.1. Load, check and aggregate a result

An application must load a document, independently check request parameters,
then aggregate after both works finish. The runtime graph routes messages
between components. The application also needs to know which work in this run
is eligible, which attempt began and whether its result can be accepted. The
local coordinator owns those checks.

```mermaid
flowchart TB
  L[load] --> A[aggregate]
  C[check] --> A
```

| Layer | Responsibility |
| --- | --- |
| Runtime graph | Components, ports and message routes |
| `WorkflowDefinition` | Permitted work types, links and procedure requirements |
| `ExecutionPlanRevision` | Concrete work and dependencies in one run |
| Coordinator state | Eligibility, current attempts and accepted resolutions |

Many runs can share one definition. The plan and `LogicalWorkId` identify work
in one run; `CoordinatorWorkAttemptRef` identifies an exact attempt.
`ExecutionFrontierRef` changes after admitted operations even without a new
plan revision. None of these is an external physical-effect ID.

## 5.2. Validating a definition and plan

These two functions are exact excerpts from [workflow_support.hpp](../../../examples/developer_guide/workflow_support.hpp).
They live in `namespace guide` after including `graph_support.hpp` and
`<adelia/workflow.hpp>`. `require` checks example conditions; the validator
returns a separate value only after successful validation.

```cpp
inline adelia::workflow::WorkflowDefinition workflow_definition() {
    using namespace adelia;
    using namespace adelia::workflow;
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{"guide-analysis"}, 1};
    draft.schemas = {{SchemaId{"guide.text"}, 1}};
    draft.nodes = {{WorkflowNodeId{"load"}, "load", SchemaId{"guide.text"}, 1},
                    {WorkflowNodeId{"check"}, "check", SchemaId{"guide.text"}, 1},
                    {WorkflowNodeId{"aggregate"}, "aggregate", SchemaId{"guide.text"}, 1}};
    draft.ports = {
        {WorkflowPortId{"load.out"}, WorkflowNodeId{"load"}, PortDirection::output, SchemaId{"guide.text"}, 1, false},
        {WorkflowPortId{"check.out"}, WorkflowNodeId{"check"}, PortDirection::output, SchemaId{"guide.text"}, 1, false},
        {WorkflowPortId{"aggregate.in"}, WorkflowNodeId{"aggregate"}, PortDirection::input, SchemaId{"guide.text"}, 1, true}};
    draft.links = {{WorkflowLinkId{"load-aggregate"}, WorkflowPortId{"load.out"}, WorkflowPortId{"aggregate.in"}},
                    {WorkflowLinkId{"check-aggregate"}, WorkflowPortId{"check.out"}, WorkflowPortId{"aggregate.in"}}};
    draft.entry_nodes = {WorkflowNodeId{"load"}, WorkflowNodeId{"check"}};
    draft.terminal_nodes = {WorkflowNodeId{"aggregate"}};
    draft.required_nodes = {WorkflowNodeId{"load"}, WorkflowNodeId{"check"}, WorkflowNodeId{"aggregate"}};
    draft.input_cardinality = {{WorkflowPortId{"aggregate.in"}, 2, 2}};
    auto validated = WorkflowIrValidator{}.validate_definition(std::move(draft));
    require(static_cast<bool>(validated), "invalid example workflow definition");
    return *validated.value;
}
```

```cpp
inline adelia::workflow::ExecutionPlanRevision workflow_plan(
    const adelia::workflow::WorkflowDefinition& definition, const std::string& run) {
    using namespace adelia::workflow;
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{run}, ExecutionPlanId{"guide-plan"}, 0};
    draft.definition_ref = definition.ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work = {{LogicalWorkId{"load-" + run}, WorkflowNodeId{"load"}, true},
                  {LogicalWorkId{"check-" + run}, WorkflowNodeId{"check"}, true},
                  {LogicalWorkId{"aggregate-" + run}, WorkflowNodeId{"aggregate"}, true}};
    draft.dependencies = {{LogicalDependencyId{"load-aggregate"}, LogicalWorkId{"load-" + run}, LogicalWorkId{"aggregate-" + run}},
                           {LogicalDependencyId{"check-aggregate"}, LogicalWorkId{"check-" + run}, LogicalWorkId{"aggregate-" + run}}};
    draft.entry_work = {LogicalWorkId{"load-" + run}, LogicalWorkId{"check-" + run}};
    draft.terminal_work = {LogicalWorkId{"aggregate-" + run}};
    auto validated = WorkflowIrValidator{}.validate_plan(std::move(draft), definition);
    require(static_cast<bool>(validated), "invalid example workflow plan");
    return *validated.value;
}
```

Complete two-run program, with the same example headers beside it:

```cpp
#include "workflow_support.hpp"

#include <iostream>

int main() try {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    const auto first = guide::workflow_plan(definition, "document-A");
    const auto second = guide::workflow_plan(definition, "document-B");
    guide::require(first.definition_ref() == second.definition_ref(), "definitions differ");
    guide::require(first.ref().run_id != second.ref().run_id, "runs alias");
    guide::require(first.ref() != second.ref(), "plan references alias");
    guide::require(first.work().front().id != second.work().front().id, "work identities alias");
    ExecutionPlanDraft invalid;
    invalid.ref = {WorkflowRunId{"invalid"}, ExecutionPlanId{"plan"}, 0};
    invalid.definition_ref = definition.ref();
    invalid.basis_frontier_ref = {invalid.ref.run_id, invalid.ref, 0};
    invalid.work = {{LogicalWorkId{"unknown"}, WorkflowNodeId{"not-in-definition"}, true}};
    guide::require(!WorkflowIrValidator{}.validate_plan(invalid, definition), "invalid plan accepted");
    std::cout << "one definition; two runs; distinct plan/work identities; invalid plan rejected\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

`input_cardinality` requires two incoming links for the single declared input
port `aggregate.in`; plan dependencies reference concrete work.
`workflow_definition_plan.cpp` creates `document-A`
and `document-B` plans, checks the shared definition, distinct run/plan/work
identities and rejection of an unknown node. Its output is:

```text
one definition; two runs; distinct plan/work identities; invalid plan rejected
```

## 5.3. From eligible work to an exact attempt

Complete [workflow_coordinator.cpp](../../../examples/developer_guide/workflow_coordinator.cpp),
with `workflow_support.hpp` and `graph_support.hpp` beside it:

```cpp
#include "workflow_support.hpp"

#include <iostream>

int main() try {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    guide::RamPublication publication;
    LocalWorkflowCoordinator coordinator(guide::workflow_plan(definition, "A"), publication);
    const LogicalWorkId load{"load-A"}, check{"check-A"}, aggregate{"aggregate-A"};
    const auto observed = coordinator.observe_preconditions();
    const auto blocked = coordinator.begin_work(observed, aggregate, CoordinatorWorkAttemptId{"too-early"});
    guide::require(blocked.disposition == CoordinatorOperationDisposition::Rejected && publication.records.empty(),
                   "blocked work changed history");
    const auto ready = coordinator.eligible_work(2);
    guide::require(ready.work_ids.size() == 2U && !ready.has_more, "independent work is not ready");
    const auto load_attempt = guide::begin(coordinator, load, "load-1");
    const auto check_attempt = guide::begin(coordinator, check, "check-1");
    const auto records_before = publication.records.size();
    const auto stale = coordinator.resolve_work(observed, load_attempt, LocalWorkResolution::CommittedCompleted);
    guide::require(stale.disposition == CoordinatorOperationDisposition::Stale &&
        publication.records.size() == records_before, "stale CAS mutated state");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), load_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    guide::require(coordinator.find_work_state(aggregate) != nullptr &&
        coordinator.find_work_state(aggregate)->disposition == LocalWorkDisposition::PendingBlocked,
        "aggregation was released before all prerequisites");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), check_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    const auto duplicate_before = publication.records.size();
    const auto duplicate = coordinator.resolve_work(coordinator.observe_preconditions(), check_attempt,
                                                      LocalWorkResolution::CommittedCompleted);
    guide::require(duplicate.disposition == CoordinatorOperationDisposition::Rejected &&
        publication.records.size() == duplicate_before, "duplicate completion mutated history");
    const auto aggregate_attempt = guide::begin(coordinator, aggregate, "aggregate-1");
    guide::committed(coordinator.resolve_work(coordinator.observe_preconditions(), aggregate_attempt,
                                              LocalWorkResolution::CommittedCompleted));
    guide::require(coordinator.eligible_work(1).work_ids.empty(), "unexpected ready work");
    guide::require(!coordinator.current_attempt(LogicalWorkId{"absent"}), "absent attempt exists");
    std::cout << "two independent works -> aggregate; blocked/stale/duplicate rejected\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

The example's `guide::begin` makes the order explicit: committed Begin first,
then an owned copy of the exact attempt:

```cpp
inline adelia::workflow::CoordinatorWorkAttemptRef begin(
    adelia::workflow::LocalWorkflowCoordinator& coordinator,
    const adelia::workflow::LogicalWorkId& work, const char* attempt_id) {
    committed(coordinator.begin_work(coordinator.observe_preconditions(), work,
        adelia::workflow::CoordinatorWorkAttemptId{attempt_id}));
    const auto attempt = coordinator.current_attempt(work);
    require(attempt.has_value(), "committed begin has no current attempt");
    return *attempt;
}
```

`guide::committed` requires disposition `Committed`. `RamPublication::publish`
appends a record to a vector and returns `Committed`: RAM publication, not
durability. The application performs work between begin and resolve. This
program checks lifecycle without downloading a real document. The coordinator
does not launch functions, threads or HTTP requests.

| Operation | Observation |
| --- | --- |
| Begin aggregate before prerequisites | `Rejected`, no history change |
| Initial `eligible_work(2)` | `load-A` and `check-A`, in coordinator-defined order |
| Resolve using the pre-Begin observation | `Stale`, no new record |
| Resolve load | aggregate remains `PendingBlocked` |
| Resolve check | aggregate can begin |
| Repeat check completion | `Rejected`, no new record |

Expected output: `two independent works -> aggregate; blocked/stale/duplicate rejected`.

`observe_preconditions` copies plan/frontier. `current_attempt` returns an owned
optional. `find_work_state` is a nullable borrowed pointer: discard it before
any mutation attempt, including rejected operations. After `Stale`, do not just
refresh CAS to force an old result through; validate run/plan/attempt binding
and applicability first.

Non-success terminal states do not satisfy success dependencies. Wakeup API
represents an obligation and observation, not a running timer. Unknown publication
freezes further mutation pending valid recovery. The fixed-membership Join J0
profile is implemented and illustrated below. Dynamic plans, general dynamic
joins and general workflow Resume are not implemented here.

## 5.4. Ending the wait versus succeeding

This complete checking program uses the same two required members. It supplies
**alternative fixed snapshots** to the pure `JoinEvaluator`, not live frontier
updates. An application's trusted adapter must construct each batch from one
consistent frontier; arbitrary providers must not supply completion statuses.

```cpp
#include "workflow_support.hpp"

int main() {
    using namespace adelia::workflow;
    const auto definition = guide::workflow_definition();
    const auto plan = guide::workflow_plan(definition, "join-example");
    const ExecutionFrontierRef frontier{plan.ref().run_id, plan.ref(), 1};
    const LogicalWorkId load{"load-join-example"}, check{"check-join-example"};
    JoinEvaluator join({JoinScopeId{"load-check"}, plan.ref(), frontier, 1},
                       {{load, true}, {check, true}});
    const auto waiting = join.evaluate({frontier, 1, {{load, JoinMemberDisposition::Completed}}});
    guide::require(waiting && waiting.value->release == JoinReleaseDisposition::Waiting, "missing member released");
    const auto complete = join.evaluate({frontier, 1,
        {{load, JoinMemberDisposition::Completed}, {check, JoinMemberDisposition::Completed}}});
    guide::require(complete && complete.value->release == JoinReleaseDisposition::Released &&
        complete.value->outcome == JoinOutcomeDisposition::Complete, "successful join failed");
    for (const auto failed : {JoinMemberDisposition::Failed, JoinMemberDisposition::Cancelled, JoinMemberDisposition::Unknown}) {
        const auto result = join.evaluate({frontier, 1, {{load, JoinMemberDisposition::Completed}, {check, failed}}});
        guide::require(result && result.value->release == JoinReleaseDisposition::Released &&
            result.value->outcome == JoinOutcomeDisposition::Indeterminate, "release mistaken for success");
    }
    guide::require(!join.evaluate({frontier, 2, {}}), "wrong epoch accepted");
}
```

| Required observations | Release | Outcome |
| --- | --- | --- |
| load Completed, check missing | Waiting | Indeterminate |
| both Completed | Released | Complete |
| Completed and Failed/Cancelled/Unknown | Released | Indeterminate |

The program exits 0 without output. Wrong epoch/frontier or batch membership
is invalid input. J0 neither runs aggregate nor authorizes external actions;
`Released` does not mean goal success.
