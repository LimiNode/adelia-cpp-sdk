#include "test.hpp"

#include <adelia/durable/file_store.hpp>
#include <adelia/durable/file_store_test_support.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

#include <sys/stat.h>

namespace adelia::durable::detail {

struct InMemoryConformanceStoreTestAccess final {
    // Called synchronously by operator new inside append, with its mutex held.
    // Never lock, allocate or use a public accessor from this witness.
    static bool published(const InMemoryConformanceStore& store,
                          const DurableStreamId& id, Sequence sequence) noexcept {
        const auto* streams = store.m_streams.data();
        for (std::size_t index = 0; index < store.m_streams.size(); ++index) {
            const auto& stream = streams[index];
            if (stream.id == id && !stream.records.empty()) {
                const auto* records = stream.records.data();
                return records[stream.records.size() - 1].envelope.stream_sequence >= sequence;
            }
        }
        return false;
    }
};

}  // namespace adelia::durable::detail

using namespace adelia;
using namespace adelia::durable;

namespace {

// Allow small MSVC Debug iterator proxies inside noexcept string moves.
constexpr std::size_t payload_allocation_bytes = 128;
thread_local bool allocation_armed = false;
thread_local bool allocation_injected = false;
thread_local const InMemoryConformanceStore* watched_store = nullptr;
thread_local const DurableStreamId* watched_stream = nullptr;
thread_local Sequence watched_sequence = 0;
thread_local const std::filesystem::path* watched_log = nullptr;
thread_local std::uintmax_t complete_log_bytes = 0;

bool publication_observed() noexcept {
    if (watched_store &&
        !detail::InMemoryConformanceStoreTestAccess::published(
            *watched_store, *watched_stream, watched_sequence)) {
        return false;
    }
    if (watched_log) {
        // Native stat does not call C++ operator new. One writer, no truncation;
        // the complete-frame size comes from a control append of the same batch.
#if defined(_WIN32)
        struct _stat64 info {};
        if (_wstat64(watched_log->c_str(), &info) != 0) return false;
#else
        struct stat info {};
        if (::stat(watched_log->c_str(), &info) != 0) return false;
#endif
        return static_cast<std::uintmax_t>(info.st_size) == complete_log_bytes;
    }
    return true;
}

struct AllocationFailure final {
    AllocationFailure(const InMemoryConformanceStore* store = nullptr,
                      const DurableStreamId* stream = nullptr,
                      Sequence sequence = 0,
                      const std::filesystem::path* log = nullptr,
                      std::uintmax_t bytes = 0) noexcept {
        watched_store = store;
        watched_stream = stream;
        watched_sequence = sequence;
        watched_log = log;
        complete_log_bytes = bytes;
        allocation_injected = false;
        allocation_armed = true;
    }
    ~AllocationFailure() { allocation_armed = false; }
};

}  // namespace

void* operator new(std::size_t size) {
    if (allocation_armed && size >= payload_allocation_bytes &&
        publication_observed()) {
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

namespace {

static_assert(std::is_nothrow_move_constructible_v<DurableBatchId>);
static_assert(std::is_nothrow_move_constructible_v<MutationReceipt>);
static_assert(std::is_nothrow_move_constructible_v<Result<MutationReceipt>>);

struct TempLog final {
    std::filesystem::path path{
        std::filesystem::temp_directory_path() /
        ("adelia-d1-exceptions-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".log")};
    ~TempLog() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};

DurableRecordEnvelope record(const DurableStreamId& stream, Sequence sequence,
                             std::optional<QualifiedDigest> previous = {}) {
    const CanonicalDigestProfile profile{"test-profile", 1, "sha-256", 1};
    const auto digest = digest_canonical_bytes(profile, "payload");
    REQUIRE(digest);
    return {stream, sequence, profile, digest.value(), "payload",
            std::move(previous)};
}

DurableBatch proposal(std::string id, const DurableRecordEnvelope& value) {
    return {DurableBatchId{std::move(id)},
            {{value.stream_id, value.stream_sequence, value.storage_predecessor}},
            {value}};
}

bool copy_throws(const std::string& value) {
    try {
        auto copied = value;
        // Make the long copy observable without an allocation in this fixture.
        volatile auto length = copied.size();
        (void)length;
    } catch (const std::bad_alloc&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE("D1 payload allocator positive control") {
    const std::string identity(1024, 'p');
    bool threw = false;
    {
        AllocationFailure fault;
        threw = copy_throws(identity);
    }
    REQUIRE(threw);
    REQUIRE(allocation_injected);
}

TEST_CASE("D1 prepares receipt before memory publication") {
    InMemoryConformanceStore store;
    const DurableStreamId stream{"receipt-owner"};
    const auto batch = proposal(std::string(1024, 'm'), record(stream, 1));
    std::optional<Result<MutationReceipt>> result;
    bool threw = false;
    bool injected_during_append = false;
    bool positive_control = false;
    {
        AllocationFailure fault(&store, &stream, 1);
        try {
            result.emplace(store.append(batch));
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        injected_during_append = allocation_injected;
        if (!injected_during_append) {
            positive_control = copy_throws(batch.batch_id.value());
        }
    }
    const auto head = store.head(stream);
    std::cout << "F03 D1-1 threw=" << threw
              << " post_publication_allocation=" << injected_during_append
              << " head=" << (head ? head.value().next_sequence : 0) << '\n';
    REQUIRE(!threw);
    REQUIRE(!injected_during_append);
    REQUIRE(positive_control);
    REQUIRE(allocation_injected);
    REQUIRE(result && *result);
    REQUIRE(result->value().status == MutationStatus::Committed);
    REQUIRE(head && head.value().next_sequence == 2);
    REQUIRE(store.append(batch).value().status == MutationStatus::Conflict);
}

TEST_CASE("D1 allocation before publication leaves the batch retryable") {
    InMemoryConformanceStore store;
    const DurableStreamId stream{"preparation-owner"};
    const auto batch = proposal(std::string(1024, 's'), record(stream, 1));
    std::optional<Result<MutationReceipt>> result;
    {
        AllocationFailure fault;
        try {
            result.emplace(store.append(batch));
        } catch (const std::bad_alloc&) {
        }
    }
    REQUIRE(allocation_injected);
    REQUIRE(!result || !*result);
    REQUIRE(store.head(stream).value().next_sequence == 1);
    REQUIRE(store.append(batch).value().status == MutationStatus::Committed);
}

TEST_CASE("D1-2 allocation after memory publication requires recovery") {
    TempLog log;
    const DurableStreamId stream{"file-owner"};
    const auto first = record(stream, 1);
    const auto a = proposal(std::string(1024, 'a'), first);
    const auto b = proposal("successor-b", record(
        stream, 2, first.qualified_content_digest));
    {
        LocalFileDurableStore store(log.path);
        REQUIRE(store.recover());
        const auto* memory =
            detail::LocalFileDurableStoreTestAccess::memory_projection(store);
        test_support::fail_next_append(
            store, test_support::LocalFileFaultPoint::AllocationAfterMemoryPublication);
        std::optional<Result<MutationReceipt>> result;
        bool threw = false;
        {
            AllocationFailure fault(memory, &stream, 1);
            try {
                result.emplace(store.append(a));
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        const auto head = store.head(stream);
        const auto read = store.read({stream, 1});
        const auto successor = store.append(b);
        const auto recovered = store.recover();
        std::cout << "F03 D1-2 injected=" << allocation_injected
                  << " threw=" << threw << " ready_advanced="
                  << (head && head.value().next_sequence == 2)
                  << " appended_B="
                  << (successor && successor.value().status == MutationStatus::Committed)
                  << " recovery_status="
                  << (recovered ? static_cast<int>(recovered.value().status) : -1)
                  << '\n';
        REQUIRE(allocation_injected);
        REQUIRE(threw || (result && !*result));
        REQUIRE(!head && !read && !successor);
        REQUIRE(head.error().code == FailureCode::backend_unavailable);
        REQUIRE(recovered && recovered.value().status == RecoveryStatus::Complete);
        REQUIRE(recovered.value().committed_batches == 0);
        REQUIRE(store.head(stream).value().next_sequence == 1);
        REQUIRE(store.append(a).value().status == MutationStatus::Committed);
        REQUIRE(store.append(a).value().status == MutationStatus::Conflict);
        REQUIRE(store.append(b).value().status == MutationStatus::Committed);
    }
    LocalFileDurableStore reopened(log.path);
    const auto recovered = reopened.recover();
    REQUIRE(recovered && recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().committed_batches == 2);
    REQUIRE(reopened.head(stream).value().next_sequence == 3);
}

TEST_CASE("D1-2 moves the receipt after a complete frame becomes visible") {
    TempLog log;
    const DurableStreamId stream{"return-owner"};
    const auto batch = proposal(std::string(1024, 'r'), record(stream, 1));
    TempLog control_log;
    {
        LocalFileDurableStore control(control_log.path);
        REQUIRE(control.recover());
        REQUIRE(control.append(batch).value().status == MutationStatus::Committed);
    }
    const auto bytes = std::filesystem::file_size(control_log.path);
    LocalFileDurableStore store(log.path);
    REQUIRE(store.recover());
    std::optional<Result<MutationReceipt>> result;
    bool threw = false;
    bool injected_during_append = false;
    bool positive_control = false;
    {
        AllocationFailure fault(nullptr, nullptr, 0, &log.path, bytes);
        try {
            result.emplace(store.append(batch));
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        injected_during_append = allocation_injected;
        if (!injected_during_append) {
            positive_control = copy_throws(batch.batch_id.value());
        }
    }
    std::cout << "F03 D1-2 return threw=" << threw
              << " post_file_allocation=" << injected_during_append << '\n';
    REQUIRE(!threw);
    REQUIRE(!injected_during_append);
    REQUIRE(positive_control);
    REQUIRE(allocation_injected);
    REQUIRE(result && *result);
    REQUIRE(result->value().status == MutationStatus::Committed);
    REQUIRE(store.recover().value().committed_batches == 1);
}

TEST_CASE("D1-2 preserves duplicate conflict at an exactly full log") {
    TempLog log;
    TempLog control_log;
    const DurableStreamId stream{"full-log-owner"};
    const auto first = record(stream, 1);
    const auto duplicate = proposal(std::string(256, 'f'), first);
    const auto successor = proposal(
        "full-log-successor",
        record(stream, 2, first.qualified_content_digest));

    std::uintmax_t committed_size = 0;
    {
        LocalFileDurableStore store(control_log.path);
        REQUIRE(store.recover());
        REQUIRE(store.append(duplicate).value().status ==
                MutationStatus::Committed);
        std::error_code error;
        committed_size = std::filesystem::file_size(control_log.path, error);
        REQUIRE(!error);
        REQUIRE(store.append(successor).value().status ==
                MutationStatus::Committed);
        REQUIRE(std::filesystem::file_size(control_log.path) - committed_size <
                committed_size);
    }

    LocalFileStoreOptions options;
    options.maximum_frame_bytes = committed_size;
    options.maximum_log_bytes = committed_size;
    {
        LocalFileDurableStore store(log.path, options);
        REQUIRE(store.recover());
        REQUIRE(store.append(duplicate).value().status ==
                MutationStatus::Committed);
        REQUIRE(std::filesystem::file_size(log.path) == committed_size);
        const auto bytes = [&log]() {
            std::ifstream input(log.path, std::ios::binary);
            REQUIRE(input);
            return std::string(std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{});
        };
        const auto before = bytes();
        const auto before_head = store.head(stream);
        REQUIRE(before_head && before_head.value().next_sequence == 2);

        for (const bool recover_first : {false, true}) {
            if (recover_first) {
                const auto recovered = store.recover();
                REQUIRE(recovered && recovered.value().status ==
                        RecoveryStatus::Complete);
                REQUIRE(recovered.value().committed_batches == 1);
            }
            const auto duplicate_result = store.append(duplicate);
            REQUIRE(duplicate_result);
            REQUIRE(duplicate_result.value().status == MutationStatus::Conflict);
            REQUIRE(bytes() == before);

            const auto new_result = store.append(successor);
            REQUIRE(!new_result);
            REQUIRE(new_result.error().code == FailureCode::validation_failed);
            REQUIRE(bytes() == before);
            const auto head = store.head(stream);
            REQUIRE(head && head.value().next_sequence == 2);
            REQUIRE(head.value().last_digest);
            REQUIRE(head.value().last_digest->value_hex ==
                    first.qualified_content_digest.value_hex);
            REQUIRE(store.read({stream, 1}).value().status ==
                    StorageReadStatus::Found);

            auto invalid_duplicate = duplicate;
            invalid_duplicate.expected_heads.front().next_sequence = 0;
            const auto invalid_result = store.append(invalid_duplicate);
            REQUIRE(!invalid_result);
            REQUIRE(invalid_result.error().code == FailureCode::invalid_argument);
            REQUIRE(bytes() == before);
        }
    }

    LocalFileDurableStore reopened(log.path, options);
    REQUIRE(reopened.recover());
    REQUIRE(reopened.head(stream).value().next_sequence == 2);
    REQUIRE(reopened.append(duplicate).value().status == MutationStatus::Conflict);
    const auto new_result = reopened.append(successor);
    REQUIRE(!new_result);
    REQUIRE(new_result.error().code == FailureCode::validation_failed);
    REQUIRE(std::filesystem::file_size(log.path) == committed_size);
}

TEST_CASE("D1-2 nonstandard publication exceptions remain unresolved until recovery") {
    using Fault = test_support::LocalFileFaultPoint;
    for (const auto point : {Fault::ExceptionAfterMemoryPublication,
                            Fault::ExceptionAfterFrameBodyBeforeCommit,
                            Fault::ExceptionAfterCommitBeforeAcknowledgement}) {
        TempLog log;
        const DurableStreamId stream{"exception-owner"};
        const auto first = record(stream, 1);
        const auto a = proposal("exception-a", first);
        const auto b = proposal("exception-b", record(
            stream, 2, first.qualified_content_digest));
        {
            LocalFileDurableStore store(log.path);
            REQUIRE(store.recover());
            test_support::fail_next_append(store, point);
            bool nonstandard_exception = false;
            try {
                (void)store.append(a);
            } catch (const std::exception&) {
            } catch (...) {
                nonstandard_exception = true;
            }
            REQUIRE(nonstandard_exception);
            REQUIRE(!store.head(stream));
            REQUIRE(!store.read({stream, 1}));
            REQUIRE(!store.append(b));

            const bool committed = point == Fault::ExceptionAfterCommitBeforeAcknowledgement;
            const auto recovered = store.recover();
            REQUIRE(recovered && recovered.value().status == RecoveryStatus::Complete);
            REQUIRE(recovered.value().committed_batches == (committed ? 1U : 0U));
            REQUIRE(recovered.value().tail ==
                    (point == Fault::ExceptionAfterFrameBodyBeforeCommit
                         ? LocalFileTailDisposition::DiscardedUncommitted
                         : LocalFileTailDisposition::Clean));
            REQUIRE(store.append(a).value().status ==
                    (committed ? MutationStatus::Conflict : MutationStatus::Committed));
            REQUIRE(store.append(b).value().status == MutationStatus::Committed);
        }
        LocalFileDurableStore reopened(log.path);
        const auto recovered = reopened.recover();
        REQUIRE(recovered && recovered.value().status == RecoveryStatus::Complete);
        REQUIRE(recovered.value().committed_batches == 2);
        REQUIRE(reopened.head(stream).value().next_sequence == 3);
    }
}

TEST_CASE("D1-2 concurrent CAS and duplicate ids preserve reopen projection") {
    TempLog log;
    const DurableStreamId stream{"concurrent-owner"};
    const auto a = proposal("concurrent-a", record(stream, 1));
    const auto b = proposal("concurrent-b", record(stream, 1));
    {
        LocalFileDurableStore store(log.path);
        REQUIRE(store.recover());
        std::optional<Result<MutationReceipt>> first;
        std::optional<Result<MutationReceipt>> second;
        std::thread left([&] { first.emplace(store.append(a)); });
        std::thread right([&] { second.emplace(store.append(b)); });
        left.join();
        right.join();
        REQUIRE(first && *first && second && *second);
        const bool first_won = first->value().status == MutationStatus::Committed;
        REQUIRE(first_won != (second->value().status == MutationStatus::Committed));
        REQUIRE(store.append(first_won ? a : b).value().status == MutationStatus::Conflict);
        REQUIRE(store.append(first_won ? b : a).value().status == MutationStatus::Conflict);
        REQUIRE(store.head(stream).value().next_sequence == 2);
    }
    LocalFileDurableStore reopened(log.path);
    const auto recovered = reopened.recover();
    REQUIRE(recovered && recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().committed_batches == 1);
    REQUIRE(reopened.head(stream).value().next_sequence == 2);
}

int main() { return adelia::test::run_all(); }
