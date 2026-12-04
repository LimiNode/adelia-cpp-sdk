#include "test.hpp"

#include <adelia/durable/file_store.hpp>
#include <adelia/durable/file_store_test_support.hpp>

#include <adelia/core/digest.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using namespace adelia;
using namespace adelia::durable;

namespace {

struct TempLog final {
    TempLog() {
        static std::uint64_t counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch();
        path = std::filesystem::temp_directory_path() /
               ("adelia-d1-file-" +
                std::to_string(stamp.count()) + "-" +
                std::to_string(counter++) + ".log");
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    ~TempLog() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    std::filesystem::path path;
};

struct RelativeLogFixture final {
    std::filesystem::path previous{std::filesystem::current_path()};
    TempLog unique;
    std::filesystem::path root{std::filesystem::absolute(unique.path)};
    std::filesystem::path first{root / "first"};
    std::filesystem::path second{root / "second"};

    RelativeLogFixture() {
        std::filesystem::create_directories(first);
        std::filesystem::create_directories(second);
    }
    ~RelativeLogFixture() {
        std::error_code error;
        std::filesystem::current_path(previous, error);
        std::filesystem::remove(first / "store.log", error);
        std::filesystem::remove(second / "store.log", error);
        std::filesystem::remove(first, error);
        std::filesystem::remove(second, error);
        std::filesystem::remove(root, error);
    }
};

CanonicalDigestProfile profile() {
    return {"test-profile", 1, "sha-256", 1};
}

DurableRecordEnvelope record(const DurableStreamId& stream, Sequence sequence,
                             std::string payload,
                             std::optional<QualifiedDigest> predecessor =
                                 std::nullopt) {
    const auto digest = digest_canonical_bytes(profile(), payload);
    REQUIRE(digest);
    return {stream, sequence, profile(), digest.value(), std::move(payload),
            std::move(predecessor)};
}

ExpectedStreamHead expected(const DurableStreamId& stream, Sequence next,
                            std::optional<QualifiedDigest> last = std::nullopt) {
    return {stream, next, std::move(last)};
}

DurableBatch batch(const char* id, std::vector<ExpectedStreamHead> heads,
                   std::vector<DurableRecordEnvelope> records) {
    return {DurableBatchId{id}, std::move(heads), std::move(records)};
}

std::uint64_t read_u64_at(const std::string& bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (unsigned int index = 0; index < 8U; ++index) {
        value |= static_cast<std::uint64_t>(
                     static_cast<unsigned char>(bytes[offset + index]))
                 << (8U * index);
    }
    return value;
}

void write_u64_at(std::string& bytes, std::size_t offset,
                  std::uint64_t value) {
    for (unsigned int index = 0; index < 8U; ++index) {
        bytes[offset + index] = static_cast<char>(value >> (8U * index));
    }
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    return {(std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>()};
}

void replace_file_bytes(const std::filesystem::path& path,
                        std::string_view bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(output.flush());
}

bool rewrite_frame_count(const std::filesystem::path& path, bool append_count) {
    constexpr std::string_view header = "ADELIA-D1-FILE-1";
    constexpr std::size_t frame_prefix_bytes = 16U;
    constexpr std::size_t digest_bytes = 64U;
    constexpr std::size_t commit_bytes = 8U;

    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::string bytes((std::istreambuf_iterator<char>(input)),
                      std::istreambuf_iterator<char>());
    if (bytes.size() < header.size() + frame_prefix_bytes + digest_bytes +
                            commit_bytes ||
        bytes.compare(0, header.size(), header) != 0) {
        return false;
    }

    const auto frame_offset = header.size();
    const auto payload_size = read_u64_at(bytes, frame_offset + 8U);
    const auto payload_offset = frame_offset + frame_prefix_bytes;
    if (payload_size > bytes.size() - payload_offset ||
        payload_offset + payload_size + digest_bytes + commit_bytes !=
            bytes.size()) {
        return false;
    }
    const auto payload_end = payload_offset + static_cast<std::size_t>(payload_size);
    std::size_t cursor = payload_offset;
    const auto batch_id_size = read_u64_at(bytes, cursor);
    if (cursor + 8U > payload_end ||
        batch_id_size > payload_end - cursor - 8U) return false;
    cursor += 8U + static_cast<std::size_t>(batch_id_size);
    const auto head_count_offset = cursor;
    if (cursor + 8U > payload_end) return false;
    const auto head_count = read_u64_at(bytes, cursor);
    cursor += 8U;
    for (std::uint64_t index = 0; index < head_count; ++index) {
        if (cursor + 8U > payload_end) return false;
        const auto stream_size = read_u64_at(bytes, cursor);
        if (stream_size > payload_end - cursor - 8U ||
            cursor + 8U + stream_size + 9U > payload_end) {
            return false;
        }
        cursor += 8U + static_cast<std::size_t>(stream_size) + 9U;
    }
    if (cursor + 8U > payload_end) return false;
    const auto append_count_offset = cursor;
    if (!append_count) {
        write_u64_at(bytes, head_count_offset, 1U << 20U);
    } else {
        write_u64_at(bytes, append_count_offset, 1U << 20U);
    }
    const auto profile = CanonicalDigestProfile{
        "adelia-d1-file-frame", 1, "sha-256", 1};
    const auto digest = digest_canonical_bytes(
        profile, std::string_view(bytes.data() + payload_offset,
                                  static_cast<std::size_t>(payload_size)));
    if (!digest) return false;
    bytes.replace(payload_end, digest_bytes, digest.value().value_hex);

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

}  // namespace

TEST_CASE("D1-2 reconstructs exact original batch membership without changing v1 bytes") {
    TempLog log;
    const DurableStreamId a{"a"}, b{"b"};
    const auto a1 = record(a, 1, "a1");
    const auto b1 = record(b, 1, "b1");
    const auto a2 = record(a, 2, "a2", a1.qualified_content_digest);
    {
        LocalFileDurableStore writer{log.path};
        REQUIRE(writer.recover());
        REQUIRE(writer.append(batch("first", {expected(a, 1), expected(b, 1)}, {a1, b1})).value().status ==
                MutationStatus::Committed);
        REQUIRE(writer.append(batch("second", {expected(a, 2, a1.qualified_content_digest)}, {a2})).value().status ==
                MutationStatus::Committed);
        const auto live = writer.read({b, 1});
        REQUIRE(live && live.value().batch_membership);
        REQUIRE(live.value().batch_membership->batch_id == DurableBatchId{"first"});
        REQUIRE(live.value().batch_membership->record_index == 1U);
        REQUIRE(live.value().batch_membership->record_count == 2U);
    }
    const auto before = file_bytes(log.path);
    LocalFileDurableStore reader{log.path};
    const auto report = reader.recover();
    REQUIRE(report && report.value().status == RecoveryStatus::Complete);
    REQUIRE(report.value().committed_batches == 2U && report.value().committed_records == 3U);
    for (const auto& item : std::vector<std::pair<ReadRequest, std::size_t>>{
             {{a, 1}, 0}, {{b, 1}, 1}}) {
        const auto read = reader.read(item.first);
        REQUIRE(read && read.value().batch_membership);
        const auto& membership = *read.value().batch_membership;
        REQUIRE(membership.batch_id == DurableBatchId{"first"});
        REQUIRE(membership.record_index == item.second && membership.record_count == 2U);
    }
    const auto later = reader.read({a, 2});
    REQUIRE(later && later.value().batch_membership);
    REQUIRE(later.value().batch_membership->batch_id == DurableBatchId{"second"});
    REQUIRE(later.value().batch_membership->record_index == 0U);
    REQUIRE(later.value().batch_membership->record_count == 1U);
    const auto absent = reader.read({b, 2});
    REQUIRE(absent && absent.value().status == StorageReadStatus::Empty);
    REQUIRE(!absent.value().batch_membership);
    REQUIRE(file_bytes(log.path) == before);
}

TEST_CASE("D1-2 recovers committed multi-stream batches") {
    TempLog log;
    const auto stream_a = DurableStreamId{"owner-a"};
    const auto stream_b = DurableStreamId{"owner-b"};
    const auto first_a = record(stream_a, 1, "a");
    const auto first_b = record(stream_b, 1, "b");
    const auto proposal = batch("batch-1",
                                {expected(stream_a, 1), expected(stream_b, 1)},
                                {first_b, first_a});

    {
        LocalFileDurableStore store(log.path);
        const auto recovered = store.recover();
        REQUIRE(recovered);
        REQUIRE(recovered.value().status == RecoveryStatus::Complete);
        REQUIRE(recovered.value().tail == LocalFileTailDisposition::Clean);
        const auto committed = store.append(proposal);
        REQUIRE(committed);
        REQUIRE(committed.value().status == MutationStatus::Committed);
    }
    {
        LocalFileDurableStore reopened(log.path);
        const auto recovered = reopened.recover();
        REQUIRE(recovered);
        REQUIRE(recovered.value().status == RecoveryStatus::Complete);
        REQUIRE(recovered.value().committed_batches == 1);
        REQUIRE(recovered.value().committed_records == 2);
        REQUIRE(recovered.value().tail == LocalFileTailDisposition::Clean);
        REQUIRE(reopened.read({stream_a, 1}));
        REQUIRE(reopened.read({stream_a, 1}).value().status ==
                StorageReadStatus::Found);
        REQUIRE(reopened.head(stream_b));
        REQUIRE(reopened.head(stream_b).value().next_sequence == 2);
    }
}

TEST_CASE("D1-2 discards an incomplete uncommitted tail") {
    TempLog log;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, "one");
    const auto proposal = batch("batch-tail", {expected(stream, 1)}, {first});

    LocalFileDurableStore store(log.path);
    REQUIRE(store.recover());
    test_support::fail_next_append(
        store, test_support::LocalFileFaultPoint::AfterFrameBodyBeforeCommit);
    REQUIRE(!store.append(proposal));

    const auto recovered = store.recover();
    REQUIRE(recovered);
    REQUIRE(recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().tail ==
            LocalFileTailDisposition::DiscardedUncommitted);
    REQUIRE(recovered.value().committed_batches == 0);
    const auto retry = store.append(proposal);
    REQUIRE(retry);
    REQUIRE(retry.value().status == MutationStatus::Committed);
}

TEST_CASE("D1-2 preserves committed bytes after frame length corruption") {
    TempLog seed;
    const DurableStreamId stream{"length-owner"};
    const auto first = record(stream, 1, "D1COMMIT D1FRAME1 " + std::string(64, '0'));
    const auto second = record(stream, 2, "second D1COMMIT", first.qualified_content_digest);
    {
        LocalFileDurableStore store(seed.path);
        REQUIRE(store.recover());
        REQUIRE(store.append(batch("length-first", {expected(stream, 1)}, {first})));
        REQUIRE(store.append(batch("length-second",
            {expected(stream, 2, first.qualified_content_digest)}, {second})));
    }
    const auto original = file_bytes(seed.path);
    constexpr std::size_t header = 16;
    constexpr std::size_t overhead = 16 + 64 + 8;
    const auto second_offset = header + overhead + read_u64_at(original, header + 8);
    {
        LocalFileDurableStore control(seed.path);
        const auto report = control.recover();
        REQUIRE(report);
        REQUIRE(report.value().status == RecoveryStatus::Complete);
        REQUIRE(report.value().committed_records == 2);
        REQUIRE(control.read({stream, 2}).value().record->canonical_payload == second.canonical_payload);
    }
    for (const auto frame_offset : {header, static_cast<std::size_t>(second_offset)}) {
        const auto size = read_u64_at(original, frame_offset + 8);
        for (const auto changed : {size + 4096, size + 1, size - 1,
                                   std::uint64_t{0}, std::uint64_t{64 * 1024 * 1024 + 1}}) {
            TempLog log;
            auto corrupted = original;
            write_u64_at(corrupted, frame_offset + 8, changed);
            replace_file_bytes(log.path, corrupted);
            LocalFileDurableStore store(log.path);
            const auto report = store.recover();
            REQUIRE(report);
            const auto after = file_bytes(log.path);
            std::cout << "F26 frame=" << frame_offset << " length=" << changed
                      << " before=" << corrupted.size() << " after=" << after.size()
                      << " status=" << to_string(report.value().status) << '\n';
            REQUIRE(report.value().status == RecoveryStatus::Conflict);
            REQUIRE(report.value().tail == LocalFileTailDisposition::Corrupt);
            REQUIRE(after == corrupted);
            REQUIRE(!store.read({stream, 1}));
        }
    }
}

TEST_CASE("D1-2 only discards tails with a verified body and partial marker") {
    TempLog seed;
    const DurableStreamId stream{"tail-owner"};
    const auto first = record(stream, 1, "prefix D1COMMIT");
    const auto second = record(stream, 2, "tail D1COMMIT", first.qualified_content_digest);
    {
        LocalFileDurableStore store(seed.path);
        REQUIRE(store.recover());
        REQUIRE(store.append(batch("tail-first", {expected(stream, 1)}, {first})));
        REQUIRE(store.append(batch("tail-second",
            {expected(stream, 2, first.qualified_content_digest)}, {second})));
    }
    const auto original = file_bytes(seed.path);
    const auto second_offset = 16 + 16 + 64 + 8 + read_u64_at(original, 16 + 8);
    const auto frame_size = original.size() - second_offset;
    for (std::size_t cut = 1; cut < frame_size; ++cut) {
        TempLog log;
        const auto partial = original.substr(0, second_offset + cut);
        replace_file_bytes(log.path, partial);
        LocalFileDurableStore store(log.path);
        const auto report = store.recover();
        REQUIRE(report);
        if (cut < frame_size - 8) {
            REQUIRE(report.value().status == RecoveryStatus::Conflict);
            REQUIRE(report.value().tail == LocalFileTailDisposition::Corrupt);
            REQUIRE(file_bytes(log.path) == partial);
            REQUIRE(!store.read({stream, 1}));
        } else {
            REQUIRE(report.value().status == RecoveryStatus::Complete);
            REQUIRE(report.value().tail == LocalFileTailDisposition::DiscardedUncommitted);
            REQUIRE(report.value().committed_records == 1);
            REQUIRE(file_bytes(log.path) == original.substr(0, second_offset));
        }
    }
    for (const auto bad_offset : {original.size() - 8, original.size() - 9}) {
        TempLog log;
        auto invalid = original.substr(0, original.size() - 7);
        invalid[bad_offset] = 'X';
        replace_file_bytes(log.path, invalid);
        LocalFileDurableStore store(log.path);
        const auto report = store.recover();
        REQUIRE(report);
        REQUIRE(report.value().status == RecoveryStatus::Conflict);
        REQUIRE(file_bytes(log.path) == invalid);
    }
    std::cout << "F26 truncation_offsets=" << frame_size - 1
              << " verified_body_partial_markers=8 opaque_marker_control=1\n";
}

TEST_CASE("D1-2 failure before frame publication leaves the store unchanged") {
    TempLog log;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, "one");
    const auto proposal = batch("batch-before-write", {expected(stream, 1)},
                                {first});

    LocalFileDurableStore store(log.path);
    REQUIRE(store.recover());
    test_support::fail_next_append(
        store, test_support::LocalFileFaultPoint::BeforeFrameWrite);
    const auto failed = store.append(proposal);
    REQUIRE(!failed);
    REQUIRE(failed.error().code == FailureCode::backend_unavailable);
    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Empty);

    const auto retry = store.append(proposal);
    REQUIRE(retry);
    REQUIRE(retry.value().status == MutationStatus::Committed);
}

TEST_CASE("D1-2 treats an acknowledged commit failure as uncertain") {
    TempLog log;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, "one");
    const auto proposal = batch("batch-uncertain", {expected(stream, 1)},
                                {first});

    {
        LocalFileDurableStore store(log.path);
        REQUIRE(store.recover());
        test_support::fail_next_append(
            store, test_support::LocalFileFaultPoint::AfterCommitBeforeAcknowledgement);
        const auto uncertain = store.append(proposal);
        REQUIRE(!uncertain);
        REQUIRE(uncertain.error().code == FailureCode::backend_unavailable);
        REQUIRE(!store.read({stream, 1}));
    }
    LocalFileDurableStore reopened(log.path);
    const auto recovered = reopened.recover();
    REQUIRE(recovered);
    REQUIRE(recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().committed_batches == 1);
    const auto duplicate = reopened.append(proposal);
    REQUIRE(duplicate);
    REQUIRE(duplicate.value().status == MutationStatus::Conflict);
}

TEST_CASE("D1-2 fails closed on corruption and frame limits") {
    TempLog log;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, "payload");
    const auto proposal = batch("batch-corrupt", {expected(stream, 1)}, {first});
    {
        LocalFileDurableStore store(log.path);
        REQUIRE(store.recover());
        REQUIRE(store.append(proposal));
    }
    {
        std::fstream file(log.path, std::ios::binary | std::ios::in |
                                        std::ios::out);
        REQUIRE(file);
        file.seekg(0, std::ios::end);
        const auto end = file.tellg();
        REQUIRE(end > 9);
        file.seekp(end - std::streamoff{9});
        char byte = '\0';
        file.read(&byte, 1);
        file.seekp(end - std::streamoff{9});
        byte = static_cast<char>(byte == '0' ? '1' : '0');
        file.write(&byte, 1);
    }
    LocalFileDurableStore corrupted(log.path);
    const auto report = corrupted.recover();
    REQUIRE(report);
    REQUIRE(report.value().status == RecoveryStatus::Conflict);
    REQUIRE(report.value().tail == LocalFileTailDisposition::Corrupt);
    REQUIRE(!corrupted.read({stream, 1}));

    TempLog limited_log;
    LocalFileStoreOptions options;
    options.maximum_frame_bytes = 16;
    options.maximum_log_bytes = 1024;
    LocalFileDurableStore limited(limited_log.path, options);
    REQUIRE(limited.recover());
    const auto rejected = limited.append(proposal);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::validation_failed);
}

TEST_CASE("D1-2 rejects impossible counts before reserve") {
    for (const bool append_count : {false, true}) {
        TempLog log;
        const auto stream = DurableStreamId{"owner-a"};
        const auto first = record(stream, 1, "payload");
        const auto proposal = batch(
            append_count ? "batch-impossible-appends" : "batch-impossible-heads",
            {expected(stream, 1)}, {first});
        {
            LocalFileDurableStore store(log.path);
            REQUIRE(store.recover());
            REQUIRE(store.append(proposal));
        }
        REQUIRE(rewrite_frame_count(log.path, append_count));

        LocalFileDurableStore corrupted(log.path);
        const auto report = corrupted.recover();
        REQUIRE(report);
        REQUIRE(report.value().status == RecoveryStatus::Conflict);
        REQUIRE(report.value().tail == LocalFileTailDisposition::Corrupt);
        REQUIRE(!corrupted.read({stream, 1}));
    }
}

TEST_CASE("D1-2 rejects decoder storage amplification before publication") {
    TempLog log;
    LocalFileStoreOptions options;
    options.maximum_frame_bytes = 4096;
    options.maximum_log_bytes = 16384;

    const auto first_stream = DurableStreamId{"owner-a"};
    std::vector<ExpectedStreamHead> heads;
    for (std::uint64_t index = 0; index < 64; ++index) {
        heads.push_back(expected(
            index == 0 ? first_stream
                       : DurableStreamId{"s" + std::to_string(index)},
            1));
    }
    const auto proposal = batch(
        "batch-storage-budget", std::move(heads),
        {record(first_stream, 1, "payload")});

    {
        LocalFileDurableStore store(log.path, options);
        REQUIRE(store.recover());
        std::error_code error;
        const auto before = std::filesystem::file_size(log.path, error);
        REQUIRE(!error);
        const auto rejected = store.append(proposal);
        REQUIRE(!rejected);
        REQUIRE(rejected.error().code == FailureCode::budget_exceeded);
        REQUIRE(std::filesystem::file_size(log.path, error) == before);
        REQUIRE(!error);
    }

    LocalFileDurableStore recovered(log.path, options);
    const auto report = recovered.recover();
    REQUIRE(report);
    REQUIRE(report.value().status == RecoveryStatus::Complete);
    REQUIRE(report.value().committed_batches == 0);
}


TEST_CASE("D1-2 rejects an append that exceeds the cumulative log limit") {
    TempLog log;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, "one");
    const auto first_batch =
        batch("batch-log-limit-1", {expected(stream, 1)}, {first});
    const auto second =
        record(stream, 2, "two", first.qualified_content_digest);
    const auto second_batch =
        batch("batch-log-limit-2",
              {expected(stream, 2, first.qualified_content_digest)}, {second});

    std::uintmax_t committed_size = 0;
    {
        LocalFileDurableStore store(log.path);
        REQUIRE(store.recover());
        REQUIRE(store.append(first_batch));
        std::error_code error;
        committed_size = std::filesystem::file_size(log.path, error);
        REQUIRE(!error);
    }

    LocalFileStoreOptions limited_options;
    limited_options.maximum_frame_bytes =
        static_cast<std::uint64_t>(committed_size);
    limited_options.maximum_log_bytes =
        static_cast<std::uint64_t>(committed_size);
    {
        LocalFileDurableStore limited(log.path, limited_options);
        REQUIRE(limited.recover());
        const auto rejected = limited.append(second_batch);
        REQUIRE(!rejected);
        REQUIRE(rejected.error().code == FailureCode::validation_failed);
        std::error_code error;
        REQUIRE(std::filesystem::file_size(log.path, error) == committed_size);
        REQUIRE(!error);
    }
    {
        LocalFileDurableStore reopened(log.path, limited_options);
        const auto recovered = reopened.recover();
        REQUIRE(recovered);
        REQUIRE(recovered.value().status == RecoveryStatus::Complete);
        REQUIRE(recovered.value().committed_batches == 1);
    }
}

TEST_CASE("D1-2 replays a sequence of batches up to the cumulative log limit") {
    TempLog log;
    LocalFileStoreOptions options;
    options.maximum_frame_bytes = 4096;
    options.maximum_log_bytes = 4096;
    const auto stream = DurableStreamId{"owner-sequence"};

    std::size_t committed_batches = 0;
    std::optional<QualifiedDigest> predecessor;
    {
        LocalFileDurableStore store(log.path, options);
        REQUIRE(store.recover());
        for (Sequence sequence = 1; sequence <= 64; ++sequence) {
            const auto payload = "value-" + std::to_string(sequence);
            const auto envelope =
                record(stream, sequence, payload, predecessor);
            const auto proposal = batch(
                ("batch-sequence-" + std::to_string(sequence)).c_str(),
                {expected(stream, sequence, predecessor)}, {envelope});
            const auto result = store.append(proposal);
            if (!result) {
                REQUIRE(result.error().code == FailureCode::validation_failed);
                break;
            }
            REQUIRE(result.value().status == MutationStatus::Committed);
            predecessor = envelope.qualified_content_digest;
            ++committed_batches;
        }
        REQUIRE(committed_batches >= 2);
        REQUIRE(committed_batches < 64);
    }

    LocalFileDurableStore reopened(log.path, options);
    const auto recovered = reopened.recover();
    REQUIRE(recovered);
    REQUIRE(recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().committed_batches == committed_batches);
    REQUIRE(recovered.value().committed_records == committed_batches);
    REQUIRE(reopened.head(stream));
    REQUIRE(reopened.head(stream).value().next_sequence ==
            committed_batches + 1);
    REQUIRE(reopened.read({stream, committed_batches}));
    REQUIRE(reopened.read({stream, committed_batches}).value().status ==
            StorageReadStatus::Found);
}

TEST_CASE("D1-2 tail spelling keeps forged values distinct") {
    REQUIRE(std::string{to_string(static_cast<LocalFileTailDisposition>(255))} ==
            "Unknown");
}

TEST_CASE("D1-2 rejects a second live owner of the same path") {
    TempLog log;
    LocalFileDurableStore second(log.path);
    {
        LocalFileDurableStore first(log.path);
        // The first recovery claims the path before the missing file is
        // created; the second recovery therefore exercises the post-creation
        // spelling of the same path.
        REQUIRE(first.recover());
        const auto conflict = second.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);
    }
    REQUIRE(second.recover());
}

TEST_CASE("D1-2 rejects equivalent lexical path aliases") {
    TempLog log;
    const auto alias = log.path.parent_path() / "." / log.path.filename();
    LocalFileDurableStore first(log.path);
    LocalFileDurableStore second(alias);

    REQUIRE(first.recover());
    const auto conflict = second.recover();
    REQUIRE(!conflict);
    REQUIRE(conflict.error().code == FailureCode::transition_rejected);
}

TEST_CASE("D1-2 retries a missing path claim against its new owner") {
    TempLog log;
    LocalFileStoreOptions options;
    options.create_if_missing = false;
    LocalFileDurableStore first(log.path, options);
    const auto missing = first.recover();
    REQUIRE(!missing);
    REQUIRE(missing.error().code == FailureCode::backend_unavailable);
    REQUIRE(!std::filesystem::exists(log.path));
    {
        LocalFileDurableStore second(log.path);
        REQUIRE(second.recover());
        const auto retry = first.recover();
        REQUIRE(!retry);
        REQUIRE(retry.error().code == FailureCode::transition_rejected);
    }
    REQUIRE(first.recover());
}

#if defined(_WIN32)
TEST_CASE("D1-2 serializes Windows case-alias creation before ownership") {
    TempLog log;
    auto alias = log.path;
    alias.replace_extension(".LOG");
    LocalFileDurableStore first(log.path);
    LocalFileDurableStore second(alias);
    std::atomic<bool> start{false};
    bool first_ready = false;
    bool second_ready = false;
    FailureCode first_error = FailureCode::internal_error;
    FailureCode second_error = FailureCode::internal_error;
    std::thread first_thread([&] {
        while (!start.load()) std::this_thread::yield();
        const auto recovered = first.recover();
        first_ready = recovered && recovered.value().status == RecoveryStatus::Complete;
        if (!recovered) first_error = recovered.error().code;
    });
    std::thread second_thread([&] {
        while (!start.load()) std::this_thread::yield();
        const auto recovered = second.recover();
        second_ready = recovered && recovered.value().status == RecoveryStatus::Complete;
        if (!recovered) second_error = recovered.error().code;
    });
    start.store(true);
    first_thread.join();
    second_thread.join();
    REQUIRE(first_ready != second_ready);
    REQUIRE((first_ready ? second_error : first_error) == FailureCode::transition_rejected);
}

TEST_CASE("D1-2 rejects Windows Unicode case aliases of a live log") {
    TempLog log;
    const auto stem = log.path.stem().native();
    log.path = log.path.parent_path() /
               std::filesystem::path{stem + L"-\u00e9\u0436.log"};
    const auto alias = log.path.parent_path() /
                       std::filesystem::path{stem + L"-\u00c9\u0416.log"};
    const auto stream = DurableStreamId{"unicode-path-owner"};
    LocalFileDurableStore second(alias);
    {
        LocalFileDurableStore first(log.path);
        REQUIRE(first.recover());
        REQUIRE(std::filesystem::equivalent(log.path, alias));
        const auto conflict = second.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);
        const auto appended = first.append(batch(
            "unicode-path-batch", {expected(stream, 1)},
            {record(stream, 1, "payload")}));
        REQUIRE(appended);
        REQUIRE(appended.value().status == MutationStatus::Committed);
    }
    const auto recovered = second.recover();
    REQUIRE(recovered);
    REQUIRE(recovered.value().status == RecoveryStatus::Complete);
    REQUIRE(recovered.value().committed_records == 1);
}
#endif

TEST_CASE("D1-2 rejects an existing hard-link alias and releases its claim") {
    TempLog log;
    TempLog alias;
    LocalFileDurableStore second(alias.path);
    {
        LocalFileDurableStore first(log.path);
        REQUIRE(first.recover());
        std::error_code error;
        std::filesystem::create_hard_link(log.path, alias.path, error);
        if (error) {
            std::cout << "Skipped hard-link ownership fixture: "
                      << error.message() << '\n';
            return;
        }
        REQUIRE(std::filesystem::equivalent(log.path, alias.path));
        const auto conflict = second.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);
    }
    REQUIRE(second.recover());
}

TEST_CASE("D1-2 permits distinct simultaneously owned files") {
    TempLog first_log;
    TempLog second_log;
    LocalFileDurableStore first(first_log.path);
    LocalFileDurableStore second(second_log.path);
    REQUIRE(first.recover());
    REQUIRE(second.recover());
    REQUIRE(!std::filesystem::equivalent(first_log.path, second_log.path));
    const auto stream = DurableStreamId{"distinct-path-owner"};
    const auto first_append = first.append(batch(
        "distinct-batch-one", {expected(stream, 1)}, {record(stream, 1, "one")}));
    const auto second_append = second.append(batch(
        "distinct-batch-two", {expected(stream, 1)}, {record(stream, 1, "two")}));
    REQUIRE(first_append);
    REQUIRE(second_append);
    REQUIRE(first_append.value().status == MutationStatus::Committed);
    REQUIRE(second_append.value().status == MutationStatus::Committed);
}

TEST_CASE("D1-2 creates a dangling symbolic target under one ownership claim") {
    TempLog target;
    TempLog alias;
    std::error_code error;
    std::filesystem::create_symlink(target.path, alias.path, error);
    if (error) {
        std::cout << "Skipped symbolic-link ownership fixture: "
                  << error.message() << '\n';
        return;
    }
    LocalFileDurableStore second(target.path);
    {
        LocalFileDurableStore first(alias.path);
        REQUIRE(first.recover());
        REQUIRE(std::filesystem::equivalent(alias.path, target.path));
        const auto conflict = second.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);
    }
    REQUIRE(second.recover());
}

TEST_CASE("D1-2 binds a relative log across host working-directory changes") {
    RelativeLogFixture fixture;
    const auto first_path = fixture.first / "store.log";
    const auto second_path = fixture.second / "store.log";
    const auto stream = DurableStreamId{"relative-owner"};
    {
        LocalFileDurableStore other(second_path);
        REQUIRE(other.recover());
    }
    const auto other_log_bytes = std::filesystem::file_size(second_path);

    std::filesystem::current_path(fixture.first);
    {
        LocalFileDurableStore store("store.log");
        REQUIRE(store.recover());
        std::filesystem::current_path(fixture.second);

        LocalFileDurableStore duplicate(first_path);
        const auto conflict = duplicate.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);

        const auto appended = store.append(batch(
            "relative-batch", {expected(stream, 1)},
            {record(stream, 1, "bound-payload")}));
        REQUIRE(appended);
        REQUIRE(appended.value().status == MutationStatus::Committed);
        REQUIRE(std::filesystem::file_size(second_path) == other_log_bytes);
        const auto recovered = store.recover();
        REQUIRE(recovered);
        REQUIRE(recovered.value().committed_records == 1);
        REQUIRE(store.path().is_absolute());
        REQUIRE(std::filesystem::equivalent(store.path(), first_path));
    }

    LocalFileDurableStore first(first_path);
    LocalFileDurableStore second(second_path);
    const auto first_recovery = first.recover();
    const auto second_recovery = second.recover();
    REQUIRE(first_recovery);
    REQUIRE(second_recovery);
    REQUIRE(first_recovery.value().committed_records == 1);
    REQUIRE(second_recovery.value().committed_records == 0);
    const auto retained = first.read({stream, 1});
    REQUIRE(retained);
    REQUIRE(retained.value().status == StorageReadStatus::Found);
}

TEST_CASE("D1-2 resolves a directory symbolic hop before its parent component") {
#ifdef _WIN32
    std::cout << "SKIP F25 POSIX directory symlink/.. traversal requires Linux\n";
#else
    RelativeLogFixture fixture;
    const auto nested = fixture.second / "nested";
    const auto hop = fixture.first / "hop";
    std::filesystem::create_directory(nested);
    struct Cleanup final {
        std::filesystem::path hop;
        std::filesystem::path nested;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove(hop, error);
            std::filesystem::remove(nested, error);
        }
    } cleanup{hop, nested};
    std::error_code error;
    std::filesystem::create_directory_symlink(nested, hop, error);
    if (error) {
        std::cout << "SKIP F25 real directory symbolic-link hop: " << error.message() << '\n';
        return;
    }
    const DurableStreamId stream{"hop-owner"};
    for (const auto& pair : {std::make_pair(fixture.first, "left-log"),
                             std::make_pair(fixture.second, "right-log")}) {
        LocalFileDurableStore store(pair.first / "store.log");
        REQUIRE(store.recover());
        REQUIRE(store.append(batch(pair.second, {expected(stream, 1)},
                                   {record(stream, 1, pair.second)})));
    }
    const auto requested = hop / ".." / "store.log";
    REQUIRE(std::filesystem::equivalent(requested, fixture.second / "store.log"));
    {
        LocalFileDurableStore store(requested);
        REQUIRE(store.recover());
        REQUIRE(std::filesystem::equivalent(store.path(), requested));
        REQUIRE(store.read({stream, 1}).value().record->canonical_payload == "right-log");
        LocalFileDurableStore duplicate(fixture.second / "store.log");
        const auto conflict = duplicate.recover();
        REQUIRE(!conflict);
        REQUIRE(conflict.error().code == FailureCode::transition_rejected);
    }
    LocalFileDurableStore reacquired(fixture.second / "store.log");
    REQUIRE(reacquired.recover());
    std::cout << "F25 real_directory_symlink_parent=PASS correct_payload=right-log\n";
#endif
}

TEST_CASE("D1-2 does not replace a missing physical parent with a lexical path") {
#ifdef _WIN32
    std::cout << "SKIP F25 POSIX missing-parent traversal requires Linux\n";
#else
    RelativeLogFixture fixture;
    const auto physical = fixture.first / "store.log";
    {
        LocalFileDurableStore store(physical);
        REQUIRE(store.recover());
    }
    const auto before = file_bytes(physical);
    LocalFileDurableStore missing(fixture.first / "absent" / ".." / "store.log");
    const auto result = missing.recover();
    std::cout << "F25 missing_parent_refused=" << !result << '\n';
    REQUIRE(!result);
    REQUIRE(result.error().code == FailureCode::backend_unavailable);
    REQUIRE(file_bytes(physical) == before);
    LocalFileDurableStore correct(physical);
    REQUIRE(correct.recover());
#endif
}

int main() { return adelia::test::run_all(); }
