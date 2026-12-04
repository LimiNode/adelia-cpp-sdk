#pragma once

#include "../core/digest.hpp"
#include "checkpoint_limits.hpp"
#include "ir.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace adelia::workflow {

struct CoordinatorWorkAttemptIdTag;
struct WakeupObligationIdTag;
struct WakeupDeliveryIdTag;

/// \brief Profile-local identity of one A8 work attempt, not an A5b effect attempt.
using CoordinatorWorkAttemptId = StrongId<CoordinatorWorkAttemptIdTag>;
/// \brief Identity of one separately recorded, single-use wakeup obligation.
using WakeupObligationId = StrongId<WakeupObligationIdTag>;
/// \brief Identity used to make duplicate local wakeup delivery inert.
using WakeupDeliveryId = StrongId<WakeupDeliveryIdTag>;

/// \brief Host-owned evidence that a successor plan passed adaptive admission.
struct CoordinatorPlanAdmission final {
    bool accepted{false};
    std::string decision_id;
    std::string policy_revision;
    std::string evidence_digest;
    /// \brief Exact CAS predecessor covered by the host assertion.
    std::optional<ExecutionPlanRef> expected_predecessor_plan_ref;
    std::optional<ExecutionFrontierRef> expected_predecessor_frontier_ref;
    std::optional<ExecutionPlanRef> successor_plan_ref; ///< Exact successor candidate covered by the host assertion.
    QualifiedDigest successor_plan_digest; ///< Content identity of the exact successor canonical bytes.
};

/// \brief Bounds for the first deterministic-local coordinator profile.
struct CoordinatorBounds final {
    std::size_t max_committed_records{4096};
    std::size_t max_wakeups{1024};
    std::size_t max_identity_history{4096}; ///< Aggregate cap across attempt, wakeup-obligation and delivery history.
    std::size_t max_work_items{4096};
    std::size_t max_dependency_edges{16384};
    /// \brief Maximum bytes retained by the bounded projection and tracked histories.
    /// This is an admission estimate, not a process RSS upper bound.
    std::size_t max_retained_projection_bytes{64U * 1024U * 1024U};
    /// \brief Cumulative admission budget for committed projection candidates.
    std::size_t max_cumulative_projection_bytes{256U * 1024U * 1024U};
};

/// \brief Bounded frontier dispositions implemented by the first local coordinator.
enum class LocalWorkDisposition {
    PendingEligible,
    PendingBlocked,
    InFlight,
    CommittedCompleted,
    Cancelled,
    Failed,
    Deferred,
    Unknown,
};

/// \brief Terminal result accepted for an exact current coordinator attempt.
enum class LocalWorkResolution {
    CommittedCompleted,
    Cancelled,
    Failed,
    Unknown,
};

/// \brief One profile-local attempt binding for an exact plan/frontier observation.
struct CoordinatorWorkAttemptRef final {
    CoordinatorWorkAttemptId id;
    LogicalWorkId work_id;
    ExecutionPlanRef plan_ref;
    ExecutionFrontierRef admitted_at;
};

bool operator==(const CoordinatorWorkAttemptRef& lhs,
                const CoordinatorWorkAttemptRef& rhs) noexcept;
bool operator!=(const CoordinatorWorkAttemptRef& lhs,
                const CoordinatorWorkAttemptRef& rhs) noexcept;

/// \brief Current local projection for one logical work item.
struct CoordinatorWorkState final {
    LogicalWorkId work_id;
    LocalWorkDisposition disposition{LocalWorkDisposition::PendingBlocked};
    std::optional<CoordinatorWorkAttemptRef> current_attempt;
    std::vector<LogicalWorkId> blocking_dependencies;
};

/// \brief Bounded owned readiness observation, not a scheduler or work admission.
/// \details The host serializes this observation with mutation. The work identities
/// follow the current plan's canonical order and share one CAS observation.
/// No transition records or attempt history are copied.
struct CoordinatorEligibleWork final {
    ExecutionPlanPreconditions observed; ///< Committed local head observed for this query.
    std::vector<LogicalWorkId> work_ids; ///< At most the requested number of ready identities.
    bool has_more{false}; ///< More ready identities existed at the observed head.
    /// \brief Invalid initial state, publication in progress or uncertainty prevents mutation.
    /// When true, work_ids is empty and has_more is false; this is not evidence of completion.
    bool is_mutation_blocked{false};
};

/// \brief A wakeup obligation remains distinct from the work disposition and delivery.
///
/// This record does not itself prove durable storage or a live timer/provider/
/// human binding. A durable profile must publish and recover it through D1.
struct CoordinatorWakeupObligation final {
    WakeupObligationId id;
    LogicalWorkId work_id;
    Revision generation{0};
};

/// \brief Type of one proposed/committed coordinator transition record.
enum class CoordinatorTransitionKind {
    BeginWork,
    ResolveWork,
    DeferWork,
    RegisterWakeup,
    DeliverWakeup,
    PublishSuccessorPlan,
};

/// \brief Immutable candidate record passed to the caller-owned publication boundary.
///
/// `successor_states` and `successor_wakeups` are complete projections, not
/// deltas. Replay applies committed records without invoking providers or
/// physical effects.
struct CoordinatorTransitionRecord final {
    Sequence sequence{0};
    CoordinatorTransitionKind kind{CoordinatorTransitionKind::BeginWork};
    ExecutionPlanRef predecessor_plan_ref;
    ExecutionFrontierRef predecessor_frontier_ref;
    ExecutionPlanRef successor_plan_ref;
    ExecutionFrontierRef successor_frontier_ref;
    std::string successor_plan_canonical_bytes;
    WorkflowDefinitionRef successor_definition_ref;
    std::optional<ExecutionPlanRef> successor_predecessor_plan_ref;
    ExecutionFrontierRef successor_plan_basis_frontier_ref;
    std::vector<LogicalWorkId> successor_entry_work;
    std::vector<LogicalWorkId> successor_terminal_work;
    std::vector<PlanCycleConstraint> successor_cycle_constraints;
    std::vector<CoordinatorWorkState> successor_states;
    std::vector<CoordinatorWakeupObligation> successor_wakeups;
    std::vector<LogicalWork> successor_work;
    std::vector<LogicalDependency> successor_dependencies;
    std::optional<CoordinatorWorkAttemptRef> attempt;
    std::optional<LocalWorkResolution> resolution;
    std::optional<LogicalWorkId> work_id;
    std::optional<CoordinatorWakeupObligation> wakeup_obligation;
    std::optional<WakeupObligationId> wakeup_obligation_id;
    std::optional<Revision> wakeup_generation;
    std::optional<CoordinatorPlanAdmission> plan_admission;
    std::optional<WakeupDeliveryId> wakeup_delivery_id;
    /// \brief Conservative admission charge calculated before publication, not process RSS.
    std::size_t retained_projection_bytes{0};
    /// \brief Historical cumulative charge including this record; fixed recovery never resets it.
    std::size_t cumulative_projection_bytes{0};
};

/// \brief Owned fixed-plan Begin/Resolve history and original admission accounting.
/// \details This is checkpoint material, not validation or permission to continue.
/// The fixed-plan codec and recovery factory reject unsupported records and
/// inconsistent identity/accounting. No runtime or provider state is included.
struct FixedPlanCoordinatorCheckpoint final {
    CoordinatorBounds bounds; ///< Original admission policy, retained across recovery.
    std::size_t initial_projection_bytes{0}; ///< Original conservative initial charge.
    std::vector<CoordinatorTransitionRecord> records; ///< Complete supported committed history at this cut.
};

/// \brief Result returned by a publication adapter for one whole candidate record.
enum class CoordinatorPublicationDisposition {
    Committed,
    Conflict,
    Failed,
    Unknown,
};

/// \brief Publication disposition and diagnostic from the host-owned adapter.
struct CoordinatorPublicationResult final {
    CoordinatorPublicationDisposition disposition{
        CoordinatorPublicationDisposition::Failed};
    std::string diagnostic;
};

/// \brief Caller-owned publication boundary for the local coordinator.
///
/// The coordinator invokes this synchronously and never retains the reference
/// passed to `publish`. Implementations must publish the whole record or report
/// a non-committed disposition. If `publish` throws, the coordinator treats the
/// external outcome as `Unknown`, because the callback may have committed before
/// the exception became visible. `Unknown` blocks later coordinator mutation
/// until a future recovery owner resolves the external head.
class CoordinatorPublicationBoundary {
public:
    virtual ~CoordinatorPublicationBoundary() = default;
    /// \brief Synchronously publish the entire candidate or report a non-committed disposition.
    virtual CoordinatorPublicationResult publish(
        const CoordinatorTransitionRecord& record) = 0;
};

/// \brief Observable result of one coordinator operation.
enum class CoordinatorOperationDisposition {
    Committed,
    Stale,
    Rejected,
    PublicationConflict,
    PublicationFailed,
    PublicationUnknown,
};

/// \brief Operation disposition with observed and optional successor frontiers.
struct CoordinatorOperationResult final {
    CoordinatorOperationDisposition disposition{
        CoordinatorOperationDisposition::Rejected};
    ExecutionPlanRef observed_plan_ref;
    ExecutionFrontierRef observed_frontier_ref;
    std::optional<ExecutionFrontierRef> successor_frontier_ref;
    std::string diagnostic;
};

/// \brief Read-only projection reconstructed from committed transition records.
struct CoordinatorReplayProjection final {
    ExecutionPlanRef plan_ref;
    ExecutionFrontierRef frontier_ref;
    WorkflowDefinitionRef definition_ref;
    std::string plan_canonical_bytes;
    std::vector<LogicalWork> work;
    std::vector<LogicalDependency> dependencies;
    std::vector<CoordinatorWorkState> states;
    std::vector<CoordinatorWakeupObligation> wakeups;
};

/// \brief Reconstructed projection or a diagnostic explaining rejection.
struct CoordinatorReplayResult final {
    std::optional<CoordinatorReplayProjection> value;
    std::string diagnostic;

    explicit operator bool() const noexcept { return value.has_value(); }
};

/// \brief Deterministic single-process A8 coordinator for the first bounded profile.
///
/// The class accepts already validated immutable plan revisions and performs
/// plan/frontier compare-and-swap before publication. It owns no provider,
/// effect, authority, join, recurrence or distributed scheduling behavior.
/// Calls are not internally synchronized; one host must serialize access.
/// The publication boundary must outlive this coordinator.
/// Borrowed observations refer to live storage, not snapshots. Copy required
/// CAS identities and discard element references before a mutation attempt,
/// even when that call does not commit.
///
/// \see docs/ADAPTIVE_EXECUTION.md
/// \see docs/plans/active/workflow-core-implementation.md
class LocalWorkflowCoordinator final {
public:
    /// \brief Own the initial plan and borrow a publication boundary that must outlive this object.
    LocalWorkflowCoordinator(ExecutionPlanRevision initial_plan,
                             CoordinatorPublicationBoundary& publication,
                             CoordinatorBounds bounds = {});

    LocalWorkflowCoordinator(const LocalWorkflowCoordinator&) = delete;
    LocalWorkflowCoordinator& operator=(const LocalWorkflowCoordinator&) = delete;
    LocalWorkflowCoordinator(LocalWorkflowCoordinator&&) = delete;
    LocalWorkflowCoordinator& operator=(LocalWorkflowCoordinator&&) = delete;

    /// \brief Borrow the current plan until a later mutation attempt or destruction.
    /// Preparing successor-plan storage can invalidate this reference even if
    /// publication fails or the call throws before commit.
    const ExecutionPlanRevision& current_plan() const noexcept;
    /// \brief Borrow the live frontier reference; copy it to retain a CAS observation.
    const ExecutionFrontierRef& current_frontier_ref() const noexcept;
    /// \brief Copy both committed CAS operands in one host-serialized observation.
    /// \details The owned value survives mutation. It does not refresh itself after
    /// Stale, authorize work, or include a candidate whose publication is uncertain.
    /// \throws std::bad_alloc Copying owned identities may allocate; no state changes.
    ExecutionPlanPreconditions observe_preconditions() const;
    /// \brief Borrow a current work state, or return nullptr for an absent identity.
    /// \details Discard the pointer before any mutation attempt, even one that fails,
    /// and before destruction. This does not expose an uncertain candidate projection.
    const CoordinatorWorkState* find_work_state(const LogicalWorkId& work_id) const noexcept;
    /// \brief Copy the committed local attempt, or return empty for absent work/no attempt.
    /// \details Use find_work_state to distinguish absent work from no attempt. The
    /// owned value survives mutation, but a later resolve still validates exact CAS
    /// and attempt identity. This lookup is not a receipt for an unsuccessful begin.
    /// \throws std::bad_alloc Copying identities may allocate; no state changes.
    std::optional<CoordinatorWorkAttemptRef> current_attempt(const LogicalWorkId& work_id) const;
    /// \brief Copy at most limit ready work identities and their shared CAS observation.
    /// \details Zero returns no identities and still reports has_more. Requests above
    /// the current work count are naturally capped by that bounded projection. A
    /// blocked observation returns no work; readiness alone never admits begin_work.
    /// The query scans current work only, never the committed-record history.
    /// \throws std::bad_alloc Materializing the owned observation may allocate; no state changes.
    CoordinatorEligibleWork eligible_work(std::size_t limit) const;
    /// \brief Borrow the live state vector; mutation can replace its elements.
    const std::vector<CoordinatorWorkState>& states() const noexcept;
    /// \brief Borrow the live obligation vector; mutation can replace its elements.
    const std::vector<CoordinatorWakeupObligation>& wakeup_obligations() const
        noexcept;
    /// \brief Borrow the live committed-record vector; reacquire elements after mutation.
    /// Capacity reservation may invalidate element references before publication.
    const std::vector<CoordinatorTransitionRecord>& committed_records() const
        noexcept;
    std::size_t retained_projection_bytes() const noexcept;
    std::size_t cumulative_projection_bytes() const noexcept;
    /// \brief Copy supported committed fixed-plan history and its original bounds/charges.
    /// \details Rejects invalid/uncertain state and operations outside Begin/Resolve.
    /// The supplied structural count and plan limits are applied to validation
    /// of the copied history. Byte and per-string limits are enforced when the
    /// checkpoint is encoded; this method does not serialize the result.
    /// Allocation exceptions propagate without mutation; host serialization applies.
    Result<FixedPlanCoordinatorCheckpoint> checkpoint_fixed_plan(
        FixedPlanCheckpointLimits limits = {}) const;
    /// \brief Whether an unknown publication outcome currently blocks further mutation.
    bool publication_uncertain() const noexcept;
    /// \brief Borrow the unresolved candidate retained after an unknown publication outcome.
    const std::optional<CoordinatorTransitionRecord>& uncertain_record() const
        noexcept;

    /// \brief Admit an exact eligible logical work attempt under plan/frontier CAS.
    CoordinatorOperationResult begin_work(
        const ExecutionPlanPreconditions& expected,
        const LogicalWorkId& work_id,
        CoordinatorWorkAttemptId attempt_id);

    /// \brief Resolve only the exact current attempt; late/superseded results reject.
    CoordinatorOperationResult resolve_work(
        const ExecutionPlanPreconditions& expected,
        const CoordinatorWorkAttemptRef& attempt,
        LocalWorkResolution resolution);

    /// \brief Move pending work to `Deferred` without creating a wakeup obligation.
    CoordinatorOperationResult defer_work(
        const ExecutionPlanPreconditions& expected,
        const LogicalWorkId& work_id);

    /// \brief Register an obligation and re-evaluate readiness in one candidate record.
    /// If work is already ready, no obligation is retained.
    CoordinatorOperationResult register_wakeup(
        const ExecutionPlanPreconditions& expected,
        CoordinatorWakeupObligation obligation);

    /// \brief Deliver one exact-generation wakeup; duplicate/stale delivery is inert.
    CoordinatorOperationResult deliver_wakeup(
        const ExecutionPlanPreconditions& expected,
        const WakeupObligationId& obligation_id,
        Revision generation,
        WakeupDeliveryId delivery_id);

    /// \brief Publish a validated successor only with host adaptive-admission evidence.
    CoordinatorOperationResult publish_successor_plan(
        const ExecutionPlanPreconditions& expected,
        ExecutionPlanRevision successor_plan,
        CoordinatorPlanAdmission admission);

    /// \brief Reconstruct committed projections without provider/effect execution.
    /// \details Reject inconsistent plan/frontier identities and record chains.
    /// Reads the supplied history without changing a live coordinator or publishing.
    static CoordinatorReplayResult replay(
        const ExecutionPlanRevision& initial_plan,
        const std::vector<CoordinatorTransitionRecord>& committed_records);

    /// \brief Reconstruct a fresh fixed-plan continuing owner without external publication.
    /// \details Native replay and re-derived operations validate every record, used
    /// attempt and conservative historical charge under the saved bounds. A larger
    /// current accounting estimate refuses recovery; cumulative usage never resets.
    /// The supplied checkpoint limits are used for bounded reconstruction and record
    /// comparison, so recovery preserves the caller's anchored policy.
    /// The real publication boundary must outlive the returned coordinator. This
    /// invokes no behavior/provider and performs no storage append. The host must
    /// revalidate the complete runtime/storage cut before exposing continuation.
    /// \throws std::bad_alloc Preparing the fresh owner may allocate; no external state changes.
    static Result<std::unique_ptr<LocalWorkflowCoordinator>> recover_fixed_plan(
        ExecutionPlanRevision initial_plan,
        const FixedPlanCoordinatorCheckpoint& checkpoint,
        CoordinatorPublicationBoundary& publication,
        FixedPlanCheckpointLimits limits = {});

private:
    std::optional<CoordinatorOperationResult> stale_or_blocked(
        const ExecutionPlanPreconditions& expected) const;
    CoordinatorOperationResult publish_candidate(
        CoordinatorTransitionRecord record,
        std::size_t pending_history_bytes = 0);
    std::vector<CoordinatorWorkState> initial_states(
        const ExecutionPlanRevision& plan,
        const std::vector<CoordinatorWorkState>* predecessor) const;
    void recompute_pending(
        const ExecutionPlanRevision& plan,
        std::vector<CoordinatorWorkState>& states) const;

    CoordinatorPublicationBoundary* m_publication{nullptr};
    std::vector<ExecutionPlanRevision> m_plan_history;
    ExecutionFrontierRef m_frontier;
    std::vector<CoordinatorWorkState> m_states;
    std::vector<CoordinatorWakeupObligation> m_wakeups;
    std::vector<CoordinatorTransitionRecord> m_records;
    std::vector<CoordinatorWorkAttemptId> m_used_attempts;
    std::vector<WakeupObligationId> m_used_wakeup_obligations;
    std::vector<WakeupDeliveryId> m_deliveries;
    CoordinatorBounds m_bounds;
    std::size_t m_retained_projection_bytes{0};
    std::size_t m_cumulative_projection_bytes{0};
    std::size_t m_initial_projection_bytes{0};
    std::size_t m_recovery_retained_floor{0};
    bool m_invalid_initial_plan{false};
    bool m_publication_in_progress{false};
    std::optional<CoordinatorTransitionRecord> m_uncertain_record;
};

const char* to_string(LocalWorkDisposition value) noexcept;
const char* to_string(CoordinatorOperationDisposition value) noexcept;

}  // namespace adelia::workflow
