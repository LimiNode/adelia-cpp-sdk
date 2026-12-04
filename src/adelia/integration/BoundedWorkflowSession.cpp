#include "BoundedWorkflowSession.hpp"
#include "session_test_support.hpp"
#include "../core/detail/canonical_bytes.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace adelia::integration {
namespace {

using workflow::ExecutionPlanRef;
using workflow::ExecutionPlanRevision;
using workflow::ExecutionPlanPreconditions;
using workflow::ExecutionPlanId;
using workflow::WorkflowRunId;
using workflow::LogicalWorkId;
using workflow::CoordinatorWorkAttemptRef;
using workflow::CoordinatorWorkAttemptId;
using workflow::CoordinatorWorkState;
using workflow::LocalWorkflowCoordinator;
using workflow::LocalWorkDisposition;
using workflow::LocalWorkResolution;
using workflow::CoordinatorPublicationBoundary;
using workflow::CoordinatorPublicationResult;
using workflow::CoordinatorPublicationDisposition;
using workflow::CoordinatorOperationDisposition;
using workflow::CoordinatorTransitionKind;
using workflow::CoordinatorTransitionRecord;
using workflow::FixedPlanCoordinatorCheckpoint;
using workflow::encode_fixed_plan_checkpoint;
using workflow::decode_fixed_plan_checkpoint;
using durable::DurableStreamId;
using durable::DurableBatchId;
using durable::DurableStreamHead;
using durable::ExpectedStreamHead;
using durable::DurableRecordEnvelope;
using durable::DurableBatch;
using durable::LocalFileDurableStore;
using durable::MutationStatus;
using durable::RecoveryStatus;
using durable::StorageReadStatus;
using durable::PayloadProfilePolicy;
using durable::PayloadInterpretationStatus;
using durable::checked_sequence_successor;
using durable::classify_payload;

const DurableStreamId runtime_stream{"adelia.fixed-session.runtime"};
const DurableStreamId workflow_stream{"adelia.fixed-session.workflow"};

CanonicalDigestProfile profile(std::string name) {
    return {std::move(name), 1, "sha-256", 1};
}

Failure invalid(std::string message) {
    return {FailureCode::validation_failed, std::move(message), false};
}

struct InvalidSession : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <typename T>
T checked(Result<T> value) {
    if (!value) throw InvalidSession{value.error().message};
    return value.take_value();
}

void checked(Result<void> value) {
    if (!value) throw InvalidSession{value.error().message};
}

class Writer {
public:
    void token(std::string_view value) { m_writer.append_token(value); }
    template <typename T> void number(T value) { m_writer.append_integer_token(value); }
    std::string take() { return std::move(m_writer).take(); }
private:
    adelia::detail::CanonicalByteWriter m_writer;
};

class Reader {
public:
    explicit Reader(std::string_view bytes) : m_bytes(bytes) {}
    std::string_view token() {
        const auto colon = m_bytes.find(':');
        if (colon == std::string_view::npos) throw InvalidSession{"missing session token length"};
        const auto size = parse<std::size_t>(m_bytes.substr(0, colon));
        m_bytes.remove_prefix(colon + 1U);
        if (size > m_bytes.size()) throw InvalidSession{"truncated session token"};
        const auto value = m_bytes.substr(0, size);
        m_bytes.remove_prefix(size);
        return value;
    }
    template <typename T> T number() { return parse<T>(token()); }
    void finish() const {
        if (!m_bytes.empty()) throw InvalidSession{"trailing session bytes"};
    }
private:
    template <typename T> static T parse(std::string_view bytes) {
        T value{};
        const auto parsed = std::from_chars(bytes.data(), bytes.data() + bytes.size(), value);
        if (bytes.empty() || parsed.ec != std::errc{} || parsed.ptr != bytes.data() + bytes.size())
            throw InvalidSession{"invalid session integer"};
        char canonical[32];
        const auto encoded = std::to_chars(canonical, canonical + sizeof(canonical), value);
        if (encoded.ec != std::errc{} || bytes != std::string_view{canonical,
                static_cast<std::size_t>(encoded.ptr - canonical)})
            throw InvalidSession{"noncanonical session integer"};
        return value;
    }
    std::string_view m_bytes;
};

void encode_plan_ref(Writer& writer, const ExecutionPlanRef& value) {
    writer.token(value.run_id.value());
    writer.token(value.plan_id.value());
    writer.number(value.revision);
}

ExecutionPlanRef decode_plan_ref(Reader& reader) {
    return {WorkflowRunId{std::string{reader.token()}}, ExecutionPlanId{std::string{reader.token()}},
            reader.number<Revision>()};
}

void encode_attempt(Writer& writer, const CoordinatorWorkAttemptRef& value) {
    writer.token(value.id.value());
    writer.token(value.work_id.value());
    encode_plan_ref(writer, value.plan_ref);
    writer.token(value.admitted_at.run_id.value());
    encode_plan_ref(writer, value.admitted_at.plan_ref);
    writer.number(value.admitted_at.revision);
}

CoordinatorWorkAttemptRef decode_attempt(Reader& reader) {
    CoordinatorWorkAttemptRef result;
    result.id = CoordinatorWorkAttemptId{std::string{reader.token()}};
    result.work_id = LogicalWorkId{std::string{reader.token()}};
    result.plan_ref = decode_plan_ref(reader);
    result.admitted_at.run_id = WorkflowRunId{std::string{reader.token()}};
    result.admitted_at.plan_ref = decode_plan_ref(reader);
    result.admitted_at.revision = reader.number<Revision>();
    return result;
}

std::string metadata(const ValidatedSystemDefinition& graph, const ExecutionPlanRevision& plan,
                     const SessionConfiguration& config) {
    Writer writer;
    writer.token("adelia.fixed-session-policy");
    writer.number(1);
    writer.token(config.session_id);
    writer.token(config.runtime_instance.value());
    writer.token(config.behavior_profile);
    writer.token(graph.fingerprint());
    writer.token(plan.canonical_bytes());
    const auto& budget = config.transition_budget;
    for (const auto value : {budget.max_messages, budget.max_outgoing_signals,
             budget.max_action_intents, budget.max_action_intent_payload_bytes,
             budget.max_state_bytes, budget.max_signal_payload_bytes}) writer.number(value);
    writer.number(budget.deadline.has_value() ? 1 : 0);
    if (budget.deadline) writer.number(*budget.deadline);
    const auto& bounds = config.coordinator_bounds;
    for (const auto value : {bounds.max_committed_records, bounds.max_wakeups,
             bounds.max_identity_history, bounds.max_work_items, bounds.max_dependency_edges,
             bounds.max_retained_projection_bytes, bounds.max_cumulative_projection_bytes})
        writer.number(value);
    const auto& runtime_limits = config.runtime_checkpoint_limits;
    for (const auto value : {runtime_limits.max_bytes, runtime_limits.max_string_bytes,
             runtime_limits.max_payload_bytes, runtime_limits.max_nodes,
             runtime_limits.max_pending_signals, runtime_limits.max_journal_records,
             runtime_limits.max_collection_items}) writer.number(value);
    const auto& workflow_limits = config.workflow_checkpoint_limits;
    for (const auto value : {workflow_limits.max_bytes, workflow_limits.max_plan_bytes,
             workflow_limits.max_plan_copy_bytes, workflow_limits.max_string_bytes,
             workflow_limits.max_records, workflow_limits.max_work_items,
             workflow_limits.max_dependency_edges, workflow_limits.max_collection_items})
        writer.number(value);
    writer.number(config.storage_options.maximum_frame_bytes);
    writer.number(config.storage_options.maximum_log_bytes);
    writer.number(config.storage_options.create_if_missing ? 1 : 0);
    writer.number(config.max_records);
    writer.number(config.max_steps);
    writer.number(config.nodes.size());
    for (const auto& node : config.nodes) {
        writer.token(node.node.value());
        writer.token(node.initial_state.schema.value());
        writer.number(node.initial_state.version);
        writer.token(std::string_view{reinterpret_cast<const char*>(node.initial_state.bytes.data()),
                                      node.initial_state.bytes.size()});
        writer.number(node.mailbox_capacity);
        writer.number(node.output_bindings.size());
        for (const auto& binding : node.output_bindings) {
            writer.token(binding.key);
            writer.token(binding.port.value());
            writer.number(binding.allow_unconnected ? 1 : 0);
        }
    }
    return writer.take();
}

DurableRecordEnvelope envelope(const DurableStreamHead& head, std::string name,
                               std::string payload) {
    DurableRecordEnvelope record;
    record.stream_id = head.stream_id;
    record.stream_sequence = head.next_sequence;
    record.canonical_profile = profile(std::move(name));
    record.qualified_content_digest = checked(digest_canonical_bytes(
        record.canonical_profile, payload));
    record.canonical_payload = std::move(payload);
    record.storage_predecessor = head.last_digest;
    return record;
}

DurableStreamHead successor(const DurableRecordEnvelope& record) {
    return {record.stream_id, checked(checked_sequence_successor(record.stream_sequence)),
            record.qualified_content_digest};
}

ExpectedStreamHead expected_head(const DurableStreamHead& head) {
    return {head.stream_id, head.next_sequence, head.last_digest};
}

bool same_bounds(const workflow::CoordinatorBounds& lhs, const workflow::CoordinatorBounds& rhs) {
    return lhs.max_committed_records == rhs.max_committed_records && lhs.max_wakeups == rhs.max_wakeups &&
        lhs.max_identity_history == rhs.max_identity_history && lhs.max_work_items == rhs.max_work_items &&
        lhs.max_dependency_edges == rhs.max_dependency_edges &&
        lhs.max_retained_projection_bytes == rhs.max_retained_projection_bytes &&
        lhs.max_cumulative_projection_bytes == rhs.max_cumulative_projection_bytes;
}

bool matches(const ExecutionPlanPreconditions& expected, const LocalWorkflowCoordinator& owner) {
    return expected.expected_plan_ref == owner.current_plan().ref() &&
           expected.expected_frontier_ref == owner.current_frontier_ref();
}

}  // namespace

struct BoundedWorkflowSession::Impl final : CoordinatorPublicationBoundary {
    struct Pending {
        CoordinatorWorkAttemptRef attempt;
        SessionInput input;
    };
    struct PreparedPublication {
        RuntimeSnapshot snapshot;
        std::optional<Pending> pending;
        std::unique_ptr<DeterministicRuntime> runtime;
    };

    ValidatedSystemDefinition graph;
    ExecutionPlanRevision initial_plan;
    SessionConfiguration config;
    BehaviorFactory factory;
    std::string policy_bytes;
    std::string initial_workflow_bytes;
    std::size_t initial_projection_bytes{0};
    LocalFileDurableStore store;
    std::unique_ptr<LocalWorkflowCoordinator> coordinator;
    std::unique_ptr<DeterministicRuntime> runtime;
    RuntimeSnapshot accepted_snapshot;
    std::optional<Pending> pending;
    DurableStreamHead runtime_head{runtime_stream, 1, {}};
    DurableStreamHead workflow_head{workflow_stream, 1, {}};
    PreparedPublication* prepared{nullptr};
    bool frozen{false};
    CoordinatorOperationDisposition freeze_reason{CoordinatorOperationDisposition::PublicationUnknown};
    bool busy{false};
    void (*after_commit_hook)() noexcept{nullptr};

    Impl(std::filesystem::path path, ValidatedSystemDefinition definition,
         ExecutionPlanRevision plan, SessionConfiguration configuration, BehaviorFactory behavior_factory)
        : graph(std::move(definition)), initial_plan(std::move(plan)), config(std::move(configuration)),
          factory(std::move(behavior_factory)), store(std::move(path), config.storage_options) {
        if (config.session_id.empty() || config.runtime_instance.empty() ||
            config.behavior_profile.empty() || !factory || config.max_records < 2U ||
            config.max_records > 4096U || config.max_steps == 0 ||
            config.nodes.size() != graph.definition().nodes.size())
            throw InvalidSession{"invalid fixed-session configuration"};
        std::sort(config.nodes.begin(), config.nodes.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.node < rhs.node; });
        for (auto& node : config.nodes) {
            std::sort(node.output_bindings.begin(), node.output_bindings.end(),
                      [](const auto& lhs, const auto& rhs) { return lhs.key < rhs.key; });
        }
        policy_bytes = metadata(graph, initial_plan, config);
        if (policy_bytes.size() > config.storage_options.maximum_frame_bytes / 4U)
            throw InvalidSession{"fixed-session policy exceeds frame allocation budget"};
        coordinator = std::make_unique<LocalWorkflowCoordinator>(initial_plan, *this,
                                                               config.coordinator_bounds);
        const auto checkpoint = checked(coordinator->checkpoint_fixed_plan(
            config.workflow_checkpoint_limits));
        initial_projection_bytes = checkpoint.initial_projection_bytes;
        initial_workflow_bytes = checked(encode_fixed_plan_checkpoint(
            initial_plan, checkpoint, config.workflow_checkpoint_limits));
    }

    Result<void> ready() const {
        if (busy || frozen) return Result<void>::failure(invalid(
            busy ? "session operation is already active" : "session requires recovery"));
        return Result<void>::success();
    }

    std::unique_ptr<DeterministicRuntime> make_runtime(const RuntimeSnapshot* snapshot = nullptr) {
        auto result = std::make_unique<DeterministicRuntime>(graph, config.runtime_instance,
            std::make_shared<ManualClock>(0), config.transition_budget);
        for (const auto& declaration : config.nodes) {
            const auto found = std::find_if(graph.definition().nodes.begin(), graph.definition().nodes.end(),
                [&declaration](const auto& node) { return node.id == declaration.node; });
            if (found == graph.definition().nodes.end()) throw InvalidSession{"unknown session node"};
            auto behavior = checked(factory(*found));
            checked(result->register_node(
                {declaration.node, std::move(behavior), declaration.output_bindings},
                declaration.initial_state, declaration.mailbox_capacity));
        }
        checked(result->seal());
        if (snapshot) checked(result->restore(*snapshot));
        return result;
    }

    void submit(DeterministicRuntime& target, const SessionInput& input) {
        SignalDraft draft;
        draft.destination = input.destination;
        draft.destination_port = input.destination_port;
        draft.payload = input.payload;
        checked(target.submit(std::move(draft)));
    }

    std::string runtime_payload(Sequence cut, std::string_view workflow_digest,
                                const RuntimeSnapshot& snapshot, const std::optional<Pending>& input) {
        Writer writer;
        writer.token("adelia.fixed-session-runtime");
        writer.number(1);
        writer.token(policy_bytes);
        writer.token(initial_workflow_bytes);
        writer.number(cut);
        writer.token(workflow_digest);
        writer.token(checked(encode_runtime_checkpoint(snapshot, config.runtime_checkpoint_limits)));
        writer.number(input.has_value() ? 1 : 0);
        if (input) {
            encode_attempt(writer, input->attempt);
            writer.token(input->input.destination.value());
            writer.token(input->input.destination_port.value());
            writer.token(input->input.payload.schema.value());
            writer.number(input->input.payload.version);
            writer.token(std::string_view{reinterpret_cast<const char*>(input->input.payload.bytes.data()),
                                          input->input.payload.bytes.size()});
        }
        return writer.take();
    }

    std::pair<RuntimeSnapshot, std::optional<Pending>> decode_runtime(
        const DurableRecordEnvelope& record, Sequence cut, std::string_view workflow_digest,
        bool anchor = false) {
        Reader reader{record.canonical_payload};
        if (reader.token() != "adelia.fixed-session-runtime" || reader.number<unsigned>() != 1U ||
            reader.token() != policy_bytes) throw InvalidSession{"runtime policy identity mismatch"};
        const auto initial_bytes = reader.token();
        if (anchor) {
            auto initial = checked(decode_fixed_plan_checkpoint(initial_bytes, initial_plan,
                                                               config.workflow_checkpoint_limits));
            if (!initial.records.empty() || !same_bounds(initial.bounds, config.coordinator_bounds))
                throw InvalidSession{"invalid initial workflow owner checkpoint"};
            initial_projection_bytes = initial.initial_projection_bytes;
            initial_workflow_bytes = std::string{initial_bytes};
            coordinator = checked(LocalWorkflowCoordinator::recover_fixed_plan(
                initial_plan, initial, *this, config.workflow_checkpoint_limits));
        } else if (initial_bytes != initial_workflow_bytes) {
            throw InvalidSession{"runtime cut changes the initial workflow anchor"};
        }
        if (reader.number<Sequence>() != cut || reader.token() != workflow_digest)
            throw InvalidSession{"runtime cut identity mismatch"};
        auto snapshot = checked(decode_runtime_checkpoint(reader.token(), config.runtime_checkpoint_limits));
        std::optional<Pending> input;
        const auto has_input = reader.number<unsigned>();
        if (has_input > 1U) throw InvalidSession{"invalid pending-input tag"};
        if (has_input != 0U) {
            input.emplace();
            input->attempt = decode_attempt(reader);
            input->input.destination = NodeId{std::string{reader.token()}};
            input->input.destination_port = PortId{std::string{reader.token()}};
            input->input.payload.schema = SchemaId{std::string{reader.token()}};
            input->input.payload.version = reader.number<std::uint32_t>();
            const auto bytes = reader.token();
            if (bytes.size() > config.transition_budget.max_signal_payload_bytes)
                throw InvalidSession{"pending input exceeds signal bound"};
            input->input.payload.bytes.assign(bytes.begin(), bytes.end());
        }
        reader.finish();
        return {std::move(snapshot), std::move(input)};
    }

    DurableRecordEnvelope read(const DurableStreamId& stream, Sequence sequence,
                              const std::string& name, Sequence cut,
                              std::size_t record_index, std::size_t record_count) {
        auto result = checked(store.read({stream, sequence}));
        if (result.status != StorageReadStatus::Found || !result.record)
            throw InvalidSession{"required session record is unavailable"};
        if (!result.batch_membership || result.batch_membership->batch_id != batch_id(cut) ||
            result.batch_membership->record_index != record_index ||
            result.batch_membership->record_count != record_count)
            throw InvalidSession{"session record has incompatible batch membership"};
        PayloadProfilePolicy policy;
        policy.supported.push_back(profile(name));
        const auto interpretation = checked(classify_payload(*result.record, policy));
        if (interpretation.status != PayloadInterpretationStatus::Supported)
            throw InvalidSession{"unsupported session owner profile"};
        return std::move(*result.record);
    }

    DurableBatchId batch_id(Sequence cut) const {
        Writer identity;
        identity.token(config.session_id);
        identity.number(cut);
        auto digest = checked(digest_canonical_bytes(profile("adelia.fixed-session-batch"), identity.take()));
        return DurableBatchId{"fixed-session-" + digest.value_hex};
    }

    DurableBatch batch(std::vector<DurableRecordEnvelope> records, Sequence cut) {
        return {batch_id(cut),
                {expected_head(runtime_head), expected_head(workflow_head)}, std::move(records)};
    }

    void validate_completed_suffix(const RuntimeSnapshot& completed, const Pending& saved) {
        auto admission = make_runtime(&accepted_snapshot);
        submit(*admission, saved.input);
        const auto admitted = checked(admission->snapshot());
        if (completed.journal_records.size() <= admitted.journal_records.size() ||
            !std::equal(admitted.journal_records.begin(), admitted.journal_records.end(),
                        completed.journal_records.begin()))
            throw InvalidSession{"completed cut does not extend its exact native ingress admission"};
        if (config.transition_budget.max_messages != 1U ||
            (config.transition_budget.deadline && completed.logical_time > *config.transition_budget.deadline))
            throw InvalidSession{"completed cut violates its transition admission policy"};
        std::size_t steps = 0;
        std::size_t commits = 0;
        std::size_t outgoing = 0;
        if (completed.node_states.size() != accepted_snapshot.node_states.size())
            throw InvalidSession{"completed cut changes the registered node set"};
        // The exact pristine anchor fixes native sorted node order for every cut.
        std::vector<Revision> revisions;
        revisions.reserve(accepted_snapshot.node_states.size());
        for (const auto& node : accepted_snapshot.node_states) revisions.push_back(node.revision);
        for (std::size_t index = admitted.journal_records.size();
             index < completed.journal_records.size(); ++index) {
            switch (completed.journal_records[index].kind) {
                case JournalKind::transition_completed:
                    if (steps == config.max_steps)
                        throw InvalidSession{"completed cut exceeds its step bound"};
                    ++steps;
                    outgoing = 0;
                    break;
                case JournalKind::state_committed: {
                    const auto& record = completed.journal_records[index];
                    const auto node = std::lower_bound(accepted_snapshot.node_states.begin(),
                        accepted_snapshot.node_states.end(), record.node,
                        [](const auto& state, const auto& id) { return state.node < id; });
                    if (node == accepted_snapshot.node_states.end() || node->node != record.node)
                        throw InvalidSession{"completed commit names an unknown node"};
                    auto& revision = revisions[static_cast<std::size_t>(
                        node - accepted_snapshot.node_states.begin())];
                    if (revision == std::numeric_limits<Revision>::max() ||
                        record.state_revision != revision + 1U)
                        throw InvalidSession{"completed commit does not extend the accepted node revision"};
                    revision = record.state_revision;
                    ++commits;
                    break;
                }
                case JournalKind::outgoing_signal_created:
                    if (outgoing == config.transition_budget.max_outgoing_signals)
                        throw InvalidSession{"completed cut exceeds its outgoing delivery bound"};
                    ++outgoing;
                    break;
                case JournalKind::transition_rejected:
                case JournalKind::signal_accepted:
                case JournalKind::perspective_initialized:
                case JournalKind::perspective_updated:
                    throw InvalidSession{"completed cut contains rejection or additional host mutation"};
                default:
                    break;
            }
        }
        if (steps == 0U || commits != steps)
            throw InvalidSession{"completed cut lacks its complete committed transitions"};
        for (std::size_t index = 0; index < revisions.size(); ++index) {
            const auto& previous = accepted_snapshot.node_states[index];
            const auto& next = completed.node_states[index];
            if (next.node != previous.node || next.revision != revisions[index] ||
                (revisions[index] == previous.revision && !(next.state == previous.state)))
                throw InvalidSession{"completed cut changes node state without its exact committed revision"};
        }
    }

    void initialize() {
        const auto recovery = checked(store.recover());
        if (recovery.status != RecoveryStatus::Complete)
            throw InvalidSession{"session log recovery is not complete"};
        runtime_head = checked(store.head(runtime_stream));
        workflow_head = checked(store.head(workflow_stream));
        if (workflow_head.next_sequence > config.max_records + 1U ||
            runtime_head.next_sequence > config.max_records + 2U ||
            recovery.committed_records != (runtime_head.next_sequence - 1U) + (workflow_head.next_sequence - 1U) ||
            recovery.committed_batches != runtime_head.next_sequence - 1U)
            throw InvalidSession{"session log contains unexpected owner records or batch coverage"};
        if (runtime_head.empty() && workflow_head.empty()) {
            runtime = make_runtime();
            accepted_snapshot = checked(runtime->snapshot());
            auto anchor = envelope(runtime_head, "adelia.fixed-session.runtime-cut",
                                   runtime_payload(0, {}, accepted_snapshot, {}));
            auto next_head = successor(anchor);
            auto mutation = checked(store.append(batch({anchor}, 0)));
            if (mutation.status != MutationStatus::Committed)
                throw InvalidSession{"session initial anchor conflicted"};
            runtime_head = std::move(next_head);
            return;
        }
        if (runtime_head.next_sequence != workflow_head.next_sequence + 1U ||
            workflow_head.next_sequence - 1U > config.max_records)
            throw InvalidSession{"session owner heads do not form a complete paired cut"};
        auto anchor = read(runtime_stream, 1, "adelia.fixed-session.runtime-cut", 0, 0, 1);
        auto initial = decode_runtime(anchor, 0, {}, true);
        if (initial.second) throw InvalidSession{"initial anchor has pending work"};
        auto validated_runtime = make_runtime();
        const auto pristine_snapshot = checked(validated_runtime->snapshot());
        if (checked(encode_runtime_checkpoint(pristine_snapshot, config.runtime_checkpoint_limits)) !=
            checked(encode_runtime_checkpoint(initial.first, config.runtime_checkpoint_limits)))
            throw InvalidSession{"runtime initial anchor is not the declared pristine state"};
        checked(validated_runtime->restore(initial.first));
        accepted_snapshot = std::move(initial.first);
        std::optional<FixedPlanCoordinatorCheckpoint> last_checkpoint;
        for (Sequence cut = 1; cut < workflow_head.next_sequence; ++cut) {
            auto owner = read(workflow_stream, cut, "adelia.fixed-session.workflow-cut", cut, 1, 2);
            auto checkpoint_record = read(runtime_stream, cut + 1U, "adelia.fixed-session.runtime-cut", cut, 0, 2);
            auto decoded_runtime = decode_runtime(checkpoint_record, cut, owner.qualified_content_digest.value_hex);
            auto raw_runtime = checked(encode_runtime_checkpoint(decoded_runtime.first,
                                                                 config.runtime_checkpoint_limits));
            const auto runtime_digest = checked(digest_canonical_bytes(
                profile("adelia.runtime-checkpoint"), raw_runtime));
            Reader reader{owner.canonical_payload};
            if (reader.token() != "adelia.fixed-session-workflow" || reader.number<unsigned>() != 1U ||
                reader.token() != policy_bytes || reader.number<Sequence>() != cut ||
                reader.token() != runtime_digest.value_hex)
                throw InvalidSession{"workflow cut identity mismatch"};
            auto checkpoint = checked(decode_fixed_plan_checkpoint(reader.token(), initial_plan,
                                                                    config.workflow_checkpoint_limits));
            reader.finish();
            if (checkpoint.records.size() != cut ||
                checkpoint.initial_projection_bytes != initial_projection_bytes ||
                !same_bounds(checkpoint.bounds, config.coordinator_bounds))
                throw InvalidSession{"workflow checkpoint does not cover the exact cut and policy"};
            // Exact canonical prefix comparison preserves every previous owner record,
            // including historical admission charges, rather than trusting a last digest.
            if (last_checkpoint) {
                auto prefix = checkpoint;
                prefix.records.pop_back();
                if (checked(encode_fixed_plan_checkpoint(initial_plan, prefix, config.workflow_checkpoint_limits)) !=
                    checked(encode_fixed_plan_checkpoint(initial_plan, *last_checkpoint, config.workflow_checkpoint_limits)))
                    throw InvalidSession{"workflow checkpoint rewrites an earlier cut"};
            }
            const auto projection = LocalWorkflowCoordinator::replay(initial_plan, checkpoint.records);
            if (!projection) throw InvalidSession{projection.diagnostic};
            std::optional<CoordinatorWorkAttemptRef> live_attempt;
            for (const auto& state : projection.value->states) {
                if (state.disposition == LocalWorkDisposition::InFlight) {
                    if (live_attempt || !state.current_attempt)
                        throw InvalidSession{"session cut has multiple in-flight attempts"};
                    live_attempt = state.current_attempt;
                }
            }
            if (live_attempt.has_value() != decoded_runtime.second.has_value() ||
                (live_attempt && *live_attempt != decoded_runtime.second->attempt) ||
                !decoded_runtime.first.pending_signals.empty())
                throw InvalidSession{"runtime and workflow cut do not agree on pending work"};
            const auto& transition = checkpoint.records.back();
            if (transition.kind == CoordinatorTransitionKind::BeginWork) {
                if (pending || !decoded_runtime.second || !transition.attempt ||
                    *transition.attempt != decoded_runtime.second->attempt ||
                    raw_runtime != checked(encode_runtime_checkpoint(accepted_snapshot,
                                                                     config.runtime_checkpoint_limits)))
                    throw InvalidSession{"begin cut changed runtime state or pending work"};
            } else if (transition.kind == CoordinatorTransitionKind::ResolveWork) {
                if (!pending || decoded_runtime.second || !transition.attempt ||
                    *transition.attempt != pending->attempt ||
                    transition.resolution != LocalWorkResolution::CommittedCompleted ||
                    decoded_runtime.first.logical_time != accepted_snapshot.logical_time ||
                    decoded_runtime.first.journal_records.size() <= accepted_snapshot.journal_records.size() ||
                    !std::equal(accepted_snapshot.journal_records.begin(), accepted_snapshot.journal_records.end(),
                                decoded_runtime.first.journal_records.begin()))
                    throw InvalidSession{"completed cut rewrites history or lacks its pending attempt"};
                validate_completed_suffix(decoded_runtime.first, *pending);
            } else {
                throw InvalidSession{"unsupported fixed-session transition"};
            }
            validated_runtime = make_runtime(&decoded_runtime.first);
            if (decoded_runtime.second) {
                auto probe = make_runtime(&decoded_runtime.first);
                submit(*probe, decoded_runtime.second->input);
            }
            accepted_snapshot = std::move(decoded_runtime.first);
            pending = std::move(decoded_runtime.second);
            last_checkpoint = std::move(checkpoint);
        }
        if (last_checkpoint)
            coordinator = checked(LocalWorkflowCoordinator::recover_fixed_plan(
                initial_plan, *last_checkpoint, *this, config.workflow_checkpoint_limits));
        runtime = std::move(validated_runtime);
    }

    CoordinatorPublicationResult publish(const CoordinatorTransitionRecord& record) override {
        if (!prepared || frozen) return {CoordinatorPublicationDisposition::Failed, {}};
        bool append_started = false;
        try {
            auto checkpoint = checked(coordinator->checkpoint_fixed_plan(
                config.workflow_checkpoint_limits));
            checkpoint.records.push_back(record);
            const auto workflow_bytes = checked(encode_fixed_plan_checkpoint(
                initial_plan, checkpoint, config.workflow_checkpoint_limits));
            const auto raw_runtime = checked(encode_runtime_checkpoint(
                prepared->snapshot, config.runtime_checkpoint_limits));
            const auto runtime_digest = checked(digest_canonical_bytes(
                profile("adelia.runtime-checkpoint"), raw_runtime));
            const auto cut = workflow_head.next_sequence;
            if (cut > config.max_records) throw InvalidSession{"session record budget exhausted"};
            Writer workflow_payload;
            workflow_payload.token("adelia.fixed-session-workflow");
            workflow_payload.number(1);
            workflow_payload.token(policy_bytes);
            workflow_payload.number(cut);
            workflow_payload.token(runtime_digest.value_hex);
            workflow_payload.token(workflow_bytes);
            auto owner = envelope(workflow_head, "adelia.fixed-session.workflow-cut", workflow_payload.take());
            if (record.kind == CoordinatorTransitionKind::BeginWork) {
                if (!record.attempt || !prepared->pending)
                    throw InvalidSession{"begin publication lacks exact pending input"};
                prepared->pending->attempt = *record.attempt;
            } else if (record.kind != CoordinatorTransitionKind::ResolveWork || prepared->pending) {
                throw InvalidSession{"unsupported fixed-session publication"};
            }
            auto runtime_record = envelope(runtime_head, "adelia.fixed-session.runtime-cut",
                runtime_payload(cut, owner.qualified_content_digest.value_hex,
                                prepared->snapshot, prepared->pending));
            auto next_runtime_head = successor(runtime_record);
            auto next_workflow_head = successor(owner);
            auto proposal = batch({std::move(runtime_record), std::move(owner)}, cut);
            CoordinatorPublicationResult committed{CoordinatorPublicationDisposition::Committed, {}};
            append_started = true;
            auto mutation = store.append(proposal);
            if (!mutation) {
                frozen = true;
                return {CoordinatorPublicationDisposition::Unknown, {}};
            }
            if (mutation.value().status != MutationStatus::Committed) {
                frozen = true;
                freeze_reason = CoordinatorOperationDisposition::PublicationConflict;
                return {CoordinatorPublicationDisposition::Conflict, {}};
            }
            if (after_commit_hook) after_commit_hook();
            static_assert(std::is_nothrow_move_assignable_v<RuntimeSnapshot>);
            static_assert(std::is_nothrow_move_assignable_v<DurableStreamHead>);
            static_assert(std::is_nothrow_move_assignable_v<std::optional<Pending>>);
            runtime_head = std::move(next_runtime_head);
            workflow_head = std::move(next_workflow_head);
            accepted_snapshot = std::move(prepared->snapshot);
            pending = std::move(prepared->pending);
            if (prepared->runtime) runtime.swap(prepared->runtime);
            return committed;
        } catch (...) {
            if (append_started) {
                frozen = true;
                return {CoordinatorPublicationDisposition::Unknown, {}};
            }
            return {CoordinatorPublicationDisposition::Failed, {}};
        }
    }

    SessionOperationResult rejected(const char* diagnostic,
                                    CoordinatorOperationDisposition disposition = CoordinatorOperationDisposition::Rejected) const {
        SessionOperationResult result;
        result.coordinator.disposition = disposition;
        result.coordinator.observed_plan_ref = coordinator->current_plan().ref();
        result.coordinator.observed_frontier_ref = coordinator->current_frontier_ref();
        result.coordinator.diagnostic = diagnostic;
        result.recovery_required = frozen;
        return result;
    }

    struct OperationGuard {
        Impl& owner;
        explicit OperationGuard(Impl& value) : owner(value) { owner.busy = true; }
        ~OperationGuard() { owner.prepared = nullptr; owner.busy = false; }
    };
};

BoundedWorkflowSession::BoundedWorkflowSession(std::unique_ptr<Impl> implementation)
    : m_impl(std::move(implementation)) {}
BoundedWorkflowSession::~BoundedWorkflowSession() = default;

Result<std::unique_ptr<BoundedWorkflowSession>> BoundedWorkflowSession::open(
    std::filesystem::path path, ValidatedSystemDefinition graph,
    ExecutionPlanRevision plan, SessionConfiguration configuration, BehaviorFactory behavior_factory) {
    try {
        auto implementation = std::make_unique<Impl>(std::move(path), std::move(graph),
            std::move(plan), std::move(configuration), std::move(behavior_factory));
        auto session = std::unique_ptr<BoundedWorkflowSession>{new BoundedWorkflowSession{std::move(implementation)}};
        session->m_impl->initialize();
        return Result<std::unique_ptr<BoundedWorkflowSession>>::success(std::move(session));
    } catch (const InvalidSession& error) {
        return Result<std::unique_ptr<BoundedWorkflowSession>>::failure(invalid(error.what()));
    }
}

Result<ExecutionPlanPreconditions> BoundedWorkflowSession::observe_preconditions() const {
    const auto ready = m_impl->ready();
    if (!ready) return Result<ExecutionPlanPreconditions>::failure(ready.error());
    return Result<ExecutionPlanPreconditions>::success(m_impl->coordinator->observe_preconditions());
}

Result<std::optional<CoordinatorWorkState>> BoundedWorkflowSession::inspect_work(const LogicalWorkId& work) const {
    const auto ready = m_impl->ready();
    if (!ready) return Result<std::optional<CoordinatorWorkState>>::failure(ready.error());
    const auto* value = m_impl->coordinator->find_work_state(work);
    return Result<std::optional<CoordinatorWorkState>>::success(value
        ? std::optional<CoordinatorWorkState>{*value} : std::optional<CoordinatorWorkState>{});
}

Result<NodeInspection> BoundedWorkflowSession::inspect_node(const NodeId& node, std::size_t max_bytes) const {
    const auto ready = m_impl->ready();
    if (!ready) return Result<NodeInspection>::failure(ready.error());
    return m_impl->runtime->inspect_node(node, max_bytes);
}

SessionOperationResult BoundedWorkflowSession::begin_work(
    const ExecutionPlanPreconditions& expected, const LogicalWorkId& work,
    CoordinatorWorkAttemptId attempt, SessionInput input) {
    auto& owner = *m_impl;
    if (!owner.ready()) return owner.rejected("session is busy or requires recovery",
        owner.frozen ? owner.freeze_reason : CoordinatorOperationDisposition::Rejected);
    if (!matches(expected, *owner.coordinator))
        return owner.rejected("stale session preconditions", CoordinatorOperationDisposition::Stale);
    const auto committed_records = owner.workflow_head.next_sequence - 1U;
    const auto effective_record_limit = std::min({
        owner.config.max_records,
        owner.config.coordinator_bounds.max_committed_records,
        owner.config.workflow_checkpoint_limits.max_records});
    if (owner.pending || committed_records > effective_record_limit ||
        effective_record_limit - committed_records < 2U)
        return owner.rejected("one in-flight attempt or reserved record budget exhausted");
    Impl::OperationGuard guard{owner};
    try {
        auto probe = owner.make_runtime(&owner.accepted_snapshot);
        owner.submit(*probe, input);
    } catch (const InvalidSession&) {
        return owner.rejected("session input does not satisfy native runtime admission");
    }
    Impl::PreparedPublication publication;
    publication.snapshot = owner.accepted_snapshot;
    publication.pending.emplace(Impl::Pending{{}, std::move(input)});
    owner.prepared = &publication;
    SessionOperationResult result;
    try {
        result.coordinator = owner.coordinator->begin_work(expected, work, std::move(attempt));
        if (owner.coordinator->publication_uncertain()) owner.frozen = true;
        result.recovery_required = owner.frozen;
        return result;
    } catch (...) {
        if (owner.coordinator->publication_uncertain()) owner.frozen = true;
        throw;
    }
}

SessionOperationResult BoundedWorkflowSession::continue_work(
    const ExecutionPlanPreconditions& expected, const CoordinatorWorkAttemptRef& attempt) {
    auto& owner = *m_impl;
    if (!owner.ready()) return owner.rejected("session is busy or requires recovery",
        owner.frozen ? owner.freeze_reason : CoordinatorOperationDisposition::Rejected);
    if (!matches(expected, *owner.coordinator))
        return owner.rejected("stale session preconditions", CoordinatorOperationDisposition::Stale);
    if (!owner.pending || owner.pending->attempt != attempt)
        return owner.rejected("attempt is not the exact pending session work");
    Impl::OperationGuard guard{owner};
    Impl::PreparedPublication publication;
    publication.runtime = owner.make_runtime(&owner.accepted_snapshot);
    owner.submit(*publication.runtime, owner.pending->input);
    checked(publication.runtime->resume());
    SessionOperationResult result;
    result.candidate_run = publication.runtime->run(owner.config.max_steps);
    if (result.candidate_run->stop_reason != RunStopReason::Idle ||
        result.candidate_run->rejected != 0U || result.candidate_run->current_step_uncertain) {
        result.coordinator = owner.rejected("private deterministic candidate did not complete cleanly").coordinator;
        return result;
    }
    publication.snapshot = checked(publication.runtime->snapshot());
    if (!publication.snapshot.pending_signals.empty())
        throw InvalidSession{"completed candidate retains pending runtime deliveries"};
    owner.prepared = &publication;
    try {
        result.coordinator = owner.coordinator->resolve_work(expected, attempt,
                                                            LocalWorkResolution::CommittedCompleted);
        if (owner.coordinator->publication_uncertain()) owner.frozen = true;
        result.recovery_required = owner.frozen;
        return result;
    } catch (...) {
        if (owner.coordinator->publication_uncertain()) owner.frozen = true;
        throw;
    }
}

bool BoundedWorkflowSession::recovery_required() const noexcept { return m_impl->frozen; }

void detail::BoundedWorkflowSessionTestAccess::fail_next_append(
    BoundedWorkflowSession& session, durable::test_support::LocalFileFaultPoint point) {
    durable::test_support::fail_next_append(session.m_impl->store, point);
}

void detail::BoundedWorkflowSessionTestAccess::after_commit(
    BoundedWorkflowSession& session, void (*hook)() noexcept) {
    session.m_impl->after_commit_hook = hook;
}

std::size_t detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(const BoundedWorkflowSession& session) {
    return session.m_impl->coordinator->cumulative_projection_bytes();
}

void detail::BoundedWorkflowSessionTestAccess::append_unpaired(BoundedWorkflowSession& session) {
    auto& owner = *session.m_impl;
    auto record = envelope(owner.runtime_head, "adelia.fixed-session.runtime-cut", "unpaired");
    const auto result = checked(owner.store.append(owner.batch({std::move(record)}, 999999U)));
    if (result.status != MutationStatus::Committed) throw InvalidSession{"test append conflicted"};
}

void detail::BoundedWorkflowSessionTestAccess::append_malformed_pair(BoundedWorkflowSession& session) {
    auto& owner = *session.m_impl;
    const auto checkpoint = checked(owner.coordinator->checkpoint_fixed_plan(
        owner.config.workflow_checkpoint_limits));
    const auto raw_runtime = checked(encode_runtime_checkpoint(owner.accepted_snapshot,
                                                               owner.config.runtime_checkpoint_limits));
    const auto runtime_digest = checked(digest_canonical_bytes(profile("adelia.runtime-checkpoint"), raw_runtime));
    Writer writer;
    writer.token("adelia.fixed-session-workflow");
    writer.number(1);
    writer.token(owner.policy_bytes);
    writer.number(owner.workflow_head.next_sequence);
    writer.token(runtime_digest.value_hex);
    // Deliberately omit the next native transition while keeping D1 digests valid.
    writer.token(checked(encode_fixed_plan_checkpoint(owner.initial_plan, checkpoint,
                                                      owner.config.workflow_checkpoint_limits)));
    auto workflow_record = envelope(owner.workflow_head, "adelia.fixed-session.workflow-cut", writer.take());
    auto runtime_record = envelope(owner.runtime_head, "adelia.fixed-session.runtime-cut",
        owner.runtime_payload(owner.workflow_head.next_sequence, workflow_record.qualified_content_digest.value_hex,
                              owner.accepted_snapshot, owner.pending));
    const auto result = checked(owner.store.append(owner.batch({std::move(runtime_record),
        std::move(workflow_record)}, owner.workflow_head.next_sequence)));
    if (result.status != MutationStatus::Committed) throw InvalidSession{"test malformed append conflicted"};
}

}  // namespace adelia::integration
