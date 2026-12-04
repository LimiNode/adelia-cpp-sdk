#include "provider_support.hpp"
#include "workflow_support.hpp"

#include <adelia/agent.hpp>

#include <iostream>

int main() try {
    using namespace adelia;
    using namespace adelia::workflow;
    using namespace guide;
    const auto definition = workflow_definition();
    const auto plan = workflow_plan(definition, "maintenance");
    RamPublication publication;
    LocalWorkflowCoordinator coordinator(plan, publication);
    const auto attempt = begin(coordinator, LogicalWorkId{"load-maintenance"}, "reindex-R1");
    const auto before_recall = coordinator.observe_preconditions();
    FakeProviderQueue<std::string> provider;
    PendingRequest maintenance{{attempt.id.value(), "maintenance", 1}, 6000};
    provider.enqueue({maintenance.binding, 5000, "reindex completed"});
    auto graph = make_text_runtime("maintenance-demo");

    FakeMemoryBackend memory;
    require(checked(memory.write({"demo", text("current index"), {}})).stored, "memory write failed");
    const auto recall_attempt = begin(coordinator, LogicalWorkId{"check-maintenance"}, "user-recall");
    const auto recall = checked(memory.recall({"demo", "current", 1})); // Host-side, while reindex is pending.
    require(recall.status == MemoryRecallStatus::matches && recall.matches.size() == 1, "recall blocked by reindex");
    submit(graph, "recall: " + recall.matches.front().content.as_string(), 200);
    run_one(graph, 200);
    require(state(graph) == "recall: current index", "recall result was not delivered");
    committed(coordinator.resolve_work(coordinator.observe_preconditions(), recall_attempt,
                                      LocalWorkResolution::CommittedCompleted));
    require(coordinator.resolve_work(before_recall, attempt, LocalWorkResolution::CommittedCompleted).disposition ==
            CoordinatorOperationDisposition::Stale, "stale frontier accepted");
    std::cout << "t=200 recall: current index\n";
    submit(graph, "heartbeat", 1000);
    run_one(graph, 1000);
    require(state(graph) == "heartbeat" && coordinator.current_attempt(attempt.work_id) == attempt,
            "heartbeat ended maintenance");
    std::cout << "t=1000 heartbeat; maintenance pending\n";
    require(provider.pop_ready(4999).empty(), "maintenance completed early");
    require(coordinator.find_work_state(attempt.work_id) != nullptr &&
            coordinator.find_work_state(attempt.work_id)->disposition == LocalWorkDisposition::InFlight,
            "maintenance left InFlight before result");
    const auto ready = provider.pop_ready(5000);
    require(ready.size() == 1 && accept(maintenance, ready.front(), 5000) == CompletionDisposition::Accepted,
            "maintenance result binding rejected");
    auto old_attempt = attempt;
    old_attempt.id = CoordinatorWorkAttemptId{"reindex-old"};
    require(coordinator.resolve_work(coordinator.observe_preconditions(), old_attempt,
            LocalWorkResolution::CommittedCompleted).disposition == CoordinatorOperationDisposition::Rejected,
            "old attempt accepted");
    committed(coordinator.resolve_work(coordinator.observe_preconditions(), attempt,
                                      LocalWorkResolution::CommittedCompleted));
    submit(graph, ready.front().result, 5000);
    run_one(graph, 5000);
    require(state(graph) == "reindex completed", "maintenance observation not delivered");
    require(coordinator.resolve_work(coordinator.observe_preconditions(), attempt,
            LocalWorkResolution::CommittedCompleted).disposition == CoordinatorOperationDisposition::Rejected,
            "duplicate maintenance completion accepted");
    std::cout << "t=5000 reindex completed; stale/old/duplicate attempts rejected\n";

    RamPublication cancelled_publication;
    LocalWorkflowCoordinator cancelled(workflow_plan(definition, "cancelled"), cancelled_publication);
    const auto cancelled_attempt = begin(cancelled, LogicalWorkId{"load-cancelled"}, "reindex-R2");
    PendingRequest cancelled_request{{cancelled_attempt.id.value(), "cancelled", 1}, 6000};
    provider.enqueue({cancelled_request.binding, 5000, "cancelled reindex completed"});
    // At virtual t=1000 the host cancels its local work, not a physical external effect.
    committed(cancelled.resolve_work(cancelled.observe_preconditions(), cancelled_attempt, LocalWorkResolution::Cancelled));
    cancelled_request.active = false;
    const auto after_cancel = provider.pop_ready(5000);
    require(after_cancel.size() == 1 &&
            accept(cancelled_request, after_cancel.front(), 5000) == CompletionDisposition::LateOrInactive,
            "cancelled provider completion accepted");
    const auto cancelled_head = cancelled.observe_preconditions();
    require(cancelled.resolve_work(cancelled_head, cancelled_attempt, LocalWorkResolution::CommittedCompleted).disposition ==
            CoordinatorOperationDisposition::Rejected, "cancelled attempt completed late");
    require(cancelled.find_work_state(cancelled_attempt.work_id) != nullptr &&
            cancelled.find_work_state(cancelled_attempt.work_id)->disposition == LocalWorkDisposition::Cancelled &&
            cancelled.committed_records().size() == 2, "late result changed cancelled projection");
    require(provider.dispatches() == 2, "maintenance redispatched unexpectedly");
    std::cout << "cancelled attempt: late completion rejected\n";
    // RAM publication is not durable storage; this fake performs no physical index swap.
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
