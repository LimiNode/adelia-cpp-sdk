#pragma once

#include "graph_support.hpp"

#include <adelia/workflow.hpp>

#include <vector>

namespace guide {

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

struct RamPublication final : adelia::workflow::CoordinatorPublicationBoundary {
    std::vector<adelia::workflow::CoordinatorTransitionRecord> records;
    adelia::workflow::CoordinatorPublicationResult publish(
        const adelia::workflow::CoordinatorTransitionRecord& record) override {
        records.push_back(record);
        return {adelia::workflow::CoordinatorPublicationDisposition::Committed, "RAM only"};
    }
};

inline void committed(const adelia::workflow::CoordinatorOperationResult& result) {
    if (result.disposition != adelia::workflow::CoordinatorOperationDisposition::Committed) {
        throw std::runtime_error(result.diagnostic);
    }
}

inline adelia::workflow::CoordinatorWorkAttemptRef begin(
    adelia::workflow::LocalWorkflowCoordinator& coordinator,
    const adelia::workflow::LogicalWorkId& work, const char* attempt_id) {
    committed(coordinator.begin_work(coordinator.observe_preconditions(), work,
        adelia::workflow::CoordinatorWorkAttemptId{attempt_id}));
    const auto attempt = coordinator.current_attempt(work);
    require(attempt.has_value(), "committed begin has no current attempt");
    return *attempt;
}

}  // namespace guide
