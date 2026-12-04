#include "test.hpp"

#include <adelia/workflow/checkpoint_codec.hpp>

#include <cstdlib>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

thread_local std::optional<std::size_t> fail_allocation_after;
thread_local bool allocation_fault_hit = false;

}  // namespace

void* operator new(std::size_t size) {
    if (fail_allocation_after && size >= 128) {
        if (*fail_allocation_after == 0) {
            fail_allocation_after.reset();
            allocation_fault_hit = true;
            throw std::bad_alloc{};
        }
        --*fail_allocation_after;
    }
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
#undef ADELIA_TEST_NOINLINE

namespace {

using namespace adelia;
using namespace adelia::workflow;

struct Publication final : CoordinatorPublicationBoundary {
    std::size_t calls{0};
    CoordinatorPublicationDisposition disposition{CoordinatorPublicationDisposition::Committed};
    CoordinatorPublicationResult publish(const CoordinatorTransitionRecord&) override {
        ++calls;
        return {disposition, {}};
    }
};

ExecutionPlanRevision make_plan(std::size_t work_capacity = 2,
                                const std::string& run = "fixed-run") {
    WorkflowDefinitionDraft definition;
    definition.ref = {WorkflowDefinitionId{"fixed-definition"}, 1};
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{WorkflowNodeId{"source"}, "source", SchemaId{"text"}, 1},
                        {WorkflowNodeId{"sink"}, "sink", SchemaId{"text"}, 1}};
    definition.ports = {
        {WorkflowPortId{"source-out"}, WorkflowNodeId{"source"}, PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"sink-in"}, WorkflowNodeId{"sink"}, PortDirection::input, SchemaId{"text"}, 1, true}};
    definition.links = {{WorkflowLinkId{"link"}, WorkflowPortId{"source-out"}, WorkflowPortId{"sink-in"}}};
    definition.entry_nodes = {WorkflowNodeId{"source"}};
    definition.terminal_nodes = {WorkflowNodeId{"sink"}};
    definition.required_nodes = {WorkflowNodeId{"source"}, WorkflowNodeId{"sink"}};
    const auto validated_definition = WorkflowIrValidator{}.validate_definition(definition);
    REQUIRE(validated_definition);
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{run}, ExecutionPlanId{"fixed-plan"}, 0};
    draft.definition_ref = validated_definition.value->ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work.reserve(work_capacity);
    draft.work.push_back({LogicalWorkId{"source-work"}, WorkflowNodeId{"source"}, true});
    draft.work.push_back({LogicalWorkId{"sink-work"}, WorkflowNodeId{"sink"}, true});
    draft.dependencies = {{LogicalDependencyId{"dependency"}, LogicalWorkId{"source-work"}, LogicalWorkId{"sink-work"}}};
    draft.entry_work = {LogicalWorkId{"source-work"}};
    draft.terminal_work = {LogicalWorkId{"sink-work"}};
    auto validated = WorkflowIrValidator{}.validate_plan(std::move(draft), *validated_definition.value);
    REQUIRE(validated);
    return std::move(*validated.value);
}

CoordinatorWorkAttemptRef begin_source(LocalWorkflowCoordinator& coordinator) {
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"source-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    auto attempt = coordinator.current_attempt(LogicalWorkId{"source-work"});
    REQUIRE(attempt);
    return std::move(*attempt);
}

FixedPlanCoordinatorCheckpoint saved_source(bool complete = true, std::size_t work_capacity = 2) {
    Publication publication;
    LocalWorkflowCoordinator coordinator(make_plan(work_capacity), publication);
    const auto attempt = begin_source(coordinator);
    if (complete) {
        REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), attempt,
                                         LocalWorkResolution::CommittedCompleted)
                    .disposition == CoordinatorOperationDisposition::Committed);
    }
    auto checkpoint = coordinator.checkpoint_fixed_plan();
    REQUIRE(checkpoint);
    return checkpoint.take_value();
}

std::vector<std::string> tokens(const std::string& bytes) {
    std::vector<std::string> result;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto colon = bytes.find(':', offset);
        REQUIRE(colon != std::string::npos);
        const auto length = std::stoull(bytes.substr(offset, colon - offset));
        REQUIRE(length <= bytes.size() - colon - 1U);
        result.push_back(bytes.substr(colon + 1U, static_cast<std::size_t>(length)));
        offset = colon + 1U + static_cast<std::size_t>(length);
    }
    return result;
}

std::string frame(const std::vector<std::string>& fields) {
    std::string result;
    for (const auto& field : fields) result += std::to_string(field.size()) + ':' + field;
    return result;
}

}  // namespace

TEST_CASE("Fixed workflow checkpoint roundtrip recovers completed work without publication") {
    const auto initial = make_plan();
    const auto checkpoint = saved_source();
    const auto bytes = encode_fixed_plan_checkpoint(initial, checkpoint);
    REQUIRE(bytes);
    auto decoded = decode_fixed_plan_checkpoint(bytes.value(), initial);
    REQUIRE(decoded);
    const auto encoded_again = encode_fixed_plan_checkpoint(initial, decoded.value());
    REQUIRE(encoded_again);
    REQUIRE(encoded_again.value() == bytes.value());
    Publication publication;
    auto recovered = LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), decoded.value(), publication);
    REQUIRE(recovered);
    REQUIRE(publication.calls == 0);
    auto& coordinator = *recovered.value();
    REQUIRE(!coordinator.current_attempt(LogicalWorkId{"source-work"}));
    REQUIRE(coordinator.find_work_state(LogicalWorkId{"source-work"})->disposition ==
            LocalWorkDisposition::CommittedCompleted);
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"reexecute-completed"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), LogicalWorkId{"sink-work"},
                                   CoordinatorWorkAttemptId{"source-attempt"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), LogicalWorkId{"sink-work"},
                                   CoordinatorWorkAttemptId{"sink-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(publication.calls == 1);
}

TEST_CASE("Fixed workflow publication callback stages committed prefix plus exact candidate") {
    const auto initial = make_plan();
    struct CheckpointPublication final : CoordinatorPublicationBoundary {
        const ExecutionPlanRevision* initial{nullptr};
        LocalWorkflowCoordinator* coordinator{nullptr};
        std::optional<std::string> bytes;
        CoordinatorPublicationResult publish(const CoordinatorTransitionRecord& candidate) override {
            auto prefix = coordinator->checkpoint_fixed_plan();
            if (!prefix) return {CoordinatorPublicationDisposition::Failed, "prefix refused"};
            prefix.value().records.push_back(candidate);
            auto encoded = encode_fixed_plan_checkpoint(*initial, prefix.value());
            if (!encoded) return {CoordinatorPublicationDisposition::Failed, "candidate refused"};
            bytes.emplace(encoded.take_value());
            return {CoordinatorPublicationDisposition::Committed, {}};
        }
    } publication;
    LocalWorkflowCoordinator coordinator(make_plan(), publication);
    publication.initial = &initial;
    publication.coordinator = &coordinator;
    const auto attempt = begin_source(coordinator);
    REQUIRE(publication.bytes);
    const auto decoded = decode_fixed_plan_checkpoint(*publication.bytes, initial);
    REQUIRE(decoded);
    REQUIRE(decoded.value().records.size() == 1);
    REQUIRE(decoded.value().records.front().attempt == attempt);
    REQUIRE(decoded.value().records.front().cumulative_projection_bytes ==
            coordinator.cumulative_projection_bytes());
    REQUIRE(decoded.value().records.front().retained_projection_bytes ==
            coordinator.retained_projection_bytes());
}

TEST_CASE("Fixed workflow original identity budget remains exhausted after recovery") {
    Publication publication;
    CoordinatorBounds bounds;
    bounds.max_identity_history = 1;
    LocalWorkflowCoordinator original(make_plan(), publication, bounds);
    const auto attempt = begin_source(original);
    REQUIRE(original.resolve_work(original.observe_preconditions(), attempt,
                                  LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto checkpoint = original.checkpoint_fixed_plan();
    REQUIRE(checkpoint);
    Publication recovered_publication;
    auto recovered = LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), checkpoint.value(),
                                                                  recovered_publication);
    REQUIRE(recovered);
    const auto before = recovered.value()->cumulative_projection_bytes();
    REQUIRE(recovered.value()->begin_work(recovered.value()->observe_preconditions(), LogicalWorkId{"sink-work"},
                                          CoordinatorWorkAttemptId{"sink-attempt"})
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(recovered.value()->cumulative_projection_bytes() == before);
    REQUIRE(recovered_publication.calls == 0);
}

TEST_CASE("Fixed workflow recovery retains exact in-flight attempt and stale CAS") {
    const auto checkpoint = saved_source(false);
    Publication publication;
    auto recovered = LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), checkpoint, publication);
    REQUIRE(recovered);
    auto& coordinator = *recovered.value();
    const auto attempt = coordinator.current_attempt(LogicalWorkId{"source-work"});
    REQUIRE(attempt);
    REQUIRE(*attempt == *checkpoint.records.front().attempt);
    const auto stale = ExecutionPlanPreconditions{attempt->plan_ref, attempt->admitted_at};
    REQUIRE(coordinator.resolve_work(stale, *attempt, LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Stale);
    auto wrong = *attempt;
    wrong.id = CoordinatorWorkAttemptId{"wrong-attempt"};
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), wrong,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.calls == 0);
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), *attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(publication.calls == 1);
}

TEST_CASE("Fixed workflow preserves excess-capacity historical charges and next commit budget") {
    const auto initial = make_plan();
    auto large = make_plan(128);
    REQUIRE(large.canonical_bytes() == initial.canonical_bytes());
    REQUIRE(large.work().capacity() > initial.work().capacity());
    Publication original_publication;
    LocalWorkflowCoordinator original(std::move(large), original_publication);
    const auto attempt = begin_source(original);
    REQUIRE(original.resolve_work(original.observe_preconditions(), attempt,
                                  LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    const auto checkpoint = original.checkpoint_fixed_plan();
    REQUIRE(checkpoint);
    Publication publication;
    auto recovered = LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), checkpoint.value(), publication);
    REQUIRE(recovered);
    REQUIRE(recovered.value()->retained_projection_bytes() == original.retained_projection_bytes());
    REQUIRE(recovered.value()->cumulative_projection_bytes() == original.cumulative_projection_bytes());
    const auto cumulative = recovered.value()->cumulative_projection_bytes();
    REQUIRE(recovered.value()->begin_work(recovered.value()->observe_preconditions(), LogicalWorkId{"sink-work"},
                                          CoordinatorWorkAttemptId{"sink-attempt"})
                .disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(recovered.value()->cumulative_projection_bytes() ==
            cumulative + recovered.value()->retained_projection_bytes());
    auto lowered = checkpoint.value();
    lowered.initial_projection_bytes = 1;
    std::size_t sum = 1;
    for (auto& record : lowered.records) {
        sum += record.retained_projection_bytes;
        record.cumulative_projection_bytes = sum;
    }
    REQUIRE(!LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), lowered, publication));
}

TEST_CASE("Fixed workflow rejects changed identity native projection and unsupported operations") {
    const auto initial = make_plan();
    const auto checkpoint = saved_source();
    const auto encoded = encode_fixed_plan_checkpoint(initial, checkpoint);
    REQUIRE(encoded);
    REQUIRE(!decode_fixed_plan_checkpoint(encoded.value(), make_plan(2, "other-run")));
    Publication publication;
    for (int mutation = 0; mutation < 6; ++mutation) {
        auto invalid = checkpoint;
        auto& record = invalid.records.back();
        if (mutation == 0) record.kind = CoordinatorTransitionKind::DeferWork;
        if (mutation == 1) record.successor_plan_canonical_bytes += 'x';
        if (mutation == 2) record.successor_states.front().disposition = LocalWorkDisposition::Unknown;
        if (mutation == 3) record.attempt->plan_ref.run_id = WorkflowRunId{"foreign-run"};
        if (mutation == 4) record.wakeup_delivery_id = WakeupDeliveryId{"unexpected"};
        if (mutation == 5) record.sequence += 1U;
        REQUIRE(!encode_fixed_plan_checkpoint(initial, invalid));
        REQUIRE(!LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), invalid, publication));
    }
    REQUIRE(publication.calls == 0);
}

TEST_CASE("Fixed workflow validates exact original accounting bounds and checked sums") {
    const auto initial = make_plan();
    const auto checkpoint = saved_source();
    Publication publication;
    for (int mutation = 0; mutation < 6; ++mutation) {
        auto invalid = checkpoint;
        if (mutation == 0) invalid.records.back().cumulative_projection_bytes -= 1U;
        if (mutation == 1) invalid.records.front().retained_projection_bytes = 0;
        if (mutation == 2) invalid.bounds.max_committed_records = 1;
        if (mutation == 3) invalid.bounds.max_work_items = 1;
        if (mutation == 4) invalid.bounds.max_cumulative_projection_bytes = invalid.initial_projection_bytes;
        if (mutation == 5) {
            invalid.bounds.max_retained_projection_bytes = std::numeric_limits<std::size_t>::max();
            invalid.records.back().retained_projection_bytes = std::numeric_limits<std::size_t>::max();
        }
        REQUIRE(!encode_fixed_plan_checkpoint(initial, invalid));
        REQUIRE(!LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), invalid, publication));
    }
    auto lower = checkpoint;
    std::size_t cumulative = lower.initial_projection_bytes;
    for (auto& record : lower.records) {
        record.retained_projection_bytes = 1;
        record.cumulative_projection_bytes = ++cumulative;
    }
    REQUIRE(encode_fixed_plan_checkpoint(initial, lower));
    REQUIRE(!LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), lower, publication));
    REQUIRE(publication.calls == 0);
}

TEST_CASE("Fixed workflow empty owner v1 has portable framed integer golden tokens") {
    const auto initial = make_plan();
    FixedPlanCoordinatorCheckpoint checkpoint;
    checkpoint.bounds = {2, 0, 2, 2, 1, 1048576, 16777216};
    checkpoint.initial_projection_bytes = 1024;
    const auto encoded = encode_fixed_plan_checkpoint(initial, checkpoint);
    REQUIRE(encoded);
    const std::vector<std::string> expected{
        "adelia.fixed-plan-coordinator", "1", initial.canonical_bytes(),
        "2", "0", "2", "2", "1", "1048576", "16777216", "1024", "0"};
    REQUIRE(tokens(encoded.value()) == expected);
    REQUIRE(encoded.value() == frame(expected));
    REQUIRE(decode_fixed_plan_checkpoint(frame(expected), initial));
}

TEST_CASE("Fixed workflow decoder rejects noncanonical malformed trailing and oversized material") {
    const auto initial = make_plan();
    const auto checkpoint = saved_source();
    const auto encoded = encode_fixed_plan_checkpoint(initial, checkpoint);
    REQUIRE(encoded);
    const auto fields = tokens(encoded.value());
    REQUIRE(fields.size() > 13);
    for (const auto index : {1U, 3U, 10U, 11U}) {
        auto mutated = fields;
        mutated[index] = "0" + mutated[index];
        REQUIRE(!decode_fixed_plan_checkpoint(frame(mutated), initial));
    }
    auto unknown = fields;
    unknown[0] = "unknown-owner";
    REQUIRE(!decode_fixed_plan_checkpoint(frame(unknown), initial));
    unknown = fields;
    unknown[1] = "2";
    REQUIRE(!decode_fixed_plan_checkpoint(frame(unknown), initial));
    unknown = fields;
    unknown[2] += 'x';
    REQUIRE(!decode_fixed_plan_checkpoint(frame(unknown), initial));
    unknown = fields;
    unknown[11] = "999999999999999999999999";
    REQUIRE(!decode_fixed_plan_checkpoint(frame(unknown), initial));
    unknown = fields;
    unknown[13] = "2";
    REQUIRE(!decode_fixed_plan_checkpoint(frame(unknown), initial));
    REQUIRE(!decode_fixed_plan_checkpoint(encoded.value() + "0:", initial));
    REQUIRE(!decode_fixed_plan_checkpoint("999999999999999999999999:", initial));
    for (std::size_t cut = 0; cut < encoded.value().size(); ++cut) {
        REQUIRE(!decode_fixed_plan_checkpoint(std::string_view{encoded.value()}.substr(0, cut), initial));
    }
    for (int category = 0; category < 5; ++category) {
        FixedPlanCheckpointLimits limits;
        if (category == 0) limits.max_bytes = encoded.value().size() - 1U;
        if (category == 1) limits.max_records = 1;
        if (category == 2) limits.max_work_items = 1;
        if (category == 3) limits.max_collection_items = 2;
        if (category == 4) limits.max_plan_copy_bytes = initial.canonical_bytes().size();
        REQUIRE(!encode_fixed_plan_checkpoint(initial, checkpoint, limits));
        REQUIRE(!decode_fixed_plan_checkpoint(encoded.value(), initial, limits));
    }
}

TEST_CASE("Fixed workflow checkpoint structural validation leaves byte limits to encoding") {
    const auto initial = make_plan();
    Publication publication;
    LocalWorkflowCoordinator coordinator(initial, publication);
    const auto attempt = begin_source(coordinator);
    REQUIRE(coordinator.resolve_work(coordinator.observe_preconditions(), attempt,
                                     LocalWorkResolution::CommittedCompleted)
                .disposition == CoordinatorOperationDisposition::Committed);
    FixedPlanCheckpointLimits limits;
    limits.max_bytes = 1U;
    limits.max_string_bytes = 1U;
    const auto checkpoint = coordinator.checkpoint_fixed_plan(limits);
    REQUIRE(checkpoint);
    REQUIRE(!encode_fixed_plan_checkpoint(initial, checkpoint.value(), limits));
    REQUIRE(publication.calls == 2U);
}

TEST_CASE("Fixed workflow refuses checkpoint after unknown and preserves native publication freeze") {
    Publication publication;
    LocalWorkflowCoordinator coordinator(make_plan(), publication);
    publication.disposition = CoordinatorPublicationDisposition::Unknown;
    REQUIRE(coordinator.begin_work(coordinator.observe_preconditions(), LogicalWorkId{"source-work"},
                                   CoordinatorWorkAttemptId{"unknown-attempt"})
                .disposition == CoordinatorOperationDisposition::PublicationUnknown);
    REQUIRE(!coordinator.checkpoint_fixed_plan());
    REQUIRE(coordinator.publication_uncertain());
    REQUIRE(!coordinator.current_attempt(LogicalWorkId{"source-work"}));
}

TEST_CASE("Fixed workflow allocation faults during reconstruction never publish old history") {
    const auto initial = make_plan();
    const auto checkpoint = saved_source();
    Publication publication;
    std::size_t hits = 0;
    for (std::size_t allocation = 0; allocation < 80; ++allocation) {
        auto prepared_plan = initial;
        fail_allocation_after = allocation;
        allocation_fault_hit = false;
        try {
            (void)LocalWorkflowCoordinator::recover_fixed_plan(std::move(prepared_plan), checkpoint, publication);
        } catch (const std::bad_alloc&) {
        }
        fail_allocation_after.reset();
        if (allocation_fault_hit) ++hits;
        REQUIRE(publication.calls == 0);
        REQUIRE(checkpoint.records.size() == 2);
        REQUIRE(checkpoint.records.back().resolution == LocalWorkResolution::CommittedCompleted);
    }
    REQUIRE(hits > 10);
    auto recovered = LocalWorkflowCoordinator::recover_fixed_plan(make_plan(), checkpoint, publication);
    REQUIRE(recovered);
    REQUIRE(publication.calls == 0);
}

int main() { return adelia::test::run_all(); }
