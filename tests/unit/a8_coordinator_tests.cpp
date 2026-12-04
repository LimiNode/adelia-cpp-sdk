#include "test.hpp"

#include <adelia/workflow.hpp>
#include <adelia/workflow/coordinator.hpp>

#include <algorithm>
#include <cstdlib>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#include <crtdbg.h>
#endif

using namespace adelia;
using namespace adelia::workflow;

namespace {

// Fail identity-payload copies, allowing MSVC Debug's small iterator proxies
// inside noexcept string moves. Armed only after synchronous publication.
constexpr std::size_t payload_allocation_bytes = 128;
thread_local bool fail_next_payload_allocation = false;
thread_local bool allocation_failure_injected = false;

}  // namespace

void* operator new(std::size_t size) {
    if (fail_next_payload_allocation && size >= payload_allocation_bytes) {
        fail_next_payload_allocation = false;
        allocation_failure_injected = true;
        throw std::bad_alloc{};
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size) { return ::operator new(size); }
// Keep the replacement deallocators opaque to GCC's inline mismatch heuristic.
#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept {
    std::free(memory);
}
#undef ADELIA_TEST_NOINLINE

namespace {

struct Publication : CoordinatorPublicationBoundary {
    std::vector<CoordinatorTransitionRecord> records;
    std::size_t publish_calls{0};
    CoordinatorPublicationDisposition next{CoordinatorPublicationDisposition::Committed};
    bool throw_after_commit{false};
    LocalWorkflowCoordinator* reentrant_coordinator{nullptr};
    std::optional<CoordinatorOperationResult> reentrant_result;

    CoordinatorPublicationResult publish(
        const CoordinatorTransitionRecord& record) override {
        ++publish_calls;
        if (reentrant_coordinator && !reentrant_result) {
            reentrant_result = reentrant_coordinator->begin_work(
                {reentrant_coordinator->current_plan().ref(),
                 reentrant_coordinator->current_frontier_ref()},
                LogicalWorkId{"source-work"},
                CoordinatorWorkAttemptId{"reentrant-attempt"});
        }
        const auto disposition = next;
        next = CoordinatorPublicationDisposition::Committed;
        if (disposition == CoordinatorPublicationDisposition::Committed)
            records.push_back(record);
        if (throw_after_commit) {
            throw_after_commit = false;
            throw std::runtime_error("publication callback threw after external commit");
        }
        return {disposition, "test-publication"};
    }
};

ExecutionPlanRevision plan(const std::string& run_identity = "run") {
    WorkflowDefinitionDraft definition;
    definition.ref = {WorkflowDefinitionId{"coord-workflow"}, 1};
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{WorkflowNodeId{"source"}, "source", SchemaId{"text"}, 1},
                        {WorkflowNodeId{"sink"}, "sink", SchemaId{"text"}, 1}};
    definition.ports = {
        {WorkflowPortId{"source-out"}, WorkflowNodeId{"source"},
         PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"sink-in"}, WorkflowNodeId{"sink"},
         PortDirection::input, SchemaId{"text"}, 1, true}};
    definition.links = {{WorkflowLinkId{"source-sink"}, WorkflowPortId{"source-out"},
                         WorkflowPortId{"sink-in"}}};
    definition.entry_nodes = {WorkflowNodeId{"source"}};
    definition.terminal_nodes = {WorkflowNodeId{"sink"}};
    definition.required_nodes = {WorkflowNodeId{"source"}, WorkflowNodeId{"sink"}};
    definition.input_cardinality = {{WorkflowPortId{"sink-in"}, 1, 1}};
    const auto validated_definition = WorkflowIrValidator{}.validate_definition(definition);
    REQUIRE(validated_definition);

    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{run_identity}, ExecutionPlanId{"plan"}, 0};
    draft.definition_ref = validated_definition.value->ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work = {{LogicalWorkId{"source-work"}, WorkflowNodeId{"source"}, true},
                  {LogicalWorkId{"sink-work"}, WorkflowNodeId{"sink"}, true}};
    draft.dependencies = {{LogicalDependencyId{"source-sink"},
                           LogicalWorkId{"source-work"}, LogicalWorkId{"sink-work"}}};
    draft.entry_work = {LogicalWorkId{"source-work"}};
    draft.terminal_work = {LogicalWorkId{"sink-work"}};
    const auto validated_plan = WorkflowIrValidator{}.validate_plan(
        std::move(draft), *validated_definition.value);
    REQUIRE(validated_plan);
    return *validated_plan.value;
}

ExecutionPlanPreconditions expected(const LocalWorkflowCoordinator& coordinator) {
    return coordinator.observe_preconditions();
}

ExecutionPlanRevision independent_plan() {
    WorkflowDefinitionDraft definition;
    definition.ref = {WorkflowDefinitionId{"independent-workflow"}, 1};
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{WorkflowNodeId{"task"}, "task", SchemaId{"text"}, 1}};
    definition.entry_nodes = {WorkflowNodeId{"task"}};
    definition.terminal_nodes = {WorkflowNodeId{"task"}};
    definition.required_nodes = {WorkflowNodeId{"task"}};
    const auto validated_definition = WorkflowIrValidator{}.validate_definition(definition);
    REQUIRE(validated_definition);
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{"independent-run"}, ExecutionPlanId{"plan"}, 0};
    draft.definition_ref = validated_definition.value->ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work = {{LogicalWorkId{"z-work"}, WorkflowNodeId{"task"}, true},
                  {LogicalWorkId{"a-work"}, WorkflowNodeId{"task"}, true},
                  {LogicalWorkId{"m-work"}, WorkflowNodeId{"task"}, true}};
    draft.entry_work = {LogicalWorkId{"z-work"}, LogicalWorkId{"a-work"}, LogicalWorkId{"m-work"}};
    draft.terminal_work = draft.entry_work;
    const auto validated = WorkflowIrValidator{}.validate_plan(
        std::move(draft), *validated_definition.value);
    REQUIRE(validated);
    return *validated.value;
}

ExecutionPlanRevision successor_plan(const LocalWorkflowCoordinator& coordinator,
                                     bool variant = false,
                                     bool fresh_completed_ids = false,
                                     bool alternate_definition = false) {
    WorkflowDefinitionDraft definition;
    definition.ref = alternate_definition
                         ? WorkflowDefinitionRef{WorkflowDefinitionId{"other-workflow"}, 1}
                         : coordinator.current_plan().definition_ref();
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{WorkflowNodeId{"source"}, "source", SchemaId{"text"}, 1},
                        {WorkflowNodeId{"sink"}, "sink", SchemaId{"text"}, 1}};
    definition.ports = {
        {WorkflowPortId{"source-out"}, WorkflowNodeId{"source"},
         PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"sink-in"}, WorkflowNodeId{"sink"},
         PortDirection::input, SchemaId{"text"}, 1, true}};
    definition.links = {{WorkflowLinkId{"source-sink"}, WorkflowPortId{"source-out"},
                         WorkflowPortId{"sink-in"}}};
    definition.entry_nodes = {WorkflowNodeId{"source"}};
    definition.terminal_nodes = {WorkflowNodeId{"sink"}};
    definition.required_nodes = {WorkflowNodeId{"source"}, WorkflowNodeId{"sink"}};
    definition.input_cardinality = {{WorkflowPortId{"sink-in"}, 1, 1}};
    const auto validated_definition = WorkflowIrValidator{}.validate_definition(definition);
    REQUIRE(validated_definition);

    ExecutionPlanDraft draft;
    draft.ref = {coordinator.current_plan().ref().run_id,
                 coordinator.current_plan().ref().plan_id,
                 coordinator.current_plan().ref().revision + 1U};
    draft.definition_ref = validated_definition.value->ref();
    draft.predecessor_plan_ref = coordinator.current_plan().ref();
    draft.basis_frontier_ref = coordinator.current_frontier_ref();
    const auto source_id = LogicalWorkId{
        fresh_completed_ids ? "source-work-next" : "source-work"};
    const auto sink_id = LogicalWorkId{
        fresh_completed_ids
            ? "sink-work-next"
            : (variant ? "sink-work-variant" : "sink-work")};
    draft.work = {{source_id, WorkflowNodeId{"source"}, true},
                  {sink_id, WorkflowNodeId{"sink"}, true}};
    draft.dependencies = {{LogicalDependencyId{"source-sink"}, source_id, sink_id}};
    draft.entry_work = {source_id};
    draft.terminal_work = {sink_id};
    const auto validated_plan = WorkflowIrValidator{}.validate_plan(
        std::move(draft), *validated_definition.value);
    REQUIRE(validated_plan);
    return *validated_plan.value;
}

QualifiedDigest plan_digest(const ExecutionPlanRevision& value) {
    const auto digest = digest_canonical_bytes(
        {"adelia-execution-plan", 1, "sha-256", 1}, value.canonical_bytes());
    REQUIRE(digest);
    return digest.value();
}

std::string canonical_record_plan(const CoordinatorTransitionRecord& record) {
    ExecutionPlanDraft draft;
    draft.ref = record.successor_plan_ref;
    draft.definition_ref = record.successor_definition_ref;
    draft.predecessor_plan_ref = record.successor_predecessor_plan_ref;
    draft.basis_frontier_ref = record.successor_plan_basis_frontier_ref;
    draft.work = record.successor_work;
    draft.dependencies = record.successor_dependencies;
    draft.entry_work = record.successor_entry_work;
    draft.terminal_work = record.successor_terminal_work;
    draft.cycle_constraints = record.successor_cycle_constraints;
    return canonical_execution_plan_bytes(draft);
}

QualifiedDigest digest_bytes(const std::string& bytes) {
    const auto digest = digest_canonical_bytes(
        {"adelia-execution-plan", 1, "sha-256", 1}, bytes);
    REQUIRE(digest);
    return digest.value();
}

const CoordinatorWorkState& work_state(const LocalWorkflowCoordinator& coordinator,
                                        const LogicalWorkId& id) {
    const auto* found = coordinator.find_work_state(id);
    REQUIRE(found != nullptr);
    return *found;
}

struct BudgetSnapshot {
    ExecutionPlanRef plan_ref;
    ExecutionFrontierRef frontier;
    std::string canonical_plan;
    std::vector<CoordinatorWorkState> states;
    std::vector<CoordinatorWakeupObligation> wakeups;
    std::size_t records;
    std::size_t publish_calls;
    std::size_t retained;
    std::size_t cumulative;
};

BudgetSnapshot budget_snapshot(const LocalWorkflowCoordinator& coordinator,
                               const Publication& publication) {
    return {coordinator.current_plan().ref(), coordinator.current_frontier_ref(),
            coordinator.current_plan().canonical_bytes(), coordinator.states(),
            coordinator.wakeup_obligations(), coordinator.committed_records().size(),
            publication.publish_calls, coordinator.retained_projection_bytes(),
            coordinator.cumulative_projection_bytes()};
}

void require_budget_refusal(const CoordinatorOperationResult& result,
                            const LocalWorkflowCoordinator& coordinator,
                            const Publication& publication,
                            const BudgetSnapshot& before,
                            std::size_t payload_bytes = 0) {
    if (result.disposition != CoordinatorOperationDisposition::Rejected) {
        std::cerr << "byte admission: disposition=" << to_string(result.disposition)
                  << ", retained=" << coordinator.retained_projection_bytes()
                  << ", cumulative=" << coordinator.cumulative_projection_bytes()
                  << ", publisher calls=" << publication.publish_calls
                  << ", payload bytes=" << payload_bytes << '\n';
    }
    REQUIRE(result.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(result.diagnostic == "coordinator projection resource budget exhausted");
    REQUIRE(result.observed_plan_ref == before.plan_ref);
    REQUIRE(result.observed_frontier_ref == before.frontier);
    REQUIRE(!result.successor_frontier_ref);
    REQUIRE(coordinator.current_plan().ref() == before.plan_ref);
    REQUIRE(coordinator.current_plan().canonical_bytes() == before.canonical_plan);
    REQUIRE(coordinator.current_frontier_ref() == before.frontier);
    REQUIRE(coordinator.committed_records().size() == before.records);
    REQUIRE(publication.records.size() == before.records);
    REQUIRE(publication.publish_calls == before.publish_calls);
    REQUIRE(coordinator.retained_projection_bytes() == before.retained);
    REQUIRE(coordinator.cumulative_projection_bytes() == before.cumulative);
    REQUIRE(!coordinator.publication_uncertain());
    REQUIRE(!coordinator.uncertain_record());
    REQUIRE(coordinator.states().size() == before.states.size());
    for (std::size_t i = 0; i < before.states.size(); ++i) {
        const auto& actual = coordinator.states()[i];
        const auto& prior = before.states[i];
        REQUIRE(actual.work_id == prior.work_id);
        REQUIRE(actual.disposition == prior.disposition);
        REQUIRE(actual.current_attempt == prior.current_attempt);
        REQUIRE(actual.blocking_dependencies == prior.blocking_dependencies);
    }
    REQUIRE(coordinator.wakeup_obligations().size() == before.wakeups.size());
    for (std::size_t i = 0; i < before.wakeups.size(); ++i) {
        const auto& actual = coordinator.wakeup_obligations()[i];
        const auto& prior = before.wakeups[i];
        REQUIRE(actual.id == prior.id);
        REQUIRE(actual.work_id == prior.work_id);
        REQUIRE(actual.generation == prior.generation);
    }
}

CoordinatorPlanAdmission admission_for(const LocalWorkflowCoordinator& coordinator,
                                        const ExecutionPlanRevision& successor) {
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "byte-budget-decision";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "byte-budget-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    return admission;
}

CoordinatorBounds byte_bounds(bool cumulative) {
    CoordinatorBounds bounds;
    if (cumulative)
        bounds.max_cumulative_projection_bytes = 256U * 1024U;
    else
        bounds.max_retained_projection_bytes = 64U * 1024U;
    return bounds;
}

void reject_oversized_delivery(bool cumulative) {
    Publication publication;
    auto bounds = byte_bounds(cumulative);
    // One registration and one successful delivery exhaust this history cap.
    bounds.max_identity_history = 2;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    const WakeupObligationId obligation{"budget-wakeup"};
    REQUIRE(coordinator.register_wakeup(
                expected(coordinator), {obligation, LogicalWorkId{"sink-work"}, 1})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto cap = cumulative ? bounds.max_cumulative_projection_bytes
                                : bounds.max_retained_projection_bytes;
    // A field alone consuming the entire cap leaves no room for its owner.
    for (const auto size : {std::size_t{1024U * 1024U}, cap, cap + 1U}) {
        const auto before = budget_snapshot(coordinator, publication);
        const auto result = coordinator.deliver_wakeup(
            expected(coordinator), obligation, 1,
            WakeupDeliveryId{std::string(size, 'd')});
        require_budget_refusal(result, coordinator, publication, before, size);
    }
    REQUIRE(coordinator.deliver_wakeup(expected(coordinator), obligation, 1,
                                       WakeupDeliveryId{"small-delivery"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.wakeup_obligations().empty());
    REQUIRE(LocalWorkflowCoordinator::replay(plan(), coordinator.committed_records()));
}

void reject_oversized_admission(bool cumulative,
                                std::string CoordinatorPlanAdmission::*field) {
    Publication publication;
    const auto bounds = byte_bounds(cumulative);
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    const auto successor = successor_plan(coordinator);
    const auto cap = cumulative ? bounds.max_cumulative_projection_bytes
                                : bounds.max_retained_projection_bytes;
    for (const auto size : {std::size_t{1024U * 1024U}, cap, cap + 1U}) {
        auto admission = admission_for(coordinator, successor);
        admission.*field = std::string(size, 'm');
        const auto before = budget_snapshot(coordinator, publication);
        const auto result = coordinator.publish_successor_plan(
            expected(coordinator), successor, std::move(admission));
        require_budget_refusal(result, coordinator, publication, before, size);
    }
    REQUIRE(coordinator.publish_successor_plan(
                expected(coordinator), successor, admission_for(coordinator, successor))
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(LocalWorkflowCoordinator::replay(plan(), coordinator.committed_records()));
}

}  // namespace

TEST_CASE("A8 owned observations survive mutation while stale and late inputs reject") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const LogicalWorkId source{"source-work"};
    REQUIRE(coordinator.find_work_state(LogicalWorkId{"missing"}) == nullptr);
    REQUIRE(!coordinator.current_attempt(LogicalWorkId{"missing"}));
    REQUIRE(coordinator.find_work_state(source) != nullptr);
    REQUIRE(!coordinator.current_attempt(source));
    const auto initial = coordinator.observe_preconditions();
    REQUIRE(coordinator.begin_work(initial, source, CoordinatorWorkAttemptId{"owned-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = coordinator.current_attempt(source);
    REQUIRE(attempt);
    REQUIRE(attempt->admitted_at == initial.expected_frontier_ref);
    REQUIRE(attempt->plan_ref == initial.expected_plan_ref);
    const auto before = coordinator.committed_records().size();
    REQUIRE(coordinator.resolve_work(initial, *attempt, LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Stale);
    REQUIRE(coordinator.committed_records().size() == before);
    REQUIRE(coordinator.current_attempt(source) == attempt);
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(!coordinator.current_attempt(source));
    REQUIRE(attempt->id == CoordinatorWorkAttemptId{"owned-attempt"});
    REQUIRE(initial.expected_frontier_ref.revision == 0);
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 eligible work is bounded canonical owned readiness without scheduling") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(independent_plan(), publication);
    const auto empty_page = coordinator.eligible_work(0);
    REQUIRE(empty_page.work_ids.empty());
    REQUIRE(empty_page.has_more);
    REQUIRE(!empty_page.is_mutation_blocked);
    const auto page = coordinator.eligible_work(2);
    REQUIRE(page.work_ids == std::vector<LogicalWorkId>({LogicalWorkId{"a-work"},
                                                       LogicalWorkId{"m-work"}}));
    REQUIRE(page.has_more);
    REQUIRE(!page.is_mutation_blocked);
    const auto complete = coordinator.eligible_work(10000);
    REQUIRE(complete.work_ids.size() == 3);
    REQUIRE(complete.work_ids.back() == LogicalWorkId{"z-work"});
    REQUIRE(!complete.has_more);
    REQUIRE(coordinator.committed_records().empty());
    REQUIRE(publication.publish_calls == 0);
    const auto retained = coordinator.retained_projection_bytes();
    const auto cumulative = coordinator.cumulative_projection_bytes();
    REQUIRE(coordinator.begin_work(page.observed, page.work_ids.front(),
                                   CoordinatorWorkAttemptId{"page-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(page.work_ids.front() == LogicalWorkId{"a-work"});
    REQUIRE(page.observed.expected_frontier_ref.revision == 0);
    REQUIRE(coordinator.begin_work(page.observed, page.work_ids.back(),
                                   CoordinatorWorkAttemptId{"stale-page-attempt"})
                .disposition == CoordinatorOperationDisposition::Stale);
    const auto next = coordinator.eligible_work(2);
    REQUIRE(next.work_ids == std::vector<LogicalWorkId>({LogicalWorkId{"m-work"},
                                                       LogicalWorkId{"z-work"}}));
    REQUIRE(!next.has_more);
    REQUIRE(coordinator.retained_projection_bytes() > retained);
    REQUIRE(coordinator.cumulative_projection_bytes() > cumulative);
    const auto after_retained = coordinator.retained_projection_bytes();
    const auto after_cumulative = coordinator.cumulative_projection_bytes();
    (void)coordinator.eligible_work(2);
    REQUIRE(coordinator.retained_projection_bytes() == after_retained);
    REQUIRE(coordinator.cumulative_projection_bytes() == after_cumulative);
}

TEST_CASE("A8 noncommitted begin never appears as a current attempt") {
    for (const auto disposition : {CoordinatorPublicationDisposition::Conflict,
                                   CoordinatorPublicationDisposition::Failed,
                                   CoordinatorPublicationDisposition::Unknown}) {
        Publication publication;
        LocalWorkflowCoordinator coordinator(plan(), publication);
        const auto initial = coordinator.observe_preconditions();
        publication.next = disposition;
        const auto operation = coordinator.begin_work(initial, LogicalWorkId{"source-work"},
                                                      CoordinatorWorkAttemptId{"not-accepted"});
        REQUIRE(operation.disposition != CoordinatorOperationDisposition::Committed);
        REQUIRE(!coordinator.current_attempt(LogicalWorkId{"source-work"}));
        const auto current = coordinator.observe_preconditions();
        REQUIRE(current.expected_plan_ref == initial.expected_plan_ref);
        REQUIRE(current.expected_frontier_ref == initial.expected_frontier_ref);
        const auto ready = coordinator.eligible_work(2);
        if (disposition == CoordinatorPublicationDisposition::Unknown) {
            REQUIRE(ready.is_mutation_blocked);
            REQUIRE(ready.work_ids.empty());
            REQUIRE(!ready.has_more);
            REQUIRE(coordinator.begin_work(current, LogicalWorkId{"source-work"},
                                           CoordinatorWorkAttemptId{"unknown-retry"})
                        .disposition == CoordinatorOperationDisposition::PublicationUnknown);
        } else {
            REQUIRE(!ready.is_mutation_blocked);
            REQUIRE(ready.work_ids == std::vector<LogicalWorkId>{LogicalWorkId{"source-work"}});
        }
    }
}

TEST_CASE("A8 readiness reports blocked initial state and publication reentry") {
    struct ObservingPublication : CoordinatorPublicationBoundary {
        LocalWorkflowCoordinator* coordinator{nullptr};
        std::optional<CoordinatorEligibleWork> during_publication;
        std::optional<CoordinatorWorkAttemptRef> proposed_attempt;
        CoordinatorPublicationResult publish(const CoordinatorTransitionRecord&) override {
            during_publication = coordinator->eligible_work(2);
            proposed_attempt = coordinator->current_attempt(LogicalWorkId{"source-work"});
            return {CoordinatorPublicationDisposition::Committed, {}};
        }
    } publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.coordinator = &coordinator;
    const auto initial = coordinator.observe_preconditions();
    REQUIRE(coordinator.begin_work(initial, LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"observed-publication"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(publication.during_publication);
    REQUIRE(publication.during_publication->is_mutation_blocked);
    REQUIRE(publication.during_publication->work_ids.empty());
    REQUIRE(publication.during_publication->observed.expected_frontier_ref ==
            initial.expected_frontier_ref);
    REQUIRE(!publication.proposed_attempt);
    REQUIRE(coordinator.current_attempt(LogicalWorkId{"source-work"}));
    CoordinatorBounds bounds;
    bounds.max_work_items = 1;
    LocalWorkflowCoordinator invalid(plan(), publication, bounds);
    const auto blocked = invalid.eligible_work(2);
    REQUIRE(blocked.is_mutation_blocked);
    REQUIRE(blocked.work_ids.empty());
    REQUIRE(!blocked.has_more);
}

TEST_CASE("A8 owned observation allocation failures never publish or change budgets") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(std::string(2U * payload_allocation_bytes, 'r')),
                                         publication);
    const LogicalWorkId source{"source-work"};
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), source,
                                   CoordinatorWorkAttemptId{"copy-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto before = budget_snapshot(coordinator, publication);
    for (int query = 0; query < 3; ++query) {
        allocation_failure_injected = false;
        fail_next_payload_allocation = true;
        bool threw = false;
        try {
            if (query == 0) (void)coordinator.observe_preconditions();
            if (query == 1) (void)coordinator.current_attempt(source);
            if (query == 2) (void)coordinator.eligible_work(2);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        fail_next_payload_allocation = false;
        REQUIRE(threw);
        REQUIRE(allocation_failure_injected);
        REQUIRE(coordinator.retained_projection_bytes() == before.retained);
        REQUIRE(coordinator.cumulative_projection_bytes() == before.cumulative);
        REQUIRE(coordinator.committed_records().size() == before.records);
        REQUIRE(publication.publish_calls == before.publish_calls);
        REQUIRE(coordinator.current_frontier_ref() == before.frontier);
    }
    allocation_failure_injected = false;
    fail_next_payload_allocation = true;
    const auto* borrowed = coordinator.find_work_state(source);
    fail_next_payload_allocation = false;
    REQUIRE(borrowed != nullptr);
    REQUIRE(!allocation_failure_injected);
    REQUIRE(coordinator.current_attempt(source));
}

TEST_CASE("A8 local coordinator admits ready work and advances dependents") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(work_state(coordinator, LogicalWorkId{"source-work"}).disposition ==
            LocalWorkDisposition::PendingEligible);
    REQUIRE(work_state(coordinator, LogicalWorkId{"sink-work"}).disposition ==
            LocalWorkDisposition::PendingBlocked);

    const auto begin = coordinator.begin_work(expected(coordinator),
                                              LogicalWorkId{"source-work"},
                                              CoordinatorWorkAttemptId{"attempt-1"});
    REQUIRE(begin.disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    const auto resolved = coordinator.resolve_work(expected(coordinator), *attempt,
                                                   LocalWorkResolution::CommittedCompleted);
    REQUIRE(resolved.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(work_state(coordinator, LogicalWorkId{"sink-work"}).disposition ==
            LocalWorkDisposition::PendingEligible);
    REQUIRE(coordinator.committed_records().size() == 2);
    REQUIRE(LocalWorkflowCoordinator::replay(plan(), coordinator.committed_records()));
}

TEST_CASE("A8 local coordinator rejects stale and superseded transitions") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const auto initial = expected(coordinator);
    const auto committed = coordinator.begin_work(initial, LogicalWorkId{"source-work"},
                                                   CoordinatorWorkAttemptId{"attempt-1"});
    REQUIRE(committed.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.defer_work(initial, LogicalWorkId{"sink-work"}).disposition ==
            CoordinatorOperationDisposition::Stale);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    auto late = *attempt;
    late.id = CoordinatorWorkAttemptId{"other-attempt"};
    REQUIRE(coordinator.resolve_work(expected(coordinator), late,
                                     LocalWorkResolution::CommittedCompleted).disposition ==
            CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 local coordinator keeps publication uncertainty fail-closed") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.next = CoordinatorPublicationDisposition::Unknown;
    const auto result = coordinator.begin_work(expected(coordinator),
                                               LogicalWorkId{"source-work"},
                                               CoordinatorWorkAttemptId{"attempt-unknown"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::PublicationUnknown);
    REQUIRE(coordinator.publication_uncertain());
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"attempt-2"})
                .disposition == CoordinatorOperationDisposition::PublicationUnknown);
}

TEST_CASE("A8 coordinator treats a publication callback throw as unknown") {
    Publication publication;
    publication.throw_after_commit = true;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"attempt-callback-throw"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::PublicationUnknown);
    REQUIRE(publication.records.size() == 1);
    REQUIRE(coordinator.publication_uncertain());
    REQUIRE(coordinator.uncertain_record().has_value());
    REQUIRE(coordinator.uncertain_record()->sequence == 1);
    REQUIRE(coordinator.begin_work(
                expected(coordinator), LogicalWorkId{"source-work"},
                CoordinatorWorkAttemptId{"attempt-after-throw"})
                .disposition == CoordinatorOperationDisposition::PublicationUnknown);
}

TEST_CASE("A8 coordinator rejects reentrant publication callbacks before staging") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.reentrant_coordinator = &coordinator;

    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"attempt-reentrant"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(publication.reentrant_result.has_value());
    REQUIRE(publication.reentrant_result->disposition ==
            CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.reentrant_result->diagnostic ==
            "coordinator publication is already in progress");
    REQUIRE(coordinator.committed_records().size() == 1);
    REQUIRE(publication.publish_calls == 1);
}

TEST_CASE("A8 coordinator keeps reentry rejected when publication then throws") {
    Publication publication;
    publication.throw_after_commit = true;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.reentrant_coordinator = &coordinator;

    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"attempt-reentrant-throw"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::PublicationUnknown);
    REQUIRE(publication.reentrant_result.has_value());
    REQUIRE(publication.reentrant_result->disposition ==
            CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.publish_calls == 1);
    REQUIRE(publication.records.size() == 1);
    REQUIRE(coordinator.publication_uncertain());
    REQUIRE(coordinator.begin_work(
                expected(coordinator), LogicalWorkId{"source-work"},
                CoordinatorWorkAttemptId{"attempt-after-reentrant-throw"})
                .disposition == CoordinatorOperationDisposition::PublicationUnknown);
}

TEST_CASE("A8 coordinator keeps reentry rejected when publication is unknown") {
    Publication publication;
    publication.next = CoordinatorPublicationDisposition::Unknown;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.reentrant_coordinator = &coordinator;

    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"attempt-reentrant-unknown"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::PublicationUnknown);
    REQUIRE(publication.reentrant_result.has_value());
    REQUIRE(publication.reentrant_result->disposition ==
            CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.publish_calls == 1);
    REQUIRE(publication.records.empty());
    REQUIRE(coordinator.publication_uncertain());
}

TEST_CASE("A8 coordinator clears the reentry guard after a committed callback") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    publication.reentrant_coordinator = &coordinator;
    const auto first = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"attempt-guard-reset"});
    REQUIRE(first.disposition == CoordinatorOperationDisposition::Committed);
    publication.reentrant_coordinator = nullptr;
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"})
                             .current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.begin_work(
                expected(coordinator), LogicalWorkId{"sink-work"},
                CoordinatorWorkAttemptId{"attempt-after-guard-reset"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(publication.publish_calls == 3);
}

TEST_CASE("A8 local coordinator separates blocked work from wakeup delivery") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const auto registered = coordinator.register_wakeup(
        expected(coordinator),
        {WakeupObligationId{"wake-1"}, LogicalWorkId{"sink-work"}, 3});
    REQUIRE(registered.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.wakeup_obligations().size() == 1);
    REQUIRE(coordinator.deliver_wakeup(expected(coordinator), WakeupObligationId{"wake-1"},
                                       2, WakeupDeliveryId{"delivery-stale"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.deliver_wakeup(expected(coordinator), WakeupObligationId{"wake-1"},
                                       3, WakeupDeliveryId{"delivery-1"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.wakeup_obligations().empty());
    REQUIRE(coordinator.deliver_wakeup(expected(coordinator), WakeupObligationId{"wake-1"},
                                       3, WakeupDeliveryId{"delivery-1"})
                .disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 wakeup obligation identities are single-use across generations") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.register_wakeup(
                expected(coordinator),
                {WakeupObligationId{"wake-single-use"}, LogicalWorkId{"sink-work"}, 1})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.deliver_wakeup(expected(coordinator),
                                       WakeupObligationId{"wake-single-use"}, 1,
                                       WakeupDeliveryId{"delivery-single-use"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.register_wakeup(
                expected(coordinator),
                {WakeupObligationId{"wake-single-use"}, LogicalWorkId{"sink-work"}, 1})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(LocalWorkflowCoordinator::replay(plan(), coordinator.committed_records()));
    auto forged = coordinator.committed_records();
    auto duplicate = forged.front();
    duplicate.sequence = 2;
    duplicate.predecessor_frontier_ref = forged.front().successor_frontier_ref;
    duplicate.successor_frontier_ref.revision =
        duplicate.predecessor_frontier_ref.revision + 1U;
    forged.push_back(std::move(duplicate));
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), forged));
}

TEST_CASE("A8 installs committed wakeup identity without payload allocation") {
    struct FaultPublication : CoordinatorPublicationBoundary {
        std::vector<CoordinatorTransitionRecord> records;
        bool arm_failure{true};

        CoordinatorPublicationResult publish(
            const CoordinatorTransitionRecord& record) override {
            records.push_back(record);
            if (arm_failure) {
                arm_failure = false;
                fail_next_payload_allocation = true;
            }
            return {CoordinatorPublicationDisposition::Committed, {}};
        }
    } publication;
    struct ResetAllocationFailure {
        ~ResetAllocationFailure() { fail_next_payload_allocation = false; }
    } reset_failure;
    const auto initial_plan = plan(std::string(payload_allocation_bytes, 'r'));
    LocalWorkflowCoordinator coordinator(initial_plan, publication);
    const WakeupObligationId obligation_id{std::string(payload_allocation_bytes, 'w')};
    // Prove this executable intercepts long-string allocations before relying
    // on the absence of a payload allocation in the commit path.
    bool probe_threw = false;
    fail_next_payload_allocation = true;
    try {
        const std::string probe = obligation_id.value();
        (void)probe;
    } catch (const std::bad_alloc&) {
        probe_threw = true;
    }
    fail_next_payload_allocation = false;
    REQUIRE(probe_threw);
    bool threw = false;
    CoordinatorOperationResult registered;
    allocation_failure_injected = false;
    try {
        registered = coordinator.register_wakeup(
            expected(coordinator),
            {obligation_id, LogicalWorkId{"sink-work"}, 1});
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    const bool injected = allocation_failure_injected;
    // The corrected commit path leaves the armed failure unused. Assertions
    // and later requests must allocate normally on both the baseline and fix.
    fail_next_payload_allocation = false;
    REQUIRE(publication.records.size() == 1);
    REQUIRE(coordinator.committed_records().size() == 1);
    REQUIRE(coordinator.wakeup_obligations().size() == 1);
    const auto delivered = coordinator.deliver_wakeup(
        expected(coordinator), obligation_id, 1,
        WakeupDeliveryId{"delivered"});
    const auto reused = coordinator.register_wakeup(
        expected(coordinator),
        {obligation_id, LogicalWorkId{"sink-work"}, 2});
    const auto replayed = LocalWorkflowCoordinator::replay(
        initial_plan, coordinator.committed_records());
    if (threw || injected ||
        reused.disposition != CoordinatorOperationDisposition::Rejected || !replayed) {
        std::cerr << "post-commit allocation: threw=" << threw
                  << ", injected=" << injected
                  << ", reuse=" << to_string(reused.disposition)
                  << ", replay=" << static_cast<bool>(replayed) << '\n';
    }
    REQUIRE(!threw);
    REQUIRE(!injected);
    REQUIRE(registered.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(delivered.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(reused.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.records.size() == 2);
    REQUIRE(replayed);
}

TEST_CASE("A8 successor admission is bound to canonical plan content") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const auto candidate_a = successor_plan(coordinator);
    const auto candidate_b = successor_plan(coordinator, true);
    REQUIRE(candidate_a.ref() == candidate_b.ref());
    REQUIRE(candidate_a.canonical_bytes() != candidate_b.canonical_bytes());

    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "content-bound-admission";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "content-bound-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = candidate_a.ref();
    admission.successor_plan_digest = plan_digest(candidate_a);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), candidate_b,
                                               admission)
                .disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 successor keeps immutable workflow definition continuity") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    const auto candidate = successor_plan(coordinator, false, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "definition-continuity";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "definition-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = candidate.ref();
    admission.successor_plan_digest = plan_digest(candidate);
    const auto rejected = coordinator.publish_successor_plan(
        expected(coordinator), candidate, std::move(admission));
    REQUIRE(rejected.disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 oversized initial plan is rejected before candidate processing") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_work_items = 1;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"oversized-initial"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.committed_records().empty());
    REQUIRE(publication.records.empty());
}

TEST_CASE("A8 zero cumulative budget rejects before initial projection setup") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_cumulative_projection_bytes = 0;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);

    REQUIRE(coordinator.states().empty());
    REQUIRE(coordinator.committed_records().empty());
    REQUIRE(publication.records.empty());
    const auto result = coordinator.begin_work(
        expected(coordinator), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"zero-budget"});
    REQUIRE(result.disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 resource admission bounds edges and retained projection") {
    Publication edge_publication;
    CoordinatorBounds edge_bounds;
    edge_bounds.max_dependency_edges = 0;
    LocalWorkflowCoordinator edge_limited(plan(), edge_publication, edge_bounds);
    REQUIRE(edge_limited.begin_work(
                    expected(edge_limited), LogicalWorkId{"source-work"},
                    CoordinatorWorkAttemptId{"edge-bound"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(edge_limited.committed_records().empty());
    REQUIRE(edge_publication.records.empty());

    Publication probe_publication;
    LocalWorkflowCoordinator probe(plan(), probe_publication);
    const auto initial_bytes = probe.cumulative_projection_bytes();
    REQUIRE(probe.begin_work(expected(probe), LogicalWorkId{"source-work"},
                             CoordinatorWorkAttemptId{"probe"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto after_bytes = probe.cumulative_projection_bytes();
    REQUIRE(after_bytes > initial_bytes);

    CoordinatorBounds budget_bounds;
    budget_bounds.max_cumulative_projection_bytes = after_bytes - 1U;
    Publication budget_publication;
    LocalWorkflowCoordinator budget_limited(plan(), budget_publication,
                                            budget_bounds);
    REQUIRE(budget_limited.cumulative_projection_bytes() == initial_bytes);
    const auto rejected = budget_limited.begin_work(
        expected(budget_limited), LogicalWorkId{"source-work"},
        CoordinatorWorkAttemptId{"budget-overflow"});
    REQUIRE(rejected.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(budget_limited.committed_records().empty());
    REQUIRE(budget_publication.records.empty());
    REQUIRE(budget_limited.cumulative_projection_bytes() == initial_bytes);
    REQUIRE(work_state(budget_limited, LogicalWorkId{"source-work"}).disposition ==
            LocalWorkDisposition::PendingEligible);
}

TEST_CASE("A8 retained byte admission accounts for delivery identity") {
    reject_oversized_delivery(false);
}

TEST_CASE("A8 cumulative byte admission accounts for delivery identity") {
    reject_oversized_delivery(true);
}

TEST_CASE("A8 byte admission accounts for moved identity capacity") {
    for (const bool cumulative : {false, true}) {
        Publication publication;
        auto bounds = byte_bounds(cumulative);
        bounds.max_identity_history = 2;
        LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
        const WakeupObligationId obligation{"reserved-capacity-wakeup"};
        REQUIRE(coordinator.register_wakeup(
                    expected(coordinator), {obligation, LogicalWorkId{"sink-work"}, 1})
                    .disposition == CoordinatorOperationDisposition::Committed);
        std::string payload{"d"};
        payload.reserve(1024U * 1024U);
        WakeupDeliveryId delivery{std::move(payload)};
        const auto capacity = delivery.value().capacity();
        REQUIRE(delivery.value().size() == 1);
        REQUIRE(capacity >= 1024U * 1024U);
        const auto before = budget_snapshot(coordinator, publication);
        const auto result = coordinator.deliver_wakeup(
            expected(coordinator), obligation, 1, std::move(delivery));
        require_budget_refusal(result, coordinator, publication, before, capacity);
        // The refused value remains applicable when retried without the capacity.
        REQUIRE(coordinator.deliver_wakeup(expected(coordinator), obligation, 1,
                                           WakeupDeliveryId{"d"})
                    .disposition == CoordinatorOperationDisposition::Committed);
    }
}

TEST_CASE("A8 retained byte admission accounts for decision metadata") {
    reject_oversized_admission(false, &CoordinatorPlanAdmission::decision_id);
}

TEST_CASE("A8 cumulative byte admission accounts for decision metadata") {
    reject_oversized_admission(true, &CoordinatorPlanAdmission::decision_id);
}

TEST_CASE("A8 retained byte admission accounts for policy metadata") {
    reject_oversized_admission(false, &CoordinatorPlanAdmission::policy_revision);
}

TEST_CASE("A8 cumulative byte admission accounts for policy metadata") {
    reject_oversized_admission(true, &CoordinatorPlanAdmission::policy_revision);
}

TEST_CASE("A8 retained byte admission accounts for evidence metadata") {
    reject_oversized_admission(false, &CoordinatorPlanAdmission::evidence_digest);
}

TEST_CASE("A8 cumulative byte admission accounts for evidence metadata") {
    reject_oversized_admission(true, &CoordinatorPlanAdmission::evidence_digest);
}

TEST_CASE("A8 retained byte admission includes permanent delivery history") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_retained_projection_bytes = 128U * 1024U;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    constexpr std::size_t delivery_bytes = 16U * 1024U;
    std::size_t committed_deliveries = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const WakeupObligationId obligation{"history-wakeup-" + std::to_string(i)};
        auto before = budget_snapshot(coordinator, publication);
        const auto registered = coordinator.register_wakeup(
            expected(coordinator), {obligation, LogicalWorkId{"sink-work"}, 1});
        if (registered.disposition == CoordinatorOperationDisposition::Rejected) {
            require_budget_refusal(registered, coordinator, publication, before);
            REQUIRE(committed_deliveries > 0);
            return;
        }
        REQUIRE(registered.disposition == CoordinatorOperationDisposition::Committed);
        before = budget_snapshot(coordinator, publication);
        const auto delivered = coordinator.deliver_wakeup(
            expected(coordinator), obligation, 1,
            WakeupDeliveryId{std::string(delivery_bytes, static_cast<char>('a' + i))});
        if (delivered.disposition == CoordinatorOperationDisposition::Rejected) {
            require_budget_refusal(delivered, coordinator, publication, before);
            return;
        }
        REQUIRE(delivered.disposition == CoordinatorOperationDisposition::Committed);
        ++committed_deliveries;
        // Every committed ID is owned by both its record and permanent history.
        const auto owned_payload = 2U * committed_deliveries * delivery_bytes;
        REQUIRE(coordinator.retained_projection_bytes() >= owned_payload);
        REQUIRE(owned_payload <= bounds.max_retained_projection_bytes);
    }
    REQUIRE(committed_deliveries < 8);
}

TEST_CASE("A8 retained byte admission includes prior admission metadata") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_retained_projection_bytes = 128U * 1024U;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    constexpr std::size_t metadata_bytes = 16U * 1024U;
    std::size_t committed_plans = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const auto successor = successor_plan(coordinator);
        auto admission = admission_for(coordinator, successor);
        admission.evidence_digest = std::string(metadata_bytes, 'e');
        const auto before = budget_snapshot(coordinator, publication);
        const auto result = coordinator.publish_successor_plan(
            expected(coordinator), successor, std::move(admission));
        if (result.disposition == CoordinatorOperationDisposition::Rejected) {
            require_budget_refusal(result, coordinator, publication, before);
            REQUIRE(committed_plans > 0);
            return;
        }
        REQUIRE(result.disposition == CoordinatorOperationDisposition::Committed);
        ++committed_plans;
        const auto owned_payload = committed_plans * metadata_bytes;
        REQUIRE(coordinator.retained_projection_bytes() >= owned_payload);
        REQUIRE(owned_payload <= bounds.max_retained_projection_bytes);
    }
    REQUIRE(committed_plans < 8);
}

TEST_CASE("A8 byte admission keeps large initial and attempt identity controls") {
    for (const bool cumulative : {false, true}) {
        const auto bounds = byte_bounds(cumulative);
        Publication initial_publication;
        LocalWorkflowCoordinator initial(plan(std::string(1024U * 1024U, 'r')),
                                          initial_publication, bounds);
        REQUIRE(initial.states().empty());
        REQUIRE(initial.begin_work(expected(initial), LogicalWorkId{"source-work"},
                                    CoordinatorWorkAttemptId{"small-attempt"})
                    .disposition == CoordinatorOperationDisposition::Rejected);
        REQUIRE(initial_publication.publish_calls == 0);

        Publication attempt_publication;
        LocalWorkflowCoordinator attempt(plan(), attempt_publication, bounds);
        const auto before = budget_snapshot(attempt, attempt_publication);
        const auto result = attempt.begin_work(
            expected(attempt), LogicalWorkId{"source-work"},
            CoordinatorWorkAttemptId{std::string(1024U * 1024U, 'a')});
        require_budget_refusal(result, attempt, attempt_publication, before);
        REQUIRE(attempt.begin_work(expected(attempt), LogicalWorkId{"source-work"},
                                    CoordinatorWorkAttemptId{"small-attempt"})
                    .disposition == CoordinatorOperationDisposition::Committed);
    }
}

TEST_CASE("A8 local coordinator rejects dependency, late result and duplicate proposals") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"sink-work"},
                                   CoordinatorWorkAttemptId{"sink-attempt"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.defer_work(expected(coordinator), LogicalWorkId{"sink-work"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"sink-work"},
                                   CoordinatorWorkAttemptId{"sink-attempt-2"})
                .disposition == CoordinatorOperationDisposition::Rejected);

    Publication conflict_publication;
    LocalWorkflowCoordinator conflict(plan(), conflict_publication);
    conflict_publication.next = CoordinatorPublicationDisposition::Conflict;
    REQUIRE(conflict.begin_work(expected(conflict), LogicalWorkId{"source-work"},
                                CoordinatorWorkAttemptId{"conflict-attempt"})
                .disposition == CoordinatorOperationDisposition::PublicationConflict);
    conflict_publication.next = CoordinatorPublicationDisposition::Failed;
    REQUIRE(conflict.begin_work(expected(conflict), LogicalWorkId{"source-work"},
                                CoordinatorWorkAttemptId{"failed-attempt"})
                .disposition == CoordinatorOperationDisposition::PublicationFailed);
}

TEST_CASE("A8 successor starts pending without prior-work assessment") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"attempt-1"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);

    auto successor = successor_plan(coordinator, false, true);
    const auto predecessor_ref = coordinator.current_plan().ref();
    const auto predecessor_frontier = coordinator.current_frontier_ref();
    const auto successor_ref = successor.ref();
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "decision-1";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "evidence-digest-1";
    admission.expected_predecessor_plan_ref = predecessor_ref;
    admission.expected_predecessor_frontier_ref = predecessor_frontier;
    admission.successor_plan_ref = successor_ref;
    admission.successor_plan_digest = plan_digest(successor);
    const auto published = coordinator.publish_successor_plan(
        expected(coordinator), std::move(successor), std::move(admission));
    REQUIRE(published.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(work_state(coordinator, LogicalWorkId{"source-work-next"}).disposition ==
            LocalWorkDisposition::PendingEligible);
    REQUIRE(work_state(coordinator, LogicalWorkId{"sink-work-next"}).disposition ==
            LocalWorkDisposition::PendingBlocked);

    const auto replayed = LocalWorkflowCoordinator::replay(plan(),
                                                            coordinator.committed_records());
    REQUIRE(replayed);
    REQUIRE(replayed.value->states.size() == 2);
    auto corrupted = coordinator.committed_records();
    corrupted.back().successor_states.front().disposition =
        LocalWorkDisposition::CommittedCompleted;
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), corrupted));
}

TEST_CASE("A8 successor rejects unresolved attempts and active wakeups") {
    Publication publication;
    LocalWorkflowCoordinator in_flight(plan(), publication);
    REQUIRE(in_flight.begin_work(expected(in_flight), LogicalWorkId{"source-work"},
                                 CoordinatorWorkAttemptId{"attempt-live"})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(in_flight);
    CoordinatorPlanAdmission live_admission;
    live_admission.accepted = true;
    live_admission.decision_id = "decision-live";
    live_admission.policy_revision = "adaptive-v1";
    live_admission.evidence_digest = "evidence-live";
    live_admission.expected_predecessor_plan_ref = in_flight.current_plan().ref();
    live_admission.expected_predecessor_frontier_ref = in_flight.current_frontier_ref();
    live_admission.successor_plan_ref = successor.ref();
    live_admission.successor_plan_digest = plan_digest(successor);
    const auto rejected = in_flight.publish_successor_plan(
        expected(in_flight), std::move(successor), std::move(live_admission));
    REQUIRE(rejected.disposition == CoordinatorOperationDisposition::Rejected);

    LocalWorkflowCoordinator wakeup(plan(), publication);
    REQUIRE(wakeup.register_wakeup(
                expected(wakeup),
                {WakeupObligationId{"wake-live"}, LogicalWorkId{"sink-work"}, 1})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto wakeup_successor = successor_plan(wakeup);
    CoordinatorPlanAdmission wakeup_admission;
    wakeup_admission.accepted = true;
    wakeup_admission.decision_id = "decision-wakeup";
    wakeup_admission.policy_revision = "adaptive-v1";
    wakeup_admission.evidence_digest = "evidence-wakeup";
    wakeup_admission.expected_predecessor_plan_ref = wakeup.current_plan().ref();
    wakeup_admission.expected_predecessor_frontier_ref = wakeup.current_frontier_ref();
    wakeup_admission.successor_plan_ref = wakeup_successor.ref();
    wakeup_admission.successor_plan_digest = plan_digest(wakeup_successor);
    const auto wakeup_rejected = wakeup.publish_successor_plan(
        expected(wakeup), std::move(wakeup_successor), std::move(wakeup_admission));
    REQUIRE(wakeup_rejected.disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 replay rejects forged plan identity and attempt provenance") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"attempt-provenance"})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto forged_attempt = coordinator.committed_records();
    forged_attempt.front().attempt->admitted_at.revision += 1U;
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), forged_attempt));

    auto forged_plan = coordinator.committed_records();
    forged_plan.front().successor_plan_canonical_bytes.push_back('x');
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), forged_plan));

    auto unexpected_metadata = coordinator.committed_records();
    unexpected_metadata.front().resolution = LocalWorkResolution::Failed;
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), unexpected_metadata));

    auto successor = successor_plan(coordinator, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "decision-forged";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "evidence-forged";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = ExecutionPlanRef{
        WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 999};
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), std::move(successor),
                                               std::move(admission))
                .disposition == CoordinatorOperationDisposition::Rejected);
}

TEST_CASE("A8 successor replay rejects each inconsistent plan and frontier identity") {
    const auto initial = plan();
    Publication publication;
    LocalWorkflowCoordinator coordinator(initial, publication);
    auto successor = successor_plan(coordinator);
    auto admission = admission_for(coordinator, successor);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), std::move(successor),
                                                std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);

    const auto valid = coordinator.committed_records();
    const auto live_plan = coordinator.current_plan().ref();
    const auto live_frontier = coordinator.current_frontier_ref();
    const auto live_bytes = coordinator.current_plan().canonical_bytes();
    const auto publish_calls = publication.publish_calls;
    const auto replayed = LocalWorkflowCoordinator::replay(initial, valid);
    REQUIRE(replayed);
    REQUIRE(replayed.value->plan_ref == live_plan);
    REQUIRE(replayed.value->frontier_ref == live_frontier);
    REQUIRE(replayed.value->plan_canonical_bytes == live_bytes);

    const auto reject = [&](const auto& mutate) {
        auto forged = valid;
        mutate(forged.back());
        REQUIRE(!LocalWorkflowCoordinator::replay(initial, forged));
        REQUIRE(coordinator.current_plan().ref() == live_plan);
        REQUIRE(coordinator.current_frontier_ref() == live_frontier);
        REQUIRE(coordinator.current_plan().canonical_bytes() == live_bytes);
        REQUIRE(coordinator.committed_records().size() == valid.size());
        REQUIRE(canonical_record_plan(coordinator.committed_records().back()) ==
                canonical_record_plan(valid.back()));
        REQUIRE(publication.publish_calls == publish_calls);
        REQUIRE(publication.records.size() == valid.size());
        REQUIRE(!coordinator.publication_uncertain());
    };

    reject([](auto& r) { r.successor_frontier_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_frontier_ref.run_id = WorkflowRunId{}; });
    reject([](auto& r) { r.successor_frontier_ref.plan_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_frontier_ref.plan_ref.plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.successor_frontier_ref.plan_ref.revision; });
    reject([](auto& r) { ++r.successor_frontier_ref.revision; });
    reject([](auto& r) { r.successor_plan_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_plan_ref.plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.successor_plan_ref.revision; });
    reject([](auto& r) { r.predecessor_plan_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.predecessor_plan_ref.plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.predecessor_plan_ref.revision; });
    reject([](auto& r) { r.predecessor_frontier_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.predecessor_frontier_ref.plan_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.predecessor_frontier_ref.plan_ref.plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.predecessor_frontier_ref.plan_ref.revision; });
    reject([](auto& r) { ++r.predecessor_frontier_ref.revision; });
    reject([](auto& r) { r.successor_predecessor_plan_ref->run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_predecessor_plan_ref->plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.successor_predecessor_plan_ref->revision; });
    reject([](auto& r) { r.successor_plan_basis_frontier_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_plan_basis_frontier_ref.plan_ref.run_id = WorkflowRunId{"other-run"}; });
    reject([](auto& r) { r.successor_plan_basis_frontier_ref.plan_ref.plan_id = ExecutionPlanId{"other-plan"}; });
    reject([](auto& r) { ++r.successor_plan_basis_frontier_ref.plan_ref.revision; });
    reject([](auto& r) { ++r.successor_plan_basis_frontier_ref.revision; });
    reject([](auto& r) { r.successor_definition_ref.id = WorkflowDefinitionId{"other-definition"}; });
    reject([](auto& r) { ++r.successor_definition_ref.revision; });
}

TEST_CASE("A8 replay requires exact successor admission bindings") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"admission-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(coordinator, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "admission-exact";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "admission-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), std::move(successor),
                                                std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);

    const auto valid = coordinator.committed_records();
    for (const auto& mutation : {0, 1, 2, 3}) {
        auto forged = valid;
        if (mutation == 0) {
            forged.back().plan_admission->expected_predecessor_plan_ref =
                ExecutionPlanRef{WorkflowRunId{"other-run"}, ExecutionPlanId{"plan"}, 0};
        } else if (mutation == 1) {
            forged.back().plan_admission->expected_predecessor_frontier_ref->revision += 1U;
        } else if (mutation == 2) {
            forged.back().plan_admission->successor_plan_ref->revision += 1U;
        } else {
            forged.back().plan_admission->successor_plan_digest.value_hex[0] =
                forged.back().plan_admission->successor_plan_digest.value_hex[0] == '0'
                    ? '1'
                    : '0';
        }
        REQUIRE(!LocalWorkflowCoordinator::replay(plan(), forged));
    }
}

TEST_CASE("A8 replay rejects self-consistent malformed successor topology") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"shape-source"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(coordinator, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "shape-admission";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "shape-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), std::move(successor),
                                                std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);

    auto forged = coordinator.committed_records();
    forged.back().successor_dependencies.clear();
    forged.back().successor_plan_canonical_bytes = canonical_record_plan(forged.back());
    forged.back().plan_admission->successor_plan_digest =
        digest_bytes(forged.back().successor_plan_canonical_bytes);
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), forged));
}

TEST_CASE("A8 replay rejects definition drift and silent completed-work reuse") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"reuse-source"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(coordinator, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "reuse-admission";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "reuse-evidence";
    admission.expected_predecessor_plan_ref = coordinator.current_plan().ref();
    admission.expected_predecessor_frontier_ref = coordinator.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(coordinator.publish_successor_plan(expected(coordinator), std::move(successor),
                                                std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);

    auto drifted = coordinator.committed_records();
    drifted.back().successor_definition_ref =
        WorkflowDefinitionRef{WorkflowDefinitionId{"other-definition"}, 1};
    drifted.back().successor_plan_canonical_bytes = canonical_record_plan(drifted.back());
    drifted.back().plan_admission->successor_plan_digest =
        digest_bytes(drifted.back().successor_plan_canonical_bytes);
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), drifted));

    auto reused = coordinator.committed_records();
    reused.back().successor_work[0].id = LogicalWorkId{"source-work"};
    reused.back().successor_work[1].id = LogicalWorkId{"sink-work"};
    reused.back().successor_dependencies[0].predecessor = LogicalWorkId{"source-work"};
    reused.back().successor_dependencies[0].successor = LogicalWorkId{"sink-work"};
    reused.back().successor_entry_work = {LogicalWorkId{"source-work"}};
    reused.back().successor_terminal_work = {LogicalWorkId{"sink-work"}};
    reused.back().successor_states[0].work_id = LogicalWorkId{"source-work"};
    reused.back().successor_states[1].work_id = LogicalWorkId{"sink-work"};
    reused.back().successor_states[1].blocking_dependencies = {
        LogicalWorkId{"source-work"}};
    reused.back().successor_plan_canonical_bytes = canonical_record_plan(reused.back());
    reused.back().plan_admission->successor_plan_digest =
        digest_bytes(reused.back().successor_plan_canonical_bytes);
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), reused));
}

TEST_CASE("A8 replay rejects successor over unresolved predecessor states") {
    Publication completed_publication;
    LocalWorkflowCoordinator completed(plan(), completed_publication);
    REQUIRE(completed.begin_work(expected(completed), LogicalWorkId{"source-work"},
                                 CoordinatorWorkAttemptId{"successor-source"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto completed_attempt =
        work_state(completed, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(completed_attempt.has_value());
    REQUIRE(completed.resolve_work(expected(completed), *completed_attempt,
                                   LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(completed, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "successor-replay";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "successor-evidence";
    admission.expected_predecessor_plan_ref = completed.current_plan().ref();
    admission.expected_predecessor_frontier_ref = completed.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(completed.publish_successor_plan(expected(completed), std::move(successor),
                                              std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto valid_successor = completed.committed_records().back();

    LocalWorkflowCoordinator in_flight(plan(), completed_publication);
    REQUIRE(in_flight.begin_work(expected(in_flight), LogicalWorkId{"source-work"},
                                 CoordinatorWorkAttemptId{"in-flight-replay"})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto in_flight_history = in_flight.committed_records();
    auto forged_in_flight = valid_successor;
    forged_in_flight.sequence = 2;
    forged_in_flight.predecessor_frontier_ref = in_flight.current_frontier_ref();
    forged_in_flight.plan_admission->expected_predecessor_frontier_ref =
        in_flight.current_frontier_ref();
    forged_in_flight.successor_plan_basis_frontier_ref = in_flight.current_frontier_ref();
    in_flight_history.push_back(std::move(forged_in_flight));
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), in_flight_history));

    LocalWorkflowCoordinator unknown(plan(), completed_publication);
    REQUIRE(unknown.begin_work(expected(unknown), LogicalWorkId{"source-work"},
                               CoordinatorWorkAttemptId{"unknown-replay"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto unknown_attempt = work_state(unknown, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(unknown_attempt.has_value());
    REQUIRE(unknown.resolve_work(expected(unknown), *unknown_attempt,
                                 LocalWorkResolution::Unknown)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto unknown_history = unknown.committed_records();
    auto forged_unknown = valid_successor;
    forged_unknown.sequence = 3;
    forged_unknown.predecessor_frontier_ref = unknown.current_frontier_ref();
    forged_unknown.plan_admission->expected_predecessor_frontier_ref =
        unknown.current_frontier_ref();
    forged_unknown.successor_plan_basis_frontier_ref = unknown.current_frontier_ref();
    unknown_history.push_back(std::move(forged_unknown));
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), unknown_history));
}

TEST_CASE("A8 replay rejects successor over outstanding wakeup") {
    Publication source_publication;
    LocalWorkflowCoordinator source(plan(), source_publication);
    REQUIRE(source.begin_work(expected(source), LogicalWorkId{"source-work"},
                              CoordinatorWorkAttemptId{"wakeup-source"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto source_attempt = work_state(source, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(source_attempt.has_value());
    REQUIRE(source.resolve_work(expected(source), *source_attempt,
                                LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    auto successor = successor_plan(source, false, true);
    CoordinatorPlanAdmission admission;
    admission.accepted = true;
    admission.decision_id = "wakeup-successor";
    admission.policy_revision = "adaptive-v1";
    admission.evidence_digest = "wakeup-evidence";
    admission.expected_predecessor_plan_ref = source.current_plan().ref();
    admission.expected_predecessor_frontier_ref = source.current_frontier_ref();
    admission.successor_plan_ref = successor.ref();
    admission.successor_plan_digest = plan_digest(successor);
    REQUIRE(source.publish_successor_plan(expected(source), std::move(successor),
                                           std::move(admission))
                .disposition == CoordinatorOperationDisposition::Committed);
    auto forged = source.committed_records().back();

    LocalWorkflowCoordinator wakeup(plan(), source_publication);
    REQUIRE(wakeup.register_wakeup(
                expected(wakeup),
                {WakeupObligationId{"replay-wakeup"}, LogicalWorkId{"sink-work"}, 1})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto history = wakeup.committed_records();
    forged.sequence = 2;
    forged.predecessor_frontier_ref = wakeup.current_frontier_ref();
    forged.plan_admission->expected_predecessor_frontier_ref =
        wakeup.current_frontier_ref();
    forged.successor_plan_basis_frontier_ref = wakeup.current_frontier_ref();
    history.push_back(std::move(forged));
    REQUIRE(!LocalWorkflowCoordinator::replay(plan(), history));
}

TEST_CASE("A8 live coordinator rejects unknown local resolution") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(plan(), publication);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"invalid-resolution"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    REQUIRE(coordinator.resolve_work(expected(coordinator), *attempt,
                                     static_cast<LocalWorkResolution>(999))
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.committed_records().size() == 1);
}

TEST_CASE("A8 replay of empty history reconstructs initial readiness") {
    const auto replayed = LocalWorkflowCoordinator::replay(plan(), {});
    REQUIRE(replayed);
    const auto source = std::find_if(replayed.value->states.begin(),
                                     replayed.value->states.end(),
                                     [](const auto& state) {
                                         return state.work_id == LogicalWorkId{"source-work"};
                                     });
    const auto sink = std::find_if(replayed.value->states.begin(),
                                   replayed.value->states.end(),
                                   [](const auto& state) {
                                       return state.work_id == LogicalWorkId{"sink-work"};
                                   });
    REQUIRE(source != replayed.value->states.end());
    REQUIRE(sink != replayed.value->states.end());
    REQUIRE(source->disposition ==
            LocalWorkDisposition::PendingEligible);
    REQUIRE(sink->disposition ==
            LocalWorkDisposition::PendingBlocked);
}

TEST_CASE("A8 coordinator enforces bounded local history") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_committed_records = 1;
    LocalWorkflowCoordinator coordinator(plan(), publication, bounds);
    REQUIRE(coordinator.begin_work(expected(coordinator), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"attempt-1"})
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto attempt = work_state(coordinator, LogicalWorkId{"source-work"}).current_attempt;
    REQUIRE(attempt.has_value());
    const auto before_frontier = coordinator.current_frontier_ref();
    const auto before_records = coordinator.committed_records().size();
    const auto before_publications = publication.records.size();
    const auto rejected = coordinator.resolve_work(
        expected(coordinator), *attempt, LocalWorkResolution::CommittedCompleted);
    REQUIRE(rejected.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(rejected.diagnostic == "coordinator bounded profile exhausted");
    REQUIRE(coordinator.current_frontier_ref() == before_frontier);
    REQUIRE(coordinator.committed_records().size() == before_records);
    REQUIRE(publication.records.size() == before_publications);
    const auto unchanged = work_state(coordinator, LogicalWorkId{"source-work"});
    REQUIRE(unchanged.disposition == LocalWorkDisposition::InFlight);
    REQUIRE(unchanged.current_attempt == attempt);
}

TEST_CASE("A8 coordinator stringifier keeps forged dispositions distinct") {
    REQUIRE(std::string{to_string(
                static_cast<CoordinatorOperationDisposition>(255))} ==
            "unknown");
}

namespace {

enum class ResultReturnOperation { Begin, Deliver, Successor };

void require_committed_result_without_payload_copy(ResultReturnOperation operation) {
    struct FaultPublication : CoordinatorPublicationBoundary {
        std::vector<CoordinatorTransitionRecord> records;
        bool arm_failure{false};

        CoordinatorPublicationResult publish(
            const CoordinatorTransitionRecord& record) override {
            records.push_back(record);
            if (arm_failure) fail_next_payload_allocation = true;
            return {CoordinatorPublicationDisposition::Committed, {}};
        }
    } publication;
    struct ResetAllocationFailure {
        ~ResetAllocationFailure() { fail_next_payload_allocation = false; }
    } reset_failure;
    const auto initial_plan = plan(std::string(2U * payload_allocation_bytes, 'r'));
    LocalWorkflowCoordinator coordinator(initial_plan, publication);
    std::optional<ExecutionPlanRevision> successor;
    std::optional<CoordinatorPlanAdmission> admission;
    const WakeupObligationId obligation_id{"return-wakeup"};
    const WakeupDeliveryId delivery_id{"return-delivery"};
    const CoordinatorWorkAttemptId attempt_id{"return-attempt"};
    if (operation == ResultReturnOperation::Deliver) {
        REQUIRE(coordinator.register_wakeup(
                    expected(coordinator),
                    {obligation_id, LogicalWorkId{"sink-work"}, 1})
                    .disposition == CoordinatorOperationDisposition::Committed);
    } else if (operation == ResultReturnOperation::Successor) {
        successor.emplace(successor_plan(coordinator));
        admission.emplace(admission_for(coordinator, *successor));
    }
    const auto before_records = coordinator.committed_records().size();
    const auto cas = expected(coordinator);
    CoordinatorOperationResult result;
    bool threw = false;
    allocation_failure_injected = false;
    publication.arm_failure = true;
    try {
        switch (operation) {
            case ResultReturnOperation::Begin:
                result = coordinator.begin_work(
                    cas, LogicalWorkId{"source-work"}, attempt_id);
                break;
            case ResultReturnOperation::Deliver:
                result = coordinator.deliver_wakeup(cas, obligation_id, 1, delivery_id);
                break;
            case ResultReturnOperation::Successor:
                result = coordinator.publish_successor_plan(cas, *successor, *admission);
                break;
        }
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    const bool injected = allocation_failure_injected;
    fail_next_payload_allocation = false;
    publication.arm_failure = false;
    REQUIRE(publication.records.size() == before_records + 1U);
    REQUIRE(coordinator.committed_records().size() == before_records + 1U);
    REQUIRE(!coordinator.publication_uncertain());
    REQUIRE(coordinator.current_frontier_ref() ==
            coordinator.committed_records().back().successor_frontier_ref);
    REQUIRE(LocalWorkflowCoordinator::replay(initial_plan, coordinator.committed_records()));
    if (operation == ResultReturnOperation::Begin) {
        REQUIRE(work_state(coordinator, LogicalWorkId{"source-work"}).disposition ==
                LocalWorkDisposition::InFlight);
        const auto duplicate = coordinator.begin_work(
            expected(coordinator), LogicalWorkId{"source-work"}, attempt_id);
        REQUIRE(duplicate.disposition == CoordinatorOperationDisposition::Rejected);
        REQUIRE(duplicate.diagnostic == "duplicate work-attempt identity");
    } else if (operation == ResultReturnOperation::Deliver) {
        REQUIRE(coordinator.wakeup_obligations().empty());
        const auto duplicate = coordinator.deliver_wakeup(
            expected(coordinator), obligation_id, 1, delivery_id);
        REQUIRE(duplicate.disposition == CoordinatorOperationDisposition::Rejected);
        REQUIRE(duplicate.diagnostic == "duplicate wakeup delivery");
    } else {
        REQUIRE(coordinator.current_plan().ref() == successor->ref());
        REQUIRE(coordinator.current_frontier_ref().plan_ref == successor->ref());
    }
    if (threw || injected) {
        std::cerr << "committed result transport: threw=" << threw
                  << ", injected=" << injected << '\n';
    }
    REQUIRE(!threw);
    REQUIRE(!injected);
    REQUIRE(result.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(result.observed_plan_ref == cas.expected_plan_ref);
    REQUIRE(result.observed_frontier_ref == cas.expected_frontier_ref);
    REQUIRE(result.successor_frontier_ref ==
            std::optional<ExecutionFrontierRef>{coordinator.current_frontier_ref()});
}

}  // namespace

TEST_CASE("A8 begin returns committed result without payload copying") {
    require_committed_result_without_payload_copy(ResultReturnOperation::Begin);
}

TEST_CASE("A8 delivery returns committed result without payload copying") {
    require_committed_result_without_payload_copy(ResultReturnOperation::Deliver);
}

TEST_CASE("A8 successor returns committed result without payload copying") {
    require_committed_result_without_payload_copy(ResultReturnOperation::Successor);
}

int main() {
#if defined(_MSC_VER)
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    return adelia::test::run_all();
}
