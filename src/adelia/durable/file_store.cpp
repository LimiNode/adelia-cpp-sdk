#include "file_store.hpp"

#include "../core/digest.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace adelia::durable {
namespace {

constexpr std::string_view kFileHeader = "ADELIA-D1-FILE-1";
constexpr std::string_view kFrameMagic = "D1FRAME1";
constexpr std::string_view kCommitMagic = "D1COMMIT";
constexpr std::size_t kFramePrefixBytes = 8U + 8U;
constexpr std::size_t kDigestBytes = 64U;
constexpr std::size_t kCommitBytes = 8U;
constexpr std::size_t kEncodedU64Bytes = 8U;
// These are conservative lower bounds for one syntactically decodable
// element.  They are used only to reject impossible counts before reserve;
// full structural validation still happens after decoding.
constexpr std::size_t kMinimumEncodedHeadBytes =
    kEncodedU64Bytes + kEncodedU64Bytes + 1U;
constexpr std::size_t kMinimumEncodedProfileBytes =
    kEncodedU64Bytes * 4U;
constexpr std::size_t kMinimumEncodedDigestBytes =
    kMinimumEncodedProfileBytes + kEncodedU64Bytes + 64U;
constexpr std::size_t kMinimumEncodedRecordBytes =
    kEncodedU64Bytes + kEncodedU64Bytes + kMinimumEncodedProfileBytes +
    kMinimumEncodedDigestBytes + kEncodedU64Bytes + 1U;
// Decoding materializes vector entries in addition to the encoded strings in
// the frame.  Keep that representation overhead bounded by a fixed multiple
// of the actual payload rather than allowing an attacker-controlled count to
// reserve the whole 64 MiB profile at once.
constexpr std::size_t kDecodedStorageAmplification = 4U;
const CanonicalDigestProfile kFrameDigestProfile{
    "adelia-d1-file-frame", 1, "sha-256", 1};

Failure failure(FailureCode code, std::string message,
                bool retryable = false) {
    return {code, std::move(message), retryable};
}

std::mutex& path_registry_mutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_set<std::string>& path_registry() {
    static auto* registry = new std::unordered_set<std::string>;
    return *registry;
}

Result<std::filesystem::path> normalized_log_path(const std::filesystem::path& path) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error) {
        return Result<std::filesystem::path>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot normalize durable log path", true));
    }
    // Resolve directory links before removing parent components. Missing
    // parents must not be cancelled lexically into a different existing log.
    error.clear();
    const auto parent = std::filesystem::canonical(absolute.parent_path(), error);
    if (error) {
        return Result<std::filesystem::path>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot resolve durable log parent", true));
    }
    // The final file may be absent (including a dangling final symlink).
    auto canonical = std::filesystem::weakly_canonical(
        parent / absolute.filename(), error);
    if (error) {
        return Result<std::filesystem::path>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot resolve durable log path", true));
    }
    return Result<std::filesystem::path>::success(std::move(canonical));
}

void append_u64(std::string& output, std::uint64_t value) {
    for (unsigned int index = 0; index < 8U; ++index) {
        const auto byte = static_cast<unsigned char>(
            (value >> (8U * index)) & static_cast<std::uint64_t>(0xffU));
        output.push_back(static_cast<char>(byte));
    }
}

bool read_u64(std::string_view input, std::size_t& offset,
              std::uint64_t& value) {
    if (offset > input.size() || input.size() - offset < 8U) return false;
    value = 0;
    for (unsigned int index = 0; index < 8U; ++index) {
        const auto byte = static_cast<std::uint64_t>(
            static_cast<unsigned char>(input[offset + index]));
        value |= byte << (8U * index);
    }
    offset += 8U;
    return true;
}

bool append_size(std::string& output, std::size_t value) {
    if (value > static_cast<std::size_t>(
                    std::numeric_limits<std::uint64_t>::max())) {
        return false;
    }
    append_u64(output, static_cast<std::uint64_t>(value));
    return true;
}

void append_string(std::string& output, std::string_view value) {
    append_u64(output, static_cast<std::uint64_t>(value.size()));
    output.append(value.data(), value.size());
}

bool read_string(std::string_view input, std::size_t& offset,
                 std::uint64_t maximum, std::string& value) {
    std::uint64_t length = 0;
    if (!read_u64(input, offset, length) || length > maximum ||
        length > static_cast<std::uint64_t>(
                     std::numeric_limits<std::size_t>::max()) ||
        offset > input.size() ||
        input.size() - offset < static_cast<std::size_t>(length)) {
        return false;
    }
    value.assign(input.data() + offset, static_cast<std::size_t>(length));
    offset += static_cast<std::size_t>(length);
    return true;
}

void append_profile(std::string& output,
                    const CanonicalDigestProfile& profile) {
    append_string(output, profile.canonical_profile_id);
    append_u64(output, profile.canonical_profile_revision);
    append_string(output, profile.algorithm_id);
    append_u64(output, profile.algorithm_revision);
}

bool read_profile(std::string_view input, std::size_t& offset,
                  std::uint64_t maximum, CanonicalDigestProfile& profile) {
    std::string canonical_id;
    std::string algorithm_id;
    if (!read_string(input, offset, maximum, canonical_id) ||
        !read_u64(input, offset, profile.canonical_profile_revision) ||
        !read_string(input, offset, maximum, algorithm_id) ||
        !read_u64(input, offset, profile.algorithm_revision)) {
        return false;
    }
    profile.canonical_profile_id = std::move(canonical_id);
    profile.algorithm_id = std::move(algorithm_id);
    return profile.valid();
}

void append_digest(std::string& output, const QualifiedDigest& digest) {
    append_profile(output, digest.profile);
    append_string(output, digest.value_hex);
}

bool read_digest(std::string_view input, std::size_t& offset,
                 std::uint64_t maximum, QualifiedDigest& digest) {
    return read_profile(input, offset, maximum, digest.profile) &&
           read_string(input, offset, maximum, digest.value_hex) &&
           digest.valid();
}

void append_optional_digest(std::string& output,
                           const std::optional<QualifiedDigest>& digest) {
    output.push_back(digest.has_value() ? '\x01' : '\x00');
    if (digest) append_digest(output, *digest);
}

bool read_optional_digest(std::string_view input, std::size_t& offset,
                          std::uint64_t maximum,
                          std::optional<QualifiedDigest>& digest) {
    if (offset > input.size() || input.size() - offset < 1U) return false;
    const auto present = static_cast<unsigned char>(input[offset++]);
    if (present == 0U) {
        digest.reset();
        return true;
    }
    if (present != 1U) return false;
    QualifiedDigest value;
    if (!read_digest(input, offset, maximum, value)) return false;
    digest = std::move(value);
    return true;
}

Result<std::string> encode_batch(const DurableBatch& batch,
                                 std::uint64_t maximum) {
    if (!batch.structurally_valid()) {
        return Result<std::string>::failure(
            failure(FailureCode::invalid_argument,
                    "durable batch is not structurally valid"));
    }
    std::string payload;
    payload.reserve(256U);
    append_string(payload, batch.batch_id.value());
    if (!append_size(payload, batch.expected_heads.size())) {
        return Result<std::string>::failure(
            failure(FailureCode::validation_failed, "head count overflow"));
    }
    for (const auto& head : batch.expected_heads) {
        append_string(payload, head.stream_id.value());
        append_u64(payload, head.next_sequence);
        append_optional_digest(payload, head.last_digest);
    }
    if (!append_size(payload, batch.appends.size())) {
        return Result<std::string>::failure(
            failure(FailureCode::validation_failed, "append count overflow"));
    }
    for (const auto& record : batch.appends) {
        append_string(payload, record.stream_id.value());
        append_u64(payload, record.stream_sequence);
        append_profile(payload, record.canonical_profile);
        append_digest(payload, record.qualified_content_digest);
        append_string(payload, record.canonical_payload);
        append_optional_digest(payload, record.storage_predecessor);
    }
    if (payload.size() > static_cast<std::size_t>(maximum)) {
        return Result<std::string>::failure(
            failure(FailureCode::validation_failed,
                    "durable frame exceeds configured limit"));
    }
    return Result<std::string>::success(std::move(payload));
}

Result<DurableBatch> decode_batch(std::string_view payload,
                                  std::uint64_t maximum) try {
    const auto payload_size = payload.size();
    const auto storage_limit =
        std::numeric_limits<std::size_t>::max() /
        kDecodedStorageAmplification;
    const std::size_t decoded_storage_budget =
        payload_size > storage_limit
            ? std::numeric_limits<std::size_t>::max()
            : payload_size * kDecodedStorageAmplification;
    std::size_t remaining_storage_budget = decoded_storage_budget;
    std::size_t offset = 0;
    std::string batch_id;
    if (!read_string(payload, offset, maximum, batch_id)) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::validation_failed, "invalid batch id"));
    }
    std::uint64_t head_count = 0;
    if (!read_u64(payload, offset, head_count) || head_count > maximum ||
        offset > payload.size() || payload.size() - offset < kEncodedU64Bytes ||
        head_count > static_cast<std::uint64_t>(
                          (payload.size() - offset - kEncodedU64Bytes) /
                          kMinimumEncodedHeadBytes) ||
        head_count > static_cast<std::uint64_t>(
                          std::numeric_limits<std::size_t>::max())) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::validation_failed, "invalid expected-head count"));
    }
    if (head_count >
        remaining_storage_budget / sizeof(ExpectedStreamHead)) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::budget_exceeded,
                    "durable batch head storage exceeds decode budget"));
    }
    remaining_storage_budget -=
        static_cast<std::size_t>(head_count) * sizeof(ExpectedStreamHead);
    std::vector<ExpectedStreamHead> heads;
    heads.reserve(static_cast<std::size_t>(head_count));
    for (std::uint64_t index = 0; index < head_count; ++index) {
        std::string stream_id;
        ExpectedStreamHead head;
        if (!read_string(payload, offset, maximum, stream_id) ||
            !read_u64(payload, offset, head.next_sequence) ||
            !read_optional_digest(payload, offset, maximum, head.last_digest)) {
            return Result<DurableBatch>::failure(
                failure(FailureCode::validation_failed,
                        "invalid expected stream head"));
        }
        head.stream_id = DurableStreamId{std::move(stream_id)};
        heads.push_back(std::move(head));
    }
    std::uint64_t append_count = 0;
    if (!read_u64(payload, offset, append_count) || append_count > maximum ||
        offset > payload.size() ||
        append_count > static_cast<std::uint64_t>(
                             (payload.size() - offset) /
                             kMinimumEncodedRecordBytes) ||
        append_count > static_cast<std::uint64_t>(
                             std::numeric_limits<std::size_t>::max())) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::validation_failed, "invalid append count"));
    }
    if (append_count >
        remaining_storage_budget / sizeof(DurableRecordEnvelope)) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::budget_exceeded,
                    "durable batch record storage exceeds decode budget"));
    }
    std::vector<DurableRecordEnvelope> appends;
    appends.reserve(static_cast<std::size_t>(append_count));
    for (std::uint64_t index = 0; index < append_count; ++index) {
        DurableRecordEnvelope record;
        std::string stream_id;
        if (!read_string(payload, offset, maximum, stream_id) ||
            !read_u64(payload, offset, record.stream_sequence) ||
            !read_profile(payload, offset, maximum, record.canonical_profile) ||
            !read_digest(payload, offset, maximum,
                         record.qualified_content_digest) ||
            !read_string(payload, offset, maximum, record.canonical_payload) ||
            !read_optional_digest(payload, offset, maximum,
                                  record.storage_predecessor)) {
            return Result<DurableBatch>::failure(
                failure(FailureCode::validation_failed,
                        "invalid durable record envelope"));
        }
        record.stream_id = DurableStreamId{std::move(stream_id)};
        appends.push_back(std::move(record));
    }
    if (offset != payload.size()) {
        return Result<DurableBatch>::failure(
            failure(FailureCode::validation_failed,
                    "trailing bytes in durable batch frame"));
    }
    return Result<DurableBatch>::success(
        DurableBatch{DurableBatchId{std::move(batch_id)}, std::move(heads),
                     std::move(appends)});
} catch (const std::bad_alloc&) {
    return Result<DurableBatch>::failure(
        failure(FailureCode::internal_error,
                "durable batch decoding allocation failed", true));
} catch (const std::length_error&) {
    return Result<DurableBatch>::failure(
        failure(FailureCode::budget_exceeded,
                "durable batch exceeds implementation length limits"));
}

struct SerializedFrame final {
    std::string body;
    std::string complete;
};

Result<SerializedFrame> serialize_frame(const DurableBatch& batch,
                                        std::uint64_t maximum) {
    const auto encoded = encode_batch(batch, maximum);
    if (!encoded) return Result<SerializedFrame>::failure(encoded.error());
    // Exercise the exact recovery decoder before publication. A frame that
    // cannot be materialized within the decoder budget is never committed.
    const auto decoded = decode_batch(encoded.value(), maximum);
    if (!decoded) return Result<SerializedFrame>::failure(decoded.error());
    const auto digest = digest_canonical_bytes(kFrameDigestProfile,
                                               encoded.value());
    if (!digest) return Result<SerializedFrame>::failure(digest.error());
    SerializedFrame frame;
    frame.body.reserve(kFramePrefixBytes + encoded.value().size() +
                       kDigestBytes);
    frame.body.append(kFrameMagic.data(), kFrameMagic.size());
    append_u64(frame.body,
               static_cast<std::uint64_t>(encoded.value().size()));
    frame.body.append(encoded.value());
    frame.body.append(digest.value().value_hex);
    frame.complete = frame.body;
    frame.complete.append(kCommitMagic.data(), kCommitMagic.size());
    return Result<SerializedFrame>::success(std::move(frame));
}

bool write_bytes(std::ofstream& output, std::string_view bytes) {
    if (bytes.size() > static_cast<std::size_t>(
                           std::numeric_limits<std::streamsize>::max())) {
        return false;
    }
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

bool truncate_file(const std::filesystem::path& path, std::uintmax_t size) {
    std::error_code error;
    std::filesystem::resize_file(path, size, error);
    return !error;
}

Result<void> unavailable(std::string message) {
    return Result<void>::failure(
        failure(FailureCode::backend_unavailable, std::move(message), true));
}

}  // namespace

const char* to_string(LocalFileTailDisposition value) noexcept {
    switch (value) {
        case LocalFileTailDisposition::Clean: return "Clean";
        case LocalFileTailDisposition::DiscardedUncommitted:
            return "DiscardedUncommitted";
        case LocalFileTailDisposition::Corrupt: return "Corrupt";
    }
    return "Unknown";
}

LocalFileDurableStore::LocalFileDurableStore(std::filesystem::path path,
                                             LocalFileStoreOptions options)
    : m_path(std::move(path)), m_options(options) {}

LocalFileDurableStore::~LocalFileDurableStore() { release_path_unlocked(); }

Result<void> LocalFileDurableStore::ensure_ready_unlocked() const {
    if (!m_options.valid() || m_path.empty()) {
        return Result<void>::failure(
            failure(FailureCode::invalid_argument,
                    "invalid local durable store configuration"));
    }
    if (!m_ready || !m_store) return unavailable("durable store requires recovery");
    return Result<void>::success();
}

Result<void> LocalFileDurableStore::claim_path_unlocked() {
    if (m_path_claimed) return Result<void>::success();
    auto normalized = normalized_log_path(m_path);
    if (!normalized) return Result<void>::failure(normalized.error());
    std::lock_guard<std::mutex> lock(path_registry_mutex());
    std::error_code error;
    const bool exists = std::filesystem::exists(normalized.value(), error);
    if (error) {
        return Result<void>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot inspect durable log path", true));
    }
    if (!exists) {
        if (!m_options.create_if_missing) {
            return Result<void>::failure(
                failure(FailureCode::backend_unavailable,
                        "durable log does not exist", true));
        }
        // Registered paths must exist before another claim checks equivalence.
        std::ofstream created(normalized.value(), std::ios::binary | std::ios::trunc);
        if (!created || !write_bytes(created, kFileHeader) || !created.flush()) {
            return Result<void>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot create durable log", true));
        }
        created.close();
        if (!created) {
            return Result<void>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot close new durable log", true));
        }
        normalized = normalized_log_path(normalized.value());
        if (!normalized) return Result<void>::failure(normalized.error());
    }
    auto key = normalized.value().generic_u8string();
    for (const auto& owned_key : path_registry()) {
        const bool equivalent = key == owned_key || std::filesystem::equivalent(
            normalized.value(), std::filesystem::u8path(owned_key), error);
        if (error) {
            return Result<void>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot compare durable log ownership", true));
        }
        if (equivalent) {
            return Result<void>::failure(
                failure(FailureCode::transition_rejected,
                        "durable log path is already owned by another adapter instance"));
        }
    }
    // Prepare the key before registry publication. After insertion, only
    // non-throwing moves and the ownership flag remain.
    m_path_key = std::move(key);
    path_registry().insert(m_path_key);
    m_path = normalized.take_value();
    m_path_claimed = true;
    return Result<void>::success();
}

void LocalFileDurableStore::release_path_unlocked() noexcept {
    if (!m_path_claimed) return;
    std::lock_guard<std::mutex> lock(path_registry_mutex());
    path_registry().erase(m_path_key);
    m_path_key.clear();
    m_path_claimed = false;
}


Result<LocalFileRecoveryReport> LocalFileDurableStore::recover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return recover_unlocked();
}

Result<LocalFileRecoveryReport> LocalFileDurableStore::recover_unlocked() try {
    LocalFileRecoveryReport report;
    m_ready = false;
    m_store.reset();
    if (!m_options.valid() || m_path.empty()) {
        return Result<LocalFileRecoveryReport>::failure(
            failure(FailureCode::invalid_argument,
                    "invalid local durable store configuration"));
    }
    const auto claimed = claim_path_unlocked();
    if (!claimed) {
        return Result<LocalFileRecoveryReport>::failure(claimed.error());
    }

    std::error_code error;
    const auto file_size = std::filesystem::file_size(m_path, error);
    if (error || file_size > m_options.maximum_log_bytes ||
        file_size > static_cast<std::uintmax_t>(
                         std::numeric_limits<std::size_t>::max())) {
        return Result<LocalFileRecoveryReport>::failure(
            failure(FailureCode::backend_unavailable,
                    "durable log cannot be read within configured limits", true));
    }
    std::ifstream input(m_path, std::ios::binary);
    if (!input) {
        return Result<LocalFileRecoveryReport>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot open durable log", true));
    }
    std::string bytes(static_cast<std::size_t>(file_size), '\0');
    if (!bytes.empty()) {
        input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!input) {
            return Result<LocalFileRecoveryReport>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot read durable log", true));
        }
    }
    if (bytes.size() < kFileHeader.size() ||
        bytes.compare(0, kFileHeader.size(), kFileHeader) != 0) {
        report.status = RecoveryStatus::Conflict;
        report.tail = LocalFileTailDisposition::Corrupt;
        report.diagnostic = "durable log header is invalid";
        return Result<LocalFileRecoveryReport>::success(std::move(report));
    }

    auto rebuilt = std::make_unique<InMemoryConformanceStore>();
    std::size_t offset = kFileHeader.size();
    std::size_t last_good = offset;
    while (offset < bytes.size()) {
        const std::size_t remaining = bytes.size() - offset;
        if (remaining < kFramePrefixBytes) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame prefix is incomplete; bytes retained";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        if (bytes.compare(offset, kFrameMagic.size(), kFrameMagic) != 0) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame magic is invalid";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        std::size_t length_offset = offset + kFrameMagic.size();
        std::uint64_t payload_size = 0;
        if (!read_u64(bytes, length_offset, payload_size) ||
            payload_size > m_options.maximum_frame_bytes ||
            payload_size > static_cast<std::uint64_t>(
                                std::numeric_limits<std::size_t>::max())) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame size is invalid";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        const std::size_t payload = static_cast<std::size_t>(payload_size);
        if (payload > std::numeric_limits<std::size_t>::max() -
                           kFramePrefixBytes - kDigestBytes - kCommitBytes) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame size overflows host limits";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        const std::size_t total = kFramePrefixBytes + payload + kDigestBytes +
                                  kCommitBytes;
        if (remaining < total - kCommitBytes) {
            // v1 has no independently authenticated length. A short body may
            // instead be a committed frame with a damaged length field.
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame boundary is ambiguous; bytes retained";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        const std::size_t payload_offset = offset + kFramePrefixBytes;
        const std::size_t digest_offset = payload_offset + payload;
        const std::size_t commit_offset = digest_offset + kDigestBytes;
        const auto digest = digest_canonical_bytes(
            kFrameDigestProfile,
            std::string_view(bytes.data() + payload_offset, payload));
        if (!digest || bytes.compare(digest_offset, kDigestBytes,
                                     digest.value().value_hex) != 0) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable frame digest mismatch";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        const auto decoded = decode_batch(
            std::string_view(bytes.data() + payload_offset, payload),
            m_options.maximum_frame_bytes);
        if (!decoded) {
            if (decoded.error().code != FailureCode::validation_failed) {
                m_ready = false;
                m_store.reset();
                return Result<LocalFileRecoveryReport>::failure(decoded.error());
            }
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = decoded.error().message;
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        if (remaining < total) {
            const auto marker_bytes = remaining - (total - kCommitBytes);
            if (!decoded.value().structurally_valid() ||
                bytes.compare(commit_offset, marker_bytes,
                              kCommitMagic.substr(0, marker_bytes)) != 0) {
                report.status = RecoveryStatus::Conflict;
                report.tail = LocalFileTailDisposition::Corrupt;
                report.diagnostic = "durable incomplete tail is invalid; bytes retained";
                return Result<LocalFileRecoveryReport>::success(std::move(report));
            }
            // The complete digest-checked, exactly decoded body establishes
            // its boundary. Only a missing suffix of its marker is discarded.
            if (!truncate_file(m_path, static_cast<std::uintmax_t>(last_good))) {
                return Result<LocalFileRecoveryReport>::failure(
                    failure(FailureCode::backend_unavailable,
                            "cannot truncate verified uncommitted tail", true));
            }
            report.tail = LocalFileTailDisposition::DiscardedUncommitted;
            report.diagnostic = "discarded verified body without complete commit marker";
            break;
        }
        if (bytes.compare(commit_offset, kCommitBytes, kCommitMagic) != 0) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "durable commit marker is invalid";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        const auto replayed = rebuilt->append(decoded.value());
        if (!replayed) {
            if (replayed.error().code == FailureCode::backend_unavailable ||
                replayed.error().code == FailureCode::internal_error ||
                replayed.error().code == FailureCode::budget_exceeded) {
                m_ready = false;
                m_store.reset();
                return Result<LocalFileRecoveryReport>::failure(
                    replayed.error());
            }
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = replayed.error().message;
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        if (replayed.value().status != MutationStatus::Committed) {
            report.status = RecoveryStatus::Conflict;
            report.tail = LocalFileTailDisposition::Corrupt;
            report.diagnostic = "replayed durable batch conflicted";
            return Result<LocalFileRecoveryReport>::success(std::move(report));
        }
        ++report.committed_batches;
        report.committed_records +=
            static_cast<std::uint64_t>(decoded.value().appends.size());
        offset += total;
        last_good = offset;
    }

    report.status = RecoveryStatus::Complete;
    if (report.diagnostic.empty()) report.diagnostic = "durable log recovered";
    m_store = std::move(rebuilt);
    m_ready = true;
    return Result<LocalFileRecoveryReport>::success(std::move(report));
} catch (const std::bad_alloc&) {
    m_ready = false;
    m_store.reset();
    return Result<LocalFileRecoveryReport>::failure(
        failure(FailureCode::internal_error,
                "durable recovery allocation failed"));
} catch (const std::length_error&) {
    m_ready = false;
    m_store.reset();
    return Result<LocalFileRecoveryReport>::failure(
        failure(FailureCode::validation_failed,
                "durable recovery exceeded implementation length limits"));
}

Result<ReadResult> LocalFileDurableStore::read(
    const ReadRequest& request) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto ready = ensure_ready_unlocked();
    if (!ready) return Result<ReadResult>::failure(ready.error());
    return m_store->read(request);
}

Result<DurableStreamHead> LocalFileDurableStore::head(
    const DurableStreamId& stream_id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto ready = ensure_ready_unlocked();
    if (!ready) return Result<DurableStreamHead>::failure(ready.error());
    return m_store->head(stream_id);
}

Result<MutationReceipt> LocalFileDurableStore::append(const DurableBatch& batch) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto ready = ensure_ready_unlocked();
    if (!ready) return Result<MutationReceipt>::failure(ready.error());
    const auto frame = serialize_frame(batch, m_options.maximum_frame_bytes);
    if (!frame) return Result<MutationReceipt>::failure(frame.error());

    std::error_code size_error;
    const auto current_size = std::filesystem::file_size(m_path, size_error);
    if (size_error) {
        return Result<MutationReceipt>::failure(
            failure(FailureCode::backend_unavailable,
                    "cannot inspect durable log size before append", true));
    }
    const auto maximum_log_bytes =
        static_cast<std::uintmax_t>(m_options.maximum_log_bytes);
    const auto physical_frame_bytes =
        static_cast<std::uintmax_t>(frame.value().complete.size());
    if (current_size > maximum_log_bytes ||
        physical_frame_bytes > maximum_log_bytes - current_size) {
        // Duplicate identity remains a conformance conflict when no bytes
        // remain. This read-only preflight must not publish memory state.
        if (m_store->has_committed_batch(batch.batch_id)) {
            return Result<MutationReceipt>::success(
                {MutationStatus::Conflict, batch.batch_id,
                 "batch identity was already committed"});
        }
        return Result<MutationReceipt>::failure(
            failure(FailureCode::validation_failed,
                    "durable append would exceed configured log limit"));
    }

    try {
        auto committed = m_store->append(batch);
        if (!committed) return committed;
        if (committed.value().status != MutationStatus::Committed) return committed;

        const auto reset_after_failure = [this]() {
            m_next_fault = FaultInjectionPoint::None;
            const auto recovered = recover_unlocked();
            if (!recovered || recovered.value().status != RecoveryStatus::Complete) {
                m_ready = false;
                m_store.reset();
            }
        };
        const auto fault = m_next_fault;
        m_next_fault = FaultInjectionPoint::None;
        if (fault == FaultInjectionPoint::AllocationAfterMemoryPublication) {
            // Test-only payload allocation, independent of filebuf internals.
            auto receipt_identity = committed.value().batch_id;
            volatile auto bytes = receipt_identity.value().size();
            (void)bytes;
        }
        if (fault == FaultInjectionPoint::ExceptionAfterMemoryPublication) {
            throw fault;
        }
        if (fault == FaultInjectionPoint::BeforeFrameWrite) {
            reset_after_failure();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "injected failure before durable frame write", true));
        }
        std::ofstream output(m_path, std::ios::binary | std::ios::app);
        if (!output || !write_bytes(output, frame.value().body)) {
            m_ready = false;
            m_store.reset();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot append durable frame body", true));
        }
        if (fault == FaultInjectionPoint::ExceptionAfterFrameBodyBeforeCommit) {
            output.flush();
            throw fault;
        }
        if (fault == FaultInjectionPoint::AfterFrameBodyBeforeCommit) {
            output.flush();
            output.close();
            // Leave the incomplete tail on disk and require an explicit recovery
            // pass so its DiscardedUncommitted evidence is observable to the
            // caller.
            m_ready = false;
            m_store.reset();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "injected failure before durable commit marker", true));
        }
        if (!write_bytes(output, kCommitMagic) || !output.flush()) {
            output.close();
            m_ready = false;
            m_store.reset();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "cannot publish durable commit marker", true));
        }
        output.close();
        if (!output) {
            m_ready = false;
            m_store.reset();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "durable frame close failed", true));
        }
        if (fault == FaultInjectionPoint::ExceptionAfterCommitBeforeAcknowledgement) {
            throw fault;
        }
        if (fault == FaultInjectionPoint::AfterCommitBeforeAcknowledgement) {
            m_ready = false;
            m_store.reset();
            return Result<MutationReceipt>::failure(
                failure(FailureCode::backend_unavailable,
                        "durable commit outcome requires recovery", true));
        }
        return committed;
    } catch (...) {
        // Memory may have advanced, and the file outcome may be uncertain.
        // Invalidate without allocating; only explicit recovery may re-admit it.
        m_ready = false;
        m_store.reset();
        m_next_fault = FaultInjectionPoint::None;
        throw;
    }
}

}  // namespace adelia::durable
