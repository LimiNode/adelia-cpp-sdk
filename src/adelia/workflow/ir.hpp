#pragma once

#include "../core/graph.hpp"
#include "../core/ids.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace adelia::workflow {

struct WorkflowDefinitionIdTag;
struct WorkflowRunIdTag;
struct ExecutionPlanIdTag;
struct WorkflowNodeIdTag;
struct WorkflowPortIdTag;
struct WorkflowLinkIdTag;
struct LogicalWorkIdTag;
struct LogicalDependencyIdTag;
struct CycleConstraintIdTag;

/// \brief Stable identity of a canonical workflow definition across its revisions.
using WorkflowDefinitionId = StrongId<WorkflowDefinitionIdTag>;
/// \brief Stable identity of one workflow run; never derived from a provider session.
using WorkflowRunId = StrongId<WorkflowRunIdTag>;
/// \brief Stable identity of the plan-revision chain inside one workflow run.
using ExecutionPlanId = StrongId<ExecutionPlanIdTag>;
/// \brief Definition-local workflow node identity, distinct from runtime `NodeId`.
using WorkflowNodeId = StrongId<WorkflowNodeIdTag>;
/// \brief Definition-local workflow port identity, distinct from runtime `PortId`.
using WorkflowPortId = StrongId<WorkflowPortIdTag>;
/// \brief Definition-local workflow link identity, distinct from runtime `LinkId`.
using WorkflowLinkId = StrongId<WorkflowLinkIdTag>;
/// \brief Stable identity of logical planned work, distinct from execution attempts.
using LogicalWorkId = StrongId<LogicalWorkIdTag>;
/// \brief Stable identity of one structural dependency in a plan revision.
using LogicalDependencyId = StrongId<LogicalDependencyIdTag>;
/// \brief Stable identity of a declared bounded cycle.
using CycleConstraintId = StrongId<CycleConstraintIdTag>;

/// \brief Fully qualified immutable workflow-definition revision.
struct WorkflowDefinitionRef {
    WorkflowDefinitionId id; ///< Definition-chain identity.
    Revision revision{0}; ///< Immutable definition revision; zero is invalid.
};

/// \brief Fully qualified identity of one immutable remaining-plan revision.
struct ExecutionPlanRef {
    WorkflowRunId run_id; ///< Owning workflow run.
    ExecutionPlanId plan_id; ///< Plan chain within the run.
    Revision revision{0}; ///< Immutable plan revision; zero denotes the initial revision.
};

/// \brief Frontier identity observed for an exact run and plan revision.
///
/// This value does not contain execution state and is not a credential.
struct ExecutionFrontierRef {
    WorkflowRunId run_id; ///< Owning workflow run; must agree with `plan_ref.run_id`.
    ExecutionPlanRef plan_ref; ///< Exact plan revision observed by this frontier.
    Revision revision{0}; ///< Append-only frontier revision within the plan observation.
};

/// \brief Owned plan/frontier CAS operands compared by the local coordinator.
/// \details IR validation checks their identity shape; the coordinator compares
/// both operands against the current committed head before publication.
/// \see docs/ADAPTIVE_EXECUTION.md
struct ExecutionPlanPreconditions {
    ExecutionPlanRef expected_plan_ref; ///< Exact expected plan head.
    ExecutionFrontierRef expected_frontier_ref; ///< Exact expected frontier head, compared independently.
};

bool operator==(const WorkflowDefinitionRef& lhs,
                const WorkflowDefinitionRef& rhs) noexcept;
bool operator!=(const WorkflowDefinitionRef& lhs,
                const WorkflowDefinitionRef& rhs) noexcept;
bool operator<(const WorkflowDefinitionRef& lhs,
               const WorkflowDefinitionRef& rhs) noexcept;
bool operator==(const ExecutionPlanRef& lhs,
                const ExecutionPlanRef& rhs) noexcept;
bool operator!=(const ExecutionPlanRef& lhs,
                const ExecutionPlanRef& rhs) noexcept;
bool operator<(const ExecutionPlanRef& lhs,
               const ExecutionPlanRef& rhs) noexcept;
bool operator==(const ExecutionFrontierRef& lhs,
                const ExecutionFrontierRef& rhs) noexcept;
bool operator!=(const ExecutionFrontierRef& lhs,
                const ExecutionFrontierRef& rhs) noexcept;
bool operator<(const ExecutionFrontierRef& lhs,
               const ExecutionFrontierRef& rhs) noexcept;

/// \brief Declared incoming-link multiplicity for one existing workflow input port.
struct InputCardinalityConstraint {
    WorkflowPortId port; ///< Existing input port whose incoming links are constrained.
    std::uint32_t minimum{0}; ///< Inclusive minimum number of declared incoming links.
    std::optional<std::uint32_t> maximum; ///< Inclusive maximum, or no additional maximum when absent.
};

/// \brief Explicit bound for one strongly connected workflow-definition component.
struct WorkflowCycleConstraint {
    CycleConstraintId id; ///< Constraint identity within the definition revision.
    std::vector<WorkflowNodeId> members; ///< Exact node members of one strongly connected component.
    std::uint32_t maximum_iterations{0}; ///< Non-zero maximum logical iterations admitted by this definition.
};

/// \brief One workflow node in the domain-specific IR.
struct WorkflowNodeDescriptor {
    WorkflowNodeId id;
    std::string kind;
    SchemaId state_schema;
    std::uint32_t state_schema_version{1};
};

/// \brief One typed workflow port; effect/admission semantics remain separately owned.
struct WorkflowPortDescriptor {
    WorkflowPortId id;
    WorkflowNodeId node;
    PortDirection direction{PortDirection::input};
    SchemaId schema;
    std::uint32_t schema_version{1};
    bool required{false};
};

/// \brief One declared producer/consumer connection in a workflow definition.
struct WorkflowLinkRecord {
    WorkflowLinkId id;
    WorkflowPortId source;
    WorkflowPortId destination;
};

/// \brief Mutable candidate consumed by deterministic workflow-definition validation.
struct WorkflowDefinitionDraft {
    WorkflowDefinitionRef ref;
    std::vector<SchemaDescriptor> schemas;
    std::vector<WorkflowNodeDescriptor> nodes;
    std::vector<WorkflowPortDescriptor> ports;
    std::vector<WorkflowLinkRecord> links;
    std::vector<WorkflowNodeId> entry_nodes;
    std::vector<WorkflowNodeId> terminal_nodes;
    std::vector<WorkflowNodeId> required_nodes;
    std::vector<InputCardinalityConstraint> input_cardinality;
    std::vector<WorkflowCycleConstraint> cycle_constraints;
};

/// \brief Immutable, normalized workflow definition produced by successful validation.
///
/// It reuses core schema and graph-validation mechanics while keeping workflow
/// node/port/link identities distinct from runtime topology. It does not imply
/// admission, applicability, authority or execution. See
/// `docs/WORKFLOW_SEMANTIC_COMPILATION.md`.
///
/// \see docs/WORKFLOW_SEMANTIC_COMPILATION.md
class WorkflowDefinition final {
public:
    WorkflowDefinition(const WorkflowDefinition&) = default;
    WorkflowDefinition(WorkflowDefinition&&) noexcept = default;
    WorkflowDefinition& operator=(const WorkflowDefinition&) = delete;
    WorkflowDefinition& operator=(WorkflowDefinition&&) noexcept = delete;

    const WorkflowDefinitionRef& ref() const noexcept { return m_ref; }
    const std::vector<SchemaDescriptor>& schemas() const noexcept {
        return m_schemas;
    }
    const std::vector<WorkflowNodeDescriptor>& nodes() const noexcept {
        return m_nodes;
    }
    const std::vector<WorkflowPortDescriptor>& ports() const noexcept {
        return m_ports;
    }
    const std::vector<WorkflowLinkRecord>& links() const noexcept {
        return m_links;
    }
    const std::vector<WorkflowNodeId>& entry_nodes() const noexcept {
        return m_entry_nodes;
    }
    const std::vector<WorkflowNodeId>& terminal_nodes() const noexcept {
        return m_terminal_nodes;
    }
    const std::vector<WorkflowNodeId>& required_nodes() const noexcept {
        return m_required_nodes;
    }
    const std::vector<InputCardinalityConstraint>& input_cardinality() const
        noexcept {
        return m_input_cardinality;
    }
    const std::vector<WorkflowCycleConstraint>& cycle_constraints() const
        noexcept {
        return m_cycle_constraints;
    }

    /// \brief Canonical v1 bytes; deterministic identity, not authority or admission.
    const std::string& canonical_bytes() const noexcept {
        return m_canonical_bytes;
    }

private:
    friend class WorkflowIrValidator;

    WorkflowDefinition(
        WorkflowDefinitionRef ref,
        std::vector<SchemaDescriptor> schemas,
        std::vector<WorkflowNodeDescriptor> nodes,
        std::vector<WorkflowPortDescriptor> ports,
        std::vector<WorkflowLinkRecord> links,
        std::vector<WorkflowNodeId> entry_nodes,
        std::vector<WorkflowNodeId> terminal_nodes,
        std::vector<WorkflowNodeId> required_nodes,
        std::vector<InputCardinalityConstraint> input_cardinality,
        std::vector<WorkflowCycleConstraint> cycle_constraints,
        std::string canonical_bytes);

    WorkflowDefinitionRef m_ref;
    std::vector<SchemaDescriptor> m_schemas;
    std::vector<WorkflowNodeDescriptor> m_nodes;
    std::vector<WorkflowPortDescriptor> m_ports;
    std::vector<WorkflowLinkRecord> m_links;
    std::vector<WorkflowNodeId> m_entry_nodes;
    std::vector<WorkflowNodeId> m_terminal_nodes;
    std::vector<WorkflowNodeId> m_required_nodes;
    std::vector<InputCardinalityConstraint> m_input_cardinality;
    std::vector<WorkflowCycleConstraint> m_cycle_constraints;
    std::string m_canonical_bytes;
};

/// \brief One logical planned unit; it is neither a worker nor a physical attempt.
struct LogicalWork {
    LogicalWorkId id; ///< Plan-local logical identity, stable across physical attempts.
    WorkflowNodeId definition_node; ///< Node semantics supplied by the validated workflow definition.
    bool required{true}; ///< Whether omission or unreachability invalidates this plan revision.
};

/// \brief Declared structural dependency between two logical work identities.
struct LogicalDependency {
    LogicalDependencyId id; ///< Stable dependency identity within the plan revision.
    LogicalWorkId predecessor; ///< Logical work that must precede `successor`.
    LogicalWorkId successor; ///< Logical work gated by `predecessor`.
};

/// \brief Explicit bound for one strongly connected plan-dependency component.
struct PlanCycleConstraint {
    CycleConstraintId id; ///< Constraint identity within the plan revision.
    std::vector<LogicalWorkId> members; ///< Exact logical-work members of one strongly connected component.
    std::uint32_t maximum_iterations{0}; ///< Non-zero bound that cannot exceed the definition-level bound.
};

/// \brief Mutable candidate for one immutable execution-plan revision.
struct ExecutionPlanDraft {
    ExecutionPlanRef ref;
    WorkflowDefinitionRef definition_ref;
    std::optional<ExecutionPlanRef> predecessor_plan_ref;
    ExecutionFrontierRef basis_frontier_ref;
    std::vector<LogicalWork> work;
    std::vector<LogicalDependency> dependencies;
    std::vector<LogicalWorkId> entry_work;
    std::vector<LogicalWorkId> terminal_work;
    std::vector<PlanCycleConstraint> cycle_constraints;
};

/// \brief Immutable, normalized structural revision of one run's remaining plan.
///
/// The value owns no live work disposition and performs no compare-and-swap,
/// scheduling, provider call, authority decision or effect. Revision zero must
/// preserve dependencies between represented required definition nodes.
/// When several `LogicalWork` values materialize one definition node, this
/// structural profile requires at least one witness dependency between the
/// corresponding definition-node groups; it deliberately does not claim a
/// Cartesian fan-out relation for every pair of work instances.
/// Successor revisions may change those dependencies only for a later
/// adaptive-admission layer with lineage and evidence; this validator does not
/// perform that admission. See `docs/ADAPTIVE_EXECUTION.md`.
///
/// \see docs/ADAPTIVE_EXECUTION.md
class ExecutionPlanRevision final {
public:
    ExecutionPlanRevision(const ExecutionPlanRevision&) = default;
    ExecutionPlanRevision(ExecutionPlanRevision&&) noexcept = default;
    ExecutionPlanRevision& operator=(const ExecutionPlanRevision&) = delete;
    ExecutionPlanRevision& operator=(ExecutionPlanRevision&&) noexcept = delete;

    const ExecutionPlanRef& ref() const noexcept { return m_ref; }
    const WorkflowDefinitionRef& definition_ref() const noexcept {
        return m_definition_ref;
    }
    const std::optional<ExecutionPlanRef>& predecessor_plan_ref() const noexcept {
        return m_predecessor_plan_ref;
    }
    const ExecutionFrontierRef& basis_frontier_ref() const noexcept {
        return m_basis_frontier_ref;
    }
    const std::vector<LogicalWork>& work() const noexcept { return m_work; }
    const std::vector<LogicalDependency>& dependencies() const noexcept {
        return m_dependencies;
    }
    const std::vector<LogicalWorkId>& entry_work() const noexcept {
        return m_entry_work;
    }
    const std::vector<LogicalWorkId>& terminal_work() const noexcept {
        return m_terminal_work;
    }
    const std::vector<PlanCycleConstraint>& cycle_constraints() const noexcept {
        return m_cycle_constraints;
    }

    /// \brief Canonical v1 bytes; deterministic identity, not a current-head claim.
    const std::string& canonical_bytes() const noexcept {
        return m_canonical_bytes;
    }

private:
    friend class WorkflowIrValidator;

    ExecutionPlanRevision(
        ExecutionPlanRef ref,
        WorkflowDefinitionRef definition_ref,
        std::optional<ExecutionPlanRef> predecessor_plan_ref,
        ExecutionFrontierRef basis_frontier_ref,
        std::vector<LogicalWork> work,
        std::vector<LogicalDependency> dependencies,
        std::vector<LogicalWorkId> entry_work,
        std::vector<LogicalWorkId> terminal_work,
        std::vector<PlanCycleConstraint> cycle_constraints,
        std::string canonical_bytes);

    ExecutionPlanRef m_ref;
    WorkflowDefinitionRef m_definition_ref;
    std::optional<ExecutionPlanRef> m_predecessor_plan_ref;
    ExecutionFrontierRef m_basis_frontier_ref;
    std::vector<LogicalWork> m_work;
    std::vector<LogicalDependency> m_dependencies;
    std::vector<LogicalWorkId> m_entry_work;
    std::vector<LogicalWorkId> m_terminal_work;
    std::vector<PlanCycleConstraint> m_cycle_constraints;
    std::string m_canonical_bytes;
};

/// \brief Stable diagnostic categories emitted by A8-core/IR validation.
enum class WorkflowDiagnosticCode {
    empty_id,
    invalid_revision,
    duplicate_schema,
    duplicate_node,
    duplicate_port,
    duplicate_link,
    duplicate_link_endpoint,
    empty_node_kind,
    unknown_schema,
    missing_node,
    missing_port,
    invalid_port_direction,
    invalid_port_flags,
    direction_mismatch,
    schema_mismatch,
    ownership_cycle,
    required_input_unbound,
    external_call_without_timeout,
    duplicate_reference,
    missing_reference,
    invalid_cardinality,
    cardinality_violation,
    unreachable_required_node,
    no_terminal_path,
    duplicate_work,
    duplicate_dependency,
    duplicate_dependency_endpoint,
    dependency_not_declared,
    duplicate_cycle_constraint,
    duplicate_cycle_component_constraint,
    invalid_cycle_constraint,
    unbounded_cycle,
    unreachable_terminal,
    unreachable_work,
    missing_required_dependency,
    foreign_run,
    foreign_plan,
    foreign_definition,
    foreign_frontier,
    invalid_revision_sequence,
    unknown_graph_issue ///< Defensive category for an enum value added without a mapping.
};

/// \brief One deterministic, non-authoritative static validation diagnostic.
struct WorkflowDiagnostic {
    /// \brief Stable category suitable for tests and machine routing.
    WorkflowDiagnosticCode code{WorkflowDiagnosticCode::missing_reference};
    std::string subject; ///< Stable identity or field path associated with the failure.
    std::string message; ///< Human-readable explanation used only as the final stable tie-breaker.
};

bool operator==(const WorkflowDiagnostic& lhs,
                const WorkflowDiagnostic& rhs) noexcept;
bool operator!=(const WorkflowDiagnostic& lhs,
                const WorkflowDiagnostic& rhs) noexcept;

/// \brief Returns the stable machine-readable spelling of a diagnostic code.
const char* to_string(WorkflowDiagnosticCode code) noexcept;

/// \brief Definition validation result; a value exists only when diagnostics are empty.
struct WorkflowDefinitionValidation {
    std::optional<WorkflowDefinition> value;
    std::vector<WorkflowDiagnostic> diagnostics;

    explicit operator bool() const noexcept { return value.has_value(); }
};

/// \brief Plan validation result; a value exists only when diagnostics are empty.
struct ExecutionPlanValidation {
    std::optional<ExecutionPlanRevision> value;
    std::vector<WorkflowDiagnostic> diagnostics;

    explicit operator bool() const noexcept { return value.has_value(); }
};

/// \brief Pure deterministic validator for the first A8-core/IR profile.
///
/// The validator normalizes unordered draft collections before analysis. It
/// never reads runtime heads, performs CAS, mutates a workflow, dispatches work
/// or grants authority.
///
/// \code
/// ExecutionPlanRef plan{WorkflowRunId{"run"}, ExecutionPlanId{"plan"}, 3};
/// ExecutionPlanPreconditions expected{
///     plan, ExecutionFrontierRef{WorkflowRunId{"run"}, plan, 7}};
/// auto diagnostics = WorkflowIrValidator{}.validate_preconditions(expected);
/// // Empty diagnostics mean the operands are internally consistent; no CAS ran.
/// \endcode
///
/// \see docs/WORKFLOW_SEMANTIC_COMPILATION.md
/// \see docs/ADAPTIVE_EXECUTION.md
class WorkflowIrValidator final {
public:
    /// \brief Normalize and validate a candidate definition without side effects.
    WorkflowDefinitionValidation validate_definition(
        WorkflowDefinitionDraft draft) const;

    /// \brief Validate a plan candidate against one exact immutable definition.
    ExecutionPlanValidation validate_plan(
        ExecutionPlanDraft draft,
        const WorkflowDefinition& definition) const;

    /// \brief Validate future CAS operand identity without reading current heads.
    std::vector<WorkflowDiagnostic> validate_preconditions(
        const ExecutionPlanPreconditions& preconditions) const;
};

/// \brief Produce the canonical bytes for an already normalized execution-plan draft.
/// This is a pure identity helper for replay/checker code; it performs no
/// validation, admission or authority decision.
std::string canonical_execution_plan_bytes(const ExecutionPlanDraft& draft);

}  // namespace adelia::workflow
