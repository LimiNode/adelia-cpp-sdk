#pragma once

#include "../core/graph.hpp"
#include "../core/budget.hpp"
#include "../core/result.hpp"
#include "../core/time.hpp"
#include "journal.hpp"
#include "node.hpp"
#include "reconstruction.hpp"
#include "snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace adelia {

struct PreparedRuntimeStateToken;

/// \brief Whether one step delivered a signal and committed or rejected a transition.
struct StepResult {
    bool progressed{false};
    bool committed{false};
    EventId delivered_event;
    NodeId node;
    std::optional<Failure> rejection;
};

/// \brief Why a bounded drain stopped; none of these dispositions proves a workflow goal.
enum class RunStopReason {
    Idle, ///< No pending signals remain.
    FuturePending, ///< Signals remain, but none is eligible at the observed clock.
    Paused, ///< Automatic execution is disabled.
    StepLimit, ///< Eligible work remains after the requested number of steps.
    OperationalFailure, ///< Drain failed; inspect uncertainty before continuing.
};

/// \brief Fixed-size diagnostic observation that never allocates during report transport.
/// \details At most 192 message bytes are retained; truncation is explicit. The bytes
/// are diagnostic text, not semantic identity or a promise of a complete UTF-8 sequence.
struct FailureObservation {
    FailureCode code{FailureCode::internal_error}; ///< Original operational category.
    bool retryable{false}; ///< Original retry hint; not permission to retry an uncertain step.
    std::array<char, 192> message_bytes{}; ///< Bounded diagnostic storage, without a required terminator.
    std::size_t message_size{0}; ///< Number of retained bytes used by message().
    bool message_truncated{false}; ///< Original text exceeded diagnostic storage.

    FailureObservation() = default;
    /// \brief Copy bounded diagnostic bytes without allocating.
    FailureObservation(FailureCode value, std::string_view text, bool can_retry) noexcept
        : code(value), retryable(can_retry),
          message_size(text.size() < message_bytes.size() ? text.size() : message_bytes.size()),
          message_truncated(text.size() > message_bytes.size()) {
        for (std::size_t index = 0; index < message_size; ++index) message_bytes[index] = text[index];
    }
    /// \brief Observe a failure without owning its unbounded diagnostic string.
    FailureObservation(const Failure& failure) noexcept
        : FailureObservation(failure.code, failure.message, failure.retryable) {}
    /// \brief Borrow the retained message bytes until this observation changes or dies.
    std::string_view message() const noexcept {
        return {message_bytes.data(),
                message_size < message_bytes.size() ? message_size : message_bytes.size()};
    }
};

/// \brief Bounded aggregate of fully observed steps, including rejected transitions.
/// \details processed equals committed plus rejected. An operational failure may occur
/// after these steps and may have changed the current step without returning its
/// outcome. This report is not a whole-run rollback or causal completion receipt.
struct RunReport {
    std::size_t processed{0}; ///< Fully observed progressed steps in this drain.
    std::size_t committed{0}; ///< Observed steps that committed their proposed transition.
    std::size_t rejected{0}; ///< Observed progressed steps that rejected their transition.
    RunStopReason stop_reason{RunStopReason::Idle}; ///< Scheduling/operational stop disposition.
    std::optional<FailureObservation> last_rejection; ///< Most recent observed rejection, if any.
    std::optional<FailureObservation> operational_failure; ///< Drain failure, separate from transition rejection.
    bool current_step_uncertain{false}; ///< A failed step may have partially progressed.
};

/// \brief Owned evidence for one registered node, without copying system history.
struct NodeInspection {
    RuntimeInstanceId runtime_instance; ///< Namespace of this owned observation.
    LogicalTime logical_time{0}; ///< Clock at the serialized observation boundary.
    Sequence through_journal_sequence{0}; ///< Inclusive observed semantic frontier.
    bool paused{false}; ///< Automatic drain state at observation.
    NodeStateSnapshot state; ///< Only the requested node's state and permitted perspective.
    std::vector<SignalEnvelope> pending_signals; ///< Only this node's pending mailbox.
};

/// \brief Inclusive journal page from one serialized observation; no retention exists yet.
struct JournalPage {
    RuntimeInstanceId runtime_instance; ///< Namespace of all returned records.
    LogicalTime logical_time{0}; ///< Clock at this page's observation boundary.
    Sequence through_journal_sequence{0}; ///< Captured upper frontier, including beyond this page.
    Sequence next_sequence{1}; ///< Inclusive cursor for the next read.
    std::vector<JournalRecord> records; ///< Owned contiguous records from the inclusive requested cursor.
};

/// \brief Operator-only copy of runtime data. It can be produced only between
/// transitions and never grants a node access to live runtime storage.
struct RuntimeInspectionSnapshot {
    RuntimeInstanceId runtime_instance;
    LogicalTime logical_time{0};
    bool paused{false};
    Sequence next_enqueue_sequence{1};
    Sequence next_event_number{1};
    Sequence next_journal_sequence{1};
    std::vector<NodeStateSnapshot> node_states;
    std::vector<SignalEnvelope> pending_signals;
    std::vector<JournalRecord> journal_records;

    // Set only by the runtime's owner-controlled preparation path. The token
    // captures canonical bytes, so mutating the public projection cannot turn
    // an arbitrary caller-constructed frame into prepared semantic state.
    std::shared_ptr<const PreparedRuntimeStateToken> preparation_token;

    /// \brief Borrow a matching node projection from this copied inspection frame.
    const NodeStateSnapshot* find_node(const NodeId& node) const noexcept;
};

/// \brief Requested replay mode and the resulting operator inspection frame.
struct ReplayResult {
    ReplayMode mode{ReplayMode::playback};
    RuntimeInspectionSnapshot frame;
};

/// \brief Single-process owner of node state, ordered delivery and semantic journal.
/// \details Node callbacks receive copied local inputs; inspection is operator-only.
/// This local runtime does not dispatch external effects or provide durable
/// persistence. See `docs/adr/0002-deterministic-reference-runtime.md` and
/// `docs/INVARIANTS.md`.
/// The host serializes operations, movement and destruction on a runtime.
/// Moving an idle runtime transfers its clock binding and continuing history;
/// the moved-from object may only be destroyed or assigned a new runtime.
class DeterministicRuntime {
public:
    /// \brief Construct a deterministic runtime with a configured resource budget.
    ///
    /// \details The bounded runtime currently admits exactly one delivered message per
    /// transition.  An unsupported `max_messages` value is rejected before a
    /// node behavior is invoked. `max_state_bytes` bounds each node's initial,
    /// next and restored state payload, including playback preparation. Other
    /// budget fields bound the corresponding transition output and deadline checks.
    /// A ManualClock is exclusively bound until runtime destruction or replacement
    /// by move assignment; another live runtime using it is rejected. Construction
    /// failure releases any acquired binding. Other IClock implementations retain
    /// host-owned time semantics and cannot restore recoverable snapshots.
    /// \throws std::invalid_argument For an invalid configuration or an already
    /// bound ManualClock. Preparation may also throw allocation exceptions.
    DeterministicRuntime(
        ValidatedSystemDefinition definition,
        RuntimeInstanceId runtime_instance,
        std::shared_ptr<IClock> clock,
        ExecutionBudget transition_budget = ExecutionBudget{});

    /// \brief A continuing runtime and its clock binding cannot be copied.
    DeterministicRuntime(const DeterministicRuntime&) = delete;
    /// \brief A continuing runtime and its clock binding cannot be copied.
    DeterministicRuntime& operator=(const DeterministicRuntime&) = delete;
    /// \brief Transfer an idle runtime; the source may only be destroyed or reassigned.
    DeterministicRuntime(DeterministicRuntime&&) = default;
    /// \brief Replace an idle runtime, releasing its old clock and taking the source's binding.
    DeterministicRuntime& operator=(DeterministicRuntime&&) = default;

    const RuntimeInstanceId& runtime_instance() const noexcept {
        return m_runtime_instance;
    }

    /// \brief Borrow this runtime's immutable canonical graph identity without copying.
    /// \details Configuration helpers may compare structurally equivalent definitions.
    /// The reference is invalidated by move assignment or destruction; do not use a
    /// moved-from runtime. Host serialization applies. This observes no execution
    /// state, allocates nothing and grants no registration or action authority.
    const std::string& definition_fingerprint() const noexcept {
        return m_definition.fingerprint();
    }

    /// \brief Install an owned behavior and validated initial state before sealing.
    /// \details State payload bytes must not exceed the configured `max_state_bytes`.
    Result<void> register_node(
        NodeRegistration registration,
        TypedPayload initial_state,
        std::size_t mailbox_capacity = 64);
    /// \brief Require every declared node to be registered before enabling execution.
    Result<void> seal();
    bool sealed() const noexcept { return m_sealed; }

    /// \brief Validate external ingress and enqueue a signal with a new runtime event identity.
    Result<EventId> submit(SignalDraft draft);

    /// \brief Deliver the next eligible signal and validate callback output before commit.
    /// \details A rejected transition is reported separately from an operational step failure.
    Result<StepResult> step();
    /// \brief Drain currently eligible work and retain observed progress on every stop.
    /// \details Never advances time or preempts callbacks. Fixed-size diagnostics copy after each
    /// observed step; an escaped exception poisons the runtime and yields an empty-message
    /// internal_error without allocating. Entry validation failures also appear in the
    /// report. Host serialization is required, including clock access.
    RunReport run(std::size_t max_steps = 100000) noexcept;
    /// \brief Run currently eligible signals up to the step bound without advancing the clock.
    /// \details The host must explicitly advance a ManualClock for future delivery.
    /// Automatic execution remains disabled while the runtime is paused.
    /// This legacy count includes rejections; failure discards the aggregate even if
    /// earlier steps committed. Prefer run() when partial progress matters.
    Result<std::size_t> run_until_idle(std::size_t max_steps = 100000);

    /// \brief Disable automatic run-until-idle execution at an idle runtime boundary.
    Result<void> pause();
    /// \brief Re-enable automatic execution after an explicit host decision.
    Result<void> resume();

    /// \brief Advance a ManualClock by a nonnegative delta, rejecting overflow.
    Result<void> advance_time(LogicalTime delta);
    /// \brief Move a ManualClock forward to the requested logical time.
    Result<void> advance_time_to(LogicalTime value);

    /// \brief Validate and journal a copied permitted perspective for one registered node.
    Result<void> set_perspective(
        const NodeId& node,
        PermittedPerspective perspective);

    /// \brief Copy a validated idle checkpoint of node state, mailboxes and journal.
    Result<RuntimeSnapshot> snapshot() const;
    /// \brief Validate a checkpoint before adopting it into an eligible ManualClock runtime.
    /// \details Restoration leaves automatic execution paused and rejects identity rewind
    /// into an already continuing runtime history. The receiving runtime's configured
    /// state limit applies; an incompatible snapshot is rejected before mutation.
    Result<void> restore(const RuntimeSnapshot& snapshot);
    /// \brief Validate playback or prepare deterministic re-execution without implicit callbacks.
    /// \details Both supported modes apply the receiving runtime's configured state limit.
    /// External-result reuse and external-effect execution modes fail closed.
    Result<ReplayResult> replay(
        const RuntimeSnapshot& snapshot,
        ReplayMode mode);

    /// \brief Copy operator-only runtime evidence between transitions.
    Result<RuntimeInspectionSnapshot> inspect() const;
    /// \brief Copy one node and its mailbox directly, or return not_found.
    /// \details Idle-only, host-serialized. max_bytes bounds an estimate of materialized
    /// values (object sizes plus owned byte lengths), not allocator capacity or RSS.
    /// An insufficient bound rejects the whole observation before copying. Allocations
    /// may throw without mutating the runtime. No journal or other node is copied.
    Result<NodeInspection> inspect_node(
        const NodeId& node, std::size_t max_bytes = 1024U * 1024U) const;
    /// \brief Copy at most limit records starting at the inclusive from_sequence cursor.
    /// \details limit is 1..4096. A cursor at next_journal_sequence yields an empty page;
    /// zero or a cursor beyond it rejects. Pages are ordered and owned, not a multi-call
    /// snapshot: later appends can extend the next page's captured frontier. No retention
    /// occurs. max_bytes uses the inspect_node materialization estimate and rejects a
    /// whole oversized page. Idle-only; allocation can throw without runtime mutation.
    Result<JournalPage> read_journal(
        Sequence from_sequence, std::size_t limit,
        std::size_t max_bytes = 1024U * 1024U) const;
    /// \brief Reconstruct one node perspective at an inclusive local journal frontier.
    Result<HistoricalPerspectiveView> historical_perspective(
        const NodeId& node,
        Sequence through_journal_sequence) const;
    /// \brief Project a canonical requested node set with explicit unreachable coverage.
    Result<SystemReconstruction> reconstruct_system(
        std::vector<NodeId> requested_nodes,
        Sequence through_journal_sequence) const;

private:
    struct ManualClockBinding {
        explicit ManualClockBinding(std::shared_ptr<IClock> clock);
        ~ManualClockBinding();
        ManualClockBinding(const ManualClockBinding&) = delete;
        ManualClockBinding& operator=(const ManualClockBinding&) = delete;
        ManualClockBinding(ManualClockBinding&& other) noexcept;
        ManualClockBinding& operator=(ManualClockBinding&& other) noexcept;

    private:
        std::shared_ptr<ManualClock> m_clock;
    };

    struct NodeSlot {
        NodeBehaviorPtr behavior;
        TypedPayload state;
        Revision revision{0};
        std::size_t mailbox_capacity{64};
        std::vector<SignalEnvelope> mailbox;
        PermittedPerspective perspective;
        std::vector<OutputPortBinding> outputs;
    };

    struct SelectedSignal {
        NodeId node;
        std::size_t index{0};
    };

    struct PreparedNodeRestore {
        TypedPayload state;
        Revision revision{0};
        std::vector<SignalEnvelope> mailbox;
        PermittedPerspective perspective;
    };

    // Validated canonical semantic state prepared entirely before restore
    // mutates the live runtime. Raw snapshot ordering is intentionally absent
    // from this representation.
    struct PreparedRuntimeSnapshot {
        RuntimeInstanceId runtime_instance;
        LogicalTime logical_time{0};
        Sequence next_enqueue_sequence{1};
        Sequence next_event_number{1};
        Sequence next_journal_sequence{1};
        std::unordered_map<NodeId, PreparedNodeRestore> nodes;
        std::vector<JournalRecord> journal_records;
        std::unordered_set<Sequence> known_event_sequences;
    };

    enum class RuntimePhase { idle, transitioning, restoring };

    class RuntimePhaseGuard {
    public:
        RuntimePhaseGuard(RuntimePhase& phase, RuntimePhase entered) noexcept;
        ~RuntimePhaseGuard() noexcept;

    private:
        RuntimePhase& m_phase;
    };

    Result<SignalEnvelope> make_envelope(SignalDraft draft);
    Result<void> enqueue(SignalEnvelope envelope);
    std::optional<SelectedSignal> select_next() const;
    Result<void> validate_ingress(
        const SignalDraft& draft,
        bool check_capacity = true) const;
    Result<void> validate_transition_input(
        const NodeTransitionInput& input) const;
    Result<void> validate_outgoing(
        const NodeId& executing_node,
        const SignalDraft& draft) const;
    Result<void> validate_envelope_for_restore(
        const SignalEnvelope& signal,
        LogicalTime snapshot_time) const;
    Result<void> validate_journal_for_restore(
        const RuntimeSnapshot& snapshot_value,
        const std::vector<JournalRecord>& journal_records,
        const std::unordered_map<NodeId, PreparedNodeRestore>& prepared_nodes,
        Sequence& max_event_sequence,
        Sequence& max_enqueue_sequence) const;
    Result<PreparedRuntimeSnapshot> prepare_snapshot(
        const RuntimeSnapshot& snapshot) const;
    Result<void> apply_prepared_snapshot(PreparedRuntimeSnapshot prepared);
    RuntimeInspectionSnapshot make_runtime_frame(
        const PreparedRuntimeSnapshot& prepared) const;
    Result<void> validate_perspective(
        const NodeId& owner,
        const PermittedPerspective& perspective,
        LogicalTime valid_at) const;
    Result<void> validate_output(
        const NodeId& executing_node,
        const NodeTransitionInput& input,
        const NodeTransitionOutput& output) const;
    Result<void> expand_emissions(const NodeId& node, NodeTransitionOutput& output) const;
    std::size_t signal_payload_limit() const noexcept;
    Result<void> require_journal_capacity(std::size_t count) const;
    Result<void> require_operational(std::string operation) const;
    void poison() noexcept;
    void append_journal(
        JournalKind kind,
        const SignalEnvelope& signal,
        const NodeId& node,
        Revision revision,
        std::string detail = {});
    void append_control_journal(
        JournalKind kind,
        const NodeId& node,
        Revision revision,
        PermittedPerspective perspective);
    const PortDescriptor* find_port(const PortId& port) const noexcept;
    bool has_declared_node(const NodeId& node) const noexcept;
    bool has_link(const PortId& source, const PortId& destination) const;
    Result<void> require_sealed(std::string operation) const;
    Result<void> require_idle(std::string operation) const;

    ValidatedSystemDefinition m_definition;
    RuntimeInstanceId m_runtime_instance;
    std::shared_ptr<IClock> m_clock;
    ManualClockBinding m_clock_binding;
    ExecutionBudget m_transition_budget;
    std::unordered_map<NodeId, NodeSlot> m_nodes;
    std::unordered_map<PortId, PortDescriptor> m_ports;
    std::unordered_map<SchemaId, std::uint32_t> m_schemas;
    std::unordered_map<NodeId, std::pair<SchemaId, std::uint32_t>>
        m_node_state_schemas;
    std::unordered_set<NodeId> m_defined_nodes;
    std::set<std::pair<PortId, PortId>> m_links;
    std::unordered_set<Sequence> m_known_event_sequences;
    InMemoryJournal m_journal;
    Sequence m_next_enqueue_sequence{1};
    Sequence m_next_event_number{1};
    Sequence m_next_journal_sequence{1};
    bool m_paused{false};
    bool m_sealed{false};
    // A stateful snapshot may be adopted only before this runtime has claimed
    // a continuing history. This prevents an in-place rewind from reissuing
    // durable identities in the same RuntimeInstanceId namespace.
    bool m_pristine_resume_target{false};
    bool m_poisoned{false};
    RuntimePhase m_phase{RuntimePhase::idle};
};

}  // namespace adelia
