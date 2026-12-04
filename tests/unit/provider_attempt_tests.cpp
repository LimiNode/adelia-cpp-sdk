#include "test.hpp"

#include <adelia/integration.hpp>
#include <adelia/GraphBuilder.hpp>
#include <adelia/runtime.hpp>

#include <cstddef>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <memory>

using namespace adelia;
using namespace adelia::integration;

namespace {

thread_local bool fail_large_allocations = false;

struct AllocationFailureScope final {
    AllocationFailureScope() noexcept { fail_large_allocations = true; }
    ~AllocationFailureScope() { fail_large_allocations = false; }
};

ProviderAttemptRequest request() {
    return {"attempt-1", "completion", "prompt", 100, 7};
}

ProviderAttemptCompletion completion(ProviderAttemptOutcome outcome =
                                         ProviderAttemptOutcome::success) {
    return {"attempt-1", 7, 10, outcome, "answer"};
}

class RecordingNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::invalid_argument, "one message required", false});
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class LongDiagnosticError final : public std::exception {
public:
    const char* what() const noexcept override {
        return "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    }
};

}  // namespace

void* operator new(std::size_t size) {
    // Fail owned diagnostic/payload buffers, allowing MSVC Debug string proxies.
    if (fail_large_allocations && size >= 32U)
        throw std::bad_alloc{};
    if (void* memory = std::malloc(size == 0U ? 1U : size))
        return memory;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
// Keep standard-library nothrow buffers in the malloc/free test family.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return ::operator new[](size);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* memory, const std::nothrow_t&) noexcept {
    std::free(memory);
}
void operator delete[](void* memory, const std::nothrow_t&) noexcept {
    std::free(memory);
}

static_assert(!std::is_copy_constructible<ProviderAttempt>::value,
              "provider attempts must have one owning lifecycle");
static_assert(!std::is_copy_assignable<ProviderAttempt>::value,
              "provider attempts must have one owning lifecycle");
static_assert(!noexcept(std::declval<ProviderAttempt&>().cancel(0)),
              "cancel may allocate its failure diagnostic");
static_assert(!noexcept(std::declval<ProviderAttempt&>().expire(0)),
              "expire may allocate its failure diagnostic");

TEST_CASE("provider test nothrow allocation preserves fault injection") {
    void* scalar = ::operator new(64U, std::nothrow);
    void* array = ::operator new[](64U, std::nothrow);
    const bool allocated = scalar != nullptr && array != nullptr;
    ::operator delete(scalar, std::nothrow);
    ::operator delete[](array, std::nothrow);

    void* failed_scalar;
    void* failed_array;
    void* small_bookkeeping;
    {
        AllocationFailureScope fault;
        small_bookkeeping = ::operator new(1U, std::nothrow);
        failed_scalar = ::operator new(64U, std::nothrow);
        failed_array = ::operator new[](64U, std::nothrow);
    }
    ::operator delete(failed_scalar, std::nothrow);
    ::operator delete[](failed_array, std::nothrow);
    ::operator delete(small_bookkeeping, std::nothrow);
    REQUIRE(allocated);
    REQUIRE(small_bookkeeping != nullptr);
    REQUIRE(failed_scalar == nullptr);
    REQUIRE(failed_array == nullptr);
}

TEST_CASE("provider attempt retains completion when delivery is rejected") {
    std::size_t replay_count = 0;
    bool reject = true;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion& value) {
            ++replay_count;
            REQUIRE(value.payload == "answer");
            if (reject)
                return Result<void>::failure(
                    {FailureCode::mailbox_full, "runtime mailbox full", true});
            return Result<void>::success();
        });
    REQUIRE(created);
    auto attempt = created.take_value();

    const auto rejected = attempt.accept(completion(), 10);
    REQUIRE(rejected);
    REQUIRE(rejected.value().disposition == ProviderAttemptDisposition::accepted);
    REQUIRE(rejected.value().delivery == ProviderAttemptDeliveryState::rejected);
    REQUIRE(rejected.value().delivery_failure.has_value());
    REQUIRE(rejected.value().delivery_failure->code == FailureCode::mailbox_full);
    REQUIRE(rejected.value().delivery_failure->message == "runtime mailbox full");
    REQUIRE(attempt.state() == ProviderAttemptState::completed);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::rejected);
    REQUIRE(attempt.retained_completion() != nullptr);
    REQUIRE(attempt.retained_completion()->payload == "answer");
    REQUIRE(replay_count == 1U);

    reject = false;
    const auto delivered = attempt.deliver();
    REQUIRE(delivered &&
            delivered.value() == ProviderAttemptDeliveryState::delivered);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::delivered);
    REQUIRE(replay_count == 2U);
    const auto duplicate = attempt.accept(completion(), 11);
    REQUIRE(duplicate && duplicate.value() == ProviderAttemptDisposition::duplicate);
    REQUIRE(replay_count == 2U);
}

TEST_CASE("provider attempt does not retry an uncertain delivery") {
    std::size_t replay_count = 0;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion&) -> Result<void> {
            ++replay_count;
            throw std::runtime_error("delivery state unknown");
        });
    REQUIRE(created);
    auto attempt = created.take_value();

    const auto result = attempt.accept(completion(), 10);
    REQUIRE(result);
    REQUIRE(result.value().admitted());
    REQUIRE(result.value().delivery == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(result.value().delivery_failure.has_value());
    REQUIRE(result.value().delivery_failure->code == FailureCode::transition_rejected);
    REQUIRE(result.value().delivery_failure->message == "delivery state unknown");
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(attempt.retained_completion() != nullptr);
    const auto retry = attempt.deliver();
    REQUIRE(retry && retry.value() == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(replay_count == 1U);
}

TEST_CASE("provider attempt contains allocation failure from delivery hook") {
    std::size_t replay_count = 0;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion&) -> Result<void> {
            ++replay_count;
            throw std::bad_alloc{};
        });
    REQUIRE(created);
    auto attempt = created.take_value();

    const auto result = attempt.accept(completion(), 10);
    REQUIRE(result);
    REQUIRE(result.value().admitted());
    REQUIRE(result.value().delivery == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(attempt.retained_completion() != nullptr);
    REQUIRE(attempt.deliver() &&
            attempt.delivery_state() == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(replay_count == 1U);
}

TEST_CASE("provider attempt bounds callback diagnostics and survives allocation failure") {
    auto created = ProviderAttempt::create(
        request(), [](const ProviderAttemptCompletion&) -> Result<void> {
            throw LongDiagnosticError{};
        });
    REQUIRE(created);
    auto attempt = created.take_value();
    const auto result = attempt.accept(completion(), 10);
    REQUIRE(result);
    REQUIRE(result.value().admitted());
    REQUIRE(result.value().delivery == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::uncertain);

    auto allocation_fault = ProviderAttempt::create(
        request(), [](const ProviderAttemptCompletion&) -> Result<void> {
            // Arm the fault after completion retention, so only construction
            // of the callback-derived diagnostic is forced to fail.
            fail_large_allocations = true;
            throw LongDiagnosticError{};
        });
    REQUIRE(allocation_fault);
    auto faulted = allocation_fault.take_value();
    const auto fallback = faulted.accept(completion(), 10);
    fail_large_allocations = false;
    REQUIRE(fallback);
    REQUIRE(fallback.value().admitted());
    REQUIRE(fallback.value().delivery == ProviderAttemptDeliveryState::uncertain);
    REQUIRE(fallback.value().delivery_failure.has_value());
    REQUIRE(fallback.value().delivery_failure->code == FailureCode::transition_rejected);
    REQUIRE(fallback.value().delivery_failure->message.empty());
    REQUIRE(faulted.delivery_state() == ProviderAttemptDeliveryState::uncertain);
}

TEST_CASE("provider attempt preserves pending state when completion retention allocates") {
    auto created = ProviderAttempt::create(request());
    REQUIRE(created);
    auto attempt = created.take_value();
    auto observed = completion();
    observed.payload = std::string(1024U, 'x');

    Result<ProviderAttemptAcceptance> rejected = [&] {
        AllocationFailureScope fault;
        return attempt.accept(observed, 10);
    }();

    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::internal_error);
    REQUIRE(attempt.pending());
    REQUIRE(attempt.retained_completion() == nullptr);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::none);
}

TEST_CASE("provider attempt cancel and expire error paths preserve state under allocation faults") {
    auto created = ProviderAttempt::create(request());
    REQUIRE(created);
    auto attempt = created.take_value();

    Result<void> cancel_result = Result<void>::success();
    Result<void> expire_result = Result<void>::success();
    {
        AllocationFailureScope fault;
        cancel_result = attempt.cancel(-1);
        expire_result = attempt.expire(0);
    }
    REQUIRE(!cancel_result);
    REQUIRE(cancel_result.error().code == FailureCode::internal_error);
    REQUIRE(!expire_result);
    REQUIRE(expire_result.error().code == FailureCode::internal_error);
    REQUIRE(attempt.pending());

    REQUIRE(attempt.cancel(50));
    Result<void> duplicate_cancel = Result<void>::success();
    Result<void> duplicate_expire = Result<void>::success();
    {
        AllocationFailureScope fault;
        duplicate_cancel = attempt.cancel(50);
        duplicate_expire = attempt.expire(100);
    }
    REQUIRE(!duplicate_cancel);
    REQUIRE(duplicate_cancel.error().code == FailureCode::internal_error);
    REQUIRE(!duplicate_expire);
    REQUIRE(duplicate_expire.error().code == FailureCode::internal_error);
    REQUIRE(attempt.state() == ProviderAttemptState::cancelled);
}

TEST_CASE("provider attempt keeps delivery diagnostics separate from admission") {
    auto created = ProviderAttempt::create(
        request(), [](const ProviderAttemptCompletion&) {
            return Result<void>::failure(
                {FailureCode::mailbox_full, std::string(512U, 'x'), true});
        });
    REQUIRE(created);
    auto attempt = created.take_value();

    const auto accepted = attempt.accept(completion(), 10);
    REQUIRE(accepted && accepted.value().admitted());
    REQUIRE(accepted.value().delivery == ProviderAttemptDeliveryState::rejected);
    REQUIRE(accepted.value().delivery_failure.has_value());
    REQUIRE(accepted.value().delivery_failure->code == FailureCode::mailbox_full);
    REQUIRE(accepted.value().delivery_failure->message.size() == 256U);

    const auto retry = attempt.deliver();
    REQUIRE(!retry);
    REQUIRE(retry.error().code == FailureCode::mailbox_full);
    REQUIRE(retry.error().message.size() == 256U);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::rejected);
}

TEST_CASE("provider attempt retains completion across real runtime admission rejection") {
    GraphBuilder graph;
    const auto text = graph.add_schema({SchemaId{"provider.text"}, 1});
    REQUIRE(text);
    const auto node = graph.add_node(NodeId{"sink"}, {"sink", text.value()});
    REQUIRE(node);
    const auto input = graph.add_input(node.value(), "input", text.value(), true);
    REQUIRE(input);
    auto definition = graph.build();
    REQUIRE(definition);
    DeterministicRuntime runtime(definition.take_value(), RuntimeInstanceId{"provider-test"},
                                 std::make_shared<ManualClock>(0));
    REQUIRE(runtime.register_node({node.value().id(), std::make_unique<RecordingNode>()},
                                  TypedPayload::from_string(SchemaId{"provider.text"}, ""), 1U));
    REQUIRE(runtime.seal());

    SignalDraft fill;
    fill.destination = node.value().id();
    fill.destination_port = input.value().id();
    fill.payload = TypedPayload::from_string(SchemaId{"provider.text"}, "fill");
    REQUIRE(runtime.submit(std::move(fill)));

    std::size_t provider_calls = 1U; // The external provider returned once.
    std::size_t delivery_calls = 0U;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion& value) {
            ++delivery_calls;
            SignalDraft ingress;
            ingress.destination = node.value().id();
            ingress.destination_port = input.value().id();
            ingress.payload = TypedPayload::from_string(
                SchemaId{"provider.text"}, value.payload);
            auto admitted = runtime.submit(std::move(ingress));
            if (!admitted) return Result<void>::failure(admitted.error());
            return Result<void>::success();
        });
    REQUIRE(created);
    auto attempt = created.take_value();
    const auto rejected = attempt.accept(completion(), 10);
    REQUIRE(rejected);
    REQUIRE(rejected.value().admitted());
    REQUIRE(rejected.value().delivery == ProviderAttemptDeliveryState::rejected);
    REQUIRE(attempt.retained_completion() != nullptr);
    REQUIRE(provider_calls == 1U);
    REQUIRE(delivery_calls == 1U);

    const auto first_run = runtime.run();
    REQUIRE(first_run.committed == 1U);
    const auto delivered = attempt.deliver();
    REQUIRE(delivered && delivered.value() == ProviderAttemptDeliveryState::delivered);
    REQUIRE(delivery_calls == 2U);
    REQUIRE(provider_calls == 1U);
    const auto second_run = runtime.run();
    REQUIRE(second_run.committed == 1U);
}

TEST_CASE("provider attempt accepts one bounded completion and rejects stale time") {
    std::size_t replay_count = 0;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion& value) {
            ++replay_count;
            REQUIRE(value.payload == "answer");
            return Result<void>::success();
        });
    REQUIRE(created);
    auto attempt = created.take_value();

    const auto invalid_time = attempt.accept(completion(), -1);
    REQUIRE(!invalid_time);
    REQUIRE(invalid_time.error().code == FailureCode::invalid_argument);

    const auto early = attempt.accept(completion(), 9);
    REQUIRE(early && early.value() == ProviderAttemptDisposition::not_ready);
    REQUIRE(attempt.pending());

    auto wrong = completion();
    wrong.generation = 8;
    const auto stale = attempt.accept(wrong, 10);
    REQUIRE(stale && stale.value() == ProviderAttemptDisposition::wrong_binding);
    REQUIRE(attempt.pending());

    const auto backwards = attempt.accept(completion(), 9);
    REQUIRE(!backwards);
    REQUIRE(backwards.error().code == FailureCode::invalid_argument);
    REQUIRE(attempt.pending());

    const auto accepted = attempt.accept(completion(), 10);
    REQUIRE(accepted && accepted.value() == ProviderAttemptDisposition::accepted);
    REQUIRE(attempt.state() == ProviderAttemptState::completed);
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::delivered);
    REQUIRE(replay_count == 1U);

    const auto duplicate = attempt.accept(completion(), 11);
    REQUIRE(duplicate && duplicate.value() == ProviderAttemptDisposition::duplicate);
    REQUIRE(replay_count == 1U);
}

TEST_CASE("provider attempt rejects invalid outcomes before mutation") {
    std::size_t replay_count = 0;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion&) {
            ++replay_count;
            return Result<void>::success();
        });
    REQUIRE(created);
    auto attempt = created.take_value();
    auto invalid = completion();
    invalid.outcome = static_cast<ProviderAttemptOutcome>(999);

    const auto first = attempt.accept(invalid, 10);
    REQUIRE(!first);
    REQUIRE(first.error().code == FailureCode::invalid_argument);
    REQUIRE(attempt.pending());
    REQUIRE(attempt.delivery_state() == ProviderAttemptDeliveryState::none);
    REQUIRE(replay_count == 0U);

    const auto second = attempt.accept(invalid, 11);
    REQUIRE(!second);
    REQUIRE(attempt.pending());
    REQUIRE(replay_count == 0U);
}

TEST_CASE("provider attempt defines moved-from ownership") {
    auto created = ProviderAttempt::create(request());
    REQUIRE(created);
    auto source = created.take_value();
    auto target = std::move(source);
    REQUIRE(source.state() == ProviderAttemptState::moved_from);
    REQUIRE(!source.pending());
    const auto moved_accept = source.accept(completion(), 10);
    REQUIRE(moved_accept &&
            moved_accept.value() == ProviderAttemptDisposition::moved_from);
    REQUIRE(target.pending());
}

TEST_CASE("provider attempt rejects late completion and preserves cancellation distinction") {
    auto late = ProviderAttempt::create(request());
    REQUIRE(late);
    auto expired = late.take_value();
    const auto result = expired.accept(completion(), 100);
    REQUIRE(result && result.value() == ProviderAttemptDisposition::late);
    REQUIRE(expired.state() == ProviderAttemptState::expired);

    auto not_ready_before_deadline = completion();
    not_ready_before_deadline.ready_at = 200;
    auto deadline = ProviderAttempt::create(request());
    REQUIRE(deadline);
    auto deadline_attempt = deadline.take_value();
    const auto at_deadline = deadline_attempt.accept(not_ready_before_deadline, 100);
    REQUIRE(at_deadline && at_deadline.value() == ProviderAttemptDisposition::late);
    REQUIRE(deadline_attempt.state() == ProviderAttemptState::expired);

    auto cancelled = ProviderAttempt::create(request());
    REQUIRE(cancelled);
    auto attempt = cancelled.take_value();
    REQUIRE(attempt.cancel(50));
    REQUIRE(attempt.state() == ProviderAttemptState::cancelled);
    const auto result_after_cancel = attempt.accept(completion(), 50);
    REQUIRE(result_after_cancel &&
            result_after_cancel.value() == ProviderAttemptDisposition::cancelled);
}

TEST_CASE("provider attempt reentrancy cannot invoke delivery twice") {
    std::size_t replay_count = 0;
    ProviderAttempt* current = nullptr;
    bool nested_failed = false;
    auto created = ProviderAttempt::create(
        request(), [&](const ProviderAttemptCompletion&) {
            ++replay_count;
            const auto nested = current->deliver();
            nested_failed = !nested &&
                            nested.error().code == FailureCode::transition_rejected;
            return Result<void>::success();
        });
    REQUIRE(created);
    auto attempt = created.take_value();
    current = &attempt;
    const auto accepted = attempt.accept(completion(), 10);
    REQUIRE(accepted && accepted.value() == ProviderAttemptDisposition::accepted);
    REQUIRE(nested_failed);
    REQUIRE(replay_count == 1U);
}

TEST_CASE("provider attempt move transfers ownership and marks source moved_from") {
    auto created = ProviderAttempt::create(request());
    REQUIRE(created);
    auto source = created.take_value();
    auto moved = std::move(source);
    REQUIRE(source.state() == ProviderAttemptState::moved_from);
    REQUIRE(!source.pending());
    const auto source_result = source.accept(completion(), 10);
    REQUIRE(source_result &&
            source_result.value() == ProviderAttemptDisposition::moved_from);
    const auto moved_result = moved.accept(completion(), 10);
    REQUIRE(moved_result &&
            moved_result.value() == ProviderAttemptDisposition::accepted);

    auto replacement = ProviderAttempt::create(request());
    REQUIRE(replacement);
    source = replacement.take_value();
    REQUIRE(source.pending());
}

TEST_CASE("provider completion diagnostics distinguish identity and payload limits") {
    auto bounded_request = request();
    bounded_request.payload.clear();
    auto created = ProviderAttempt::create(
        std::move(bounded_request), {}, ProviderAttemptLimits{16, 4});
    REQUIRE(created);
    auto attempt = created.take_value();

    for (const auto& id : {std::string{}, std::string(17, 'i')}) {
        auto value = completion();
        value.attempt_id = id;
        value.payload.clear();
        const auto rejected = attempt.accept(value, 10);
        REQUIRE(!rejected);
        REQUIRE(rejected.error().code == FailureCode::invalid_argument);
        REQUIRE(rejected.error().message == "provider completion identity is invalid");
        REQUIRE(attempt.pending());
        REQUIRE(attempt.retained_completion() == nullptr);
    }
    auto oversized = completion();
    oversized.payload = "12345";
    const auto rejected = attempt.accept(oversized, 10);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::budget_exceeded);
    REQUIRE(rejected.error().message == "provider completion payload exceeds its bound");
    REQUIRE(attempt.pending());

    auto valid = completion();
    valid.payload = "1234";
    valid.ready_at = 1;
    const auto accepted = attempt.accept(valid, 1);
    REQUIRE(accepted && accepted.value().admitted());
}

TEST_CASE("provider attempt validates bounded requests before retaining them") {
    auto bad = request();
    bad.attempt_id.clear();
    auto invalid = ProviderAttempt::create(std::move(bad));
    REQUIRE(!invalid);
    REQUIRE(invalid.error().code == FailureCode::invalid_argument);

    auto bounded = request();
    bounded.payload = "12345";
    const auto limited = ProviderAttempt::create(
        std::move(bounded), {}, ProviderAttemptLimits{64, 4});
    REQUIRE(!limited);
    REQUIRE(limited.error().code == FailureCode::budget_exceeded);
}

int main() { return adelia::test::run_all(); }
