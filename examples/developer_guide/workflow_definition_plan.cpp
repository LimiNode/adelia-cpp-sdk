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
