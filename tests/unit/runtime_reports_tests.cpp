#include "test.hpp"

#include <adelia/runtime.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <type_traits>

namespace {
bool fail_allocations = false;
std::size_t failed_allocations = 0;
}

#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    if (fail_allocations) { ++failed_allocations; throw std::bad_alloc{}; }
    if (auto* value = std::malloc(size == 0 ? 1 : size)) return value;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void operator delete(void* value) noexcept { std::free(value); }
ADELIA_TEST_NOINLINE void operator delete(void* value, std::size_t) noexcept { std::free(value); }
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete[](void* value) noexcept { std::free(value); }
ADELIA_TEST_NOINLINE void operator delete[](void* value, std::size_t) noexcept { std::free(value); }
// Keep STL nothrow temporary buffers in the same allocation family.
ADELIA_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new(size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new[](size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void operator delete(void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete[](void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
#undef ADELIA_TEST_NOINLINE

using namespace adelia;

namespace {

static_assert(std::is_nothrow_move_constructible_v<RunReport>);
static_assert(noexcept(std::declval<DeterministicRuntime&>().run()));

class Behavior final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        const auto& bytes = input.delivered_messages.front().payload.bytes;
        if (!bytes.empty() && bytes.front() == static_cast<std::uint8_t>('x')) {
            fail_allocations = true;
            throw std::bad_alloc{};
        }
        if (!bytes.empty() && bytes.front() == static_cast<std::uint8_t>('r')) {
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "expected rejection", false});
        }
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

ValidatedSystemDefinition graph() {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back({NodeId{"node"}, "report.test", {}, SchemaId{"text"}, 1});
    definition.ports.push_back({PortId{"input"}, NodeId{"node"}, PortDirection::input,
                               SchemaId{"text"}, 1, false, false, false, false, true});
    auto result = GraphValidator{}.validate_definition(std::move(definition));
    REQUIRE(result);
    return result.take_value();
}

std::unique_ptr<DeterministicRuntime> runtime() {
    auto value = std::make_unique<DeterministicRuntime>(graph(), RuntimeInstanceId{"reports"},
                                                       std::make_shared<ManualClock>(0));
    REQUIRE(value->register_node({NodeId{"node"}, std::make_unique<Behavior>()},
                                 TypedPayload::from_string(SchemaId{"text"}, "", 1)));
    REQUIRE(value->seal());
    return value;
}

void submit(DeterministicRuntime& value, std::string text, LogicalTime time = 0) {
    SignalDraft draft;
    draft.destination = NodeId{"node"};
    draft.destination_port = PortId{"input"};
    draft.payload = TypedPayload::from_string(SchemaId{"text"}, text, 1);
    draft.deliver_at = time;
    REQUIRE(value.submit(std::move(draft)));
}

}  // namespace

TEST_CASE("run report distinguishes rejection, commit and future work") {
    auto value = runtime();
    submit(*value, "ok");
    submit(*value, "r");
    submit(*value, "later", 1000);
    auto report = value->run();
    REQUIRE(report.processed == 2U);
    REQUIRE(report.committed == 1U);
    REQUIRE(report.rejected == 1U);
    REQUIRE(report.last_rejection);
    REQUIRE(report.last_rejection->code == FailureCode::transition_rejected);
    REQUIRE(report.stop_reason == RunStopReason::FuturePending);
    REQUIRE(!report.operational_failure);
    REQUIRE(value->advance_time_to(1000));
    auto later = value->run();
    REQUIRE(later.processed == 1U);
    REQUIRE(later.committed == 1U);
    REQUIRE(later.stop_reason == RunStopReason::Idle);
}

TEST_CASE("run report covers zero exact and exhausted limits and pause") {
    auto value = runtime();
    REQUIRE(value->run(0).stop_reason == RunStopReason::Idle);
    submit(*value, "one");
    submit(*value, "two");
    REQUIRE(value->run(0).stop_reason == RunStopReason::StepLimit);
    REQUIRE(value->pause());
    const auto paused = value->run(1);
    REQUIRE(paused.stop_reason == RunStopReason::Paused);
    REQUIRE(paused.processed == 0U);
    REQUIRE(value->resume());
    const auto limited = value->run(1);
    REQUIRE(limited.stop_reason == RunStopReason::StepLimit);
    REQUIRE(limited.committed == 1U);
    const auto exact = value->run(1);
    REQUIRE(exact.stop_reason == RunStopReason::Idle);
    REQUIRE(exact.committed == 1U);
}

TEST_CASE("run preserves prior commit under persistent allocation failure without elision") {
    auto value = runtime();
    submit(*value, "first");
    submit(*value, "x");
    auto report = value->run();
    fail_allocations = false;
    REQUIRE(report.processed == 1U);
    REQUIRE(report.committed == 1U);
    REQUIRE(report.rejected == 0U);
    REQUIRE(report.stop_reason == RunStopReason::OperationalFailure);
    REQUIRE(report.current_step_uncertain);
    REQUIRE(report.operational_failure);
    REQUIRE(report.operational_failure->code == FailureCode::internal_error);
    REQUIRE(report.operational_failure->message().size() <= 192U);
    REQUIRE(!value->inspect_node(NodeId{"node"}));
}

TEST_CASE("narrow observations match complete inspection and page across appends") {
    auto value = runtime();
    submit(*value, "future", 1000);
    auto narrow = value->inspect_node(NodeId{"node"});
    auto full = value->inspect();
    REQUIRE(narrow && full);
    const auto* node = full.value().find_node(NodeId{"node"});
    REQUIRE(node);
    REQUIRE(narrow.value().state.state == node->state);
    REQUIRE(narrow.value().state.revision == node->revision);
    REQUIRE(narrow.value().state.perspective == node->perspective);
    REQUIRE(narrow.value().pending_signals.size() == 1U);
    REQUIRE(narrow.value().pending_signals.front().event_id ==
            full.value().pending_signals.front().event_id);
    auto first = value->read_journal(1, 1);
    REQUIRE(first);
    REQUIRE(first.value().records.size() == 1U);
    REQUIRE(first.value().next_sequence == 2U);
    submit(*value, "now");
    REQUIRE(value->run().committed == 1U);
    auto current = value->inspect();
    REQUIRE(current);
    std::vector<JournalRecord> paged = first.value().records;
    auto cursor = first.value().next_sequence;
    while (cursor < current.value().next_journal_sequence) {
        auto page = value->read_journal(cursor, 2);
        REQUIRE(page);
        REQUIRE(page.value().through_journal_sequence ==
                current.value().next_journal_sequence - 1U);
        REQUIRE(!page.value().records.empty());
        paged.insert(paged.end(), page.value().records.begin(), page.value().records.end());
        cursor = page.value().next_sequence;
    }
    REQUIRE(paged == current.value().journal_records);
    const auto empty = value->read_journal(cursor, 1);
    REQUIRE(empty);
    REQUIRE(empty.value().records.empty());
    REQUIRE(empty.value().next_sequence == cursor);
}

TEST_CASE("narrow observations reject invalid bounds and cursors without mutation") {
    auto value = runtime();
    const auto before = value->snapshot();
    REQUIRE(before);
    REQUIRE(!value->inspect_node(NodeId{"missing"}));
    REQUIRE(value->inspect_node(NodeId{"missing"}).error().code == FailureCode::not_found);
    REQUIRE(!value->inspect_node(NodeId{"node"}, 0));
    REQUIRE(!value->read_journal(0, 1));
    REQUIRE(!value->read_journal(1, 0));
    REQUIRE(!value->read_journal(1, 4097));
    REQUIRE(!value->read_journal(1, 1, 0));
    REQUIRE(!value->read_journal(before.value().next_journal_sequence + 1U, 1));
    const auto after = value->snapshot();
    REQUIRE(after);
    REQUIRE(before.value().journal_records == after.value().journal_records);
    REQUIRE(before.value().next_event_number == after.value().next_event_number);
}

TEST_CASE("narrow observations reject allocation failure and preserve runtime") {
    auto value = runtime();
    submit(*value, std::string(256, 'a'), 1000);
    bool threw = false;
    fail_allocations = true;
    try { (void)value->inspect_node(NodeId{"node"}); }
    catch (const std::bad_alloc&) { threw = true; }
    fail_allocations = false;
    REQUIRE(threw);
    REQUIRE(value->inspect_node(NodeId{"node"}));
    REQUIRE(value->advance_time_to(1000));
    REQUIRE(value->run().committed == 1U);
}

TEST_CASE("failure observations retain bounded diagnostics without allocation") {
    const Failure failure{FailureCode::transition_rejected, std::string(1000U, 'q'), false};
    fail_allocations = true;
    const FailureObservation observation{failure};
    fail_allocations = false;
    REQUIRE(observation.code == FailureCode::transition_rejected);
    REQUIRE(observation.message().size() == 192U);
    REQUIRE(observation.message_truncated);
}

TEST_CASE("narrow projections preserve future queue after compatible restore") {
    auto original = runtime();
    submit(*original, "later", 5000);
    const auto saved = original->snapshot();
    REQUIRE(saved);
    auto restored = runtime();
    REQUIRE(restored->restore(saved.value()));
    const auto projection = restored->inspect_node(NodeId{"node"});
    REQUIRE(projection);
    REQUIRE(projection.value().paused);
    REQUIRE(projection.value().pending_signals.size() == 1U);
    REQUIRE(projection.value().pending_signals.front().deliver_at == 5000);
    const auto page = restored->read_journal(1, 4096);
    REQUIRE(page);
    REQUIRE(page.value().records == saved.value().journal_records);
    REQUIRE(restored->resume());
    REQUIRE(restored->run().stop_reason == RunStopReason::FuturePending);
}

TEST_CASE("run and narrow observations reject callback reentrancy without poisoning outer work") {
    class Reentrant final : public INodeBehavior {
    public:
        Reentrant(const DeterministicRuntime& value, bool& guarded) : m_runtime(value), m_guarded(guarded) {}
        Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
            const auto node = m_runtime.inspect_node(NodeId{"node"});
            const auto journal = m_runtime.read_journal(1, 1);
            m_guarded = !node && !journal &&
                node.error().code == FailureCode::validation_failed &&
                journal.error().code == FailureCode::validation_failed;
            NodeTransitionOutput output;
            output.next_state = input.local_state;
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
    private:
        const DeterministicRuntime& m_runtime;
        bool& m_guarded;
    };
    bool guarded = false;
    DeterministicRuntime value{graph(), RuntimeInstanceId{"reentry"}, std::make_shared<ManualClock>(0)};
    REQUIRE(value.register_node({NodeId{"node"}, std::make_unique<Reentrant>(value, guarded)},
                                 TypedPayload::from_string(SchemaId{"text"}, "", 1)));
    REQUIRE(value.seal());
    submit(value, "ok");
    const auto report = value.run();
    REQUIRE(guarded);
    REQUIRE(report.committed == 1U);
    REQUIRE(value.inspect_node(NodeId{"node"}));
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string{argv[1]} == "--benchmark") {
        std::cout << "transitions,journal_records,inspect_us,inspect_node_us,read_page_us\n";
        for (const auto transitions : {100U, 1000U, 10000U}) {
            auto value = runtime();
            for (unsigned index = 0; index < transitions; ++index) {
                submit(*value, "sample");
                REQUIRE(value->run().committed == 1U);
            }
            std::size_t observed = 0;
            const auto measure = [&observed](auto function) {
                const auto begin = std::chrono::steady_clock::now();
                for (unsigned repeat = 0; repeat < 20U; ++repeat) observed += function();
                return std::chrono::duration<double, std::micro>(
                    std::chrono::steady_clock::now() - begin).count() / 20.0;
            };
            const auto full = measure([&] { auto r = value->inspect(); REQUIRE(r);
                                             return r.value().journal_records.size(); });
            const auto node = measure([&] { auto r = value->inspect_node(NodeId{"node"}); REQUIRE(r);
                                             return static_cast<std::size_t>(r.value().state.revision); });
            const auto page = measure([&] { auto r = value->read_journal(1, 16); REQUIRE(r);
                                             return r.value().records.size(); });
            const auto inspection = value->inspect();
            REQUIRE(inspection);
            std::cout << transitions << ',' << inspection.value().journal_records.size() << ','
                      << full << ',' << node << ',' << page << '\n';
            REQUIRE(observed != 0U);
        }
        return 0;
    }
    return adelia::test::run_all();
}
