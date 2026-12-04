#pragma once

#include "../durable.hpp"
#include "../runtime.hpp"
#include "../workflow.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace adelia::integration {

namespace detail {
struct BoundedWorkflowSessionTestAccess;
}

/// \brief Immutable runtime registration policy pinned by a session's initial anchor.
struct SessionNode {
    NodeId node; ///< Registered instance from the fixed validated graph.
    TypedPayload initial_state; ///< Exact initial schema, revision and bytes.
    std::size_t mailbox_capacity{64}; ///< Capacity applied by session-owned runtime construction.
    std::vector<OutputPortBinding> output_bindings; ///< Host-owned behavior-local output bindings.
};

/// \brief Supported deterministic profile and admission limits, checked exactly on reopen.
struct SessionConfiguration {
    std::string session_id; ///< Owner namespace used to derive framed D1 batch identities.
    RuntimeInstanceId runtime_instance; ///< Continuing runtime identity retained on restart.
    /// Host assertion of behavior and codec compatibility, not a proof of effect freedom.
    std::string behavior_profile;
    std::vector<SessionNode> nodes; ///< Exact node registrations, normalized by node/key before anchoring.
    ExecutionBudget transition_budget; ///< Applied identically to accepted and private runtimes.
    workflow::CoordinatorBounds coordinator_bounds; ///< Original workflow admission limits.
    RuntimeCheckpointLimits runtime_checkpoint_limits; ///< Limits for every runtime owner checkpoint.
    workflow::FixedPlanCheckpointLimits workflow_checkpoint_limits; ///< Limits for complete fixed-plan history.
    durable::LocalFileStoreOptions storage_options; ///< Local flush/recovery and frame/log admission options.
    std::size_t max_records{128}; ///< Maximum coordinator publications, including Begin and Resolve.
    std::size_t max_steps{1000}; ///< Maximum private runtime steps for one deterministic attempt.
};

/// \brief Exact external ingress persisted before a pure deterministic attempt can run.
struct SessionInput {
    NodeId destination; ///< Fixed graph node admitting this external input.
    PortId destination_port; ///< Declared external-ingress port of destination.
    TypedPayload payload; ///< Exact schema, revision and bytes persisted with the attempt.
};

/// \brief Coordinator disposition and optional speculative execution evidence.
/// \details candidate_run describes a private computation. Its local commits become the
/// session's accepted runtime only when the coordinator operation is Committed.
/// A rejected or uncertain attempt is not a durable workflow completion.
struct SessionOperationResult {
    workflow::CoordinatorOperationResult coordinator; ///< Actual publication/CAS disposition.
    std::optional<RunReport> candidate_run; ///< Private work evidence; absent for Begin and early refusal.
    bool recovery_required{false}; ///< Both owners are frozen until verified reopen when true.
};

/// \brief One host-owned deterministic fixed-plan runtime/workflow checkpoint session.
/// \details Owns its runtime, coordinator and one local D1 adapter. At most one attempt
/// is InFlight. Behaviors must be deterministic and effect-free; factories create fresh
/// owned behaviors and must not dispatch external work. No mutable owner is exposed.
/// Calls, factories, filesystem ownership and destruction are host-serialized.
/// Process restart after successful local flush is supported. Power-loss durability,
/// external-effect retry, general A8 Resume, dynamic plans and distributed recovery are
/// outside this profile. See docs/BOUNDED_WORKFLOW_SESSION.md.
class BoundedWorkflowSession final {
public:
    /// \brief Construct a fresh owned behavior for a declared node on each private preparation.
    using BehaviorFactory = std::function<Result<NodeBehaviorPtr>(const NodeDescriptor&)>;

    /// \brief Initialize an empty log or validate and adopt its latest complete paired cut.
    /// \details Exact graph/plan/profile/policy mismatch refuses recovery. Every required
    /// record is verified; no older-cut fallback or callback execution occurs on reopen.
    /// Allocation/factory exceptions may propagate before a session is published.
    /// A failed initialization may already have written its anchor; retain the log
    /// and reopen to inspect it. Failure is not a no-effect or delete/retry receipt.
    static Result<std::unique_ptr<BoundedWorkflowSession>> open(
        std::filesystem::path path, ValidatedSystemDefinition graph,
        workflow::ExecutionPlanRevision plan, SessionConfiguration configuration,
        BehaviorFactory behavior_factory);
    /// \brief Release local owners without running callbacks or resolving pending work.
    ~BoundedWorkflowSession();
    BoundedWorkflowSession(const BoundedWorkflowSession&) = delete;
    BoundedWorkflowSession& operator=(const BoundedWorkflowSession&) = delete;
    BoundedWorkflowSession(BoundedWorkflowSession&&) = delete;
    BoundedWorkflowSession& operator=(BoundedWorkflowSession&&) = delete;

    /// \brief Observe owned plan/frontier CAS preconditions while the session is ready.
    Result<workflow::ExecutionPlanPreconditions> observe_preconditions() const;
    /// \brief Copy one work state, or an empty optional for an unknown ID.
    Result<std::optional<workflow::CoordinatorWorkState>> inspect_work(
        const workflow::LogicalWorkId& work) const;
    /// \brief Copy one runtime node directly without copying the session journal.
    Result<NodeInspection> inspect_node(const NodeId& node,
                                       std::size_t max_bytes = 1024U * 1024U) const;
    /// \brief Persist an exact attempt and its validated typed ingress before execution.
    /// \details Invalid ingress rejects without publication. Allocation/factory exceptions
    /// may propagate during preparation. Unknown publication requires destroy/reopen.
    SessionOperationResult begin_work(
        const workflow::ExecutionPlanPreconditions& expected,
        const workflow::LogicalWorkId& work,
        workflow::CoordinatorWorkAttemptId attempt, SessionInput input);
    /// \brief Explicitly prepare and durably complete the exact current pure attempt.
    /// \details A recovered InFlight attempt can be re-prepared; Completed work never runs
    /// again. Rejection/future work/step limit discard the private candidate. Any unknown
    /// append freezes this session; destroy/reopen and inspect the actual committed cut.
    /// Preparation may allocate/throw. After possible append, exceptions freeze the session
    /// and are rethrown if a truthful owned result cannot be returned.
    SessionOperationResult continue_work(
        const workflow::ExecutionPlanPreconditions& expected,
        const workflow::CoordinatorWorkAttemptRef& attempt);
    /// \brief Whether uncertainty or a storage-head conflict requires destroy/reopen.
    bool recovery_required() const noexcept;

private:
    struct Impl;
    explicit BoundedWorkflowSession(std::unique_ptr<Impl> implementation);
    friend struct detail::BoundedWorkflowSessionTestAccess;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace adelia::integration
