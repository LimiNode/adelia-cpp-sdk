#include "scenario.hpp"

#include <iostream>
#include <memory>

int main() {
    using namespace adelia;

    const auto make_runtime = []() -> std::unique_ptr<DeterministicRuntime> {
        auto definition = example::validated_dialogue_definition();
        if (!definition) return nullptr;
        auto runtime = std::make_unique<DeterministicRuntime>(
            definition.take_value(), RuntimeInstanceId{"static-dialogue-replay"},
            std::make_shared<ManualClock>(100));
        if (!example::register_dialogue_nodes(*runtime) || !runtime->seal()) {
            return nullptr;
        }
        return runtime;
    };

    auto runtime = make_runtime();
    if (!runtime) {
        std::cerr << "runtime preparation failed\n";
        return 1;
    }

    const auto initial_snapshot = runtime->snapshot();
    if (!initial_snapshot) {
        std::cerr << initial_snapshot.error().message << '\n';
        return 1;
    }

    if (!example::send_user_text(*runtime, "remember:sky=cobalt") ||
        !runtime->run_until_idle() ||
        !example::send_user_text(*runtime, "sky") ||
        !runtime->run_until_idle()) {
        std::cerr << "dialogue execution failed\n";
        return 1;
    }

    const auto first_response = example::facade_response(*runtime);
    const auto first_inspection = runtime->inspect();
    if (!first_inspection) {
        std::cerr << first_inspection.error().message << '\n';
        return 1;
    }
    const auto first_journal =
        semantic_journal(first_inspection.value().journal_records);

    auto replayed = make_runtime();
    if (!replayed || !replayed->restore(initial_snapshot.value())) {
        std::cerr << "dialogue replay failed\n";
        return 1;
    }
    replayed->resume();
    if (!example::send_user_text(*replayed, "remember:sky=cobalt") ||
        !replayed->run_until_idle() ||
        !example::send_user_text(*replayed, "sky") ||
        !replayed->run_until_idle()) {
        std::cerr << "dialogue replay failed\n";
        return 1;
    }

    const auto replay_response = example::facade_response(*replayed);
    const auto replay_inspection = replayed->inspect();
    if (!replay_inspection) {
        std::cerr << replay_inspection.error().message << '\n';
        return 1;
    }
    const auto replay_journal =
        semantic_journal(replay_inspection.value().journal_records);
    const bool deterministic =
        first_response == replay_response && first_journal == replay_journal;

    std::cout << "response: " << replay_response << '\n'
              << "journal records: "
              << replay_inspection.value().journal_records.size() << '\n'
              << "deterministic replay: "
              << (deterministic ? "yes" : "no") << '\n';
    return deterministic ? 0 : 2;
}
