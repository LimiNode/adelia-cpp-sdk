#include "test.hpp"

#include <adelia/durable.hpp>

#include <optional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace adelia;
using namespace adelia::durable;

namespace {

CanonicalDigestProfile profile(std::string id = "test-profile") {
    return {std::move(id), 1, "sha-256", 1};
}

DurableRecordEnvelope record(const DurableStreamId& stream, Sequence sequence,
                             const CanonicalDigestProfile& digest_profile,
                             std::string payload,
                             std::optional<QualifiedDigest> predecessor =
                                 std::nullopt) {
    const auto digest = digest_canonical_bytes(digest_profile, payload);
    REQUIRE(digest);
    return {stream, sequence, digest_profile, digest.value(),
            std::move(payload), std::move(predecessor)};
}

ExpectedStreamHead expected(const DurableStreamId& stream, Sequence next,
                            std::optional<QualifiedDigest> last = std::nullopt) {
    return {stream, next, std::move(last)};
}

DurableBatch batch(const char* id, std::vector<ExpectedStreamHead> heads,
                   std::vector<DurableRecordEnvelope> records) {
    return {DurableBatchId{id}, std::move(heads), std::move(records)};
}

}  // namespace

TEST_CASE("D1 reads retain exact confirmed batch membership without publishing failed proposals") {
    InMemoryConformanceStore store;
    const DurableStreamId a{"a"}, b{"b"};
    const auto a1 = record(a, 1, profile(), "a1");
    const auto a2 = record(a, 2, profile(), "a2", a1.qualified_content_digest);
    const auto b1 = record(b, 1, profile(), "b1");
    const auto proposal = batch("three-members", {expected(a, 1), expected(b, 1)}, {a1, b1, a2});
    store.fail_next_commit();
    REQUIRE(!store.append(proposal));
    const auto absent = store.read({a, 1});
    REQUIRE(absent && absent.value().status == StorageReadStatus::Empty);
    REQUIRE(!absent.value().record && !absent.value().batch_membership);
    REQUIRE(store.append(proposal).value().status == MutationStatus::Committed);
    for (const auto& item : std::vector<std::pair<ReadRequest, std::size_t>>{
             {{a, 1}, 0}, {{b, 1}, 1}, {{a, 2}, 2}}) {
        const auto read = store.read(item.first);
        REQUIRE(read && read.value().status == StorageReadStatus::Found);
        REQUIRE(read.value().batch_membership);
        const auto& membership = *read.value().batch_membership;
        REQUIRE(membership.batch_id == proposal.batch_id);
        REQUIRE(membership.record_index == item.second && membership.record_count == 3U);
    }
    REQUIRE(store.append(proposal).value().status == MutationStatus::Conflict);
    store.set_available(false);
    const auto unavailable = store.read({a, 1});
    REQUIRE(unavailable && unavailable.value().status == StorageReadStatus::Unavailable);
    REQUIRE(!unavailable.value().batch_membership);
    store.set_available(true);
    REQUIRE(store.corrupt_payload_for_test(a, 1, "tampered"));
    const auto corrupt = store.read({a, 2});
    REQUIRE(corrupt && corrupt.value().status == StorageReadStatus::Corrupt);
    REQUIRE(!corrupt.value().record && !corrupt.value().batch_membership);
}

TEST_CASE("D1 status spaces have stable names") {
    REQUIRE(std::string{to_string(StorageReadStatus::Found)} == "Found");
    REQUIRE(storage_read_status_from_string("Unavailable").value() ==
            StorageReadStatus::Unavailable);
    REQUIRE(payload_interpretation_status_from_string("Incompatible").value() ==
            PayloadInterpretationStatus::Incompatible);
    REQUIRE(mutation_status_from_string("Committed").value() ==
            MutationStatus::Committed);
    REQUIRE(recovery_status_from_string("NeedsReconciliation").value() ==
            RecoveryStatus::NeedsReconciliation);
    REQUIRE(std::string{to_string(RecoveryStatus::Complete)} == "Complete");
    REQUIRE(std::string{to_string(RecoveryStatus::Incomplete)} == "Incomplete");
    REQUIRE(std::string{to_string(RecoveryStatus::Conflict)} == "Conflict");
    REQUIRE(std::string{to_string(RecoveryStatus::Blocked)} == "Blocked");
    REQUIRE(std::string{to_string(RecoveryStatus::NeedsReconciliation)} ==
            "NeedsReconciliation");
    REQUIRE(std::string{to_string(static_cast<StorageReadStatus>(255))} ==
            "Unknown");
    REQUIRE(std::string{
                to_string(static_cast<PayloadInterpretationStatus>(255))} ==
            "Unknown");
    REQUIRE(std::string{to_string(static_cast<MutationStatus>(255))} ==
            "Unknown");
    REQUIRE(std::string{to_string(static_cast<RecoveryStatus>(255))} ==
            "Unknown");
    const auto unknown_storage = storage_read_status_from_string("future");
    REQUIRE(!unknown_storage);
    REQUIRE(unknown_storage.error().code == FailureCode::invalid_argument);
    const auto unknown_interpretation =
        payload_interpretation_status_from_string("future");
    REQUIRE(!unknown_interpretation);
    REQUIRE(unknown_interpretation.error().code ==
            FailureCode::invalid_argument);
    const auto unknown_mutation = mutation_status_from_string("future");
    REQUIRE(!unknown_mutation);
    REQUIRE(unknown_mutation.error().code == FailureCode::invalid_argument);
    const auto unknown_recovery = recovery_status_from_string("future");
    REQUIRE(!unknown_recovery);
    REQUIRE(unknown_recovery.error().code == FailureCode::invalid_argument);
}

TEST_CASE("D1 appends and reads stream-local records") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto digest_profile = profile();
    const auto first = record(stream, 1, digest_profile, "one");

    const auto result = store.append(
        batch("batch-1", {expected(stream, 1)}, {first}));
    REQUIRE(result);
    REQUIRE(result.value().status == MutationStatus::Committed);

    const auto found = store.read({stream, 1});
    REQUIRE(found);
    REQUIRE(found.value().status == StorageReadStatus::Found);
    REQUIRE(found.value().record.has_value());
    REQUIRE(found.value().record->canonical_payload == "one");
    REQUIRE(store.read({stream, 2}));
    REQUIRE(store.read({stream, 2}).value().status == StorageReadStatus::Empty);
    const auto stream_head = store.head(stream);
    REQUIRE(stream_head);
    REQUIRE(stream_head.value().next_sequence == 2);
    REQUIRE(stream_head.value().last_digest.has_value());
}

TEST_CASE("D1 separates profile interpretation from storage integrity") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto known_profile = profile();
    const auto unknown_profile = profile("future-profile");
    const auto future = record(stream, 1, unknown_profile, "future");

    REQUIRE(store.append(batch("batch-future", {expected(stream, 1)},
                               {future})));
    const auto found = store.read({stream, 1});
    REQUIRE(found);
    REQUIRE(found.value().status == StorageReadStatus::Found);
    REQUIRE(found.value().record.has_value());

    const PayloadProfilePolicy policy{{known_profile}, {}};
    const auto interpretation = classify_payload(*found.value().record, policy);
    REQUIRE(interpretation);
    REQUIRE(interpretation.value().status ==
            PayloadInterpretationStatus::Unsupported);
    const PayloadProfilePolicy incompatible{{}, {unknown_profile}};
    const auto incompatible_result =
        classify_payload(*found.value().record, incompatible);
    REQUIRE(incompatible_result);
    REQUIRE(incompatible_result.value().status ==
            PayloadInterpretationStatus::Incompatible);
    REQUIRE(store.corrupt_payload_for_test(stream, 1, "tampered"));
    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Corrupt);
}

TEST_CASE("D1 batch CAS is atomic across owner streams") {
    InMemoryConformanceStore store;
    const auto digest_profile = profile();
    const auto stream_a = DurableStreamId{"owner-a"};
    const auto stream_b = DurableStreamId{"owner-b"};
    const auto first_a = record(stream_a, 1, digest_profile, "a");
    const auto first_b = record(stream_b, 1, digest_profile, "b");

    const auto committed = store.append(
        batch("batch-atomic", {expected(stream_a, 1), expected(stream_b, 1)},
              {first_b, first_a}));
    REQUIRE(committed);
    REQUIRE(committed.value().status == MutationStatus::Committed);
    REQUIRE(store.read({stream_a, 1}));
    REQUIRE(store.read({stream_a, 1}).value().status == StorageReadStatus::Found);
    REQUIRE(store.read({stream_b, 1}));
    REQUIRE(store.read({stream_b, 1}).value().status == StorageReadStatus::Found);

    const auto stale = record(stream_a, 2, digest_profile, "stale",
                               first_a.qualified_content_digest);
    const auto conflict = store.append(
        batch("batch-conflict", {expected(stream_a, 1)}, {stale}));
    REQUIRE(conflict);
    REQUIRE(conflict.value().status == MutationStatus::Conflict);
    REQUIRE(store.read({stream_a, 2}));
    REQUIRE(store.read({stream_a, 2}).value().status == StorageReadStatus::Empty);

    const auto cross_stream = record(stream_b, 2, digest_profile, "b2",
                                     first_b.qualified_content_digest);
    const auto cross_conflict = store.append(
        batch("batch-cross-conflict", {expected(stream_a, 1),
                                        expected(stream_b, 2,
                                                first_b.qualified_content_digest)},
              {stale, cross_stream}));
    REQUIRE(cross_conflict);
    REQUIRE(cross_conflict.value().status == MutationStatus::Conflict);
    REQUIRE(store.read({stream_b, 2}));
    REQUIRE(store.read({stream_b, 2}).value().status == StorageReadStatus::Empty);
}

TEST_CASE("D1 repeated committed batch id is a conflict without republishing") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, profile(), "one");
    const auto proposal = batch("batch-repeat", {expected(stream, 1)}, {first});

    const auto committed = store.append(proposal);
    REQUIRE(committed);
    REQUIRE(committed.value().status == MutationStatus::Committed);

    const auto repeated = store.append(proposal);
    REQUIRE(repeated);
    REQUIRE(repeated.value().status == MutationStatus::Conflict);
    REQUIRE(repeated.value().batch_id == DurableBatchId{"batch-repeat"});

    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Found);
    REQUIRE(store.read({stream, 2}));
    REQUIRE(store.read({stream, 2}).value().status == StorageReadStatus::Empty);
    const auto stream_head = store.head(stream);
    REQUIRE(stream_head);
    REQUIRE(stream_head.value().next_sequence == 2);
}

TEST_CASE("D1 checks every expected head, including guard-only streams") {
    InMemoryConformanceStore store;
    const auto digest_profile = profile();
    const auto stream_a = DurableStreamId{"owner-a"};
    const auto stream_b = DurableStreamId{"owner-b"};
    const auto first_a = record(stream_a, 1, digest_profile, "a");
    const auto first_b = record(stream_b, 1, digest_profile, "b");
    REQUIRE(store.append(batch("batch-seed-a", {expected(stream_a, 1)},
                               {first_a})));
    REQUIRE(store.append(batch("batch-seed-b", {expected(stream_b, 1)},
                               {first_b})));

    const auto next_a = record(stream_a, 2, digest_profile, "a2",
                               first_a.qualified_content_digest);
    const auto stale_guard = store.append(
        batch("batch-stale-guard",
              {expected(stream_a, 2, first_a.qualified_content_digest),
               expected(stream_b, 1)},
              {next_a}));
    REQUIRE(stale_guard);
    REQUIRE(stale_guard.value().status == MutationStatus::Conflict);
    REQUIRE(store.read({stream_a, 2}));
    REQUIRE(store.read({stream_a, 2}).value().status == StorageReadStatus::Empty);
}

TEST_CASE("D1 rejects duplicate expected heads and wrong predecessors") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto digest_profile = profile();
    const auto first = record(stream, 1, digest_profile, "one");

    const auto duplicate = store.append(
        batch("batch-duplicate-head",
              {expected(stream, 1), expected(stream, 1)}, {first}));
    REQUIRE(!duplicate);
    REQUIRE(duplicate.error().code == FailureCode::invalid_argument);

    REQUIRE(store.append(batch("batch-first", {expected(stream, 1)}, {first})));
    auto wrong_predecessor = record(stream, 2, digest_profile, "two");
    wrong_predecessor.storage_predecessor = first.qualified_content_digest;
    wrong_predecessor.storage_predecessor->value_hex[0] =
        wrong_predecessor.storage_predecessor->value_hex[0] == '0' ? '1' : '0';
    const auto rejected = store.append(
        batch("batch-wrong-predecessor",
              {expected(stream, 2, first.qualified_content_digest)},
              {wrong_predecessor}));
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::validation_failed);
}

TEST_CASE("D1 rejects envelope identity mismatch and unsupported algorithms") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first_profile = profile("profile-a");
    const auto other_profile = profile("profile-b");
    const auto other_digest = digest_canonical_bytes(other_profile, "payload");
    REQUIRE(other_digest);
    DurableRecordEnvelope mismatched{stream, 1, first_profile,
                                    other_digest.value(), "payload", std::nullopt};
    const auto mismatch = store.append(
        batch("batch-profile-mismatch", {expected(stream, 1)}, {mismatched}));
    REQUIRE(!mismatch);
    REQUIRE(mismatch.error().code == FailureCode::invalid_argument);

    const auto classifier = classify_payload(mismatched, {{first_profile}, {}});
    REQUIRE(!classifier);
    REQUIRE(classifier.error().code == FailureCode::validation_failed);

    const CanonicalDigestProfile future_algorithm{
        "future-profile", 1, "future-hash", 1};
    DurableRecordEnvelope unsupported{stream, 1, future_algorithm,
                                      {future_algorithm, std::string(64, '0')},
                                      "payload", std::nullopt};
    const auto unsupported_result = store.append(
        batch("batch-unsupported-algorithm", {expected(stream, 1)},
              {unsupported}));
    REQUIRE(!unsupported_result);
    REQUIRE(unsupported_result.error().code == FailureCode::validation_failed);
    const auto unsupported_interpretation =
        classify_payload(unsupported, {{}, {}});
    REQUIRE(unsupported_interpretation);
    REQUIRE(unsupported_interpretation.value().status ==
            PayloadInterpretationStatus::Unsupported);
}

TEST_CASE("D1 rejects invalid predecessor and digest without mutation") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto digest_profile = profile();
    auto invalid = record(stream, 1, digest_profile, "one");
    invalid.qualified_content_digest.value_hex.assign(64, '0');
    const auto digest_failure =
        store.append(batch("batch-invalid-digest", {expected(stream, 1)},
                           {invalid}));
    REQUIRE(!digest_failure);
    REQUIRE(digest_failure.error().code == FailureCode::validation_failed);
    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Empty);

    const auto first = record(stream, 1, digest_profile, "one");
    REQUIRE(store.append(batch("batch-valid", {expected(stream, 1)},
                               {first})));
    auto invalid_next = record(stream, 3, digest_profile, "three");
    invalid_next.storage_predecessor = first.qualified_content_digest;
    const auto sequence_failure = store.append(
        batch("batch-invalid-sequence",
              {expected(stream, 2, first.qualified_content_digest)},
              {invalid_next}));
    REQUIRE(!sequence_failure);
    REQUIRE(sequence_failure.error().code == FailureCode::validation_failed);
    REQUIRE(store.read({stream, 2}));
    REQUIRE(store.read({stream, 2}).value().status == StorageReadStatus::Empty);
}

TEST_CASE("D1 unavailable and simulated commit failure are explicit") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto first = record(stream, 1, profile(), "one");

    store.set_available(false);
    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Unavailable);
    const auto unavailable =
        store.append(batch("batch-unavailable", {expected(stream, 1)}, {first}));
    REQUIRE(!unavailable);
    REQUIRE(unavailable.error().code == FailureCode::backend_unavailable);

    store.set_available(true);
    store.fail_next_commit();
    const auto interrupted =
        store.append(batch("batch-interrupted", {expected(stream, 1)}, {first}));
    REQUIRE(!interrupted);
    REQUIRE(store.read({stream, 1}));
    REQUIRE(store.read({stream, 1}).value().status == StorageReadStatus::Empty);
}

TEST_CASE("D1 corruption is fail-closed for tail reads, heads and appends") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    const auto digest_profile = profile();
    const auto first = record(stream, 1, digest_profile, "one");
    REQUIRE(store.append(batch("batch-corrupt-seed", {expected(stream, 1)},
                               {first})));
    REQUIRE(store.corrupt_payload_for_test(stream, 1, "tampered"));

    const auto past_tail = store.read({stream, 2});
    REQUIRE(past_tail);
    REQUIRE(past_tail.value().status == StorageReadStatus::Corrupt);

    const auto corrupt_head = store.head(stream);
    REQUIRE(!corrupt_head);
    REQUIRE(corrupt_head.error().code == FailureCode::validation_failed);

    const auto successor = record(stream, 2, digest_profile, "two",
                                  first.qualified_content_digest);
    const auto append_result = store.append(
        batch("batch-over-corruption",
              {expected(stream, 2, first.qualified_content_digest)},
              {successor}));
    REQUIRE(!append_result);
    REQUIRE(append_result.error().code == FailureCode::validation_failed);
}

TEST_CASE("D1 head acquisition reports unavailable storage") {
    InMemoryConformanceStore store;
    const auto stream = DurableStreamId{"owner-a"};
    store.set_available(false);
    const auto result = store.head(stream);
    REQUIRE(!result);
    REQUIRE(result.error().code == FailureCode::backend_unavailable);
}

TEST_CASE("D1 rejects sequence overflow before publication") {
    const auto zero = checked_sequence_successor(0);
    REQUIRE(!zero);
    REQUIRE(zero.error().code == FailureCode::invalid_argument);

    const auto terminal = checked_sequence_successor(
        std::numeric_limits<Sequence>::max());
    REQUIRE(!terminal);
    REQUIRE(terminal.error().code == FailureCode::sequence_exhausted);

    const auto penultimate = checked_sequence_successor(
        std::numeric_limits<Sequence>::max() - 1);
    REQUIRE(penultimate);
    REQUIRE(penultimate.value() == std::numeric_limits<Sequence>::max());
}

TEST_CASE("D1 publication failure leaves all streams invisible") {
    InMemoryConformanceStore store;
    const auto digest_profile = profile();
    const auto stream_a = DurableStreamId{"owner-a"};
    const auto stream_b = DurableStreamId{"owner-b"};
    const auto first_a = record(stream_a, 1, digest_profile, "a");
    const auto first_b = record(stream_b, 1, digest_profile, "b");

    store.fail_next_commit();
    const auto interrupted = store.append(
        batch("batch-publication-failure",
              {expected(stream_a, 1), expected(stream_b, 1)},
              {first_a, first_b}));
    REQUIRE(!interrupted);
    REQUIRE(interrupted.error().code == FailureCode::backend_unavailable);
    REQUIRE(store.read({stream_a, 1}));
    REQUIRE(store.read({stream_a, 1}).value().status == StorageReadStatus::Empty);
    REQUIRE(store.read({stream_b, 1}));
    REQUIRE(store.read({stream_b, 1}).value().status == StorageReadStatus::Empty);

    const auto retry = store.append(
        batch("batch-publication-retry",
              {expected(stream_a, 1), expected(stream_b, 1)},
              {first_a, first_b}));
    REQUIRE(retry);
    REQUIRE(retry.value().status == MutationStatus::Committed);
}

TEST_CASE("D1 invalid read requests are not storage corruption") {
    InMemoryConformanceStore store;
    const auto invalid = store.read({DurableStreamId{}, 1});
    REQUIRE(!invalid);
    REQUIRE(invalid.error().code == FailureCode::invalid_argument);
}

int main() { return adelia::test::run_all(); }
