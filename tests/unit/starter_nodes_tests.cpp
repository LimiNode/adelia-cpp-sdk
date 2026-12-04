#include "test.hpp"

#include <adelia/starter_nodes.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <type_traits>
#include <vector>

using namespace adelia;
using namespace adelia::starter_nodes;
using adelia::standard_nodes::ResourceBounds;

namespace {
thread_local bool allocation_armed = false;
thread_local bool allocation_injected = false;
thread_local std::size_t allocations_remaining = 0U;

struct AllocationFailure final {
    explicit AllocationFailure(std::size_t nth) {
        allocation_injected = false;
        allocations_remaining = nth;
        allocation_armed = true;
    }
    ~AllocationFailure() { allocation_armed = false; }
};

struct AtLeastTen {
    bool operator()(const int& value) const { return value >= 10; }
};

struct CopyOnlyPredicate {
    CopyOnlyPredicate() = default;
    CopyOnlyPredicate(const CopyOnlyPredicate&) = default;
    CopyOnlyPredicate(CopyOnlyPredicate&&) = delete;

    bool operator()(const int&) const { return true; }
};

struct ThrowingPredicate {
    enum class Mode { none, allocation, other };
    static Mode mode;

    ThrowingPredicate() = default;
    ThrowingPredicate(const ThrowingPredicate&) {
        if (mode == Mode::allocation) throw std::bad_alloc{};
        if (mode == Mode::other) throw 7;
    }
    ThrowingPredicate(ThrowingPredicate&&) {
        if (mode == Mode::allocation) throw std::bad_alloc{};
        if (mode == Mode::other) throw 7;
    }
    bool operator()(const int&) const { return true; }
};

ThrowingPredicate::Mode ThrowingPredicate::mode = ThrowingPredicate::Mode::none;
}  // namespace

#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define ADELIA_TEST_NOINLINE __declspec(noinline)
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    // Do not fault small MSVC Debug iterator proxies inside noexcept moves.
    if (allocation_armed && size >= 64U) {
        if (allocations_remaining == 0U) {
            allocation_injected = true;
            throw std::bad_alloc{};
        }
        --allocations_remaining;
    }
    if (auto* memory = std::malloc(size == 0U ? 1U : size)) return memory;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
#undef ADELIA_TEST_NOINLINE

template <typename T>
T checked(Result<T> result) {
    REQUIRE(result);
    return result.take_value();
}

TEST_CASE("rule router keeps unknown routes explicit") {
    auto router = checked(RuleRouter::create({{"build", "compile"}, {"test", "verify"}}));
    const auto matched = checked(router.evaluate("test"));
    REQUIRE(matched.disposition == RouterDisposition::matched);
    REQUIRE(matched.route == "verify");
    const auto unknown = checked(router.evaluate("deploy"));
    REQUIRE(unknown.disposition == RouterDisposition::unknown);
    REQUIRE(unknown.route.empty());
    REQUIRE((!RuleRouter::create({{"build", "compile"}, {"build", "other"}})));
    REQUIRE((!RuleRouter::create({{"build", "compile"}, {"test", "verify"}}, 1U)));
}

TEST_CASE("typed predicate router evaluates a value without dispatch") {
    auto router = checked(PredicateRouter<int, AtLeastTen>::create(AtLeastTen{}));
    REQUIRE(checked(router.evaluate(9)) == false);
    REQUIRE(checked(router.evaluate(10)) == true);
}

TEST_CASE("typed predicate router accepts named and const lvalue callables") {
    std::function<bool(const int&)> named = [](const int& value) {
        return value % 2 == 0;
    };
    const auto const_named = named;
    auto named_router = checked(
        PredicateRouter<int, std::function<bool(const int&)>>::create(named));
    auto const_router = checked(
        PredicateRouter<int, std::function<bool(const int&)>>::create(const_named));
    REQUIRE(checked(named_router.evaluate(4)));
    REQUIRE(!checked(named_router.evaluate(3)));
    REQUIRE(checked(const_router.evaluate(6)));
    REQUIRE(!checked(const_router.evaluate(5)));
}

TEST_CASE("typed predicate router accepts copy-only lvalue callables") {
    static_assert(std::is_copy_constructible_v<CopyOnlyPredicate>);
    static_assert(!std::is_move_constructible_v<CopyOnlyPredicate>);
    CopyOnlyPredicate predicate;
    auto router = checked(
        PredicateRouter<int, CopyOnlyPredicate>::create(predicate));
    REQUIRE(checked(router.evaluate(42)));
    const CopyOnlyPredicate const_predicate;
    auto const_router = checked(
        PredicateRouter<int, CopyOnlyPredicate>::create(const_predicate));
    REQUIRE(checked(const_router.evaluate(42)));
    auto temporary_router = checked(
        PredicateRouter<int, CopyOnlyPredicate>::create(CopyOnlyPredicate{}));
    REQUIRE(checked(temporary_router.evaluate(42)));
}

TEST_CASE("typed predicate router validates function and member pointers") {
    using Function = bool (*)(const int&);
    Function function = +[](const int& value) { return value >= 10; };
    auto router = checked(PredicateRouter<int, Function>::create(function));
    REQUIRE(checked(router.evaluate(10)));
    REQUIRE(!checked(router.evaluate(9)));
    const auto invalid = PredicateRouter<int, Function>::create(nullptr);
    REQUIRE(!invalid);
    REQUIRE(invalid.error().code == FailureCode::invalid_argument);

    struct Input { bool allowed; };
    using Member = bool Input::*;
    auto member_router = checked(PredicateRouter<Input, Member>::create(&Input::allowed));
    REQUIRE(checked(member_router.evaluate(Input{true})));
    REQUIRE(!checked(member_router.evaluate(Input{false})));
    const auto invalid_member = PredicateRouter<Input, Member>::create(nullptr);
    REQUIRE(!invalid_member);
    REQUIRE(invalid_member.error().code == FailureCode::invalid_argument);
}

TEST_CASE("typed predicate router reports construction failures") {
    ThrowingPredicate::mode = ThrowingPredicate::Mode::allocation;
    const auto allocation = PredicateRouter<int, ThrowingPredicate>::create(ThrowingPredicate{});
    REQUIRE(!allocation);
    REQUIRE(allocation.error().code == FailureCode::internal_error);
    REQUIRE(allocation.error().message.empty());

    ThrowingPredicate::mode = ThrowingPredicate::Mode::other;
    const auto other = PredicateRouter<int, ThrowingPredicate>::create(ThrowingPredicate{});
    REQUIRE(!other);
    REQUIRE(other.error().code == FailureCode::transition_rejected);
    REQUIRE(other.error().message.empty());

    ThrowingPredicate::mode = ThrowingPredicate::Mode::none;
}

TEST_CASE("ordered reducer distinguishes incomplete duplicate and order") {
    auto reducer = checked(OrderedReducer::create(
        {"left", "right"}, 2,
        [](const std::vector<std::string>& values) -> Result<std::string> {
            return Result<std::string>::success(values[0] + ":" + values[1]);
        }));
    const auto incomplete = checked(reducer.reduce({{"left", 0, "A"}}));
    REQUIRE(incomplete.disposition == ReducerDisposition::incomplete);
    const auto duplicate = checked(reducer.reduce({{"left", 0, "A"}, {"left", 0, "B"}}));
    REQUIRE(duplicate.disposition == ReducerDisposition::duplicate);
    const auto order = checked(reducer.reduce({{"left", 1, "A"}, {"right", 1, "B"}}));
    REQUIRE(order.disposition == ReducerDisposition::out_of_order);
    const auto complete = checked(reducer.reduce({{"right", 1, "B"}, {"left", 0, "A"}}));
    REQUIRE(complete.disposition == ReducerDisposition::complete);
    REQUIRE(complete.value == "A:B");
    const auto unknown = checked(reducer.reduce({{"other", 0, "X"}, {"right", 1, "B"}}));
    REQUIRE(unknown.disposition == ReducerDisposition::unknown_member);
}

TEST_CASE("hold gate exposes pending approval denial and stale decisions") {
    const auto gate = checked(HoldGate::create());
    const HoldRequest request{"req-1", 4, "payload"};
    REQUIRE(checked(gate.evaluate(request, std::nullopt)).disposition == HoldDisposition::pending);
    REQUIRE(checked(gate.evaluate(request, ApprovalDecision{"req-1", 4, false})).disposition == HoldDisposition::denied);
    REQUIRE(checked(gate.evaluate(request, ApprovalDecision{"req-1", 3, true})).disposition == HoldDisposition::stale);
    const auto released = checked(gate.evaluate(request, ApprovalDecision{"req-1", 4, true}));
    REQUIRE(released.disposition == HoldDisposition::released);
    REQUIRE(released.value == "payload");
    const auto bounded_gate = checked(HoldGate::create(ResourceBounds{4U}));
    REQUIRE((!bounded_gate.evaluate(HoldRequest{"long-request", 4, "x"}, std::nullopt)));
}

TEST_CASE("retry policy computes bounded local policy only") {
    const auto policy = checked(RetryPolicy::create(3, 2, 2, 5));
    const auto first = checked(policy.decide(1, RetryCause::transient_failure));
    REQUIRE(first.disposition == RetryDisposition::retry);
    REQUIRE(first.next_attempt == 2U);
    REQUIRE(first.delay_ticks == 2U);
    const auto second = checked(policy.decide(2, RetryCause::transient_failure));
    REQUIRE(second.delay_ticks == 4U);
    REQUIRE(checked(policy.decide(3, RetryCause::transient_failure)).disposition == RetryDisposition::exhausted);
    REQUIRE(checked(policy.decide(1, RetryCause::unknown_outcome)).disposition == RetryDisposition::stopped);
    REQUIRE((!policy.decide(0, RetryCause::transient_failure)));
    const auto flat = checked(RetryPolicy::create(
        std::numeric_limits<std::size_t>::max(), 1U, 1U,
        std::numeric_limits<std::uint64_t>::max()));
    REQUIRE(checked(flat.decide(std::numeric_limits<std::size_t>::max() - 1U,
                                RetryCause::transient_failure)).delay_ticks == 1U);
}

TEST_CASE("retrieval envelope preserves stale and duplicate distinctions") {
    const RetrievalRequest request{"r-1", "profile-1", 10, 2};
    auto stale = checked(validate_retrieval(
        request, {"r-1", "profile-1", 9, RetrievalDisposition::complete, {{"a", 0, "A"}}}));
    REQUIRE(stale.disposition == RetrievalDisposition::stale);
    const auto empty = checked(validate_retrieval(
        request, {"r-1", "profile-1", 10, RetrievalDisposition::complete, {}}));
    REQUIRE(empty.disposition == RetrievalDisposition::empty);
    REQUIRE((!validate_retrieval(
        request, {"r-1", "profile-1", 10, RetrievalDisposition::complete,
                  {{"a", 1, "A"}, {"a", 2, "B"}}})));
    REQUIRE((!validate_retrieval(
        {"r-1", "p", 10, 2},
        {"r-1", "p", 10, RetrievalDisposition::complete, {{"item-too-long", 0, "A"}}},
        ResourceBounds{4U})));
    REQUIRE((!validate_retrieval(
        request, {"r-1", "profile-1", 10, RetrievalDisposition::empty,
                  {{"a", 0, "A"}}})));
    const auto malformed_disposition = static_cast<RetrievalDisposition>(99);
    REQUIRE((!validate_retrieval(
        request, {"r-1", "profile-1", 10, malformed_disposition, {}})));
}

TEST_CASE("starter allocation failures preserve objects and use code-only diagnostics") {
    const std::string long_value(256U, 'x');
    const auto router = checked(RuleRouter::create({{long_value, long_value}}, 1U));
    const auto reducer = checked(OrderedReducer::create(
        {long_value}, 1U, [](const std::vector<std::string>& values) {
            return Result<std::string>::success(values.front());
        }));
    const auto gate = checked(HoldGate::create());
    const HoldRequest held{long_value, 1U, long_value};
    const std::optional<ApprovalDecision> approval{ApprovalDecision{long_value, 1U, true}};
    const std::vector<ReducerInput> contributions{{long_value, 0U, long_value}};
    const RetrievalRequest request{long_value, long_value, 1U, 1U};
    const std::vector<EffectRequest> effects{{long_value, long_value, 1U, long_value}};
    std::array<bool, 7U> witnessed{};

    for (std::size_t nth = 0U; nth != 8U; ++nth) {
        auto rules = std::vector<RouterRule>{{long_value, long_value}};
        auto members = std::vector<std::string>{long_value};
        ReducerFunction combine = [](const std::vector<std::string>& values) {
            return Result<std::string>::success(values.front());
        };
        auto response = RetrievalResponse{long_value, long_value, 1U,
            RetrievalDisposition::complete, {{long_value, 0U, long_value}}};
        const auto verify = [&witnessed](std::size_t operation, const auto& result) {
            if (allocation_injected) {
                witnessed[operation] = true;
                REQUIRE(!result);
                REQUIRE(result.error().code == FailureCode::internal_error);
                REQUIRE(result.error().message.empty());
            }
        };
        { AllocationFailure fault{nth}; verify(0U, RuleRouter::create(std::move(rules), 1U)); }
        { AllocationFailure fault{nth}; verify(1U, OrderedReducer::create(std::move(members), 1U, std::move(combine))); }
        { AllocationFailure fault{nth}; verify(2U, router.evaluate(long_value)); }
        { AllocationFailure fault{nth}; verify(3U, reducer.reduce(contributions)); }
        { AllocationFailure fault{nth}; verify(4U, gate.evaluate(held, approval)); }
        { AllocationFailure fault{nth}; verify(5U, validate_retrieval(request, std::move(response))); }
        { AllocationFailure fault{nth}; verify(6U, validate_effect_batch(effects, 1U, 1U)); }
    }
    for (const auto injected : witnessed) REQUIRE(injected);
    REQUIRE(checked(router.evaluate(long_value)).route == long_value);
    REQUIRE(checked(reducer.reduce(contributions)).value == long_value);
    REQUIRE(checked(gate.evaluate(held, approval)).value == long_value);
}

TEST_CASE("reducer callback errors and output bounds remain operation failures") {
    const auto throwing = checked(OrderedReducer::create({"a"}, 1U,
        [](const auto&) -> Result<std::string> { throw 7; }));
    const auto failure = throwing.reduce({{"a", 0U, "x"}});
    REQUIRE(!failure);
    REQUIRE(failure.error().code == FailureCode::transition_rejected);
    const auto bounded = checked(OrderedReducer::create({"a"}, 1U,
        [](const auto&) { return Result<std::string>::success("large"); }, ResourceBounds{4U}));
    const auto oversize = bounded.reduce({{"a", 0U, "x"}});
    REQUIRE(!oversize);
    REQUIRE(oversize.error().code == FailureCode::budget_exceeded);
}

TEST_CASE("effect boundary validates generation and duplicates without dispatch") {
    const std::vector<EffectRequest> requests{{"e-1", "filesystem.write", 7, "x"}};
    const auto admitted = checked(validate_effect_batch(requests, 7, 2));
    REQUIRE(admitted.disposition == EffectDisposition::admitted);
    REQUIRE(admitted.accepted == 1U);
    const auto stale = checked(validate_effect_batch({{"e-1", "filesystem.write", 6, "x"}}, 7, 2));
    REQUIRE(stale.disposition == EffectDisposition::stale_generation);
    const auto duplicate = checked(validate_effect_batch(
        {{"e-1", "filesystem.write", 7, "x"}, {"e-1", "filesystem.write", 7, "y"}}, 7, 2));
    REQUIRE(duplicate.disposition == EffectDisposition::duplicate);
    REQUIRE((!validate_effect_batch({{"e-1", "filesystem.write", 7, "x"}}, 7, 2,
                                    ResourceBounds{4U})));
}

int main() { return adelia::test::run_all(); }
