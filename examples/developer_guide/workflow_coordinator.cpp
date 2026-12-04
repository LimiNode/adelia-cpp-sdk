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
