#include "protocol.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <limits>
#include <mutex>
#include <type_traits>
#include <utility>

namespace adelia::durable {
namespace {

static_assert(std::is_nothrow_move_constructible_v<Result<MutationReceipt>>,
              "published receipts must move without throwing");

bool same_profile(const CanonicalDigestProfile& lhs,
                  const CanonicalDigestProfile& rhs) noexcept {
    return lhs.canonical_profile_id == rhs.canonical_profile_id &&
           lhs.canonical_profile_revision == rhs.canonical_profile_revision &&
           lhs.algorithm_id == rhs.algorithm_id &&
           lhs.algorithm_revision == rhs.algorithm_revision;
}

bool same_digest(const QualifiedDigest& lhs,
                 const QualifiedDigest& rhs) noexcept {
    return same_profile(lhs.profile, rhs.profile) &&
           lhs.value_hex == rhs.value_hex;
}

bool contains_profile(const std::vector<CanonicalDigestProfile>& profiles,
                      const CanonicalDigestProfile& profile) noexcept {
    return std::any_of(profiles.begin(), profiles.end(),
                       [&profile](const CanonicalDigestProfile& candidate) {
                           return same_profile(candidate, profile);
                       });
}

bool can_verify_digest(const CanonicalDigestProfile& profile) noexcept {
    return profile.algorithm_id == "sha-256" &&
           profile.algorithm_revision == 1;
}

enum class DigestVerification {
    Verified,
    Unsupported,
    Mismatch,
};

DigestVerification verify_digest(const DurableRecordEnvelope& record) {
    if (!can_verify_digest(record.canonical_profile)) {
        return DigestVerification::Unsupported;
    }
    const auto expected = digest_canonical_bytes(
        record.canonical_profile, record.canonical_payload);
    if (!expected) return DigestVerification::Mismatch;
    return same_digest(expected.value(), record.qualified_content_digest)
               ? DigestVerification::Verified
               : DigestVerification::Mismatch;
}

template <typename Records>
bool predecessor_matches(const Records& records, std::size_t index) {
    const auto& record = records[index].envelope;
    if (index == 0) return !record.storage_predecessor.has_value();
    return record.storage_predecessor.has_value() &&
           same_digest(record.storage_predecessor.value(),
                       records[index - 1].envelope.qualified_content_digest);
}

}  // namespace

bool DurableRecordEnvelope::structurally_valid() const noexcept {
    return static_cast<bool>(stream_id) && stream_sequence != 0 &&
           canonical_profile.valid() && qualified_content_digest.valid() &&
           same_profile(canonical_profile, qualified_content_digest.profile) &&
           (!storage_predecessor.has_value() || storage_predecessor->valid());
}

bool DurableBatch::structurally_valid() const noexcept {
    if (!static_cast<bool>(batch_id) || expected_heads.empty() ||
        appends.empty()) {
        return false;
    }

    for (const auto& expected : expected_heads) {
        if (!expected.valid()) return false;
        const auto duplicate = std::count_if(
            expected_heads.begin(), expected_heads.end(),
            [&expected](const ExpectedStreamHead& candidate) {
                return candidate.stream_id == expected.stream_id;
            });
        if (duplicate != 1) return false;
    }

    return std::all_of(appends.begin(), appends.end(),
                       [](const DurableRecordEnvelope& record) {
                           return record.structurally_valid();
                       });
}

Result<StorageReadStatus> storage_read_status_from_string(
    std::string_view value) {
    if (value == "Found") return Result<StorageReadStatus>::success(
        StorageReadStatus::Found);
    if (value == "Empty") return Result<StorageReadStatus>::success(
        StorageReadStatus::Empty);
    if (value == "Unavailable") return Result<StorageReadStatus>::success(
        StorageReadStatus::Unavailable);
    if (value == "Corrupt") return Result<StorageReadStatus>::success(
        StorageReadStatus::Corrupt);
    return Result<StorageReadStatus>::failure(
        {FailureCode::invalid_argument, "unknown storage-read status spelling",
         false});
}

Result<PayloadInterpretationStatus> payload_interpretation_status_from_string(
    std::string_view value) {
    if (value == "Supported") return Result<PayloadInterpretationStatus>::success(
        PayloadInterpretationStatus::Supported);
    if (value == "Unsupported") {
        return Result<PayloadInterpretationStatus>::success(
            PayloadInterpretationStatus::Unsupported);
    }
    if (value == "Incompatible") {
        return Result<PayloadInterpretationStatus>::success(
            PayloadInterpretationStatus::Incompatible);
    }
    return Result<PayloadInterpretationStatus>::failure(
        {FailureCode::invalid_argument,
         "unknown payload-interpretation status spelling", false});
}

Result<MutationStatus> mutation_status_from_string(std::string_view value) {
    if (value == "Committed") return Result<MutationStatus>::success(
        MutationStatus::Committed);
    if (value == "Conflict") return Result<MutationStatus>::success(
        MutationStatus::Conflict);
    return Result<MutationStatus>::failure(
        {FailureCode::invalid_argument, "unknown mutation status spelling",
         false});
}

Result<RecoveryStatus> recovery_status_from_string(std::string_view value) {
    if (value == "Complete") return Result<RecoveryStatus>::success(
        RecoveryStatus::Complete);
    if (value == "Incomplete") return Result<RecoveryStatus>::success(
        RecoveryStatus::Incomplete);
    if (value == "Conflict") return Result<RecoveryStatus>::success(
        RecoveryStatus::Conflict);
    if (value == "Blocked") return Result<RecoveryStatus>::success(
        RecoveryStatus::Blocked);
    if (value == "NeedsReconciliation") {
        return Result<RecoveryStatus>::success(
            RecoveryStatus::NeedsReconciliation);
    }
    return Result<RecoveryStatus>::failure(
        {FailureCode::invalid_argument, "unknown recovery status spelling",
         false});
}

const char* to_string(StorageReadStatus value) noexcept {
    switch (value) {
        case StorageReadStatus::Found: return "Found";
        case StorageReadStatus::Empty: return "Empty";
        case StorageReadStatus::Unavailable: return "Unavailable";
        case StorageReadStatus::Corrupt: return "Corrupt";
    }
    return "Unknown";
}

const char* to_string(PayloadInterpretationStatus value) noexcept {
    switch (value) {
        case PayloadInterpretationStatus::Supported: return "Supported";
        case PayloadInterpretationStatus::Unsupported: return "Unsupported";
        case PayloadInterpretationStatus::Incompatible: return "Incompatible";
    }
    return "Unknown";
}

const char* to_string(MutationStatus value) noexcept {
    switch (value) {
        case MutationStatus::Committed: return "Committed";
        case MutationStatus::Conflict: return "Conflict";
    }
    return "Unknown";
}

const char* to_string(RecoveryStatus value) noexcept {
    switch (value) {
        case RecoveryStatus::Complete: return "Complete";
        case RecoveryStatus::Incomplete: return "Incomplete";
        case RecoveryStatus::Conflict: return "Conflict";
        case RecoveryStatus::Blocked: return "Blocked";
        case RecoveryStatus::NeedsReconciliation:
            return "NeedsReconciliation";
    }
    return "Unknown";
}

Result<Sequence> checked_sequence_successor(Sequence value) {
    if (value == 0) {
        return Result<Sequence>::failure(
            {FailureCode::invalid_argument, "sequence must be one-based", false});
    }
    if (value == std::numeric_limits<Sequence>::max()) {
        return Result<Sequence>::failure(
            {FailureCode::sequence_exhausted,
             "stream sequence space is exhausted", false});
    }
    return Result<Sequence>::success(value + 1);
}

Result<PayloadInterpretation> classify_payload(
    const DurableRecordEnvelope& record, const PayloadProfilePolicy& policy) {
    if (!record.structurally_valid()) {
        return Result<PayloadInterpretation>::failure(
            {FailureCode::validation_failed,
             "record envelope failed integrity validation", false});
    }
    const auto digest_status = verify_digest(record);
    if (digest_status == DigestVerification::Mismatch) {
        return Result<PayloadInterpretation>::failure(
            {FailureCode::validation_failed,
             "record content digest does not match canonical payload", false});
    }
    if (contains_profile(policy.incompatible, record.canonical_profile)) {
        return Result<PayloadInterpretation>::success(
            {PayloadInterpretationStatus::Incompatible,
             "profile cannot be interpreted under the requested operation"});
    }
    if (!contains_profile(policy.supported, record.canonical_profile) ||
        digest_status == DigestVerification::Unsupported) {
        return Result<PayloadInterpretation>::success(
            {PayloadInterpretationStatus::Unsupported,
             "well-formed profile or digest algorithm is unsupported"});
    }
    return Result<PayloadInterpretation>::success(
        {PayloadInterpretationStatus::Supported, {}});
}

const InMemoryConformanceStore::StoredStream*
InMemoryConformanceStore::find_stream(
    const DurableStreamId& stream_id) const {
    const auto found = std::find_if(
        m_streams.begin(), m_streams.end(),
        [&stream_id](const StoredStream& stream) { return stream.id == stream_id; });
    return found == m_streams.end() ? nullptr : &*found;
}

InMemoryConformanceStore::StoredStream* InMemoryConformanceStore::find_stream(
    const DurableStreamId& stream_id) {
    const auto found = std::find_if(
        m_streams.begin(), m_streams.end(),
        [&stream_id](const StoredStream& stream) { return stream.id == stream_id; });
    return found == m_streams.end() ? nullptr : &*found;
}

template <typename Records>
bool stream_integrity_holds(const Records& records);

Result<DurableStreamHead> InMemoryConformanceStore::head(
    const DurableStreamId& stream_id) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return head_unlocked(stream_id);
}

Result<DurableStreamHead> InMemoryConformanceStore::head_unlocked(
    const DurableStreamId& stream_id) const {
    if (!static_cast<bool>(stream_id)) {
        return Result<DurableStreamHead>::failure(
            {FailureCode::invalid_argument, "invalid stream identity", false});
    }
    if (!m_available) {
        return Result<DurableStreamHead>::failure(
            {FailureCode::backend_unavailable,
             "in-memory backend is unavailable", true});
    }

    DurableStreamHead result{stream_id, 1, std::nullopt};
    const auto* stream = find_stream(stream_id);
    if (!stream || stream->records.empty()) {
        return Result<DurableStreamHead>::success(result);
    }
    if (!stream_integrity_holds(stream->records)) {
        return Result<DurableStreamHead>::failure(
            {FailureCode::validation_failed,
             "stream integrity failed while acquiring head", false});
    }
    const auto next_sequence = checked_sequence_successor(
        stream->records.back().envelope.stream_sequence);
    if (!next_sequence) {
        return Result<DurableStreamHead>::failure(next_sequence.error());
    }
    result.next_sequence = next_sequence.value();
    result.last_digest =
        stream->records.back().envelope.qualified_content_digest;
    return Result<DurableStreamHead>::success(std::move(result));
}

template <typename Records>
bool stream_integrity_holds_through(const Records& records,
                                    std::size_t index) {
    for (std::size_t current = 0; current <= index; ++current) {
        const auto& envelope = records[current].envelope;
        if (envelope.stream_sequence != current + 1 ||
            !envelope.structurally_valid() ||
            verify_digest(envelope) != DigestVerification::Verified ||
            !predecessor_matches(records, current)) {
            return false;
        }
    }
    return true;
}

template <typename Records>
bool stream_integrity_holds(const Records& records) {
    return records.empty() ||
           stream_integrity_holds_through(records, records.size() - 1);
}

Result<ReadResult> InMemoryConformanceStore::read(
    const ReadRequest& request) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (!request.valid()) {
        return Result<ReadResult>::failure(
            {FailureCode::invalid_argument, "invalid read request", false});
    }
    if (!m_available) {
        return Result<ReadResult>::success(
            {StorageReadStatus::Unavailable, std::nullopt,
             "in-memory backend is unavailable"});
    }

    const auto* stream = find_stream(request.stream_id);
    if (!stream) {
        return Result<ReadResult>::success(
            {StorageReadStatus::Empty, std::nullopt, {}});
    }

    if (request.stream_sequence > stream->records.size()) {
        if (!stream_integrity_holds(stream->records)) {
            return Result<ReadResult>::success(
                {StorageReadStatus::Corrupt, std::nullopt,
                 "record framing, digest or predecessor integrity failed"});
        }
        return Result<ReadResult>::success(
            {StorageReadStatus::Empty, std::nullopt, {}});
    }

    const auto index = static_cast<std::size_t>(request.stream_sequence - 1);
    if (!stream_integrity_holds_through(stream->records, index)) {
        return Result<ReadResult>::success(
            {StorageReadStatus::Corrupt, std::nullopt,
             "record framing, digest or predecessor integrity failed"});
    }

    const auto& stored = stream->records[index];
    return Result<ReadResult>::success(
        {StorageReadStatus::Found, stored.envelope, {},
         DurableBatchMembership{m_committed_batches[stored.batch_index],
                                stored.record_index, stored.record_count}});
}

Result<MutationReceipt> InMemoryConformanceStore::append(
    const DurableBatch& batch) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_available) {
        return Result<MutationReceipt>::failure(
            {FailureCode::backend_unavailable,
             "in-memory backend is unavailable", true});
    }
    if (!batch.structurally_valid()) {
        return Result<MutationReceipt>::failure(
            {FailureCode::invalid_argument,
             "durable batch is not structurally valid", false});
    }
    if (std::find(m_committed_batches.begin(), m_committed_batches.end(),
                  batch.batch_id) != m_committed_batches.end()) {
        return Result<MutationReceipt>::success(
            {MutationStatus::Conflict, batch.batch_id,
             "batch identity was already committed"});
    }

    std::vector<DurableStreamId> touched;
    for (const auto& record : batch.appends) {
        if (std::find(touched.begin(), touched.end(), record.stream_id) ==
            touched.end()) {
            touched.push_back(record.stream_id);
        }
    }

    for (const auto& expected : batch.expected_heads) {
        const auto current = head_unlocked(expected.stream_id);
        if (!current) {
            return Result<MutationReceipt>::failure(current.error());
        }
        if (current.value().next_sequence != expected.next_sequence ||
            current.value().last_digest.has_value() !=
                expected.last_digest.has_value() ||
            (current.value().last_digest &&
             !same_digest(*current.value().last_digest,
                          *expected.last_digest))) {
            return Result<MutationReceipt>::success(
                {MutationStatus::Conflict, batch.batch_id,
                 "expected stream head does not match"});
        }
    }

    for (const auto& stream_id : touched) {
        const auto expected = std::find_if(
            batch.expected_heads.begin(), batch.expected_heads.end(),
            [&stream_id](const ExpectedStreamHead& candidate) {
                return candidate.stream_id == stream_id;
            });
        if (expected == batch.expected_heads.end()) {
            return Result<MutationReceipt>::failure(
                {FailureCode::invalid_argument,
                 "every appended stream needs an expected head", false});
        }

        Sequence expected_sequence = expected->next_sequence;
        std::optional<QualifiedDigest> predecessor = expected->last_digest;
        const auto stream_record_count = static_cast<std::size_t>(
            std::count_if(batch.appends.begin(), batch.appends.end(),
                          [&stream_id](const DurableRecordEnvelope& record) {
                              return record.stream_id == stream_id;
                          }));
        std::size_t validated_records = 0;
        for (const auto& record : batch.appends) {
            if (record.stream_id != stream_id) continue;
            if (record.stream_sequence != expected_sequence ||
                (predecessor.has_value() !=
                 record.storage_predecessor.has_value()) ||
                (predecessor &&
                 !same_digest(*predecessor, *record.storage_predecessor)) ||
                verify_digest(record) != DigestVerification::Verified) {
                return Result<MutationReceipt>::failure(
                    {FailureCode::validation_failed,
                     "append sequence, predecessor or digest is invalid", false});
            }
            ++validated_records;
            if (record.stream_sequence ==
                    std::numeric_limits<Sequence>::max() &&
                validated_records != stream_record_count) {
                return Result<MutationReceipt>::failure(
                    {FailureCode::sequence_exhausted,
                     "stream sequence space is exhausted", false});
            }
            predecessor = record.qualified_content_digest;
            if (record.stream_sequence !=
                std::numeric_limits<Sequence>::max()) {
                const auto next_sequence =
                    checked_sequence_successor(expected_sequence);
                if (!next_sequence) {
                    return Result<MutationReceipt>::failure(
                        next_sequence.error());
                }
                expected_sequence = next_sequence.value();
            }
        }
    }

    try {
        auto staged_streams = m_streams;
        auto staged_batches = m_committed_batches;

        for (const auto& stream_id : touched) {
            auto stream = std::find_if(
                staged_streams.begin(), staged_streams.end(),
                [&stream_id](const StoredStream& candidate) {
                    return candidate.id == stream_id;
                });
            if (stream == staged_streams.end()) {
                staged_streams.push_back({stream_id, {}});
                stream = std::prev(staged_streams.end());
            }
            for (std::size_t index = 0; index < batch.appends.size(); ++index) {
                const auto& record = batch.appends[index];
                if (record.stream_id == stream_id) {
                    stream->records.push_back({record, m_committed_batches.size(),
                                               index, batch.appends.size()});
                }
            }
        }
        staged_batches.push_back(batch.batch_id);
        auto committed = Result<MutationReceipt>::success(
            {MutationStatus::Committed, batch.batch_id, {}});

        // The only live-state publication is the pair of noexcept swaps below.
        // Failure injection occurs immediately before that boundary, proving
        // that an interrupted publication leaves every stream untouched.
        if (m_fail_next_commit) {
            m_fail_next_commit = false;
            return Result<MutationReceipt>::failure(
                {FailureCode::backend_unavailable,
                 "simulated failure before batch publication", true});
        }

        m_streams.swap(staged_streams);
        m_committed_batches.swap(staged_batches);
        return committed;
    } catch (const std::exception& error) {
        return Result<MutationReceipt>::failure(
            {FailureCode::internal_error,
             std::string{"failed to stage durable batch: "} + error.what(),
             true});
    }
}

bool InMemoryConformanceStore::has_committed_batch(
    const DurableBatchId& batch_id) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return std::find(m_committed_batches.begin(), m_committed_batches.end(),
                     batch_id) != m_committed_batches.end();
}

bool InMemoryConformanceStore::corrupt_payload_for_test(
    const DurableStreamId& stream_id, Sequence stream_sequence,
    std::string replacement) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    auto* stream = find_stream(stream_id);
    if (!stream || stream_sequence == 0 ||
        stream_sequence > stream->records.size()) {
        return false;
    }
    stream->records[static_cast<std::size_t>(stream_sequence - 1)]
        .envelope.canonical_payload = std::move(replacement);
    return true;
}

void InMemoryConformanceStore::set_available(bool available) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_available = available;
}

void InMemoryConformanceStore::fail_next_commit() {
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_fail_next_commit = true;
}

}  // namespace adelia::durable
