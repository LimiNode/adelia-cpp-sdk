#include "graph_support.hpp"

#include <iostream>

int main() try {
    using namespace adelia;
    std::size_t calls = 0;
    auto original = guide::make_text_runtime("snapshot", false, &calls);
    guide::submit(original, "hello");
    guide::submit(original, "future", 5000);
    guide::require(original.runtime->run().committed == 1U, "initial transition missing");
    const auto checkpoint = guide::checked(original.runtime->snapshot());
    const auto before = guide::checked(original.runtime->inspect());
    const auto played = guide::checked(original.runtime->replay(checkpoint, ReplayMode::playback));
    guide::require(calls == 1U, "playback invoked callback");
    guide::require(semantic_journal(before.journal_records) == semantic_journal(played.frame.journal_records),
                   "playback semantic trace differs");
    guide::require(guide::state(original) == "hello", "playback mutated live state");
    auto page = guide::checked(original.runtime->read_journal(1, 2));
    std::size_t records = page.records.size();
    while (!page.records.empty()) {
        page = guide::checked(original.runtime->read_journal(page.next_sequence, 2));
        records += page.records.size();
    }
    guide::require(records == before.journal_records.size(), "journal pagination lost records");
    original.runtime.reset(); // Transfer continuing ownership; never run both histories.
    auto restored = guide::make_text_runtime("snapshot", false, &calls);
    guide::checked(restored.runtime->restore(checkpoint));
    guide::require(restored.runtime->run().stop_reason == RunStopReason::Paused, "restore must remain paused");
    const auto restored_frame = guide::checked(restored.runtime->inspect());
    guide::require(semantic_journal(restored_frame.journal_records) == semantic_journal(played.frame.journal_records),
                   "restored trace differs from playback");
    guide::require(restored_frame.pending_signals.size() == 1U, "future queue lost on restore");
    guide::checked(restored.runtime->resume());
    guide::checked(restored.runtime->advance_time_to(4999));
    guide::require(restored.runtime->run().processed == 0U, "restored future delivered early");
    guide::checked(restored.runtime->advance_time_to(5000));
    guide::require(restored.runtime->run().committed == 1U && guide::state(restored) == "future", "restore did not continue");
    guide::require(calls == 2U, "completed callback repeated during restore");
    std::cout << "playback callbacks=0; semantic traces equal; future queue resumed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
