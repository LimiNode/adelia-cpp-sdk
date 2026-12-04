#include "test.hpp"

#include <adelia/workflow.hpp>
#include <adelia/workflow/detail/diagnostic_mapping.hpp>

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

using namespace adelia;
using namespace adelia::workflow;

namespace {

static_assert(std::is_copy_constructible_v<WorkflowDefinition>);
static_assert(!std::is_copy_assignable_v<WorkflowDefinition>);
static_assert(std::is_copy_constructible_v<ExecutionPlanRevision>);
static_assert(!std::is_copy_assignable_v<ExecutionPlanRevision>);
static_assert(!std::is_same_v<NodeId, WorkflowNodeId>);
static_assert(!std::is_same_v<PortId, WorkflowPortId>);

bool has_code(const std::vector<WorkflowDiagnostic>& diagnostics,
              WorkflowDiagnosticCode code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [code](const WorkflowDiagnostic& diagnostic) {
                           return diagnostic.code == code;
                       });
}

WorkflowDefinitionDraft chain_definition() {
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{"workflow"}, 1};
    draft.schemas.push_back({SchemaId{"text"}, 1});
    draft.nodes = {
        {WorkflowNodeId{"source"}, "source", SchemaId{"text"}, 1},
        {WorkflowNodeId{"process"}, "process", SchemaId{"text"}, 1},
        {WorkflowNodeId{"sink"}, "sink", SchemaId{"text"}, 1}};
    draft.ports = {
        {WorkflowPortId{"source-out"}, WorkflowNodeId{"source"},
         PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"process-in"}, WorkflowNodeId{"process"},
         PortDirection::input, SchemaId{"text"}, 1, true},
        {WorkflowPortId{"process-out"}, WorkflowNodeId{"process"},
         PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"sink-in"}, WorkflowNodeId{"sink"},
         PortDirection::input, SchemaId{"text"}, 1, true}};
    draft.links = {
        {WorkflowLinkId{"source-process"}, WorkflowPortId{"source-out"},
         WorkflowPortId{"process-in"}},
        {WorkflowLinkId{"process-sink"}, WorkflowPortId{"process-out"},
         WorkflowPortId{"sink-in"}}};
    draft.entry_nodes = {WorkflowNodeId{"source"}};
    draft.terminal_nodes = {WorkflowNodeId{"sink"}};
    draft.required_nodes = {WorkflowNodeId{"source"},
                            WorkflowNodeId{"process"},
                            WorkflowNodeId{"sink"}};
    draft.input_cardinality = {
        {WorkflowPortId{"process-in"}, 1, 1},
        {WorkflowPortId{"sink-in"}, 1, 1}};
    return draft;
}

WorkflowDefinition validated_chain() {
    auto result = WorkflowIrValidator{}.validate_definition(chain_definition());
    REQUIRE(result);
    return std::move(*result.value);
}

ExecutionPlanDraft initial_plan() {
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 0};
    draft.definition_ref = {WorkflowDefinitionId{"workflow"}, 1};
    draft.basis_frontier_ref =
        {WorkflowRunId{"run"}, draft.ref, 0};
    draft.work = {
        {LogicalWorkId{"work-source"}, WorkflowNodeId{"source"}, true},
        {LogicalWorkId{"work-process"}, WorkflowNodeId{"process"}, true},
        {LogicalWorkId{"work-sink"}, WorkflowNodeId{"sink"}, true}};
    draft.dependencies = {
        {LogicalDependencyId{"dep-source-process"},
         LogicalWorkId{"work-source"}, LogicalWorkId{"work-process"}},
        {LogicalDependencyId{"dep-process-sink"},
         LogicalWorkId{"work-process"}, LogicalWorkId{"work-sink"}}};
    draft.entry_work = {LogicalWorkId{"work-source"}};
    draft.terminal_work = {LogicalWorkId{"work-sink"}};
    return draft;
}

WorkflowDefinitionDraft cyclic_definition(bool bounded) {
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{"cyclic-workflow"}, 1};
    draft.schemas.push_back({SchemaId{"text"}, 1});
    draft.nodes = {
        {WorkflowNodeId{"a"}, "step", SchemaId{"text"}, 1},
        {WorkflowNodeId{"b"}, "step", SchemaId{"text"}, 1},
        {WorkflowNodeId{"end"}, "terminal", SchemaId{"text"}, 1}};
    draft.ports = {
        {WorkflowPortId{"a-in"}, WorkflowNodeId{"a"}, PortDirection::input,
         SchemaId{"text"}, 1, true},
        {WorkflowPortId{"a-out"}, WorkflowNodeId{"a"}, PortDirection::output,
         SchemaId{"text"}, 1, false},
        {WorkflowPortId{"b-in"}, WorkflowNodeId{"b"}, PortDirection::input,
         SchemaId{"text"}, 1, true},
        {WorkflowPortId{"b-out"}, WorkflowNodeId{"b"}, PortDirection::output,
         SchemaId{"text"}, 1, false},
        {WorkflowPortId{"end-in"}, WorkflowNodeId{"end"},
         PortDirection::input, SchemaId{"text"}, 1, true}};
    draft.links = {
        {WorkflowLinkId{"a-b"}, WorkflowPortId{"a-out"},
         WorkflowPortId{"b-in"}},
        {WorkflowLinkId{"b-a"}, WorkflowPortId{"b-out"},
         WorkflowPortId{"a-in"}},
        {WorkflowLinkId{"b-end"}, WorkflowPortId{"b-out"},
         WorkflowPortId{"end-in"}}};
    draft.entry_nodes = {WorkflowNodeId{"a"}};
    draft.terminal_nodes = {WorkflowNodeId{"end"}};
    draft.required_nodes = {WorkflowNodeId{"a"}, WorkflowNodeId{"b"},
                            WorkflowNodeId{"end"}};
    if (bounded) {
        draft.cycle_constraints.push_back(
            {CycleConstraintId{"loop"},
             {WorkflowNodeId{"a"}, WorkflowNodeId{"b"}}, 3});
    }
    return draft;
}

WorkflowDefinitionDraft two_cycle_definition() {
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{"two-cycles"}, 1};
    draft.schemas.push_back({SchemaId{"text"}, 1});
    for (const auto& id : {"a", "b", "c", "d", "end"}) {
        draft.nodes.push_back(
            {WorkflowNodeId{id}, id == std::string{"end"} ? "terminal" : "step",
             SchemaId{"text"}, 1});
    }
    for (const auto& id : {"a", "b", "c", "d"}) {
        draft.ports.push_back({WorkflowPortId{std::string{id} + "-in"},
                               WorkflowNodeId{id}, PortDirection::input,
                               SchemaId{"text"}, 1, true});
        draft.ports.push_back({WorkflowPortId{std::string{id} + "-out"},
                               WorkflowNodeId{id}, PortDirection::output,
                               SchemaId{"text"}, 1, false});
    }
    draft.ports.push_back({WorkflowPortId{"end-in"}, WorkflowNodeId{"end"},
                           PortDirection::input, SchemaId{"text"}, 1, true});
    const auto link = [&](const char* source, const char* destination) {
        draft.links.push_back({
            WorkflowLinkId{std::string{source} + "-" + destination},
            WorkflowPortId{std::string{source} + "-out"},
            WorkflowPortId{std::string{destination} + "-in"}});
    };
    link("a", "b");
    link("b", "a");
    link("b", "c");
    link("c", "d");
    link("d", "c");
    link("d", "end");
    draft.entry_nodes = {WorkflowNodeId{"a"}};
    draft.terminal_nodes = {WorkflowNodeId{"end"}};
    draft.required_nodes = {WorkflowNodeId{"a"}, WorkflowNodeId{"b"},
                            WorkflowNodeId{"c"}, WorkflowNodeId{"d"},
                            WorkflowNodeId{"end"}};
    draft.cycle_constraints = {
        {CycleConstraintId{"ab"},
         {WorkflowNodeId{"a"}, WorkflowNodeId{"b"}}, 3},
        {CycleConstraintId{"cd"},
         {WorkflowNodeId{"c"}, WorkflowNodeId{"d"}}, 5}};
    return draft;
}

WorkflowDefinitionDraft stress_definition(std::size_t count, bool cycle) {
    WorkflowDefinitionDraft draft;
    draft.ref = {WorkflowDefinitionId{cycle ? "stress-cycle" : "stress-chain"},
                 1};
    draft.schemas.push_back({SchemaId{"text"}, 1});
    for (std::size_t index = 0; index < count; ++index) {
        const auto id = std::to_string(index);
        draft.nodes.push_back({WorkflowNodeId{id}, "step", SchemaId{"text"}, 1});
        if (cycle || index != 0) {
            draft.ports.push_back({WorkflowPortId{id + "-in"},
                                   WorkflowNodeId{id}, PortDirection::input,
                                   SchemaId{"text"}, 1, true});
            draft.input_cardinality.push_back(
                {WorkflowPortId{id + "-in"}, 1, 1});
        }
        if (cycle || index + 1 < count) {
            draft.ports.push_back({WorkflowPortId{id + "-out"},
                                   WorkflowNodeId{id}, PortDirection::output,
                                   SchemaId{"text"}, 1, false});
        }
        draft.required_nodes.push_back(WorkflowNodeId{id});
    }
    for (std::size_t index = 0; index + 1 < count; ++index) {
        draft.links.push_back({
            WorkflowLinkId{std::to_string(index) + "-" +
                           std::to_string(index + 1)},
            WorkflowPortId{std::to_string(index) + "-out"},
            WorkflowPortId{std::to_string(index + 1) + "-in"}});
    }
    if (cycle) {
        draft.links.push_back({WorkflowLinkId{"cycle-close"},
                               WorkflowPortId{std::to_string(count - 1) + "-out"},
                               WorkflowPortId{"0-in"}});
        std::vector<WorkflowNodeId> members;
        for (std::size_t index = 0; index < count; ++index) {
            members.emplace_back(std::to_string(index));
        }
        draft.cycle_constraints.push_back(
            {CycleConstraintId{"stress"}, std::move(members), 2});
    }
    draft.entry_nodes = {WorkflowNodeId{"0"}};
    draft.terminal_nodes = {WorkflowNodeId{std::to_string(count - 1)}};
    return draft;
}

}  // namespace

TEST_CASE("A8 IR validates and normalizes workflow definition and plan") {
    auto definition_result =
        WorkflowIrValidator{}.validate_definition(chain_definition());
    REQUIRE(definition_result);
    const auto& definition = *definition_result.value;
    REQUIRE((definition.ref() ==
             WorkflowDefinitionRef{WorkflowDefinitionId{"workflow"}, 1}));
    REQUIRE(!definition.canonical_bytes().empty());

    auto plan_result =
        WorkflowIrValidator{}.validate_plan(initial_plan(), definition);
    REQUIRE(plan_result);
    const auto& plan = *plan_result.value;
    REQUIRE((plan.ref() == ExecutionPlanRef{
                               WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 0}));
    REQUIRE(!plan.predecessor_plan_ref());
    REQUIRE((plan.basis_frontier_ref() ==
             ExecutionFrontierRef{WorkflowRunId{"run"}, plan.ref(), 0}));
    REQUIRE(!plan.canonical_bytes().empty());

    auto successor = initial_plan();
    const auto predecessor = successor.ref;
    successor.ref.revision = 1;
    successor.predecessor_plan_ref = predecessor;
    successor.basis_frontier_ref =
        {WorkflowRunId{"run"}, predecessor, 5};
    const auto successor_result =
        WorkflowIrValidator{}.validate_plan(std::move(successor), definition);
    REQUIRE(successor_result);
    REQUIRE(successor_result.value->predecessor_plan_ref());
    REQUIRE(*successor_result.value->predecessor_plan_ref() == predecessor);
    REQUIRE(successor_result.value->basis_frontier_ref().revision == 5);
}

TEST_CASE("A8 IR preserves canonical values under input permutation") {
    auto first_definition = chain_definition();
    auto second_definition = first_definition;
    std::reverse(second_definition.schemas.begin(),
                 second_definition.schemas.end());
    std::reverse(second_definition.nodes.begin(),
                 second_definition.nodes.end());
    std::reverse(second_definition.ports.begin(),
                 second_definition.ports.end());
    std::reverse(second_definition.links.begin(),
                 second_definition.links.end());
    std::reverse(second_definition.required_nodes.begin(),
                 second_definition.required_nodes.end());
    std::reverse(second_definition.input_cardinality.begin(),
                 second_definition.input_cardinality.end());
    const auto first =
        WorkflowIrValidator{}.validate_definition(std::move(first_definition));
    const auto second =
        WorkflowIrValidator{}.validate_definition(std::move(second_definition));
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(first.value->canonical_bytes() == second.value->canonical_bytes());

    auto first_plan = initial_plan();
    auto second_plan = first_plan;
    std::reverse(second_plan.work.begin(), second_plan.work.end());
    std::reverse(second_plan.dependencies.begin(), second_plan.dependencies.end());
    const auto plan_a =
        WorkflowIrValidator{}.validate_plan(std::move(first_plan), *first.value);
    const auto plan_b =
        WorkflowIrValidator{}.validate_plan(std::move(second_plan), *first.value);
    REQUIRE(plan_a);
    REQUIRE(plan_b);
    REQUIRE(plan_a.value->canonical_bytes() == plan_b.value->canonical_bytes());
}

TEST_CASE("A8 IR diagnoses duplicate identities deterministically") {
    auto first = chain_definition();
    first.nodes.push_back(first.nodes.front());
    first.entry_nodes.push_back(WorkflowNodeId{"missing-entry"});
    first.ports.back().schema = SchemaId{"unknown-schema"};
    auto second = first;
    std::reverse(second.nodes.begin(), second.nodes.end());
    std::reverse(second.ports.begin(), second.ports.end());
    std::reverse(second.links.begin(), second.links.end());
    std::reverse(second.entry_nodes.begin(), second.entry_nodes.end());
    const auto result_a = WorkflowIrValidator{}.validate_definition(first);
    const auto result_b = WorkflowIrValidator{}.validate_definition(second);
    REQUIRE(!result_a);
    REQUIRE(!result_b);
    REQUIRE(has_code(result_a.diagnostics, WorkflowDiagnosticCode::duplicate_node));
    REQUIRE(has_code(result_a.diagnostics, WorkflowDiagnosticCode::missing_node));
    REQUIRE(has_code(result_a.diagnostics, WorkflowDiagnosticCode::unknown_schema));
    REQUIRE(result_a.diagnostics == result_b.diagnostics);

    auto plan = initial_plan();
    plan.work.push_back(plan.work.front());
    const auto plan_result =
        WorkflowIrValidator{}.validate_plan(plan, validated_chain());
    REQUIRE(!plan_result);
    REQUIRE(has_code(plan_result.diagnostics, WorkflowDiagnosticCode::duplicate_work));
}

TEST_CASE("A8 IR rejects missing references and incompatible ports") {
    auto missing = chain_definition();
    missing.entry_nodes.push_back(WorkflowNodeId{"missing"});
    const auto missing_result =
        WorkflowIrValidator{}.validate_definition(std::move(missing));
    REQUIRE(!missing_result);
    REQUIRE(has_code(missing_result.diagnostics, WorkflowDiagnosticCode::missing_node));

    auto incompatible = chain_definition();
    incompatible.ports.back().schema = SchemaId{"other"};
    const auto incompatible_result =
        WorkflowIrValidator{}.validate_definition(std::move(incompatible));
    REQUIRE(!incompatible_result);
    REQUIRE(has_code(incompatible_result.diagnostics,
                     WorkflowDiagnosticCode::unknown_schema));
    REQUIRE(has_code(incompatible_result.diagnostics,
                     WorkflowDiagnosticCode::schema_mismatch));

    auto plan = initial_plan();
    plan.dependencies.front().predecessor = LogicalWorkId{"missing"};
    const auto plan_result =
        WorkflowIrValidator{}.validate_plan(std::move(plan), validated_chain());
    REQUIRE(!plan_result);
    REQUIRE(has_code(plan_result.diagnostics,
                     WorkflowDiagnosticCode::missing_reference));
}

TEST_CASE("A8 IR rejects cardinality violations") {
    auto definition = chain_definition();
    definition.input_cardinality.back().minimum = 0;
    definition.input_cardinality.back().maximum = 0;
    const auto result =
        WorkflowIrValidator{}.validate_definition(std::move(definition));
    REQUIRE(!result);
    REQUIRE(has_code(result.diagnostics,
                     WorkflowDiagnosticCode::cardinality_violation));
}

TEST_CASE("A8 IR rejects unreachable mandatory nodes") {
    auto definition = chain_definition();
    definition.nodes.push_back(
        {WorkflowNodeId{"orphan"}, "step", SchemaId{"text"}, 1});
    definition.required_nodes.push_back(WorkflowNodeId{"orphan"});
    const auto result =
        WorkflowIrValidator{}.validate_definition(std::move(definition));
    REQUIRE(!result);
    REQUIRE(has_code(result.diagnostics,
                     WorkflowDiagnosticCode::unreachable_required_node));
    REQUIRE(has_code(result.diagnostics,
                     WorkflowDiagnosticCode::no_terminal_path));

    auto plan = initial_plan();
    plan.work[1].required = false;
    const auto plan_result =
        WorkflowIrValidator{}.validate_plan(std::move(plan), validated_chain());
    REQUIRE(!plan_result);
    REQUIRE(has_code(plan_result.diagnostics,
                     WorkflowDiagnosticCode::missing_reference));
}

TEST_CASE("A8 IR requires explicit bounded workflow and plan cycles") {
    const auto unbounded =
        WorkflowIrValidator{}.validate_definition(cyclic_definition(false));
    REQUIRE(!unbounded);
    REQUIRE(has_code(unbounded.diagnostics,
                     WorkflowDiagnosticCode::unbounded_cycle));

    const auto bounded =
        WorkflowIrValidator{}.validate_definition(cyclic_definition(true));
    REQUIRE(bounded);
    ExecutionPlanDraft plan;
    plan.ref = {WorkflowRunId{"run"}, ExecutionPlanId{"cycle-plan"}, 0};
    plan.definition_ref = bounded.value->ref();
    plan.basis_frontier_ref = {WorkflowRunId{"run"}, plan.ref, 0};
    plan.work = {{LogicalWorkId{"wa"}, WorkflowNodeId{"a"}, true},
                 {LogicalWorkId{"wb"}, WorkflowNodeId{"b"}, true},
                 {LogicalWorkId{"wend"}, WorkflowNodeId{"end"}, true}};
    plan.dependencies = {
        {LogicalDependencyId{"a-b"}, LogicalWorkId{"wa"}, LogicalWorkId{"wb"}},
        {LogicalDependencyId{"b-a"}, LogicalWorkId{"wb"}, LogicalWorkId{"wa"}},
        {LogicalDependencyId{"b-end"}, LogicalWorkId{"wb"},
         LogicalWorkId{"wend"}}};
    plan.entry_work = {LogicalWorkId{"wa"}};
    plan.terminal_work = {LogicalWorkId{"wend"}};
    const auto unbounded_plan =
        WorkflowIrValidator{}.validate_plan(plan, *bounded.value);
    REQUIRE(!unbounded_plan);
    REQUIRE(has_code(unbounded_plan.diagnostics,
                     WorkflowDiagnosticCode::unbounded_cycle));
    plan.cycle_constraints.push_back(
        {CycleConstraintId{"loop"},
         {LogicalWorkId{"wa"}, LogicalWorkId{"wb"}}, 3});
    REQUIRE(WorkflowIrValidator{}.validate_plan(plan, *bounded.value));
}

TEST_CASE("A8 IR rejects foreign plan frontier and invalid revision sequence") {
    const auto definition = validated_chain();
    auto foreign_definition = initial_plan();
    foreign_definition.definition_ref.revision = 2;
    const auto definition_result =
        WorkflowIrValidator{}.validate_plan(foreign_definition, definition);
    REQUIRE(!definition_result);
    REQUIRE(has_code(definition_result.diagnostics,
                     WorkflowDiagnosticCode::foreign_definition));

    auto foreign_run = initial_plan();
    foreign_run.basis_frontier_ref.run_id = WorkflowRunId{"other-run"};
    const auto run_result =
        WorkflowIrValidator{}.validate_plan(foreign_run, definition);
    REQUIRE(!run_result);
    REQUIRE(has_code(run_result.diagnostics, WorkflowDiagnosticCode::foreign_run));

    auto foreign_plan = initial_plan();
    foreign_plan.basis_frontier_ref.plan_ref.plan_id =
        ExecutionPlanId{"other-plan"};
    const auto plan_result =
        WorkflowIrValidator{}.validate_plan(foreign_plan, definition);
    REQUIRE(!plan_result);
    REQUIRE(has_code(plan_result.diagnostics, WorkflowDiagnosticCode::foreign_plan));
    REQUIRE(has_code(plan_result.diagnostics,
                     WorkflowDiagnosticCode::foreign_frontier));

    auto skipped_revision = initial_plan();
    skipped_revision.ref.revision = 2;
    skipped_revision.predecessor_plan_ref =
        ExecutionPlanRef{WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 0};
    skipped_revision.basis_frontier_ref =
        {WorkflowRunId{"run"}, *skipped_revision.predecessor_plan_ref, 4};
    const auto sequence_result =
        WorkflowIrValidator{}.validate_plan(skipped_revision, definition);
    REQUIRE(!sequence_result);
    REQUIRE(has_code(sequence_result.diagnostics,
                     WorkflowDiagnosticCode::invalid_revision_sequence));
}

TEST_CASE("A8 IR validates typed future CAS operands without performing CAS") {
    const ExecutionPlanRef plan{
        WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 4};
    ExecutionPlanPreconditions valid{
        plan, ExecutionFrontierRef{WorkflowRunId{"run"}, plan, 9}};
    REQUIRE(WorkflowIrValidator{}.validate_preconditions(valid).empty());

    auto foreign = valid;
    foreign.expected_frontier_ref.run_id = WorkflowRunId{"other-run"};
    foreign.expected_frontier_ref.plan_ref.plan_id =
        ExecutionPlanId{"other-plan"};
    const auto diagnostics =
        WorkflowIrValidator{}.validate_preconditions(foreign);
    REQUIRE(has_code(diagnostics, WorkflowDiagnosticCode::foreign_run));
    REQUIRE(has_code(diagnostics, WorkflowDiagnosticCode::foreign_plan));
    REQUIRE(has_code(diagnostics, WorkflowDiagnosticCode::foreign_frontier));
}

TEST_CASE("A8 IR rejects duplicate bounds for one cycle component") {
    auto duplicate = cyclic_definition(true);
    duplicate.cycle_constraints.push_back(
        {CycleConstraintId{"second-bound"},
         {WorkflowNodeId{"a"}, WorkflowNodeId{"b"}}, 100});
    const auto duplicate_result =
        WorkflowIrValidator{}.validate_definition(std::move(duplicate));
    REQUIRE(!duplicate_result);
    REQUIRE(has_code(duplicate_result.diagnostics,
                     WorkflowDiagnosticCode::duplicate_cycle_component_constraint));

    const auto independent =
        WorkflowIrValidator{}.validate_definition(two_cycle_definition());
    REQUIRE(independent);
}

TEST_CASE("A8 IR requires initial plans to preserve required dependencies") {
    const auto definition = validated_chain();
    auto missing = initial_plan();
    missing.dependencies.erase(missing.dependencies.begin());
    const auto result =
        WorkflowIrValidator{}.validate_plan(std::move(missing), definition);
    REQUIRE(!result);
    REQUIRE(has_code(result.diagnostics,
                     WorkflowDiagnosticCode::missing_required_dependency));

}

TEST_CASE("A8 IR defines witness semantics for repeated logical work") {
    const auto definition = validated_chain();
    auto fan_out = initial_plan();
    fan_out.work.push_back(
        {LogicalWorkId{"work-process-2"}, WorkflowNodeId{"process"}, true});
    fan_out.dependencies.push_back(
        {LogicalDependencyId{"dep-source-process-2"},
         LogicalWorkId{"work-source"}, LogicalWorkId{"work-process-2"}});
    fan_out.dependencies.push_back(
        {LogicalDependencyId{"dep-process-2-sink"},
         LogicalWorkId{"work-process-2"}, LogicalWorkId{"work-sink"}});
    // The revision-zero rule requires a witness edge between each pair of
    // represented definition-node groups. It intentionally does not require
    // a Cartesian product of all repeated LogicalWork instances.
    REQUIRE(WorkflowIrValidator{}.validate_plan(std::move(fan_out), definition));

    auto incomplete = initial_plan();
    incomplete.work.push_back(
        {LogicalWorkId{"work-process-2"}, WorkflowNodeId{"process"}, true});
    incomplete.dependencies.push_back(
        {LogicalDependencyId{"dep-source-process-2"},
         LogicalWorkId{"work-source"}, LogicalWorkId{"work-process-2"}});
    const auto result =
        WorkflowIrValidator{}.validate_plan(std::move(incomplete), definition);
    REQUIRE(!result);
    REQUIRE(has_code(result.diagnostics,
                     WorkflowDiagnosticCode::no_terminal_path));
}

TEST_CASE("A8 IR diagnoses terminal and optional dead-end projections") {
    auto isolated_terminal = chain_definition();
    isolated_terminal.nodes.push_back(
        {WorkflowNodeId{"isolated-terminal"}, "terminal", SchemaId{"text"}, 1});
    isolated_terminal.terminal_nodes.push_back(
        WorkflowNodeId{"isolated-terminal"});
    const auto terminal_result =
        WorkflowIrValidator{}.validate_definition(std::move(isolated_terminal));
    REQUIRE(!terminal_result);
    REQUIRE(has_code(terminal_result.diagnostics,
                     WorkflowDiagnosticCode::unreachable_terminal));

    auto optional_branch = chain_definition();
    optional_branch.nodes.push_back(
        {WorkflowNodeId{"optional-branch"}, "step", SchemaId{"text"}, 1});
    optional_branch.ports.push_back(
        {WorkflowPortId{"optional-in"}, WorkflowNodeId{"optional-branch"},
         PortDirection::input, SchemaId{"text"}, 1, true});
    optional_branch.links.push_back(
        {WorkflowLinkId{"source-optional"}, WorkflowPortId{"source-out"},
         WorkflowPortId{"optional-in"}});
    const auto branch_result =
        WorkflowIrValidator{}.validate_definition(std::move(optional_branch));
    REQUIRE(!branch_result);
    REQUIRE(has_code(branch_result.diagnostics,
                     WorkflowDiagnosticCode::no_terminal_path));

    auto optional_work_definition = chain_definition();
    optional_work_definition.nodes.push_back(
        {WorkflowNodeId{"inactive"}, "step", SchemaId{"text"}, 1});
    const auto definition_result = WorkflowIrValidator{}.validate_definition(
        std::move(optional_work_definition));
    REQUIRE(definition_result);
    auto plan = initial_plan();
    plan.work.push_back(
        {LogicalWorkId{"inactive-work"}, WorkflowNodeId{"inactive"}, false});
    const auto plan_result =
        WorkflowIrValidator{}.validate_plan(std::move(plan), *definition_result.value);
    REQUIRE(!plan_result);
    REQUIRE(has_code(plan_result.diagnostics,
                     WorkflowDiagnosticCode::unreachable_work));
}

TEST_CASE("A8 IR computes SCCs without recursion on large graphs") {
    const auto chain =
        WorkflowIrValidator{}.validate_definition(stress_definition(1024, false));
    REQUIRE(chain);
    const auto cycle =
        WorkflowIrValidator{}.validate_definition(stress_definition(512, true));
    REQUIRE(cycle);
}

TEST_CASE("A8 IR exposes a typed unknown graph-issue diagnostic") {
    REQUIRE(std::string(to_string(WorkflowDiagnosticCode::unknown_graph_issue)) ==
            "unknown_graph_issue");
}

TEST_CASE("A8 IR maps unknown graph issue values fail closed") {
    using GraphIssueUnderlying = std::underlying_type_t<GraphIssueCode>;
    const auto unknown = static_cast<GraphIssueCode>(
        std::numeric_limits<GraphIssueUnderlying>::max());

    REQUIRE(ir_detail::map_graph_issue_code(unknown) ==
            WorkflowDiagnosticCode::unknown_graph_issue);
    REQUIRE(ir_detail::map_graph_issue_code(GraphIssueCode::duplicate_node) ==
            WorkflowDiagnosticCode::duplicate_node);
    REQUIRE(ir_detail::map_graph_issue_code(
                GraphIssueCode::invalid_schema_version) ==
            WorkflowDiagnosticCode::invalid_revision);
}

int main() { return adelia::test::run_all(); }
