#include "graph_support.hpp"

#include <iostream>

int main() try {
    using adelia::RunStopReason;
    auto graph = guide::make_text_runtime("run-report", true);
    guide::submit(graph, "accepted");
    guide::submit(graph, "reject");
    guide::submit(graph, "future", 1000);
    const auto zero = graph.runtime->run(0);
    guide::require(zero.processed == 0U && zero.stop_reason == RunStopReason::StepLimit, "zero budget changed work");
    const auto first = graph.runtime->run(1);
    guide::require(first.committed == 1U && first.stop_reason == RunStopReason::StepLimit, "first bounded step failed");
    const auto rejected = graph.runtime->run(1);
    guide::require(rejected.processed == 1U && rejected.committed == 0U && rejected.rejected == 1U &&
        rejected.last_rejection && rejected.stop_reason == RunStopReason::FuturePending, "rejection hidden as success");
    guide::require(guide::state(graph) == "accepted", "rejection committed state");
    std::cout << "processed=2 committed=1 rejected=1 stop=FuturePending\n";
    guide::checked(graph.runtime->pause());
    guide::checked(graph.runtime->advance_time_to(1000));
    guide::require(graph.runtime->run().stop_reason == RunStopReason::Paused, "paused run executed");
    guide::checked(graph.runtime->resume());
    const auto future = graph.runtime->run(1);
    guide::require(future.committed == 1U && future.stop_reason == RunStopReason::Idle, "exact final limit is not idle");
    std::cout << "future committed after resume; admission was not completion\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
