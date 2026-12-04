#include "test.hpp"

#include <adelia/core.hpp>

#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

using namespace adelia;

namespace {

// Ignore small Debug iterator proxies inside noexcept standard-library moves.
thread_local bool allocation_armed = false;
thread_local bool allocation_injected = false;
thread_local std::size_t allocation_size_to_fail = 0;

struct AllocationFailure final {
    explicit AllocationFailure(std::size_t exact_size = 0) {
        allocation_injected = false;
        allocation_size_to_fail = exact_size;
        allocation_armed = true;
    }
    ~AllocationFailure() {
        allocation_armed = false;
        allocation_size_to_fail = 0;
    }
};

struct PayloadException {};

struct ThrowingPayload {
    int value;
    inline static bool throw_copy_construct = false;
    inline static bool throw_move_construct = false;
    inline static bool throw_copy_assign = false;
    inline static bool throw_move_assign = false;

    explicit ThrowingPayload(int initial) : value(initial) {}
    ThrowingPayload(const ThrowingPayload& other) : value(other.value) {
        if (throw_copy_construct) throw PayloadException{};
    }
    ThrowingPayload(ThrowingPayload&& other) : value(other.value) {
        if (throw_move_construct) throw PayloadException{};
        other.value = -1;
    }
    ThrowingPayload& operator=(const ThrowingPayload& other) {
        if (throw_copy_assign) throw PayloadException{};
        value = other.value;
        return *this;
    }
    ThrowingPayload& operator=(ThrowingPayload&& other) {
        if (throw_move_assign) throw PayloadException{};
        value = other.value;
        other.value = -1;
        return *this;
    }
};

struct PayloadFailure final {
    explicit PayloadFailure(bool construction, bool move) {
        ThrowingPayload::throw_copy_construct = construction && !move;
        ThrowingPayload::throw_move_construct = construction && move;
        ThrowingPayload::throw_copy_assign = !construction && !move;
        ThrowingPayload::throw_move_assign = !construction && move;
    }
    ~PayloadFailure() {
        ThrowingPayload::throw_copy_construct = false;
        ThrowingPayload::throw_move_construct = false;
        ThrowingPayload::throw_copy_assign = false;
        ThrowingPayload::throw_move_assign = false;
    }
};

struct CopyOnly {
    CopyOnly() = default;
    CopyOnly(const CopyOnly&) = default;
    CopyOnly& operator=(const CopyOnly&) = default;
    CopyOnly(CopyOnly&&) = delete;
    CopyOnly& operator=(CopyOnly&&) = delete;
};

struct NonAssignable {
    NonAssignable() = default;
    NonAssignable(const NonAssignable&) = default;
    NonAssignable(NonAssignable&&) = default;
    NonAssignable& operator=(const NonAssignable&) = delete;
    NonAssignable& operator=(NonAssignable&&) = delete;
};

template <typename T>
constexpr bool matching_traits() {
    using R = Result<T>;
    using O = std::optional<T>;
    return std::is_copy_constructible_v<R> == std::is_copy_constructible_v<O> &&
           std::is_move_constructible_v<R> == std::is_move_constructible_v<O> &&
           std::is_copy_assignable_v<R> == std::is_copy_assignable_v<O> &&
           std::is_move_assignable_v<R> == std::is_move_assignable_v<O> &&
           std::is_nothrow_move_constructible_v<R> ==
               std::is_nothrow_move_constructible_v<O> &&
           std::is_nothrow_move_assignable_v<R> ==
               std::is_nothrow_move_assignable_v<O>;
}

static_assert(matching_traits<int>());
static_assert(matching_traits<std::string>());
static_assert(matching_traits<std::unique_ptr<int>>());
static_assert(matching_traits<ThrowingPayload>());
static_assert(matching_traits<CopyOnly>());
static_assert(matching_traits<NonAssignable>());
static_assert(std::is_nothrow_move_assignable_v<Result<void>>);

Failure failure(char fill = 'f') {
    return {FailureCode::mailbox_full, std::string(1024, fill), true};
}

ValidatedSystemDefinition graph(std::size_t nodes) {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    for (std::size_t index = 0; index < nodes; ++index) {
        definition.nodes.push_back(
            {NodeId{"n" + std::to_string(index)}, "test", std::nullopt,
             SchemaId{"state"}, 1});
    }
    auto validated = GraphValidator{}.validate_definition(std::move(definition));
    REQUIRE(validated);
    return validated.take_value();
}

bool coherent(const ValidatedSystemDefinition& value) {
    const auto checked = GraphValidator{}.validate_definition(value.definition());
    return checked && checked.value().fingerprint() == value.fingerprint();
}

}  // namespace

void* operator new(std::size_t size) {
    if (allocation_armed && size >= 128 &&
        (allocation_size_to_fail == 0 || size == allocation_size_to_fail)) {
        allocation_armed = false;
        allocation_injected = true;
        throw std::bad_alloc{};
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept {
    std::free(memory);
}
#undef ADELIA_TEST_NOINLINE

TEST_CASE("allocator control witnesses a long diagnostic copy") {
    const auto original = failure();
    bool threw = false;
    {
        AllocationFailure fault;
        try {
            const auto copy = original;
            volatile auto bytes = copy.message.size();
            (void)bytes;
        } catch (const std::bad_alloc&) { threw = true; }
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
}

TEST_CASE("result success survives failed diagnostic preparation") {
    auto target = Result<int>::success(17);
    const auto source = Result<int>::failure(failure());
    bool threw = false;
    {
        AllocationFailure fault;
        try { target = source; }
        catch (const std::bad_alloc&) { threw = true; }
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
    REQUIRE(target.has_value());
    REQUIRE(target.value() == 17);
    REQUIRE(source.error().message.size() == 1024U);
}

TEST_CASE("result failure survives allocating success preparation") {
    auto target = Result<std::string>::failure(failure());
    const auto source = Result<std::string>::success(std::string(2048, 's'));
    bool threw = false;
    {
        AllocationFailure fault;
        try { target = source; }
        catch (const std::bad_alloc&) { threw = true; }
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
    REQUIRE(!target.has_value());
    REQUIRE(target.error().message == std::string(1024, 'f'));
}

TEST_CASE("result failure survives throwing payload construction") {
    using R = Result<ThrowingPayload>;
    for (bool move : {false, true}) {
        auto target = R::failure(failure());
        auto source = R::success(ThrowingPayload{41});
        bool threw = false;
        {
            PayloadFailure fault(true, move);
            try {
                if (move) target = std::move(source);
                else target = source;
            } catch (const PayloadException&) { threw = true; }
        }
        REQUIRE(threw);
        REQUIRE(!target.has_value());
        REQUIRE(target.error().message == std::string(1024, 'f'));
        REQUIRE(source.has_value());
    }
}

TEST_CASE("result same success retains its alternative when payload assignment throws") {
    using R = Result<ThrowingPayload>;
    for (bool move : {false, true}) {
        auto target = R::success(ThrowingPayload{17});
        auto source = R::success(ThrowingPayload{41});
        bool threw = false;
        {
            PayloadFailure fault(false, move);
            try {
                if (move) target = std::move(source);
                else target = source;
            } catch (const PayloadException&) { threw = true; }
        }
        REQUIRE(threw);
        REQUIRE(target.has_value());
        REQUIRE(target.value().value == 17);
    }
}

TEST_CASE("result same failure retains accessible evidence after allocation failure") {
    auto target = Result<int>::failure({FailureCode::not_found, "old", false});
    const auto source = Result<int>::failure(failure());
    bool threw = false;
    {
        AllocationFailure fault;
        try { target = source; }
        catch (const std::bad_alloc&) { threw = true; }
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
    REQUIRE(!target.has_value());
    REQUIRE(target.error().message == "old");
}

TEST_CASE("result successful assignments cover every direction") {
    for (bool move : {false, true}) {
        for (bool target_success : {false, true}) {
            for (bool source_success : {false, true}) {
                auto target = target_success ? Result<int>::success(17)
                                             : Result<int>::failure(failure('t'));
                auto source = source_success ? Result<int>::success(41)
                                             : Result<int>::failure(failure('s'));
                if (move) target = std::move(source);
                else target = source;
                REQUIRE(target.has_value() == source_success);
                if (source_success) REQUIRE(target.value() == 41);
                else REQUIRE(target.error().message == std::string(1024, 's'));
            }
        }
    }
}

TEST_CASE("result copy and move self assignment leave both alternatives unchanged") {
    using R = Result<ThrowingPayload>;
    auto success = R::success(ThrowingPayload{17});
    auto error = R::failure(failure());
    auto* success_alias = &success;
    auto* error_alias = &error;
    {
        PayloadFailure fault(false, false);
        success = *success_alias;
    }
    {
        PayloadFailure fault(false, true);
        success = std::move(*success_alias);
    }
    {
        AllocationFailure fault;
        error = *error_alias;
        error = std::move(*error_alias);
    }
    REQUIRE(!allocation_injected);
    REQUIRE(success.value().value == 17);
    REQUIRE(error.error().message == std::string(1024, 'f'));
}

TEST_CASE("result move-only values retain ownership through assignments") {
    using R = Result<std::unique_ptr<int>>;
    auto target = R::failure(failure());
    auto source = R::success(std::make_unique<int>(41));
    target = std::move(source);
    REQUIRE(*target.value() == 41);
    REQUIRE(source.has_value());
    REQUIRE(source.value() == nullptr);
    target = R::failure(failure());
    REQUIRE(!target.has_value());
    REQUIRE(target.error().message.size() == 1024U);
}

TEST_CASE("void result remains discriminated across assignment and failed copy") {
    for (bool move : {false, true}) {
        for (bool target_success : {false, true}) {
            for (bool source_success : {false, true}) {
                auto target = target_success ? Result<void>::success()
                                              : Result<void>::failure(failure('t'));
                auto source = source_success ? Result<void>::success()
                                              : Result<void>::failure(failure('s'));
                if (move) target = std::move(source);
                else target = source;
                REQUIRE(target.has_value() == source_success);
                if (!source_success) REQUIRE(target.error().message.size() == 1024U);
            }
        }
    }
    const auto source = Result<void>::failure(failure());
    for (bool success : {false, true}) {
        auto target = success ? Result<void>::success()
                              : Result<void>::failure(
                                    {FailureCode::not_found, "old", false});
        bool threw = false;
        {
            AllocationFailure fault;
            try { target = source; }
            catch (const std::bad_alloc&) { threw = true; }
        }
        REQUIRE(threw);
        REQUIRE(allocation_injected);
        REQUIRE(!target.has_value());
        (void)target.error();
    }
    for (bool success : {false, true}) {
        auto target = success ? Result<void>::success()
                              : Result<void>::failure(failure());
        auto* alias = &target;
        target = *alias;
        target = std::move(*alias);
        REQUIRE(target.has_value() == success);
        if (!success) (void)target.error();
    }
}

TEST_CASE("validated graph retains its graph and fingerprint when the final copy fails") {
    auto target = graph(1);
    const auto old_fingerprint = target.fingerprint();
    const auto source = graph(32);
    const auto fingerprint_bytes = source.fingerprint().size() + 1;
    bool control_threw = false;
    {
        AllocationFailure fault(fingerprint_bytes);
        try {
            const auto copied = source.fingerprint();
            volatile auto bytes = copied.size();
            (void)bytes;
        } catch (const std::bad_alloc&) { control_threw = true; }
    }
    REQUIRE(control_threw);
    REQUIRE(allocation_injected);

    bool threw = false;
    {
        // Match the fingerprint allocation size, not an allocation ordinal.
        AllocationFailure fault(fingerprint_bytes);
        try { target = source; }
        catch (const std::bad_alloc&) { threw = true; }
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
    REQUIRE(target.definition().nodes.size() == 1U);
    REQUIRE(target.fingerprint() == old_fingerprint);
    REQUIRE(coherent(target));
    REQUIRE(coherent(source));
}

TEST_CASE("validated graph copy move and self assignment retain canonical identity") {
    static_assert(std::is_copy_assignable_v<ValidatedSystemDefinition>);
    static_assert(std::is_nothrow_move_assignable_v<ValidatedSystemDefinition>);
    static_assert(std::is_nothrow_move_constructible_v<ValidatedSystemDefinition>);
    const auto source = graph(32);
    auto target = graph(1);
    target = source;
    REQUIRE(target.definition().nodes.size() == 32U);
    REQUIRE(target.fingerprint() == source.fingerprint());
    REQUIRE(coherent(target));
    auto* alias = &target;
    {
        AllocationFailure fault;
        target = *alias;
        target = std::move(*alias);
    }
    REQUIRE(!allocation_injected);
    REQUIRE(coherent(target));
    auto moved = graph(1);
    moved = std::move(target);
    REQUIRE(moved.fingerprint() == source.fingerprint());
    REQUIRE(coherent(moved));
}

int main() { return adelia::test::run_all(); }
