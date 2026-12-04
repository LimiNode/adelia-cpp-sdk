#pragma once

#include "../core/digest.hpp"
#include "../core/ids.hpp"
#include "../core/result.hpp"

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// \file protocol.hpp
/// \brief Backend-neutral D1 durable-record protocol and local conformance store.
///
/// \details This header materializes the D1-0 contract in
/// `docs/DURABLE_EXECUTION.md`.  It owns storage envelopes, stream-local
/// ordering, expected-head CAS and result-space separation.  It does not own
/// workflow scheduling, A5b physical effects, crash-safe persistence or
/// recovery claims; those remain in their documented layers.
///
/// The implementation status is tracked in
/// `docs/IMPLEMENTATION_STATUS.md`.  The D1-1 implementation is
/// deterministic-local only.

namespace adelia::durable {

namespace detail {
struct InMemoryConformanceStoreTestAccess;
}

/// \brief Strong identity for one owner-controlled durable stream.
struct DurableStreamIdTag;
/// \brief Strong identity for one backend transaction batch.
struct DurableBatchIdTag;

/// \brief Typed durable stream identity.
using DurableStreamId = StrongId<DurableStreamIdTag>;
/// \brief Typed backend batch identity.
using DurableBatchId = StrongId<DurableBatchIdTag>;

/// \brief Facts reported by a storage read, distinct from interpretation.
enum class StorageReadStatus {
    Found, ///< A verified record was found at the requested position.
    Empty, ///< The requested position is absent from an intact stream.
    Unavailable, ///< The backend could not answer the read.
    Corrupt, ///< Envelope, digest or predecessor integrity could not be verified.
};

/// \brief Compatibility of an intact payload with a requested profile.
enum class PayloadInterpretationStatus {
    Supported, ///< The profile and digest are supported for this operation.
    Unsupported, ///< The record is well formed but this implementation lacks support.
    Incompatible, ///< The understood profile cannot be used for the requested operation.
};

/// \brief Result of expected-head compare-and-append mutation.
enum class MutationStatus {
    Committed, ///< All expected heads matched and the batch became visible.
    Conflict, ///< At least one expected head did not match; nothing was published.
};

/// \brief D1 recovery assessments reserved for later durable adapters.
enum class RecoveryStatus {
    Complete, ///< All required checkpoint/tail evidence was recovered.
    Incomplete, ///< Recovery evidence is missing but not yet contradictory.
    Conflict, ///< Recovery found mutually inconsistent evidence or identity.
    Blocked, ///< Recovery cannot proceed under the current authority/fencing state.
    NeedsReconciliation, ///< An uncertain effect or tail requires explicit reconciliation.
};

/// \brief Storage envelope around an owner-specific canonical payload.
///
/// \details The envelope is not a semantic owner.  Its predecessor is a storage
/// integrity link, not causal, plan or effect lineage.  The profile embedded
/// in \ref qualified_content_digest must agree with \ref canonical_profile.
struct DurableRecordEnvelope final {
    DurableStreamId stream_id; ///< Owner stream to which this record belongs.
    Sequence stream_sequence{0}; ///< One-based sequence local to \ref stream_id.
    CanonicalDigestProfile canonical_profile; ///< Canonical payload profile and revision.
    QualifiedDigest qualified_content_digest; ///< Digest qualified by the same profile and algorithm revision.
    std::string canonical_payload; ///< Canonical bytes owned by the producing subsystem.
    /// \brief Digest of the previous record in this storage stream, if any.
    std::optional<QualifiedDigest> storage_predecessor;

    /// \brief Check envelope framing and profile identity agreement.
    ///
    /// \details This does not prove that the current implementation can verify the
    /// named digest algorithm; use storage read/append validation for that
    /// claim.
    bool structurally_valid() const noexcept;
};

/// \brief Verified tail position of one owner stream.
struct DurableStreamHead final {
    DurableStreamId stream_id; ///< Stream whose head was read.
    Sequence next_sequence{1}; ///< Sequence that the next append must use.
    std::optional<QualifiedDigest> last_digest; ///< Digest of the last record, absent for an empty stream.

    /// \brief Whether this head denotes a stream with no records.
    bool empty() const noexcept {
        return next_sequence == 1 && !last_digest.has_value();
    }
};

/// \brief CAS precondition for one stream in a durable batch.
struct ExpectedStreamHead final {
    DurableStreamId stream_id; ///< Stream whose current head is required.
    Sequence next_sequence{1}; ///< Next sequence expected by the proposal.
    std::optional<QualifiedDigest> last_digest; ///< Digest expected at the current tail, if the stream is non-empty.

    /// \brief Check that the CAS operand has a usable identity and sequence.
    bool valid() const noexcept {
        return static_cast<bool>(stream_id) && next_sequence != 0;
    }
};

/// \brief Atomic append proposal across one or more owner streams.
///
/// \ref batch_id is backend transaction identity only.  It is not a semantic
/// global sequence, causal clock, owner identity or A5b effect identity.
/// D1-1 treats a repeated committed batch id as \ref MutationStatus::Conflict;
/// receipt lookup and uncertain-outcome reconciliation belong to D1-2.
struct DurableBatch final {
    DurableBatchId batch_id; ///< Backend transaction identity; not a semantic operation identity.
    std::vector<ExpectedStreamHead> expected_heads; ///< All heads that must match, including guard-only streams.
    std::vector<DurableRecordEnvelope> appends; ///< Records to append in stream-local sequence order.

    /// \brief Check batch identity, CAS operands and appended envelopes.
    ///
    /// \details This is structural validation only.  It does not read storage, prove
    /// current heads or make the batch idempotent; those checks belong to
    /// \ref InMemoryConformanceStore::append and a future durable adapter.
    bool structurally_valid() const noexcept;
};

/// \brief Stream-local read position.
struct ReadRequest final {
    DurableStreamId stream_id; ///< Stream to inspect.
    Sequence stream_sequence{0}; ///< One-based stream-local position.

    /// \brief Check that the request names a concrete stream position.
    bool valid() const noexcept {
        return static_cast<bool>(stream_id) && stream_sequence != 0;
    }
};

/// \brief Physical transaction membership retained by a verified storage read.
/// \details This describes one confirmed batch, not semantic or causal identity.
/// The index is zero-based in the original append list; count includes every
/// record across all streams. It does not authenticate externally replaced logs.
struct DurableBatchMembership final {
    DurableBatchId batch_id; ///< Identity of the confirmed backend transaction.
    std::size_t record_index{0}; ///< Position in the batch's original append list.
    std::size_t record_count{0}; ///< Total appended records, including other streams.
};

/// \brief Storage read result; interpretation is a separate operation.
struct ReadResult final {
    StorageReadStatus status{StorageReadStatus::Empty}; ///< Storage fact; interpretation is not implied by `Found`.
    std::optional<DurableRecordEnvelope> record; ///< Present only for `Found`.
    std::string diagnostic; ///< Human-readable diagnostic for logs/tests, not authority evidence.
    /// \brief Original confirmed transaction membership, present only for `Found`.
    /// \details The local stores reconstruct this from append/recovery, without
    /// changing owner payloads or the D1 v1 file format. Owners may impose a
    /// narrower membership profile; generic D1 permits arbitrary valid batches.
    std::optional<DurableBatchMembership> batch_membership{};
};

/// \brief Result of a durable batch mutation.
struct MutationReceipt final {
    MutationStatus status{MutationStatus::Conflict}; ///< Storage mutation result.
    DurableBatchId batch_id; ///< Batch identity associated with the result.
    std::string diagnostic; ///< Human-readable diagnostic for logs/tests.
};

/// \brief Supported and explicitly incompatible interpretation profiles.
struct PayloadProfilePolicy final {
    std::vector<CanonicalDigestProfile> supported; ///< Profiles this operation can interpret.
    /// \brief Profiles understood but forbidden for this operation/recovery path.
    std::vector<CanonicalDigestProfile> incompatible;
};

/// \brief Interpretation outcome for an integrity-verified envelope.
struct PayloadInterpretation final {
    /// \brief Compatibility result after integrity validation.
    PayloadInterpretationStatus status{
        PayloadInterpretationStatus::Unsupported};
    std::string diagnostic; ///< Human-readable diagnostic for logs/tests.
};

/// \brief Parse a storage-read status spelling.
/// \return The parsed status, or `invalid_argument` when the spelling is
/// unknown.  Parse failure is not a storage verdict.
Result<StorageReadStatus> storage_read_status_from_string(
    std::string_view value);
/// \brief Parse a payload-interpretation status spelling.
/// \return The parsed status, or `invalid_argument` when the spelling is
/// unknown.  Parse failure is not an interpretation verdict.
Result<PayloadInterpretationStatus> payload_interpretation_status_from_string(
    std::string_view value);
/// \brief Parse a mutation status spelling.
/// \return The parsed status, or `invalid_argument` when the spelling is
/// unknown.  Parse failure is not a mutation conflict.
Result<MutationStatus> mutation_status_from_string(std::string_view value);
/// \brief Parse a recovery status spelling.
/// \return The parsed status, or `invalid_argument` when the spelling is
/// unknown.  Parse failure is not a recovery assessment.
Result<RecoveryStatus> recovery_status_from_string(std::string_view value);

/// \brief Return the stable spelling of a storage-read status.
const char* to_string(StorageReadStatus value) noexcept;
/// \brief Return the stable spelling of a payload-interpretation status.
const char* to_string(PayloadInterpretationStatus value) noexcept;
/// \brief Return the stable spelling of a mutation status.
const char* to_string(MutationStatus value) noexcept;
/// \brief Return the stable spelling of a recovery status.
const char* to_string(RecoveryStatus value) noexcept;

/// \brief Advance a one-based stream sequence without unsigned wraparound.
/// \return `FailureCode::sequence_exhausted` at the maximum representable
/// sequence, or `invalid_argument` for zero.
Result<Sequence> checked_sequence_successor(Sequence value);

/// \brief Verify and classify a payload under an interpretation policy.
///
/// \details Framing/profile mismatch and digest mismatch return a `Result` failure.
/// Unknown profiles or digest algorithms return
/// \ref adelia::durable::PayloadInterpretationStatus::Unsupported; a known profile that is
/// forbidden by the policy returns \ref adelia::durable::PayloadInterpretationStatus::Incompatible;
/// a supported and verified profile returns
/// \ref adelia::durable::PayloadInterpretationStatus::Supported.  See
/// `docs/DURABLE_EXECUTION.md`.
Result<PayloadInterpretation> classify_payload(
    const DurableRecordEnvelope& record,
    const PayloadProfilePolicy& policy);

/// \brief Serialized in-memory implementation of the D1-1 conformance protocol.
///
/// \details Public operations are mutex-serialized so readers cannot observe the two
/// internal state swaps separately.  This is a deterministic-local conformance
/// store, not crash-safe or power-loss durable storage.
///
/// Typical use keeps the semantic payload owner outside this class:
/// \code
/// auto result = store.append(batch);
/// if (result && result.value().status == MutationStatus::Committed) {
///     // The owner may now record the durable mutation receipt.
/// }
/// \endcode
class InMemoryConformanceStore final {
public:
    /// \brief Construct an empty deterministic-local conformance store.
    ///
    /// \details The store owns a mutex protecting all public operations.  It is
    /// intentionally non-copyable and non-movable; keep one instance in the
    /// owning test or adapter scope rather than transferring live state.
    InMemoryConformanceStore() = default;
    InMemoryConformanceStore(const InMemoryConformanceStore&) = delete;
    InMemoryConformanceStore& operator=(
        const InMemoryConformanceStore&) = delete;
    InMemoryConformanceStore(InMemoryConformanceStore&&) = delete;
    InMemoryConformanceStore& operator=(InMemoryConformanceStore&&) = delete;

    /// \brief Read one stream position or report a storage read status.
    Result<ReadResult> read(const ReadRequest& request) const;
    /// \brief Validate and atomically append a batch under all expected heads.
    /// \return `Conflict` or a failure without publishing partial state.
    /// \details The complete success result is prepared before publication and
    /// moved on return. Exceptions may escape validation/preparation, including
    /// diagnostic allocation; the committed projection remains unchanged.
    Result<MutationReceipt> append(const DurableBatch& batch);

    /// \brief Acquire an integrity-checked stream head.
    ///
    /// \details Unavailable storage, corruption and sequence exhaustion are returned as
    /// failures rather than authoritative head values.
    Result<DurableStreamHead> head(const DurableStreamId& stream_id) const;

    /// \brief Enable/disable the simulated backend for subsequent operations.
    void set_available(bool available);
    /// \brief Inject one failure immediately before the publication boundary.
    ///
    /// \details This proves local all-or-nothing publication only; it is not crash
    /// simulation or process/power-loss durability evidence.
    void fail_next_commit();

    /// \brief Test-only payload tamper hook for integrity regressions.
    bool corrupt_payload_for_test(const DurableStreamId& stream_id,
                                  Sequence stream_sequence,
                                  std::string replacement);

private:
    friend class LocalFileDurableStore;
    friend struct detail::InMemoryConformanceStoreTestAccess;

    struct StoredRecord final {
        DurableRecordEnvelope envelope;
        std::size_t batch_index{0};
        std::size_t record_index{0};
        std::size_t record_count{0};
    };

    struct StoredStream final {
        DurableStreamId id;
        std::vector<StoredRecord> records;
    };

    const StoredStream* find_stream(const DurableStreamId& stream_id) const;
    StoredStream* find_stream(const DurableStreamId& stream_id);
    Result<DurableStreamHead> head_unlocked(
        const DurableStreamId& stream_id) const;
    bool has_committed_batch(const DurableBatchId& batch_id) const;

    mutable std::mutex m_mutex;
    bool m_available{true};
    bool m_fail_next_commit{false};
    std::vector<StoredStream> m_streams;
    std::vector<DurableBatchId> m_committed_batches;
};

}  // namespace adelia::durable
