#include "provider_support.hpp"

#include <adelia/agent.hpp>

#include <iostream>

int main() try {
    using namespace adelia;
    using namespace guide;
    FakeMemoryBackend memory;
    const auto written = checked(memory.write({"demo", text("temperature: 22 C"), {}}));
    require(written.stored, "fake memory write failed");
    FakeProviderQueue<MemoryRecallResult> provider;
    std::vector<PendingRequest> pending;
    std::vector<std::pair<LogicalTime, std::string>> recorded_ingress;
    auto graph = make_text_runtime("recall-demo");
    std::size_t searches = 0;

    for (int scenario = 0; scenario < 3; ++scenario) {
        const LogicalTime due = 100 + scenario * 100;
        pending.push_back({{"recall-" + std::to_string(scenario + 1), "demo", 1}, 1000});
        const auto& request = pending.back();
        memory.set_available(scenario != 2);
        // The application calls the backend; a transition receives only the recorded result.
        const auto result = checked(memory.recall({request.binding.scope, scenario == 1 ? "absent" : "temperature", 10}));
        ++searches;
        provider.enqueue({request.binding, due, result});
    }
    // All three searches were dispatched at t=0, with virtual delays of 100, 200 and 300 ms.
    for (int scenario = 0; scenario < 3; ++scenario) {
        const LogicalTime due = 100 + scenario * 100;
        auto& request = pending.at(static_cast<std::size_t>(scenario));
        require(provider.pop_ready(due - 1).empty(), "recall completed early");
        auto ready = provider.pop_ready(due);
        require(ready.size() == 1, "missing recall completion");
        auto wrong_scope = ready.front();
        wrong_scope.binding.scope = "another-user";
        require(accept(request, wrong_scope, due) == CompletionDisposition::WrongBinding,
                "cross-scope recall accepted");
        auto old_generation = ready.front();
        old_generation.binding.generation = 0;
        require(accept(request, old_generation, due) == CompletionDisposition::WrongBinding,
                "old recall generation accepted");
        PendingRequest expired{request.binding, due};
        require(accept(expired, ready.front(), due) == CompletionDisposition::LateOrInactive,
                "expired recall accepted");
        require(accept(request, ready.front(), due) == CompletionDisposition::Accepted, "recall result rejected");
        require(accept(request, ready.front(), due) == CompletionDisposition::LateOrInactive, "recall reused");
        const auto& recalled = ready.front().result;
        std::string observation;
        if (scenario == 0) {
            require(recalled.status == MemoryRecallStatus::matches && recalled.matches.size() == 1,
                    "expected one match");
            require(recalled.matches.front().scope == request.binding.scope &&
                    recalled.matches.front().id == written.id, "incorrect matching record");
            observation = "matches: " + recalled.matches.front().content.as_string();
        } else {
            const auto expected = scenario == 1 ? MemoryRecallStatus::no_matches : MemoryRecallStatus::backend_unavailable;
            require(recalled.status == expected && recalled.matches.empty(), "empty/unavailable fabricated a match");
            observation = scenario == 1 ? "no_matches" : "backend_unavailable";
        }
        const auto ingress = request.binding.request_id + ": " + observation;
        recorded_ingress.emplace_back(due, ingress);
        submit(graph, ingress, due);
        run_one(graph, due);
        require(state(graph) == ingress, "recall ingress was not committed");
        std::cout << "t=" << due << ' ' << observation << '\n';
    }
    const auto final_state = state(graph);
    graph.runtime.reset();
    auto replay = make_text_runtime("recall-demo");
    for (const auto& input : recorded_ingress) {
        submit(replay, input.second, input.first);
        run_one(replay, input.first);
        require(state(replay) == input.second, "recorded recall trace changed");
    }
    require(state(replay) == final_state && searches == 3 && provider.dispatches() == 3,
            "recorded input replay repeated search");
    std::cout << "recorded ingress replayed; backend searches=3\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
