#include "graph_support.hpp"

#include <iostream>

int main() try {
    auto graph = guide::make_text_runtime("logical-time");
    guide::submit(graph, "heartbeat", 1000);
    guide::submit(graph, "search complete", 5000);
    guide::require(graph.runtime->run().stop_reason == adelia::RunStopReason::FuturePending, "expected future work");
    std::cout << "t=0: job submitted\n";
    guide::checked(graph.runtime->advance_time_to(1000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "heartbeat", "heartbeat blocked");
    std::cout << "t=1000: heartbeat processed\n";
    guide::checked(graph.runtime->advance_time_to(4999));
    guide::require(graph.runtime->run().processed == 0U, "completion delivered early");
    std::cout << "t=4999: search still pending\n";
    guide::checked(graph.runtime->advance_time_to(5000));
    guide::require(graph.runtime->run().committed == 1U && guide::state(graph) == "search complete", "completion missing");
    std::cout << "t=5000: search result accepted\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
