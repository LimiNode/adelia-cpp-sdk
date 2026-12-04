#include "DeterministicRuntime.hpp"
#include "../core/detail/canonical_bytes.hpp"
#include "detail/canonical_profiles.hpp"

#include <algorithm>
#include <exception>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace adelia {

struct PreparedRuntimeStateToken {
    explicit PreparedRuntimeStateToken(std::string bytes)
        : canonical_bytes(std::move(bytes)) {}

    std::string canonical_bytes;
};

namespace {

bool signal_before(const SignalEnvelope& lhs, const SignalEnvelope& rhs) {
    if (lhs.deliver_at != rhs.deliver_at) {
        return lhs.deliver_at < rhs.deliver_at;
    }
    if (lhs.enqueue_sequence != rhs.enqueue_sequence) {
        return lhs.enqueue_sequence < rhs.enqueue_sequence;
    }
    if (lhs.destination != rhs.destination) {
        return lhs.destination < rhs.destination;
    }
    return lhs.event_id < rhs.event_id;
}

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}

bool payload_before(const TypedPayload& lhs, const TypedPayload& rhs) {
    if (lhs.schema != rhs.schema) {
        return lhs.schema < rhs.schema;
    }
    if (lhs.version != rhs.version) {
        return lhs.version < rhs.version;
    }
    return lhs.bytes < rhs.bytes;
}

PermittedPerspective canonicalize_perspective(PermittedPerspective perspective) {
    std::sort(perspective.accessible_nodes.begin(),
              perspective.accessible_nodes.end());
    std::sort(perspective.facts.begin(), perspective.facts.end(), payload_before);
    return perspective;
}

std::string canonical_perspective(
    const PermittedPerspective& perspective) {
    const auto canonical = canonicalize_perspective(perspective);
    detail::CanonicalByteWriter encoded;
    encoded.append_token("adelia-perspective-v1");
    encoded.append_token(canonical.id.value());
    encoded.append_token(canonical.owner.value());
    encoded.append_integer_token(canonical.valid_at);

    encoded.append_integer_token(canonical.accessible_nodes.size());
    for (const auto& node : canonical.accessible_nodes) {
        encoded.append_token(node.value());
    }

    encoded.append_integer_token(canonical.facts.size());
    for (const auto& fact : canonical.facts) {
        detail::CanonicalByteWriter encoded_fact;
        encoded_fact.append_token(fact.schema.value());
        encoded_fact.append_integer_token(fact.version);
        const std::string bytes{fact.bytes.begin(), fact.bytes.end()};
        encoded_fact.append_token(bytes);
        encoded.append_token(encoded_fact.bytes());
    }
    return std::move(encoded).take();
}

void append_optional_id(
    detail::CanonicalByteWriter& encoded,
    const std::optional<EventId>& value) {
    encoded.append_token(value ? "1" : "0");
    if (value) {
        encoded.append_token(value->value());
    }
}

void append_payload(
    detail::CanonicalByteWriter& encoded,
    const TypedPayload& payload) {
    encoded.append_token(payload.schema.value());
    encoded.append_integer_token(payload.version);
    const std::string_view bytes{
        payload.bytes.empty()
            ? ""
            : reinterpret_cast<const char*>(payload.bytes.data()),
        payload.bytes.size()};
    encoded.append_token(bytes);
}

void append_signal(
    detail::CanonicalByteWriter& encoded,
    const SignalEnvelope& signal) {
    encoded.append_integer_token(signal.event_sequence);
    encoded.append_token(signal.event_id.value());
    encoded.append_token(signal.trace_id.value());
    append_optional_id(encoded, signal.cause);
    encoded.append_token(signal.origin.value());
    encoded.append_token(signal.source_port.value());
    encoded.append_token(signal.destination.value());
    encoded.append_token(signal.destination_port.value());
    append_payload(encoded, signal.payload);
    encoded.append_integer_token(signal.accepted_at);
    encoded.append_integer_token(signal.deliver_at);
    encoded.append_integer_token(signal.enqueue_sequence);
}

CanonicalDigestProfile runtime_state_digest_profile() {
    return {"adelia-runtime-semantic-state-v1", 1, "sha-256", 1};
}

EventId canonical_event_id(Sequence sequence) {
    return EventId{"event-" + std::to_string(sequence)};
}

Result<void> validate_optional_identity(const SignalDraft& draft) {
    if (draft.trace && draft.trace->empty()) {
        return Result<void>::failure(
            invalid("signal trace id must not be empty when supplied"));
    }
    if (draft.cause && draft.cause->empty()) {
        return Result<void>::failure(
            invalid("signal cause id must not be empty when supplied"));
    }
    if (draft.cause && !parse_canonical_runtime_event_id(*draft.cause)) {
        return Result<void>::failure(
            invalid("signal cause id must use canonical event-N form"));
    }
    return Result<void>::success();
}

ValidatedSystemDefinition revalidate_definition(
    const ValidatedSystemDefinition& definition) {
    auto revalidated =
        GraphValidator{}.validate_definition(definition.definition());
    if (!revalidated) {
        throw std::invalid_argument(
            "DeterministicRuntime requires a valid system definition");
    }
    if (revalidated.value().fingerprint() != definition.fingerprint()) {
        throw std::invalid_argument(
            "DeterministicRuntime definition fingerprint mismatch");
    }
    return revalidated.take_value();
}

bool is_known_journal_kind(JournalKind kind) noexcept {
    switch (kind) {
        case JournalKind::signal_accepted:
        case JournalKind::signal_enqueued:
        case JournalKind::signal_delivered:
        case JournalKind::transition_completed:
        case JournalKind::transition_rejected:
        case JournalKind::state_committed:
        case JournalKind::outgoing_signal_created:
        case JournalKind::perspective_initialized:
        case JournalKind::perspective_updated:
            return true;
    }
    return false;
}

bool is_control_journal_kind(JournalKind kind) noexcept {
    return kind == JournalKind::perspective_initialized ||
           kind == JournalKind::perspective_updated;
}

class HistoricalPerspectiveProjector final {
public:
    HistoricalPerspectiveProjector(
        RuntimeInstanceId runtime_instance,
        NodeId node,
        Sequence through_journal_sequence,
        LogicalTime frontier_time) {
        m_frame.runtime_instance = std::move(runtime_instance);
        m_frame.node = std::move(node);
        m_frame.through_journal_sequence = through_journal_sequence;
        m_frame.frontier_time = frontier_time;
    }

    void observe(const JournalRecord& record) {
        if (record.node != m_frame.node) {
            return;
        }
        if (is_control_journal_kind(record.kind) && record.perspective) {
            m_frame.perspective = *record.perspective;
            m_frame.freshness.perspective_recorded_journal_sequence =
                record.journal_sequence;
            m_frame.freshness.perspective_recorded_at = record.time;
            m_has_perspective = true;
        }
        if (record.kind == JournalKind::signal_delivered) {
            m_frame.delivered_events.push_back(
                {record.runtime_instance, std::nullopt, record.event_id,
                 record.event_sequence, record.trace_id});
        }
    }

    Result<std::optional<HistoricalPerspectiveView>> finalize() && {
        if (!m_has_perspective) {
            return Result<std::optional<HistoricalPerspectiveView>>::success(
                std::nullopt);
        }
        if (m_frame.perspective.valid_at >
                m_frame.freshness.perspective_recorded_at ||
            m_frame.freshness.perspective_recorded_at >
                m_frame.frontier_time) {
            return Result<std::optional<HistoricalPerspectiveView>>::failure(
                {FailureCode::internal_error,
                 "historical perspective projector has inconsistent "
                 "freshness evidence",
                 false});
        }
        // The ordering checks above prove that the age is non-negative, but
        // they do not prove that the signed subtraction is representable.
        // Compute the distance in the order-preserving unsigned domain first
        // so INT64_MAX - INT64_MIN cannot trigger undefined behaviour.
        constexpr auto sign_bit =
            std::uint64_t{1} << (sizeof(LogicalTime) * 8U - 1U);
        const auto ordered_frontier =
            static_cast<std::uint64_t>(m_frame.frontier_time) ^ sign_bit;
        const auto ordered_valid_at =
            static_cast<std::uint64_t>(m_frame.perspective.valid_at) ^ sign_bit;
        const auto distance = ordered_frontier - ordered_valid_at;
        if (distance > static_cast<std::uint64_t>(
                           std::numeric_limits<LogicalTime>::max())) {
            return Result<std::optional<HistoricalPerspectiveView>>::failure(
                {FailureCode::validation_failed,
                 "historical perspective age is outside LogicalTime range",
                 false});
        }
        m_frame.freshness.age_at_frontier =
            static_cast<LogicalTime>(distance);
        return Result<std::optional<HistoricalPerspectiveView>>::success(
            std::optional<HistoricalPerspectiveView>{std::move(m_frame)});
    }

private:
    HistoricalPerspectiveView m_frame;
    bool m_has_perspective{false};
};

}  // namespace

std::string detail::canonical_perspective_bytes(
    const PermittedPerspective& perspective) {
    return canonical_perspective(perspective);
}

Result<std::string> canonical_runtime_state_bytes(
    const RuntimeInspectionSnapshot& prepared_state) {
    if (!prepared_state.paused || prepared_state.runtime_instance.empty()) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "runtime semantic state must be a paused prepared frame", false});
    }
    if (prepared_state.next_enqueue_sequence == 0 ||
        prepared_state.next_event_number == 0 ||
        prepared_state.next_journal_sequence == 0) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "runtime semantic state counters must be positive", false});
    }

    auto nodes = prepared_state.node_states;
    std::sort(nodes.begin(), nodes.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.node < rhs.node;
    });
    for (std::size_t index = 0; index < nodes.size(); ++index) {
        if (nodes[index].node.empty() || nodes[index].state.schema.empty() ||
            nodes[index].state.version == 0 ||
            (index != 0 && nodes[index - 1].node == nodes[index].node)) {
            return Result<std::string>::failure(
                {FailureCode::validation_failed,
                 "runtime semantic state contains invalid or duplicate nodes",
                 false});
        }
    }

    auto pending = prepared_state.pending_signals;
    std::stable_sort(pending.begin(), pending.end(), signal_before);
    std::unordered_set<EventId> event_ids;
    std::unordered_set<Sequence> event_sequences;
    std::unordered_set<Sequence> enqueue_sequences;
    for (const auto& signal : pending) {
        const bool has_origin = !signal.origin.empty();
        const bool has_source_port = !signal.source_port.empty();
        if (signal.event_sequence == 0 || signal.event_id.empty() ||
            signal.trace_id.empty() || has_origin != has_source_port ||
            (has_origin && !signal.cause) || signal.destination.empty() ||
            signal.destination_port.empty() || signal.payload.schema.empty() ||
            signal.payload.version == 0 || signal.enqueue_sequence == 0 ||
            (signal.cause && signal.cause->empty()) ||
            !event_ids.insert(signal.event_id).second ||
            !event_sequences.insert(signal.event_sequence).second ||
            !enqueue_sequences.insert(signal.enqueue_sequence).second) {
            return Result<std::string>::failure(
                {FailureCode::validation_failed,
                 "runtime semantic state contains invalid pending signals",
                 false});
        }
    }

    detail::CanonicalByteWriter encoded;
    encoded.append_token("adelia-runtime-semantic-state-v1");
    encoded.append_token(prepared_state.runtime_instance.value());
    encoded.append_integer_token(prepared_state.logical_time);
    encoded.append_integer_token(prepared_state.next_enqueue_sequence);
    encoded.append_integer_token(prepared_state.next_event_number);
    encoded.append_integer_token(prepared_state.next_journal_sequence);

    encoded.append_integer_token(nodes.size());
    for (const auto& node : nodes) {
        encoded.append_token(node.node.value());
        encoded.append_integer_token(node.revision);
        append_payload(encoded, node.state);
        encoded.append_token(canonical_perspective(node.perspective));
    }

    encoded.append_integer_token(pending.size());
    for (const auto& signal : pending) {
        encoded.append_token("signal");
        append_signal(encoded, signal);
    }
    encoded.append_token(semantic_journal(prepared_state.journal_records));
    return Result<std::string>::success(std::move(encoded).take());
}

Result<std::string> detail::canonical_prepared_runtime_state_bytes(
    const RuntimeInspectionSnapshot& prepared_state) {
    if (!prepared_state.preparation_token) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "runtime semantic state was not produced by A3 preparation",
             false});
    }
    const auto current = canonical_runtime_state_bytes(prepared_state);
    if (!current || current.value() !=
                        prepared_state.preparation_token->canonical_bytes) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "runtime semantic projection no longer matches A3 preparation",
             false});
    }
    return Result<std::string>::success(
        prepared_state.preparation_token->canonical_bytes);
}

Result<QualifiedDigest> detail::canonical_prepared_runtime_state_digest(
    const RuntimeInspectionSnapshot& prepared_state) {
    auto bytes = canonical_prepared_runtime_state_bytes(prepared_state);
    if (!bytes) {
        return Result<QualifiedDigest>::failure(bytes.error());
    }
    return digest_canonical_bytes(runtime_state_digest_profile(), bytes.value());
}

const char* to_string(JournalKind kind) noexcept {
    switch (kind) {
        case JournalKind::signal_accepted:
            return "signal_accepted";
        case JournalKind::signal_enqueued:
            return "signal_enqueued";
        case JournalKind::signal_delivered:
            return "signal_delivered";
        case JournalKind::transition_completed:
            return "transition_completed";
        case JournalKind::transition_rejected:
            return "transition_rejected";
        case JournalKind::state_committed:
            return "state_committed";
        case JournalKind::outgoing_signal_created:
            return "outgoing_signal_created";
        case JournalKind::perspective_initialized:
            return "perspective_initialized";
        case JournalKind::perspective_updated:
            return "perspective_updated";
    }
    return "unknown";
}

std::string semantic_journal(const std::vector<JournalRecord>& records) {
    detail::CanonicalByteWriter stream;
    stream.append_token("adelia-semantic-journal-v7");
    stream.append_integer_token(records.size());
    for (const auto& record : records) {
        stream.append_token("record");
        stream.append_token(record.runtime_instance.value());
        stream.append_integer_token(record.journal_sequence);
        stream.append_token(to_string(record.kind));
        stream.append_integer_token(record.time);
        stream.append_integer_token(record.accepted_at);
        stream.append_integer_token(record.deliver_at);
        stream.append_integer_token(record.event_sequence);
        stream.append_integer_token(record.enqueue_sequence);
        stream.append_token(record.event_id.value());
        stream.append_token(record.trace_id.value());
        stream.append_token(record.cause ? "1" : "0");
        stream.append_token(
                     record.cause ? record.cause->value() : std::string_view{});
        stream.append_token(record.origin.value());
        stream.append_token(record.source_port.value());
        stream.append_token(record.destination.value());
        stream.append_token(record.destination_port.value());
        stream.append_token(record.node.value());
        stream.append_integer_token(record.state_revision);
        stream.append_token(record.detail);
        stream.append_token(record.perspective ? "1" : "0");
        stream.append_token(record.perspective
                                 ? detail::canonical_perspective_bytes(
                                       *record.perspective)
                                 : std::string{});
    }
    return std::move(stream).take();
}

DeterministicRuntime::ManualClockBinding::ManualClockBinding(
    std::shared_ptr<IClock> clock)
    : m_clock(std::dynamic_pointer_cast<ManualClock>(clock)) {
    bool unbound = false;
    if (m_clock && !m_clock->m_runtime_bound.compare_exchange_strong(unbound, true)) {
        throw std::invalid_argument("ManualClock is already bound to a live runtime");
    }
}

DeterministicRuntime::ManualClockBinding::~ManualClockBinding() {
    if (m_clock) m_clock->m_runtime_bound.store(false);
}

DeterministicRuntime::ManualClockBinding::ManualClockBinding(
    ManualClockBinding&& other) noexcept
    : m_clock(std::move(other.m_clock)) {}

DeterministicRuntime::ManualClockBinding&
DeterministicRuntime::ManualClockBinding::operator=(
    ManualClockBinding&& other) noexcept {
    if (this != &other) {
        if (m_clock) m_clock->m_runtime_bound.store(false);
        m_clock = std::move(other.m_clock);
    }
    return *this;
}

DeterministicRuntime::DeterministicRuntime(
    ValidatedSystemDefinition definition,
    RuntimeInstanceId runtime_instance,
    std::shared_ptr<IClock> clock,
    ExecutionBudget transition_budget)
    : m_definition(revalidate_definition(definition)),
      m_runtime_instance(std::move(runtime_instance)),
      m_clock(std::move(clock)),
      m_clock_binding(m_clock),
      m_transition_budget(std::move(transition_budget)) {
    if (m_runtime_instance.empty()) {
        throw std::invalid_argument(
            "DeterministicRuntime requires a runtime instance id");
    }
    if (!m_clock) {
        throw std::invalid_argument("DeterministicRuntime requires a clock");
    }
    if (m_definition.fingerprint().empty()) {
        throw std::invalid_argument(
            "DeterministicRuntime requires a validated system definition");
    }
    for (const auto& schema : m_definition.definition().schemas) {
        m_schemas.emplace(schema.id, schema.version);
    }
    for (const auto& node : m_definition.definition().nodes) {
        m_defined_nodes.insert(node.id);
        m_node_state_schemas.emplace(
            node.id,
            std::make_pair(node.state_schema, node.state_schema_version));
    }
    for (const auto& port : m_definition.definition().ports) {
        m_ports.emplace(port.id, port);
    }
    for (const auto& link : m_definition.definition().links) {
        m_links.emplace(link.source, link.destination);
    }
}

const NodeStateSnapshot* RuntimeInspectionSnapshot::find_node(
    const NodeId& node) const noexcept {
    const auto it = std::find_if(
        node_states.begin(), node_states.end(),
        [&node](const NodeStateSnapshot& state) { return state.node == node; });
    return it == node_states.end() ? nullptr : &*it;
}

DeterministicRuntime::RuntimePhaseGuard::RuntimePhaseGuard(
    RuntimePhase& phase,
    RuntimePhase entered) noexcept
    : m_phase(phase) {
    m_phase = entered;
}

DeterministicRuntime::RuntimePhaseGuard::~RuntimePhaseGuard() noexcept {
    m_phase = RuntimePhase::idle;
}

Result<void> DeterministicRuntime::register_node(
    NodeRegistration registration,
    TypedPayload initial_state,
    std::size_t mailbox_capacity) try {
    const auto operational = require_operational("register_node");
    if (!operational) {
        return operational;
    }
    if (m_sealed) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "cannot register nodes after runtime is sealed", false});
    }
    if (!registration.behavior) {
        return Result<void>::failure(invalid("node behavior must not be null"));
    }
    const NodeId node_id = registration.node_id;
    if (node_id.empty()) {
        return Result<void>::failure(invalid("node id must not be empty"));
    }
    if (!has_declared_node(node_id)) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "node is not declared in the validated definition: " +
                 node_id.value(),
             false});
    }
    if (mailbox_capacity == 0) {
        return Result<void>::failure(invalid("mailbox capacity must be positive"));
    }
    if (initial_state.schema.empty()) {
        return Result<void>::failure(invalid("initial state schema must not be empty"));
    }
    if (initial_state.bytes.size() > m_transition_budget.max_state_bytes) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded,
             "initial node state exceeds its byte budget", false});
    }
    const auto state_schema_it = m_node_state_schemas.find(node_id);
    if (state_schema_it == m_node_state_schemas.end() ||
        initial_state.schema != state_schema_it->second.first ||
        initial_state.version != state_schema_it->second.second) {
        return Result<void>::failure(
            {FailureCode::schema_mismatch,
             "initial node state does not match the declared state schema",
             false});
    }
    if (m_nodes.find(node_id) != m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::duplicate_id, "duplicate node id: " + node_id.value(),
             false});
    }

    NodeSlot slot;
    std::sort(registration.outputs.begin(), registration.outputs.end(),
              [](const OutputPortBinding& left, const OutputPortBinding& right) {
                  return left.key < right.key;
              });
    std::unordered_set<PortId> bound_ports;
    std::string previous_key;
    for (const auto& binding : registration.outputs) {
        const auto* port = find_port(binding.port);
        if (binding.key.empty() || !port || port->node != node_id ||
            port->direction != PortDirection::output) {
            return Result<void>::failure(invalid("output binding must name an owned output port"));
        }
        if (binding.key == previous_key || !bound_ports.insert(binding.port).second) {
            return Result<void>::failure(
                {FailureCode::duplicate_id, "duplicate local output binding", false});
        }
        previous_key = binding.key;
    }
    slot.outputs = std::move(registration.outputs);
    slot.behavior = std::move(registration.behavior);
    slot.state = std::move(initial_state);
    slot.mailbox_capacity = mailbox_capacity;
    slot.perspective.id = PerspectiveId{"perspective:" + node_id.value()};
    slot.perspective.owner = node_id;
    slot.perspective.accessible_nodes.push_back(node_id);
    slot.perspective.valid_at = m_clock->now();
    const auto perspective_validation =
        validate_perspective(node_id, slot.perspective, m_clock->now());
    if (!perspective_validation) {
        return perspective_validation;
    }
    m_nodes.emplace(node_id, std::move(slot));
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    poison();
    return Result<void>::failure(
        {FailureCode::internal_error, "runtime poisoned by allocation failure", false});
}

Result<void> DeterministicRuntime::seal() try {
    const auto operational = require_operational("seal");
    if (!operational) {
        return operational;
    }
    if (m_sealed) {
        return Result<void>::success();
    }
    for (const auto& node : m_defined_nodes) {
        if (m_nodes.find(node) == m_nodes.end()) {
            return Result<void>::failure(
                {FailureCode::not_found,
                 "declared node is not registered: " + node.value(), false});
        }
    }
    const auto journal_capacity = require_journal_capacity(m_nodes.size());
    if (!journal_capacity) {
        return journal_capacity;
    }
    std::vector<NodeId> node_ids;
    node_ids.reserve(m_nodes.size());
    for (const auto& pair : m_nodes) {
        node_ids.push_back(pair.first);
    }
    std::sort(node_ids.begin(), node_ids.end());
    for (const auto& node : node_ids) {
        const auto& slot = m_nodes.at(node);
        append_control_journal(JournalKind::perspective_initialized, node,
                               slot.revision, slot.perspective);
    }
    m_sealed = true;
    m_pristine_resume_target = true;
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    poison();
    return Result<void>::failure(
        {FailureCode::internal_error, "runtime poisoned by allocation failure", false});
}

Result<SignalEnvelope> DeterministicRuntime::make_envelope(SignalDraft draft) {
    if (draft.destination.empty()) {
        return Result<SignalEnvelope>::failure(
            invalid("signal destination must not be empty"));
    }
    if (draft.destination_port.empty()) {
        return Result<SignalEnvelope>::failure(
            invalid("signal destination port must not be empty"));
    }
    if (draft.payload.schema.empty()) {
        return Result<SignalEnvelope>::failure(
            invalid("signal payload schema must not be empty"));
    }
    const auto identity = validate_optional_identity(draft);
    if (!identity) {
        return Result<SignalEnvelope>::failure(identity.error());
    }
    if (m_next_event_number == std::numeric_limits<Sequence>::max() ||
        m_next_enqueue_sequence == std::numeric_limits<Sequence>::max()) {
        return Result<SignalEnvelope>::failure(
            {FailureCode::sequence_exhausted,
             "signal identity sequence is exhausted", false});
    }

    const auto number = m_next_event_number;
    if (draft.cause) {
        const auto cause_sequence =
            parse_canonical_runtime_event_id(*draft.cause);
        if (!cause_sequence || *cause_sequence >= number) {
            return Result<SignalEnvelope>::failure(
                invalid("signal cause must be causally earlier than its event"));
        }
        if (m_known_event_sequences.find(*cause_sequence) ==
            m_known_event_sequences.end()) {
            return Result<SignalEnvelope>::failure(
                invalid("signal cause has no known event lifecycle"));
        }
    }
    ++m_next_event_number;
    SignalEnvelope envelope;
    envelope.event_sequence = number;
    envelope.event_id = canonical_event_id(number);
    envelope.trace_id =
        draft.trace.value_or(TraceId{"trace-" + std::to_string(number)});
    envelope.cause = std::move(draft.cause);
    envelope.origin = std::move(draft.origin);
    envelope.source_port = std::move(draft.source_port);
    envelope.destination = std::move(draft.destination);
    envelope.destination_port = std::move(draft.destination_port);
    envelope.payload = std::move(draft.payload);
    envelope.accepted_at = m_clock->now();
    envelope.deliver_at = draft.deliver_at.value_or(envelope.accepted_at);
    envelope.enqueue_sequence = m_next_enqueue_sequence++;
    return Result<SignalEnvelope>::success(std::move(envelope));
}

Result<void> DeterministicRuntime::enqueue(SignalEnvelope envelope) {
    const auto destination_it = m_nodes.find(envelope.destination);
    if (destination_it == m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "unknown destination node: " + envelope.destination.value(), false});
    }
    auto& mailbox = destination_it->second.mailbox;
    if (mailbox.size() >= destination_it->second.mailbox_capacity) {
        return Result<void>::failure(
            {FailureCode::mailbox_full,
             "mailbox is full: " + envelope.destination.value(), true});
    }
    mailbox.push_back(std::move(envelope));
    std::stable_sort(mailbox.begin(), mailbox.end(), signal_before);
    return Result<void>::success();
}

Result<EventId> DeterministicRuntime::submit(SignalDraft draft) try {
    const auto idle = require_idle("submit");
    if (!idle) {
        return Result<EventId>::failure(idle.error());
    }
    const auto sealed = require_sealed("submit");
    if (!sealed) {
        return Result<EventId>::failure(sealed.error());
    }
    const auto preflight = validate_ingress(draft);
    if (!preflight) {
        return Result<EventId>::failure(preflight.error());
    }
    const auto journal_capacity = require_journal_capacity(2);
    if (!journal_capacity) {
        return Result<EventId>::failure(journal_capacity.error());
    }
    auto envelope_result = make_envelope(std::move(draft));
    if (!envelope_result) {
        return Result<EventId>::failure(envelope_result.error());
    }
    auto envelope = envelope_result.take_value();

    const auto destination_it = m_nodes.find(envelope.destination);
    if (destination_it == m_nodes.end()) {
        return Result<EventId>::failure(
            {FailureCode::not_found,
             "unknown destination node: " + envelope.destination.value(), false});
    }
    if (destination_it->second.mailbox.size() >=
        destination_it->second.mailbox_capacity) {
        return Result<EventId>::failure(
            {FailureCode::mailbox_full,
             "mailbox is full: " + envelope.destination.value(), true});
    }

    const EventId event_id = envelope.event_id;
    append_journal(JournalKind::signal_accepted, envelope, envelope.destination,
                   destination_it->second.revision,
                   envelope.destination_port.value());
    auto enqueue_result = enqueue(envelope);
    if (!enqueue_result) {
        return Result<EventId>::failure(enqueue_result.error());
    }
    const auto& stored = destination_it->second.mailbox;
    const auto stored_it = std::find_if(
        stored.begin(), stored.end(),
        [&](const SignalEnvelope& item) { return item.event_id == event_id; });
    append_journal(JournalKind::signal_enqueued, *stored_it,
                   stored_it->destination, destination_it->second.revision,
                   stored_it->destination_port.value());
    return Result<EventId>::success(event_id);
} catch (const std::bad_alloc&) {
    poison();
    return Result<EventId>::failure(
        {FailureCode::internal_error, "runtime poisoned by allocation failure", false});
}

std::optional<DeterministicRuntime::SelectedSignal>
DeterministicRuntime::select_next() const {
    std::optional<SelectedSignal> selected;
    const SignalEnvelope* best = nullptr;
    for (const auto& pair : m_nodes) {
        const auto& mailbox = pair.second.mailbox;
        if (mailbox.empty() || mailbox.front().deliver_at > m_clock->now()) {
            continue;
        }
        if (!best || signal_before(mailbox.front(), *best)) {
            best = &mailbox.front();
            selected = SelectedSignal{pair.first, 0};
        }
    }
    return selected;
}

const PortDescriptor* DeterministicRuntime::find_port(
    const PortId& port) const noexcept {
    const auto it = m_ports.find(port);
    return it == m_ports.end() ? nullptr : &it->second;
}

bool DeterministicRuntime::has_declared_node(
    const NodeId& node) const noexcept {
    return m_defined_nodes.find(node) != m_defined_nodes.end();
}

bool DeterministicRuntime::has_link(
    const PortId& source,
    const PortId& destination) const {
    return m_links.find({source, destination}) != m_links.end();
}

Result<void> DeterministicRuntime::require_sealed(
    std::string operation) const {
    if (m_sealed) {
        return Result<void>::success();
    }
    return Result<void>::failure(
        {FailureCode::validation_failed,
          std::move(operation) + " requires a sealed runtime", false});
}

Result<void> DeterministicRuntime::require_operational(
    std::string operation) const {
    if (!m_poisoned) {
        return Result<void>::success();
    }
    return Result<void>::failure(
        {FailureCode::internal_error,
         std::move(operation) + " is unavailable after allocation failure", false});
}

void DeterministicRuntime::poison() noexcept {
    m_poisoned = true;
    m_paused = true;
}

Result<void> DeterministicRuntime::require_idle(std::string operation) const {
    const auto operational = require_operational(operation);
    if (!operational) {
        return operational;
    }
    if (m_phase != RuntimePhase::idle) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             std::move(operation) + " is unavailable during a runtime transition",
             false});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::require_journal_capacity(
    std::size_t count) const {
    const auto maximum = std::numeric_limits<Sequence>::max();
    if (count == 0) {
        return Result<void>::success();
    }
    if (m_next_journal_sequence >= maximum ||
        count > maximum - m_next_journal_sequence) {
        return Result<void>::failure(
            {FailureCode::sequence_exhausted,
             "journal sequence is exhausted", false});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_perspective(
    const NodeId& owner,
    const PermittedPerspective& perspective,
    LogicalTime valid_at) const {
    if (perspective.id.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "perspective id must not be empty", false});
    }
    if (perspective.owner != owner) {
        return Result<void>::failure(
            invalid("perspective owner must match the target node"));
    }
    if (perspective.valid_at > valid_at) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
              "perspective valid_at is in the future", false});
    }
    if (!(perspective == canonicalize_perspective(perspective))) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "perspective contents must use canonical set order", false});
    }

    bool owner_accessible = false;
    std::unordered_set<NodeId> accessible_nodes;
    for (const auto& node : perspective.accessible_nodes) {
        if (node == owner) {
            owner_accessible = true;
        }
        if (!has_declared_node(node)) {
            return Result<void>::failure(
                {FailureCode::not_found,
                 "perspective references an unknown accessible node: " +
                     node.value(),
                 false});
        }
        if (!accessible_nodes.insert(node).second) {
            return Result<void>::failure(
                {FailureCode::validation_failed,
                 "perspective contains duplicate accessible nodes", false});
        }
    }
    if (!owner_accessible) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "perspective must include its owner as accessible", false});
    }

    for (const auto& fact : perspective.facts) {
        const auto schema_it = m_schemas.find(fact.schema);
        if (schema_it == m_schemas.end()) {
            return Result<void>::failure(
                {FailureCode::schema_mismatch,
                 "perspective fact references an unknown schema", false});
        }
        if (schema_it->second != fact.version) {
            return Result<void>::failure(
                {FailureCode::schema_mismatch,
                 "perspective fact schema version is not declared", false});
        }
    }
    if (std::adjacent_find(perspective.facts.begin(), perspective.facts.end()) !=
        perspective.facts.end()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "perspective contains duplicate facts", false});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_ingress(
    const SignalDraft& draft,
    bool check_capacity) const {
    if (draft.payload.bytes.size() > signal_payload_limit()) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded, "signal payload exceeds its byte budget", false});
    }
    const auto identity = validate_optional_identity(draft);
    if (!identity) {
        return identity;
    }
    if (!draft.origin.empty() || !draft.source_port.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "external ingress must not claim an origin or source port", false});
    }
    const auto destination_it = m_nodes.find(draft.destination);
    if (destination_it == m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "unknown destination node: " + draft.destination.value(), false});
    }
    const auto* destination_port = find_port(draft.destination_port);
    if (!destination_port) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "unknown destination port: " + draft.destination_port.value(),
             false});
    }
    if (destination_port->node != draft.destination ||
        destination_port->direction != PortDirection::input ||
        !destination_port->external_ingress) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "signal is not addressed to a declared external ingress input",
             false});
    }
    if (destination_port->schema != draft.payload.schema ||
        destination_port->schema_version != draft.payload.version) {
        return Result<void>::failure(
            {FailureCode::schema_mismatch,
             "signal payload does not match the destination port schema",
             false});
    }
    if (check_capacity && destination_it->second.mailbox.size() >=
        destination_it->second.mailbox_capacity) {
        return Result<void>::failure(
            {FailureCode::mailbox_full,
             "mailbox is full: " + draft.destination.value(), true});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_transition_input(
    const NodeTransitionInput& input) const {
    // The bounded runtime delivers exactly one signal to a transition. Keep
    // this admission check before the user callback so unsupported budgets do
    // not cause user work whose result will only be discarded later.
    if (input.budget.max_messages != 1U) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "the deterministic runtime supports exactly one message per transition",
             false});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_outgoing(
    const NodeId& executing_node,
    const SignalDraft& draft) const {
    if (draft.payload.bytes.size() > signal_payload_limit()) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded, "signal payload exceeds its byte budget", false});
    }
    const auto identity = validate_optional_identity(draft);
    if (!identity) {
        return identity;
    }
    if (m_nodes.find(executing_node) == m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "outgoing signal origin is not a registered node", false});
    }
    if (!draft.origin.empty() && draft.origin != executing_node) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "transition cannot forge another origin node", false});
    }
    if (draft.source_port.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "outgoing signal must declare a source port", false});
    }
    const auto* source_port = find_port(draft.source_port);
    const auto* destination_port = find_port(draft.destination_port);
    if (!source_port || !destination_port) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "outgoing signal references an unknown port", false});
    }
    if (source_port->node != executing_node ||
        source_port->direction != PortDirection::output) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "outgoing source port is not a declared output of the node",
             false});
    }
    if (destination_port->node != draft.destination ||
        destination_port->direction != PortDirection::input) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "outgoing destination port is not a declared input of the target",
             false});
    }
    if (source_port->schema != draft.payload.schema ||
        source_port->schema_version != draft.payload.version ||
        destination_port->schema != draft.payload.schema ||
        destination_port->schema_version != draft.payload.version) {
        return Result<void>::failure(
            {FailureCode::schema_mismatch,
             "outgoing payload does not match the declared port schema",
             false});
    }
    if (!has_link(draft.source_port, draft.destination_port)) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "outgoing signal is not allowed by the validated graph", false});
    }
    if (m_nodes.find(draft.destination) == m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::not_found,
             "outgoing signal targets an unregistered node", false});
    }
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_envelope_for_restore(
    const SignalEnvelope& signal,
    LogicalTime snapshot_time) const {
    if (signal.event_id.empty() || signal.trace_id.empty() ||
        (signal.cause && signal.cause->empty()) ||
        signal.destination.empty() || signal.destination_port.empty() ||
        signal.payload.schema.empty() || signal.event_sequence == 0 ||
        signal.enqueue_sequence == 0) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "snapshot signal has an incomplete envelope", false});
    }
    if (signal.event_id != canonical_event_id(signal.event_sequence)) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "snapshot signal event identity is not runtime-canonical", false});
    }
    if (signal.cause) {
        const auto cause_sequence =
            parse_canonical_runtime_event_id(*signal.cause);
        if (!cause_sequence || *cause_sequence >= signal.event_sequence) {
            return Result<void>::failure(
                {FailureCode::validation_failed,
                 "snapshot signal cause is not causally earlier", false});
        }
    }
    if (!signal.origin.empty() && !signal.cause) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "internal snapshot signal requires a causal event", false});
    }
    if (signal.accepted_at > snapshot_time) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "snapshot signal was accepted after snapshot time", false});
    }

    SignalDraft draft;
    draft.origin = signal.origin;
    draft.source_port = signal.source_port;
    draft.destination = signal.destination;
    draft.destination_port = signal.destination_port;
    draft.payload = signal.payload;
    draft.deliver_at = signal.deliver_at;
    draft.cause = signal.cause;
    draft.trace = signal.trace_id;

    if (signal.origin.empty()) {
        return validate_ingress(draft, false);
    }
    return validate_outgoing(signal.origin, draft);
}

Result<void> DeterministicRuntime::validate_journal_for_restore(
    const RuntimeSnapshot& snapshot_value,
    const std::vector<JournalRecord>& journal_records,
    const std::unordered_map<NodeId, PreparedNodeRestore>& prepared_nodes,
    Sequence& max_event_sequence,
    Sequence& max_enqueue_sequence) const {
    struct EventIdentity {
        EventId event;
        TraceId trace;
        std::optional<EventId> cause;
        Sequence enqueue{0};
        NodeId origin;
        PortId source_port;
        NodeId destination;
        PortId destination_port;
        LogicalTime accepted_at{0};
        LogicalTime deliver_at{0};
    };
    struct EventLifecycle {
        EventIdentity identity;
        bool accepted{false};
        bool created{false};
        bool enqueued{false};
        bool delivered{false};
        bool completed{false};
        bool rejected{false};
        bool committed{false};
        NodeId route_node;
        std::string route_port;
        NodeId transition_node;
        Revision transition_revision{0};
        LogicalTime transition_time{0};
    };

    std::unordered_map<Sequence, EventLifecycle> events;
    std::unordered_map<Sequence, Sequence> enqueue_owner;
    std::unordered_map<NodeId, Revision> current_revisions;
    std::unordered_map<NodeId, PermittedPerspective> latest_perspectives;
    std::unordered_set<NodeId> initialized_perspectives;
    Sequence expected_created_sequence{1};
    // Canonical event sequences start at one; zero closes the emission window.
    Sequence open_emission_parent{0};
    std::optional<Sequence> pending_emission_child;
    std::optional<Sequence> pending_external_enqueue;
    enum class ActiveTransitionPhase { awaiting_result, awaiting_commit };
    struct ActiveTransition {
        Sequence event_sequence{0};
        ActiveTransitionPhase phase{ActiveTransitionPhase::awaiting_result};
    };
    std::optional<ActiveTransition> active_transition;
    for (const auto& pair : prepared_nodes) {
        current_revisions.emplace(pair.first, 0);
    }

    const auto invalid_journal = [](std::string message) {
        return Result<void>::failure(
            {FailureCode::validation_failed, std::move(message), false});
    };

    std::vector<NodeId> expected_initialization_order;
    expected_initialization_order.reserve(prepared_nodes.size());
    for (const auto& pair : prepared_nodes) {
        expected_initialization_order.push_back(pair.first);
    }
    std::sort(expected_initialization_order.begin(),
              expected_initialization_order.end());
    if (journal_records.size() <
        expected_initialization_order.size()) {
        return invalid_journal(
            "snapshot journal is missing its initial perspective prefix");
    }
    std::optional<LogicalTime> seal_time;
    for (std::size_t index = 0;
         index < expected_initialization_order.size(); ++index) {
        const auto& record = journal_records[index];
        if (record.kind != JournalKind::perspective_initialized ||
            record.node != expected_initialization_order[index] ||
            record.state_revision != 0) {
            return invalid_journal(
                "snapshot journal has a non-canonical initial perspective prefix");
        }
        if (!seal_time) {
            seal_time = record.time;
        } else if (record.time != *seal_time) {
            return invalid_journal(
                "snapshot initial perspective records disagree about seal time");
        }
    }

    const auto event_before = [](const EventIdentity& lhs,
                                 const EventIdentity& rhs) {
        if (lhs.deliver_at != rhs.deliver_at) {
            return lhs.deliver_at < rhs.deliver_at;
        }
        if (lhs.enqueue != rhs.enqueue) {
            return lhs.enqueue < rhs.enqueue;
        }
        if (lhs.destination != rhs.destination) {
            return lhs.destination < rhs.destination;
        }
        return lhs.event < rhs.event;
    };

    LogicalTime previous_time = std::numeric_limits<LogicalTime>::min();
    for (std::size_t index = 0; index < journal_records.size();
         ++index) {
        const auto& record = journal_records[index];
        if (record.runtime_instance != snapshot_value.runtime_instance) {
            return invalid_journal(
                "snapshot journal record belongs to another runtime instance");
        }
        if (record.journal_sequence != index + 1 ||
            !is_known_journal_kind(record.kind)) {
            return Result<void>::failure(
                {FailureCode::validation_failed,
                 "snapshot journal record is not canonically sequenced or typed",
                 false});
        }
        if (record.time < previous_time ||
            record.time > snapshot_value.logical_time) {
            return Result<void>::failure(
                {FailureCode::validation_failed,
                 "snapshot journal time is outside its causal frontier", false});
        }
        previous_time = record.time;

        if (pending_external_enqueue &&
            (record.kind != JournalKind::signal_enqueued ||
             record.event_sequence != *pending_external_enqueue)) {
            return invalid_journal(
                "snapshot journal does not enqueue an accepted external signal immediately");
        }
        if (active_transition) {
            const bool is_active_event =
                record.event_sequence == active_transition->event_sequence;
            const bool expected_result =
                active_transition->phase == ActiveTransitionPhase::awaiting_result &&
                is_active_event &&
                (record.kind == JournalKind::transition_completed ||
                 record.kind == JournalKind::transition_rejected);
            const bool expected_commit =
                active_transition->phase == ActiveTransitionPhase::awaiting_commit &&
                is_active_event && record.kind == JournalKind::state_committed;
            if (!expected_result && !expected_commit) {
                return invalid_journal(
                    "snapshot journal interleaves an unfinished single-thread transition");
            }
        }

        bool completed_emission_pair = false;
        if (pending_emission_child &&
            (record.kind != JournalKind::signal_enqueued ||
             record.event_sequence != *pending_emission_child)) {
            return invalid_journal(
                "snapshot journal does not enqueue an emitted child immediately");
        }
        if (pending_emission_child) {
            pending_emission_child.reset();
            completed_emission_pair = true;
        }
        if (open_emission_parent && !completed_emission_pair) {
            const auto cause_sequence =
                record.cause
                    ? parse_canonical_runtime_event_id(*record.cause)
                    : std::nullopt;
            const bool is_emitted_child =
                record.kind == JournalKind::outgoing_signal_created &&
                cause_sequence && *cause_sequence == open_emission_parent;
            if (!is_emitted_child) {
                open_emission_parent = 0;
            }
        }

        const auto node = prepared_nodes.find(record.node);
        if (record.node.empty() || node == prepared_nodes.end() ||
            record.state_revision > node->second.revision) {
            return invalid_journal(
                "snapshot journal references an impossible node revision");
        }

        if (is_control_journal_kind(record.kind)) {
            if (record.event_sequence != 0 || record.enqueue_sequence != 0 ||
                !record.event_id.empty() || record.cause ||
                !record.origin.empty() || !record.source_port.empty() ||
                !record.destination.empty() || !record.destination_port.empty() ||
                record.trace_id != TraceId{"control"} || !record.detail.empty() ||
                record.accepted_at != 0 || record.deliver_at != 0 ||
                !record.perspective) {
                return invalid_journal(
                    "snapshot journal control record is incomplete");
            }
            const auto revision = current_revisions.find(record.node);
            if (revision == current_revisions.end() ||
                record.state_revision != revision->second) {
                return invalid_journal(
                    "snapshot journal control record has an impossible revision");
            }
            const auto perspective_validation = validate_perspective(
                record.node, *record.perspective, record.time);
            if (!perspective_validation) {
                return perspective_validation;
            }
            if (record.kind == JournalKind::perspective_initialized) {
                if (!events.empty() || !initialized_perspectives.insert(record.node).second ||
                    record.state_revision != 0) {
                    return invalid_journal(
                        "snapshot journal has an invalid perspective initialization");
                }
                PermittedPerspective canonical;
                canonical.id = PerspectiveId{"perspective:" + record.node.value()};
                canonical.owner = record.node;
                canonical.accessible_nodes = {record.node};
                canonical.valid_at = record.time;
                if (!(*record.perspective == canonical)) {
                    return invalid_journal(
                        "snapshot journal perspective initialization is not canonical");
                }
            } else if (initialized_perspectives.find(record.node) ==
                       initialized_perspectives.end()) {
                return invalid_journal(
                    "snapshot journal updates a perspective before initialization");
            }
            latest_perspectives[record.node] = *record.perspective;
            continue;
        }

        if (record.event_sequence == 0 || record.enqueue_sequence == 0 ||
            record.event_id != canonical_event_id(record.event_sequence) ||
            record.trace_id.empty() ||
            record.event_sequence >= snapshot_value.next_event_number ||
            record.enqueue_sequence >= snapshot_value.next_enqueue_sequence) {
            return invalid_journal(
                "snapshot journal event identity is not runtime-canonical");
        }
        if (record.cause) {
            const auto cause_sequence =
                parse_canonical_runtime_event_id(*record.cause);
            if (!cause_sequence || *cause_sequence >= record.event_sequence) {
                return invalid_journal(
                    "snapshot journal cause is not causally earlier");
            }
            if (events.find(*cause_sequence) == events.end()) {
                return invalid_journal(
                    "snapshot journal cause has no earlier event lifecycle");
            }
        }

        const EventIdentity identity{record.event_id,
                                     record.trace_id,
                                     record.cause,
                                     record.enqueue_sequence,
                                     record.origin,
                                     record.source_port,
                                     record.destination,
                                     record.destination_port,
                                     record.accepted_at,
                                     record.deliver_at};
        EventLifecycle new_lifecycle;
        new_lifecycle.identity = identity;
        const auto [event, inserted] = events.emplace(
            record.event_sequence, std::move(new_lifecycle));
        if (!inserted && (event->second.identity.event != identity.event ||
                           event->second.identity.trace != identity.trace ||
                           event->second.identity.cause != identity.cause ||
                           event->second.identity.enqueue != identity.enqueue ||
                           event->second.identity.origin != identity.origin ||
                           event->second.identity.source_port != identity.source_port ||
                           event->second.identity.destination != identity.destination ||
                           event->second.identity.destination_port !=
                               identity.destination_port ||
                           event->second.identity.accepted_at != identity.accepted_at ||
                           event->second.identity.deliver_at != identity.deliver_at)) {
            return invalid_journal(
                "snapshot journal disagrees about an event identity");
        }
        if (inserted) {
            if (record.event_sequence != record.enqueue_sequence ||
                record.event_sequence != expected_created_sequence) {
                return invalid_journal(
                    "snapshot journal violates baseline event allocation chronology");
            }
            if (expected_created_sequence ==
                std::numeric_limits<Sequence>::max()) {
                return invalid_journal(
                    "snapshot journal creates an exhausted event identity");
            }
            ++expected_created_sequence;
        }
        const auto [enqueue, enqueue_inserted] = enqueue_owner.emplace(
            record.enqueue_sequence, record.event_sequence);
        if (!enqueue_inserted && enqueue->second != record.event_sequence) {
            return invalid_journal(
                "snapshot journal reuses an enqueue sequence across events");
        }

        const auto revision = current_revisions.find(record.node);
        if (revision == current_revisions.end()) {
            return invalid_journal("snapshot journal references an unknown node");
        }
        if (record.kind == JournalKind::state_committed) {
            if (revision->second == std::numeric_limits<Revision>::max() ||
                record.state_revision != revision->second + 1) {
                return invalid_journal(
                    "snapshot state commit has a non-sequential revision");
            }
        } else if (record.state_revision != revision->second) {
            return invalid_journal(
                "snapshot journal record has an impossible node revision");
        }

        auto& lifecycle = event->second;
        switch (record.kind) {
            case JournalKind::signal_accepted:
                if (lifecycle.accepted || lifecycle.created || lifecycle.enqueued ||
                    lifecycle.delivered || lifecycle.completed ||
                    lifecycle.rejected || lifecycle.committed) {
                    return invalid_journal(
                        "snapshot journal accepts an event more than once");
                }
                lifecycle.accepted = true;
                if (!record.origin.empty() || !record.source_port.empty() ||
                    record.destination.empty() || record.destination_port.empty() ||
                    record.node != record.destination ||
                    record.detail != record.destination_port.value() ||
                    record.time != record.accepted_at) {
                    return invalid_journal(
                        "snapshot journal accepts an invalid external ingress route");
                }
                {
                    const auto* destination_port =
                        find_port(record.destination_port);
                    if (!destination_port ||
                        destination_port->node != record.destination ||
                        destination_port->direction != PortDirection::input ||
                        !destination_port->external_ingress) {
                        return invalid_journal(
                            "snapshot journal accepts an undeclared external ingress port");
                    }
                }
                lifecycle.route_node = record.node;
                lifecycle.route_port = record.detail;
                pending_external_enqueue = record.event_sequence;
                break;
            case JournalKind::outgoing_signal_created: {
                if (lifecycle.accepted || lifecycle.created || lifecycle.enqueued ||
                    lifecycle.delivered || lifecycle.completed ||
                    lifecycle.rejected || lifecycle.committed ||
                    !record.cause) {
                    return invalid_journal(
                        "snapshot journal creates an invalid internal event");
                }
                {
                    const auto& cause = events.at(
                        *parse_canonical_runtime_event_id(*record.cause));
                    if (!cause.committed || record.node != record.origin ||
                        record.origin != cause.transition_node ||
                        record.state_revision != cause.transition_revision + 1 ||
                        record.trace_id != cause.identity.trace ||
                        record.time != cause.transition_time ||
                        record.time != record.accepted_at ||
                        record.source_port.empty() || record.destination.empty() ||
                        record.destination_port.empty() ||
                        record.detail != record.destination_port.value()) {
                        return invalid_journal(
                            "snapshot journal creates an internal event with invalid provenance");
                    }
                }
                const auto* source_port = find_port(record.source_port);
                const auto* destination_port = find_port(record.destination_port);
                if (!source_port || !destination_port ||
                    source_port->node != record.origin ||
                    source_port->direction != PortDirection::output ||
                    destination_port->node != record.destination ||
                    destination_port->direction != PortDirection::input ||
                    !has_link(record.source_port, record.destination_port)) {
                    return invalid_journal(
                        "snapshot journal creates an internal event on an invalid route");
                }
                const auto cause_sequence =
                    parse_canonical_runtime_event_id(*record.cause);
                if (!cause_sequence || !open_emission_parent ||
                    *cause_sequence != open_emission_parent) {
                    return invalid_journal(
                        "snapshot journal emits a child outside its parent transition window");
                }
                pending_emission_child = record.event_sequence;
                lifecycle.created = true;
                break;
            }
            case JournalKind::signal_enqueued:
                if ((!lifecycle.accepted && !lifecycle.created) ||
                    lifecycle.enqueued || lifecycle.delivered ||
                    lifecycle.completed || lifecycle.rejected ||
                    lifecycle.committed) {
                    return invalid_journal(
                        "snapshot journal enqueues an event outside its lifecycle");
                }
                if (record.node != record.destination ||
                    record.detail != record.destination_port.value() ||
                    record.time != lifecycle.identity.accepted_at) {
                    return invalid_journal(
                        "snapshot journal enqueues an event on an invalid destination route");
                }
                if (lifecycle.accepted &&
                    (record.node != lifecycle.route_node ||
                     record.detail != lifecycle.route_port)) {
                    return invalid_journal(
                        "snapshot journal changes an accepted event route");
                }
                lifecycle.enqueued = true;
                lifecycle.route_node = record.node;
                lifecycle.route_port = record.detail;
                if (pending_external_enqueue &&
                    *pending_external_enqueue == record.event_sequence) {
                    pending_external_enqueue.reset();
                }
                break;
            case JournalKind::signal_delivered:
                if (!lifecycle.enqueued || lifecycle.delivered ||
                    lifecycle.completed || lifecycle.rejected ||
                    lifecycle.committed || record.node != lifecycle.route_node ||
                    record.detail != lifecycle.route_port ||
                    record.node != record.destination ||
                    record.detail != record.destination_port.value()) {
                    return invalid_journal(
                        "snapshot journal delivers an event outside its lifecycle");
                }
                if (record.time < lifecycle.identity.accepted_at ||
                    record.time < lifecycle.identity.deliver_at) {
                    return invalid_journal(
                        "snapshot journal delivers an event before it is available");
                }
                for (const auto& candidate_pair : events) {
                    if (candidate_pair.first == record.event_sequence) {
                        continue;
                    }
                    const auto& candidate = candidate_pair.second;
                    if (!candidate.enqueued || candidate.delivered ||
                        candidate.identity.deliver_at > record.time) {
                        continue;
                    }
                    if (event_before(candidate.identity, lifecycle.identity)) {
                        return invalid_journal(
                            "snapshot journal violates deterministic delivery order");
                    }
                }
                lifecycle.delivered = true;
                lifecycle.transition_node = record.node;
                lifecycle.transition_revision = record.state_revision;
                lifecycle.transition_time = record.time;
                active_transition = ActiveTransition{record.event_sequence,
                                                     ActiveTransitionPhase::awaiting_result};
                break;
            case JournalKind::transition_completed:
            case JournalKind::transition_rejected:
                if (!lifecycle.delivered || lifecycle.completed ||
                    lifecycle.rejected || lifecycle.committed ||
                    record.node != lifecycle.transition_node ||
                    record.state_revision != lifecycle.transition_revision ||
                    record.time != lifecycle.transition_time ||
                    record.node != record.destination) {
                    return invalid_journal(
                        "snapshot journal records an impossible transition result");
                }
                if (record.kind == JournalKind::transition_completed) {
                    lifecycle.completed = true;
                    active_transition->phase = ActiveTransitionPhase::awaiting_commit;
                } else {
                    lifecycle.rejected = true;
                    active_transition.reset();
                }
                break;
            case JournalKind::state_committed:
                if (!lifecycle.completed || lifecycle.committed ||
                    record.node != lifecycle.transition_node ||
                    record.state_revision != lifecycle.transition_revision + 1 ||
                    record.time != lifecycle.transition_time ||
                    record.node != record.destination) {
                    return invalid_journal(
                        "snapshot journal commits state outside a completed transition");
                }
                lifecycle.committed = true;
                revision->second = record.state_revision;
                open_emission_parent = record.event_sequence;
                active_transition.reset();
                break;
            case JournalKind::perspective_updated:
            case JournalKind::perspective_initialized:
                return invalid_journal("snapshot journal control record was misclassified");
        }
        max_event_sequence = std::max(max_event_sequence, record.event_sequence);
        max_enqueue_sequence =
            std::max(max_enqueue_sequence, record.enqueue_sequence);
    }

    if (pending_emission_child) {
        return invalid_journal(
            "snapshot journal ends before an emitted child is enqueued");
    }

    std::unordered_map<Sequence, const SignalEnvelope*> pending;
    for (const auto& signal : snapshot_value.pending_signals) {
        const auto [pending_event, inserted] =
            pending.emplace(signal.event_sequence, &signal);
        if (!inserted) {
            return invalid_journal(
                "snapshot pending mailbox contains duplicate event sequences");
        }
        const auto event = events.find(signal.event_sequence);
        if (event == events.end() || !event->second.enqueued ||
            event->second.delivered || event->second.completed ||
            event->second.rejected || event->second.committed ||
            event->second.identity.event != signal.event_id ||
            event->second.identity.trace != signal.trace_id ||
            event->second.identity.cause != signal.cause ||
            event->second.identity.enqueue != signal.enqueue_sequence ||
            event->second.identity.origin != signal.origin ||
            event->second.identity.source_port != signal.source_port ||
            event->second.identity.destination != signal.destination ||
            event->second.identity.destination_port != signal.destination_port ||
            event->second.identity.accepted_at != signal.accepted_at ||
            event->second.identity.deliver_at != signal.deliver_at ||
            event->second.route_node != signal.destination ||
            event->second.route_port != signal.destination_port.value()) {
            return invalid_journal(
                "snapshot pending signal does not match its journal lifecycle");
        }
        max_event_sequence = std::max(max_event_sequence, signal.event_sequence);
        max_enqueue_sequence =
            std::max(max_enqueue_sequence, signal.enqueue_sequence);
    }

    for (const auto& pair : events) {
        const auto event = pending.find(pair.first);
        const auto& lifecycle = pair.second;
        if (!lifecycle.enqueued) {
            return invalid_journal("snapshot journal event was never enqueued");
        }
        if (lifecycle.delivered) {
            if ((lifecycle.completed == lifecycle.rejected) ||
                (lifecycle.completed && !lifecycle.committed) || event != pending.end()) {
                return invalid_journal(
                    "snapshot journal delivered event has an incomplete terminal lifecycle");
            }
        } else if (lifecycle.completed || lifecycle.rejected || lifecycle.committed ||
                   event == pending.end()) {
            return invalid_journal(
                "snapshot journal undelivered event is not pending");
        }
    }

    for (const auto& pair : prepared_nodes) {
        if (initialized_perspectives.find(pair.first) ==
            initialized_perspectives.end()) {
            return invalid_journal(
                "snapshot journal is missing an initial perspective record");
        }
        if (current_revisions.at(pair.first) != pair.second.revision) {
            return invalid_journal(
                "snapshot node revision does not match journal commits");
        }
        const auto perspective = latest_perspectives.find(pair.first);
        if (perspective == latest_perspectives.end() ||
            !(perspective->second == pair.second.perspective)) {
            return invalid_journal(
                "snapshot perspective does not match the latest journal update");
        }
    }
    return Result<void>::success();
}

std::size_t DeterministicRuntime::signal_payload_limit() const noexcept {
    return m_transition_budget.max_signal_payload_bytes;
}

Result<void> DeterministicRuntime::expand_emissions(
    const NodeId& node, NodeTransitionOutput& output) const {
    if (output.emissions.empty()) return Result<void>::success();
    if (!output.outgoing.empty()) {
        return Result<void>::failure(invalid("addressed drafts and port emissions cannot be mixed"));
    }
    const auto& bindings = m_nodes.at(node).outputs;
    for (auto& emission : output.emissions) {
        const auto binding = std::lower_bound(bindings.begin(), bindings.end(), emission.output_key,
            [](const OutputPortBinding& item, const std::string& key) { return item.key < key; });
        if (binding == bindings.end() || binding->key != emission.output_key) {
            return Result<void>::failure(invalid("unknown local output key"));
        }
        const auto* source = find_port(binding->port);
        if (emission.payload.schema != source->schema ||
            emission.payload.version != source->schema_version) {
            return Result<void>::failure(
                {FailureCode::schema_mismatch, "emission does not match output schema", false});
        }
        if (emission.payload.bytes.size() > signal_payload_limit()) {
            return Result<void>::failure(
                {FailureCode::budget_exceeded, "emission payload exceeds its byte budget", false});
        }
        auto route = m_links.lower_bound({binding->port, PortId{}});
        if ((route == m_links.end() || route->first != binding->port) &&
            !binding->allow_unconnected) {
            return Result<void>::failure(invalid("required output has no declared route"));
        }
        for (; route != m_links.end() && route->first == binding->port; ++route) {
            if (output.outgoing.size() >= m_transition_budget.max_outgoing_signals) {
                return Result<void>::failure(
                    {FailureCode::budget_exceeded, "expanded emission exceeds signal budget", false});
            }
            const auto* target = find_port(route->second);
            output.outgoing.push_back({node, binding->port, target->node, target->id,
                                      emission.payload, emission.deliver_at, std::nullopt, std::nullopt});
        }
    }
    output.emissions.clear();
    return Result<void>::success();
}

Result<void> DeterministicRuntime::validate_output(
    const NodeId& executing_node,
    const NodeTransitionInput& input,
    const NodeTransitionOutput& output) const {
    if (input.budget.max_messages != 1U) {
        return Result<void>::failure(
            {FailureCode::invalid_argument,
             "the deterministic runtime supports exactly one message per transition",
             false});
    }
    if (output.next_state.schema.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "transition produced state with an empty schema", false});
    }
    if (output.next_state.schema != input.local_state.schema ||
        output.next_state.version != input.local_state.version) {
        return Result<void>::failure(
            {FailureCode::schema_mismatch,
             "transition changed its state schema without a migration", false});
    }
    if (output.next_state.bytes.size() > input.budget.max_state_bytes) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded,
             "transition state exceeds its byte budget", false});
    }
    if (!output.contribution_drafts.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "transition contributions are not yet supported by the runtime",
             false});
    }
    if (output.action_intent_drafts.size() >
        input.budget.max_action_intents) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded,
             "transition emitted too many action intents", false});
    }
    std::unordered_set<IdempotencyKey> intent_keys;
    for (const auto& draft : output.action_intent_drafts) {
        if (!draft.valid()) {
            return Result<void>::failure(
                {FailureCode::invalid_argument,
                 "transition emitted a malformed action intent", false});
        }
        if (draft.request.bytes.size() >
            input.budget.max_action_intent_payload_bytes) {
            return Result<void>::failure(
                {FailureCode::budget_exceeded,
                 "transition action intent exceeds its byte budget", false});
        }
        if (!intent_keys.insert(draft.idempotency_key).second) {
            return Result<void>::failure(
                {FailureCode::duplicate_id,
                 "transition repeated an action-intent idempotency key", false});
        }
    }
    if (!output.action_intent_drafts.empty()) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "transition action intents are not yet supported by the runtime",
             false});
    }
    if (output.outgoing.size() > input.budget.max_outgoing_signals) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded,
             "transition emitted too many signals", false});
    }
    if (input.state_revision >= std::numeric_limits<Revision>::max() - 1) {
        return Result<void>::failure(
            {FailureCode::sequence_exhausted,
             "node state revision is exhausted", false});
    }
    if (!output.outgoing.empty() &&
        (m_next_event_number >= std::numeric_limits<Sequence>::max() ||
         output.outgoing.size() >
             std::numeric_limits<Sequence>::max() - m_next_event_number ||
         m_next_enqueue_sequence >= std::numeric_limits<Sequence>::max() ||
         output.outgoing.size() >
             std::numeric_limits<Sequence>::max() - m_next_enqueue_sequence)) {
        return Result<void>::failure(
            {FailureCode::sequence_exhausted,
             "outgoing signal identity sequence is exhausted", false});
    }
    if (input.budget.deadline && m_clock->now() > *input.budget.deadline) {
        return Result<void>::failure(
            {FailureCode::budget_exceeded, "transition deadline expired", false});
    }

    std::unordered_map<NodeId, std::size_t> additions;
    for (const auto& draft : output.outgoing) {
        const auto contract = validate_outgoing(executing_node, draft);
        if (!contract) {
            return contract;
        }
        const auto destination_it = m_nodes.find(draft.destination);
        const auto count = ++additions[draft.destination];
        const auto occupied = destination_it->second.mailbox.size();
        if (count > destination_it->second.mailbox_capacity - occupied) {
            return Result<void>::failure(
                {FailureCode::mailbox_full,
                 "outgoing signals exceed destination mailbox capacity", true});
        }
    }
    return Result<void>::success();
}

Result<StepResult> DeterministicRuntime::step() try {
    const auto idle = require_idle("step");
    if (!idle) {
        return Result<StepResult>::failure(idle.error());
    }
    const auto sealed = require_sealed("step");
    if (!sealed) {
        return Result<StepResult>::failure(sealed.error());
    }
    const auto selected = select_next();
    if (!selected) {
        return Result<StepResult>::success(StepResult{});
    }
    if (m_transition_budget.max_outgoing_signals >
        (std::numeric_limits<std::size_t>::max() - 3) / 2) {
        return Result<StepResult>::failure(invalid("outgoing budget overflows journal reservation"));
    }
    const auto max_journal_records_per_step = 3 + 2 * m_transition_budget.max_outgoing_signals;
    const auto journal_capacity =
        require_journal_capacity(max_journal_records_per_step);
    if (!journal_capacity) {
        return Result<StepResult>::failure(journal_capacity.error());
    }

    auto node_it = m_nodes.find(selected->node);
    auto& slot = node_it->second;
    SignalEnvelope signal = std::move(slot.mailbox[selected->index]);
    slot.mailbox.erase(slot.mailbox.begin() +
                       static_cast<std::ptrdiff_t>(selected->index));
    append_journal(JournalKind::signal_delivered, signal, selected->node,
                   slot.revision, signal.destination_port.value());

    NodeTransitionInput input;
    input.local_state = slot.state;
    input.state_revision = slot.revision;
    input.delivered_messages.push_back(signal);
    input.perspective = slot.perspective;
    input.transition_time = m_clock->now();
    input.budget = m_transition_budget;

    Result<NodeTransitionOutput> transition_result =
        Result<NodeTransitionOutput>::failure(
            {FailureCode::internal_error, "transition was not invoked", false});
    const auto input_validation = validate_transition_input(input);
    if (!input_validation) {
        transition_result =
            Result<NodeTransitionOutput>::failure(input_validation.error());
    } else if (input.budget.deadline && m_clock->now() > *input.budget.deadline) {
        transition_result = Result<NodeTransitionOutput>::failure(
            {FailureCode::budget_exceeded, "transition deadline expired",
             false});
    } else {
        RuntimePhaseGuard phase_guard{m_phase, RuntimePhase::transitioning};
        try {
            transition_result = slot.behavior->transition(input);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& exception) {
            transition_result = Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected,
                 std::string{"node exception: "} + exception.what(), false});
        } catch (...) {
            transition_result = Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "unknown node exception",
                 false});
        }
    }

    StepResult step_result;
    step_result.progressed = true;
    step_result.delivered_event = signal.event_id;
    step_result.node = selected->node;

    if (!transition_result) {
        step_result.rejection = transition_result.error();
        append_journal(JournalKind::transition_rejected, signal, selected->node,
                       slot.revision, transition_result.error().message);
        return Result<StepResult>::success(std::move(step_result));
    }

    auto output = transition_result.take_value();
    auto validation = expand_emissions(selected->node, output);
    if (validation) validation = validate_output(selected->node, input, output);
    if (!validation) {
        step_result.rejection = validation.error();
        append_journal(JournalKind::transition_rejected, signal, selected->node,
                       slot.revision, validation.error().message);
        return Result<StepResult>::success(std::move(step_result));
    }

    append_journal(JournalKind::transition_completed, signal, selected->node,
                   slot.revision);
    slot.state = std::move(output.next_state);
    ++slot.revision;
    append_journal(JournalKind::state_committed, signal, selected->node,
                   slot.revision);
    step_result.committed = true;

    for (auto& draft : output.outgoing) {
        draft.origin = selected->node;
        draft.cause = signal.event_id;
        draft.trace = signal.trace_id;
        auto envelope_result = make_envelope(std::move(draft));
        if (!envelope_result) {
            return Result<StepResult>::failure(envelope_result.error());
        }
        auto envelope = envelope_result.take_value();
        const auto destination = envelope.destination;
        append_journal(JournalKind::outgoing_signal_created, envelope,
                       selected->node, slot.revision,
                       envelope.destination_port.value());
        auto enqueue_result = enqueue(envelope);
        if (!enqueue_result) {
            return Result<StepResult>::failure(enqueue_result.error());
        }
        const auto& mailbox = m_nodes.at(destination).mailbox;
        const auto& stored = *std::max_element(
            mailbox.begin(), mailbox.end(),
            [](const SignalEnvelope& lhs, const SignalEnvelope& rhs) {
                return lhs.enqueue_sequence < rhs.enqueue_sequence;
            });
        append_journal(JournalKind::signal_enqueued, stored, destination,
                       m_nodes.at(destination).revision,
                       stored.destination_port.value());
    }

    return Result<StepResult>::success(std::move(step_result));
} catch (const std::bad_alloc&) {
    poison();
    return Result<StepResult>::failure(
        {FailureCode::internal_error, "runtime poisoned by allocation failure", false});
}

RunReport DeterministicRuntime::run(std::size_t max_steps) noexcept {
    static_assert(std::is_nothrow_move_constructible_v<RunReport>);
    static_assert(std::is_nothrow_move_assignable_v<FailureObservation>);
    RunReport report;
    bool inside_step = false;
    try {
        const auto idle = require_idle("run");
        const auto sealed = idle ? require_sealed("run") : idle;
        if (!sealed) {
            report.stop_reason = RunStopReason::OperationalFailure;
            report.operational_failure = sealed.error();
            return report;
        }
        if (m_paused) {
            report.stop_reason = RunStopReason::Paused;
            return report;
        }
        while (report.processed < max_steps) {
            inside_step = true;
            auto outcome = step();
            if (!outcome) {
                report.stop_reason = RunStopReason::OperationalFailure;
                report.current_step_uncertain = true;
                report.operational_failure = outcome.error();
                return report;
            }
            inside_step = false;
            const auto& result = outcome.value();
            if (!result.progressed) break;
            ++report.processed;
            if (result.committed) {
                ++report.committed;
            } else {
                ++report.rejected;
                report.last_rejection = result.rejection;
            }
        }
        if (select_next()) {
            report.stop_reason = RunStopReason::StepLimit;
        } else {
            const bool pending = std::any_of(m_nodes.begin(), m_nodes.end(),
                [](const auto& item) { return !item.second.mailbox.empty(); });
            report.stop_reason = pending ? RunStopReason::FuturePending : RunStopReason::Idle;
        }
        return report;
    } catch (...) {
        // Do not allocate another diagnostic after a possibly committed step.
        if (inside_step) poison();
        report.stop_reason = RunStopReason::OperationalFailure;
        report.current_step_uncertain = inside_step;
        report.operational_failure.emplace(FailureCode::internal_error, std::string_view{}, false);
        return report;
    }
}

Result<std::size_t> DeterministicRuntime::run_until_idle(std::size_t max_steps) {
    auto report = run(max_steps);
    if (report.operational_failure) {
        const auto& failure = *report.operational_failure;
        return Result<std::size_t>::failure(
            {failure.code, std::string{failure.message()}, failure.retryable});
    }
    if (report.stop_reason == RunStopReason::StepLimit) {
        return Result<std::size_t>::failure(
            {FailureCode::budget_exceeded, "run_until_idle reached its step budget", true});
    }
    return Result<std::size_t>::success(report.processed);
}

Result<void> DeterministicRuntime::pause() {
    const auto idle = require_idle("pause");
    if (!idle) {
        return idle;
    }
    m_paused = true;
    return Result<void>::success();
}

Result<void> DeterministicRuntime::resume() {
    const auto idle = require_idle("resume");
    if (!idle) {
        return idle;
    }
    m_paused = false;
    return Result<void>::success();
}

Result<void> DeterministicRuntime::advance_time(LogicalTime delta) {
    const auto idle = require_idle("advance_time");
    if (!idle) {
        return idle;
    }
    const auto sealed = require_sealed("advance_time");
    if (!sealed) {
        return sealed;
    }
    auto* manual_clock = dynamic_cast<ManualClock*>(m_clock.get());
    if (manual_clock == nullptr) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "logical time can be advanced only with a ManualClock", false});
    }
    return manual_clock->advance(delta);
}

Result<void> DeterministicRuntime::advance_time_to(LogicalTime value) {
    const auto idle = require_idle("advance_time_to");
    if (!idle) {
        return idle;
    }
    const auto sealed = require_sealed("advance_time_to");
    if (!sealed) {
        return sealed;
    }
    auto* manual_clock = dynamic_cast<ManualClock*>(m_clock.get());
    if (manual_clock == nullptr) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "logical time can be advanced only with a ManualClock", false});
    }
    return manual_clock->advance_to(value);
}

Result<void> DeterministicRuntime::set_perspective(
    const NodeId& node,
    PermittedPerspective perspective) try {
    const auto idle = require_idle("set_perspective");
    if (!idle) {
        return idle;
    }
    const auto sealed = require_sealed("set_perspective");
    if (!sealed) {
        return sealed;
    }
    const auto it = m_nodes.find(node);
    if (it == m_nodes.end()) {
        return Result<void>::failure(
            {FailureCode::not_found, "unknown node: " + node.value(), false});
    }
    perspective = canonicalize_perspective(std::move(perspective));
    const auto validation =
        validate_perspective(node, perspective, m_clock->now());
    if (!validation) {
        return validation;
    }
    const auto journal_capacity = require_journal_capacity(1);
    if (!journal_capacity) {
        return journal_capacity;
    }
    it->second.perspective = std::move(perspective);
    append_control_journal(JournalKind::perspective_updated, node,
                           it->second.revision, it->second.perspective);
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    poison();
    return Result<void>::failure(
        {FailureCode::internal_error, "runtime poisoned by allocation failure", false});
}

Result<RuntimeSnapshot> DeterministicRuntime::snapshot() const {
    const auto idle = require_idle("snapshot");
    if (!idle) {
        return Result<RuntimeSnapshot>::failure(idle.error());
    }
    const auto sealed = require_sealed("snapshot");
    if (!sealed) {
        return Result<RuntimeSnapshot>::failure(sealed.error());
    }
    if (dynamic_cast<const ManualClock*>(m_clock.get()) == nullptr) {
        return Result<RuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "recoverable snapshot requires a ManualClock", false});
    }
    RuntimeSnapshot snapshot;
    snapshot.runtime_instance = m_runtime_instance;
    snapshot.definition_fingerprint = m_definition.fingerprint();
    snapshot.logical_time = m_clock->now();
    snapshot.next_enqueue_sequence = m_next_enqueue_sequence;
    snapshot.next_event_number = m_next_event_number;
    snapshot.next_journal_sequence = m_next_journal_sequence;
    snapshot.journal_records = m_journal.records();

    for (const auto& pair : m_nodes) {
        snapshot.node_states.push_back(
            {pair.first, pair.second.state, pair.second.revision,
             pair.second.perspective});
        snapshot.pending_signals.insert(snapshot.pending_signals.end(),
                                        pair.second.mailbox.begin(),
                                        pair.second.mailbox.end());
    }
    std::sort(snapshot.node_states.begin(), snapshot.node_states.end(),
              [](const NodeStateSnapshot& lhs, const NodeStateSnapshot& rhs) {
                  return lhs.node < rhs.node;
              });
    std::stable_sort(snapshot.pending_signals.begin(),
                     snapshot.pending_signals.end(), signal_before);
    return Result<RuntimeSnapshot>::success(std::move(snapshot));
}

Result<void> DeterministicRuntime::restore(
    const RuntimeSnapshot& snapshot_value) {
    auto prepared = prepare_snapshot(snapshot_value);
    if (!prepared) {
        return Result<void>::failure(prepared.error());
    }
    return apply_prepared_snapshot(prepared.take_value());
}

Result<DeterministicRuntime::PreparedRuntimeSnapshot>
DeterministicRuntime::prepare_snapshot(
    const RuntimeSnapshot& snapshot_value) const try {
    const auto idle = require_idle("snapshot preparation");
    if (!idle) {
        return Result<PreparedRuntimeSnapshot>::failure(idle.error());
    }
    const auto sealed = require_sealed("snapshot preparation");
    if (!sealed) {
        return Result<PreparedRuntimeSnapshot>::failure(sealed.error());
    }
    if (snapshot_value.definition_fingerprint != m_definition.fingerprint()) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot was produced by a different system definition", false});
    }
    if (snapshot_value.runtime_instance != m_runtime_instance) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot was produced by a different runtime instance", false});
    }
    if (snapshot_value.node_states.size() != m_nodes.size()) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot topology does not match the registered runtime", false});
    }

    if (snapshot_value.next_enqueue_sequence == 0 ||
        snapshot_value.next_event_number == 0 ||
        snapshot_value.next_journal_sequence == 0) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot counters must be positive", false});
    }
    if (snapshot_value.next_event_number !=
        snapshot_value.next_enqueue_sequence) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "baseline event and enqueue counter frontiers must match", false});
    }

    if (snapshot_value.next_journal_sequence !=
        snapshot_value.journal_records.size() + 1) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot journal frontier does not match its records", false});
    }

    std::unordered_set<NodeId> seen_nodes;
    std::unordered_map<NodeId, PreparedNodeRestore> prepared_nodes;
    for (const auto& state : snapshot_value.node_states) {
        const auto node_it = m_nodes.find(state.node);
        if (node_it == m_nodes.end()) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::not_found,
                 "snapshot references an unknown node: " + state.node.value(),
                 false});
        }
        if (!seen_nodes.insert(state.node).second) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::validation_failed,
                 "snapshot contains duplicate node state: " +
                     state.node.value(),
                 false});
        }
        if (state.state.schema.empty()) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::validation_failed,
                 "snapshot node state has an empty schema", false});
        }
        if (state.state.bytes.size() > m_transition_budget.max_state_bytes) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::budget_exceeded,
                 "snapshot node state exceeds its byte budget", false});
        }
        const auto state_schema_it = m_node_state_schemas.find(state.node);
        if (state_schema_it == m_node_state_schemas.end() ||
            state.state.schema != state_schema_it->second.first ||
            state.state.version != state_schema_it->second.second) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::schema_mismatch,
                 "snapshot node state schema does not match the definition",
                 false});
        }
        if (state.revision >= std::numeric_limits<Revision>::max()) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::sequence_exhausted,
                 "snapshot node state revision is exhausted", false});
        }
        auto perspective = canonicalize_perspective(state.perspective);
        const auto perspective_validation = validate_perspective(
            state.node, perspective, snapshot_value.logical_time);
        if (!perspective_validation) {
            return Result<PreparedRuntimeSnapshot>::failure(
                perspective_validation.error());
        }

        PreparedNodeRestore prepared;
        prepared.state = state.state;
        prepared.revision = state.revision;
        prepared.perspective = std::move(perspective);
        prepared_nodes.emplace(state.node, std::move(prepared));
    }

    std::vector<JournalRecord> prepared_journal =
        snapshot_value.journal_records;
    for (auto& record : prepared_journal) {
        if (record.perspective) {
            record.perspective =
                canonicalize_perspective(std::move(*record.perspective));
        }
    }

    Sequence max_event_sequence = 0;
    Sequence max_enqueue_sequence = 0;
    const auto journal_validation = validate_journal_for_restore(
        snapshot_value, prepared_journal, prepared_nodes, max_event_sequence,
        max_enqueue_sequence);
    if (!journal_validation) {
        return Result<PreparedRuntimeSnapshot>::failure(
            journal_validation.error());
    }
    std::unordered_set<Sequence> prepared_known_event_sequences;
    prepared_known_event_sequences.reserve(prepared_journal.size());
    for (const auto& record : prepared_journal) {
        if (record.event_sequence != 0) {
            prepared_known_event_sequences.insert(record.event_sequence);
        }
    }

    std::unordered_map<NodeId, std::size_t> pending_counts;
    std::unordered_set<EventId> event_ids;
    std::unordered_set<Sequence> event_sequences;
    std::unordered_set<Sequence> enqueue_sequences;
    for (const auto& signal : snapshot_value.pending_signals) {
        const auto signal_validation =
            validate_envelope_for_restore(signal, snapshot_value.logical_time);
        if (!signal_validation) {
            return Result<PreparedRuntimeSnapshot>::failure(
                signal_validation.error());
        }
        const auto it = m_nodes.find(signal.destination);
        if (++pending_counts[signal.destination] > it->second.mailbox_capacity) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::mailbox_full,
                 "snapshot exceeds a mailbox capacity", false});
        }
        if (!event_ids.insert(signal.event_id).second) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::validation_failed,
                 "snapshot contains duplicate event ids", false});
        }
        if (!event_sequences.insert(signal.event_sequence).second) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::validation_failed,
                 "snapshot contains duplicate event sequences", false});
        }
        if (!enqueue_sequences.insert(signal.enqueue_sequence).second) {
            return Result<PreparedRuntimeSnapshot>::failure(
                {FailureCode::validation_failed,
                 "snapshot contains duplicate enqueue sequences", false});
        }
        max_enqueue_sequence =
            std::max(max_enqueue_sequence, signal.enqueue_sequence);
        max_event_sequence =
            std::max(max_event_sequence, signal.event_sequence);
    }
    if (max_event_sequence == std::numeric_limits<Sequence>::max() ||
        max_enqueue_sequence == std::numeric_limits<Sequence>::max() ||
        snapshot_value.next_event_number != max_event_sequence + 1 ||
        snapshot_value.next_enqueue_sequence != max_enqueue_sequence + 1) {
        return Result<PreparedRuntimeSnapshot>::failure(
            {FailureCode::validation_failed,
             "snapshot signal counter frontiers do not follow observed identities",
             false});
    }

    for (const auto& signal : snapshot_value.pending_signals) {
        prepared_nodes.at(signal.destination).mailbox.push_back(signal);
    }
    for (auto& pair : prepared_nodes) {
        std::stable_sort(pair.second.mailbox.begin(),
                         pair.second.mailbox.end(), signal_before);
    }

    PreparedRuntimeSnapshot prepared;
    prepared.runtime_instance = snapshot_value.runtime_instance;
    prepared.logical_time = snapshot_value.logical_time;
    prepared.next_enqueue_sequence = snapshot_value.next_enqueue_sequence;
    prepared.next_event_number = snapshot_value.next_event_number;
    prepared.next_journal_sequence = snapshot_value.next_journal_sequence;
    prepared.nodes = std::move(prepared_nodes);
    prepared.journal_records = std::move(prepared_journal);
    prepared.known_event_sequences =
        std::move(prepared_known_event_sequences);
    return Result<PreparedRuntimeSnapshot>::success(std::move(prepared));
} catch (const std::bad_alloc&) {
    return Result<PreparedRuntimeSnapshot>::failure(
        {FailureCode::internal_error,
         "snapshot preparation allocation failed", false});
}

Result<void> DeterministicRuntime::apply_prepared_snapshot(
    PreparedRuntimeSnapshot prepared) try {
    const auto idle = require_idle("restore");
    if (!idle) {
        return idle;
    }
    const auto sealed = require_sealed("restore");
    if (!sealed) {
        return sealed;
    }
    auto* manual_clock = dynamic_cast<ManualClock*>(m_clock.get());
    if (manual_clock == nullptr) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "cannot restore logical time on a non-manual clock", false});
    }
    if (!m_pristine_resume_target) {
        return Result<void>::failure(
            {FailureCode::validation_failed,
             "stateful snapshot restore requires a pristine resume target",
             false});
    }

    RuntimePhaseGuard phase_guard{m_phase, RuntimePhase::restoring};
    for (auto& pair : prepared.nodes) {
        auto& slot = m_nodes.at(pair.first);
        slot.state = std::move(pair.second.state);
        slot.revision = pair.second.revision;
        slot.mailbox = std::move(pair.second.mailbox);
        slot.perspective = std::move(pair.second.perspective);
    }
    m_next_enqueue_sequence = prepared.next_enqueue_sequence;
    m_next_event_number = prepared.next_event_number;
    m_next_journal_sequence = prepared.next_journal_sequence;
    m_journal.replace(std::move(prepared.journal_records));
    m_known_event_sequences = std::move(prepared.known_event_sequences);
    m_paused = true;
    m_pristine_resume_target = false;
    manual_clock->restore_to(prepared.logical_time);
    return Result<void>::success();
} catch (const std::bad_alloc&) {
    poison();
    return Result<void>::failure(
        {FailureCode::internal_error,
         "runtime poisoned by allocation failure", false});
}

RuntimeInspectionSnapshot DeterministicRuntime::make_runtime_frame(
    const PreparedRuntimeSnapshot& prepared) const {
    RuntimeInspectionSnapshot frame;
    frame.runtime_instance = prepared.runtime_instance;
    frame.logical_time = prepared.logical_time;
    frame.paused = true;
    frame.next_enqueue_sequence = prepared.next_enqueue_sequence;
    frame.next_event_number = prepared.next_event_number;
    frame.next_journal_sequence = prepared.next_journal_sequence;
    frame.journal_records = prepared.journal_records;
    for (const auto& pair : prepared.nodes) {
        frame.node_states.push_back(
            {pair.first, pair.second.state, pair.second.revision,
             pair.second.perspective});
        frame.pending_signals.insert(frame.pending_signals.end(),
                                     pair.second.mailbox.begin(),
                                     pair.second.mailbox.end());
    }
    std::sort(frame.node_states.begin(), frame.node_states.end(),
              [](const NodeStateSnapshot& lhs, const NodeStateSnapshot& rhs) {
                  return lhs.node < rhs.node;
              });
    std::stable_sort(frame.pending_signals.begin(), frame.pending_signals.end(),
                     signal_before);
    const auto canonical = canonical_runtime_state_bytes(frame);
    if (!canonical) {
        throw std::logic_error(
            "owner-controlled runtime preparation produced invalid semantic state");
    }
    frame.preparation_token = std::make_shared<PreparedRuntimeStateToken>(
        canonical.value());
    return frame;
}

Result<ReplayResult> DeterministicRuntime::replay(
    const RuntimeSnapshot& snapshot_value,
    ReplayMode mode) try {
    bool apply = false;
    switch (mode) {
        case ReplayMode::playback:
            break;
        case ReplayMode::deterministic_reexecution:
            apply = true;
            break;
        case ReplayMode::reuse_recorded_external_result:
        case ReplayMode::execute_external_effect:
            return Result<ReplayResult>::failure(
                {FailureCode::validation_failed,
                 "requested replay mode is not implemented by the A3 baseline",
                 false});
        default:
            return Result<ReplayResult>::failure(
                {FailureCode::invalid_argument, "unknown replay mode", false});
    }

    auto prepared = prepare_snapshot(snapshot_value);
    if (!prepared) {
        return Result<ReplayResult>::failure(prepared.error());
    }
    ReplayResult result;
    result.mode = mode;
    result.frame = make_runtime_frame(prepared.value());

    if (apply) {
        const auto restored =
            apply_prepared_snapshot(prepared.take_value());
        if (!restored) {
            return Result<ReplayResult>::failure(restored.error());
        }
    }
    return Result<ReplayResult>::success(std::move(result));
} catch (const std::bad_alloc&) {
    return Result<ReplayResult>::failure(
        {FailureCode::internal_error, "replay allocation failed", false});
}

Result<RuntimeInspectionSnapshot> DeterministicRuntime::inspect() const {
    const auto idle = require_idle("inspect");
    if (!idle) {
        return Result<RuntimeInspectionSnapshot>::failure(idle.error());
    }

    RuntimeInspectionSnapshot inspection;
    inspection.runtime_instance = m_runtime_instance;
    inspection.logical_time = m_clock->now();
    inspection.paused = m_paused;
    inspection.next_enqueue_sequence = m_next_enqueue_sequence;
    inspection.next_event_number = m_next_event_number;
    inspection.next_journal_sequence = m_next_journal_sequence;
    inspection.journal_records = m_journal.records();
    for (const auto& pair : m_nodes) {
        inspection.node_states.push_back(
            {pair.first, pair.second.state, pair.second.revision,
             pair.second.perspective});
        inspection.pending_signals.insert(inspection.pending_signals.end(),
                                           pair.second.mailbox.begin(),
                                           pair.second.mailbox.end());
    }
    std::sort(inspection.node_states.begin(), inspection.node_states.end(),
              [](const NodeStateSnapshot& lhs, const NodeStateSnapshot& rhs) {
                  return lhs.node < rhs.node;
              });
    std::stable_sort(inspection.pending_signals.begin(),
                     inspection.pending_signals.end(), signal_before);
    return Result<RuntimeInspectionSnapshot>::success(std::move(inspection));
}

namespace {

class ObservationBudget {
public:
    explicit ObservationBudget(std::size_t bytes) : m_remaining(bytes) {}
    bool add(std::size_t bytes) noexcept {
        if (bytes > m_remaining) return false;
        m_remaining -= bytes;
        return true;
    }
    bool payload(const TypedPayload& value) noexcept {
        return add(value.schema.value().size()) && add(value.bytes.size());
    }
    bool perspective(const PermittedPerspective& value) noexcept {
        if (!add(value.id.value().size()) || !add(value.owner.value().size())) return false;
        for (const auto& node : value.accessible_nodes) {
            if (!add(sizeof(NodeId)) || !add(node.value().size())) return false;
        }
        for (const auto& fact : value.facts) {
            if (!add(sizeof(TypedPayload)) || !payload(fact)) return false;
        }
        return true;
    }
    bool signal(const SignalEnvelope& value) noexcept {
        return add(sizeof(SignalEnvelope)) && add(value.event_id.value().size()) &&
            add(value.trace_id.value().size()) &&
            (!value.cause || add(value.cause->value().size())) &&
            add(value.origin.value().size()) && add(value.source_port.value().size()) &&
            add(value.destination.value().size()) && add(value.destination_port.value().size()) &&
            payload(value.payload);
    }
    bool record(const JournalRecord& value) noexcept {
        return add(sizeof(JournalRecord)) && add(value.event_id.value().size()) &&
            add(value.trace_id.value().size()) &&
            (!value.cause || add(value.cause->value().size())) &&
            add(value.origin.value().size()) && add(value.source_port.value().size()) &&
            add(value.destination.value().size()) && add(value.destination_port.value().size()) &&
            add(value.node.value().size()) && add(value.detail.size()) &&
            add(value.runtime_instance.value().size()) &&
            (!value.perspective || perspective(*value.perspective));
    }
private:
    std::size_t m_remaining;
};

Failure observation_too_large() {
    return {FailureCode::budget_exceeded, "observation exceeds materialization byte bound", false};
}

}  // namespace

Result<NodeInspection> DeterministicRuntime::inspect_node(
    const NodeId& node, std::size_t max_bytes) const {
    const auto idle = require_idle("inspect_node");
    if (!idle) return Result<NodeInspection>::failure(idle.error());
    const auto found = m_nodes.find(node);
    if (found == m_nodes.end()) {
        return Result<NodeInspection>::failure(
            {FailureCode::not_found, "inspection references an unknown node", false});
    }
    ObservationBudget budget{max_bytes};
    const auto& slot = found->second;
    if (!budget.add(sizeof(NodeInspection)) || !budget.add(m_runtime_instance.value().size()) ||
        !budget.add(node.value().size()) || !budget.payload(slot.state) ||
        !budget.perspective(slot.perspective)) {
        return Result<NodeInspection>::failure(observation_too_large());
    }
    for (const auto& signal : slot.mailbox) {
        if (!budget.signal(signal)) return Result<NodeInspection>::failure(observation_too_large());
    }
    NodeInspection result;
    result.runtime_instance = m_runtime_instance;
    result.logical_time = m_clock->now();
    result.through_journal_sequence = m_next_journal_sequence - 1U;
    result.paused = m_paused;
    result.state = {node, slot.state, slot.revision, slot.perspective};
    result.pending_signals = slot.mailbox;
    return Result<NodeInspection>::success(std::move(result));
}

Result<JournalPage> DeterministicRuntime::read_journal(
    Sequence from_sequence, std::size_t limit, std::size_t max_bytes) const {
    const auto idle = require_idle("read_journal");
    if (!idle) return Result<JournalPage>::failure(idle.error());
    if (limit == 0 || limit > 4096U || from_sequence == 0 ||
        from_sequence > m_next_journal_sequence) {
        return Result<JournalPage>::failure(
            {FailureCode::invalid_argument, "invalid journal page cursor or limit", false});
    }
    const auto& records = m_journal.records();
    const auto first = static_cast<std::size_t>(from_sequence - 1U);
    const auto count = std::min(limit, records.size() - first);
    ObservationBudget budget{max_bytes};
    if (!budget.add(sizeof(JournalPage)) || !budget.add(m_runtime_instance.value().size())) {
        return Result<JournalPage>::failure(observation_too_large());
    }
    for (std::size_t index = first; index < first + count; ++index) {
        if (!budget.record(records[index])) {
            return Result<JournalPage>::failure(observation_too_large());
        }
    }
    JournalPage page;
    page.runtime_instance = m_runtime_instance;
    page.logical_time = m_clock->now();
    page.through_journal_sequence = m_next_journal_sequence - 1U;
    page.next_sequence = from_sequence + count;
    page.records.assign(records.begin() + static_cast<std::ptrdiff_t>(first),
                        records.begin() + static_cast<std::ptrdiff_t>(first + count));
    return Result<JournalPage>::success(std::move(page));
}

Result<HistoricalPerspectiveView>
DeterministicRuntime::historical_perspective(
    const NodeId& node,
    Sequence through_journal_sequence) const try {
    const auto idle = require_idle("historical_perspective");
    if (!idle) {
        return Result<HistoricalPerspectiveView>::failure(idle.error());
    }
    const auto sealed = require_sealed("historical_perspective");
    if (!sealed) {
        return Result<HistoricalPerspectiveView>::failure(sealed.error());
    }
    if (node.empty() || m_nodes.find(node) == m_nodes.end()) {
        return Result<HistoricalPerspectiveView>::failure(
            {FailureCode::not_found,
             "historical perspective references an unknown node", false});
    }

    const auto& records = m_journal.records();
    if (through_journal_sequence == 0 ||
        through_journal_sequence > static_cast<Sequence>(records.size())) {
        return Result<HistoricalPerspectiveView>::failure(
            {FailureCode::validation_failed,
             "historical perspective frontier is outside the journal", false});
    }

    const auto frontier_time =
        records[static_cast<std::size_t>(through_journal_sequence - 1)].time;
    HistoricalPerspectiveProjector projector{
        m_runtime_instance, node, through_journal_sequence, frontier_time};
    for (const auto& record : records) {
        if (record.journal_sequence > through_journal_sequence) {
            break;
        }
        projector.observe(record);
    }

    auto projected = std::move(projector).finalize();
    if (!projected) {
        return Result<HistoricalPerspectiveView>::failure(projected.error());
    }
    auto frame = projected.take_value();
    if (!frame) {
        return Result<HistoricalPerspectiveView>::failure(
            {FailureCode::not_found,
             "node perspective did not exist at the requested frontier",
             false});
    }
    return Result<HistoricalPerspectiveView>::success(std::move(*frame));
} catch (const std::bad_alloc&) {
    return Result<HistoricalPerspectiveView>::failure(
        {FailureCode::internal_error,
         "historical perspective allocation failed", false});
}

Result<SystemReconstruction> DeterministicRuntime::reconstruct_system(
    std::vector<NodeId> requested_nodes,
    Sequence through_journal_sequence) const try {
    const auto idle = require_idle("reconstruct_system");
    if (!idle) {
        return Result<SystemReconstruction>::failure(idle.error());
    }
    const auto sealed = require_sealed("reconstruct_system");
    if (!sealed) {
        return Result<SystemReconstruction>::failure(sealed.error());
    }
    if (requested_nodes.empty()) {
        return Result<SystemReconstruction>::failure(
            {FailureCode::validation_failed,
             "system reconstruction scope must not be empty", false});
    }
    std::sort(requested_nodes.begin(), requested_nodes.end());
    if (std::adjacent_find(requested_nodes.begin(), requested_nodes.end()) !=
            requested_nodes.end()) {
        return Result<SystemReconstruction>::failure(
            {FailureCode::validation_failed,
             "system reconstruction scope contains duplicate nodes", false});
    }
    for (const auto& node : requested_nodes) {
        if (node.empty()) {
            return Result<SystemReconstruction>::failure(
                {FailureCode::validation_failed,
                 "system reconstruction scope contains an empty node id",
                 false});
        }
        if (!has_declared_node(node)) {
            return Result<SystemReconstruction>::failure(
                {FailureCode::not_found,
                 "system reconstruction references an unknown node: " +
                     node.value(),
                 false});
        }
    }

    const auto& records = m_journal.records();
    if (through_journal_sequence == 0 ||
        through_journal_sequence > static_cast<Sequence>(records.size())) {
        return Result<SystemReconstruction>::failure(
            {FailureCode::validation_failed,
             "system reconstruction frontier is outside the journal", false});
    }

    SystemReconstruction reconstruction;
    reconstruction.frontier.runtime_instance = m_runtime_instance;
    reconstruction.frontier.through_journal_sequence =
        through_journal_sequence;
    reconstruction.frontier.frontier_time =
        records[static_cast<std::size_t>(through_journal_sequence - 1)].time;
    reconstruction.requested_nodes = std::move(requested_nodes);

    std::unordered_map<NodeId, HistoricalPerspectiveProjector> projectors;
    projectors.reserve(reconstruction.requested_nodes.size());
    for (const auto& node : reconstruction.requested_nodes) {
        projectors.emplace(
            node,
            HistoricalPerspectiveProjector{
                m_runtime_instance, node, through_journal_sequence,
                reconstruction.frontier.frontier_time});
    }

    for (const auto& record : records) {
        if (record.journal_sequence > through_journal_sequence) {
            break;
        }
        const auto projector_it = projectors.find(record.node);
        if (projector_it == projectors.end()) {
            continue;
        }
        projector_it->second.observe(record);
    }

    reconstruction.represented_nodes.reserve(
        reconstruction.requested_nodes.size());
    reconstruction.unreachable_nodes.reserve(
        reconstruction.requested_nodes.size());
    for (const auto& node : reconstruction.requested_nodes) {
        auto projected = std::move(projectors.at(node)).finalize();
        if (!projected) {
            return Result<SystemReconstruction>::failure(projected.error());
        }
        auto frame = projected.take_value();
        if (!frame) {
            reconstruction.unreachable_nodes.push_back(
                {node, ReconstructionUnreachableReason::
                           no_admissible_frame_at_frontier});
            continue;
        }
        reconstruction.represented_nodes.push_back(std::move(*frame));
    }
    reconstruction.coverage = reconstruction.unreachable_nodes.empty()
        ? ReconstructionCoverage::complete
        : ReconstructionCoverage::incomplete;
    return Result<SystemReconstruction>::success(std::move(reconstruction));
} catch (const std::bad_alloc&) {
    return Result<SystemReconstruction>::failure(
        {FailureCode::internal_error,
         "system reconstruction allocation failed", false});
}

void DeterministicRuntime::append_journal(
    JournalKind kind,
    const SignalEnvelope& signal,
    const NodeId& node,
    Revision revision,
    std::string detail) {
    JournalRecord record;
    record.runtime_instance = m_runtime_instance;
    record.journal_sequence = m_next_journal_sequence++;
    record.kind = kind;
    record.time = m_clock->now();
    record.accepted_at = signal.accepted_at;
    record.deliver_at = signal.deliver_at;
    record.event_sequence = signal.event_sequence;
    record.enqueue_sequence = signal.enqueue_sequence;
    record.event_id = signal.event_id;
    record.trace_id = signal.trace_id;
    record.cause = signal.cause;
    record.origin = signal.origin;
    record.source_port = signal.source_port;
    record.destination = signal.destination;
    record.destination_port = signal.destination_port;
    record.node = node;
    record.state_revision = revision;
    record.detail = std::move(detail);
    m_journal.append(std::move(record));
    if (m_sealed) {
        m_pristine_resume_target = false;
    }
    if (signal.event_sequence != 0) {
        m_known_event_sequences.insert(signal.event_sequence);
    }
}

void DeterministicRuntime::append_control_journal(
    JournalKind kind,
    const NodeId& node,
    Revision revision,
    PermittedPerspective perspective) {
    JournalRecord record;
    record.runtime_instance = m_runtime_instance;
    record.journal_sequence = m_next_journal_sequence++;
    record.kind = kind;
    record.time = m_clock->now();
    record.trace_id = TraceId{"control"};
    record.node = node;
    record.state_revision = revision;
    record.perspective = canonicalize_perspective(std::move(perspective));
    m_journal.append(std::move(record));
    if (m_sealed) {
        m_pristine_resume_target = false;
    }
}

}  // namespace adelia
