#include "coordinator.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <type_traits>
#include <utility>

namespace adelia::workflow {

namespace {

static_assert(std::is_nothrow_move_constructible_v<CoordinatorTransitionRecord>);
static_assert(std::is_nothrow_move_constructible_v<CoordinatorOperationResult>);
static_assert(std::is_nothrow_move_constructible_v<ExecutionPlanRevision>);
static_assert(std::is_nothrow_move_assignable_v<ExecutionFrontierRef>);
static_assert(std::is_nothrow_move_assignable_v<
              std::vector<CoordinatorWorkState>>);
static_assert(std::is_nothrow_move_assignable_v<
              std::vector<CoordinatorWakeupObligation>>);

constexpr const char* kPlanDigestProfile = "adelia-execution-plan";

CanonicalDigestProfile plan_digest_profile() {
    return {std::string{kPlanDigestProfile}, 1, "sha-256", 1};
}

bool same_digest(const QualifiedDigest& lhs, const QualifiedDigest& rhs) {
    return lhs.profile.canonical_profile_id ==
               rhs.profile.canonical_profile_id &&
           lhs.profile.canonical_profile_revision ==
               rhs.profile.canonical_profile_revision &&
           lhs.profile.algorithm_id == rhs.profile.algorithm_id &&
           lhs.profile.algorithm_revision == rhs.profile.algorithm_revision &&
           lhs.value_hex == rhs.value_hex;
}

std::optional<QualifiedDigest> digest_plan_bytes(std::string_view bytes) {
    const auto digest = digest_canonical_bytes(plan_digest_profile(), bytes);
    if (!digest) return std::nullopt;
    return digest.value();
}

bool same_expected(const ExecutionPlanPreconditions& expected,
                   const ExecutionPlanRef& plan,
                   const ExecutionFrontierRef& frontier) {
    return expected.expected_plan_ref == plan &&
           expected.expected_frontier_ref == frontier;
}

CoordinatorWorkState* state_for(std::vector<CoordinatorWorkState>& states,
                                const LogicalWorkId& id) {
    const auto found = std::find_if(states.begin(), states.end(),
                                    [&id](const auto& value) {
                                        return value.work_id == id;
                                    });
    return found == states.end() ? nullptr : &*found;
}

bool contains(const std::vector<CoordinatorWorkAttemptId>& values,
              const CoordinatorWorkAttemptId& id) {
    return std::find(values.begin(), values.end(), id) != values.end();
}

bool contains(const std::vector<WakeupDeliveryId>& values,
              const WakeupDeliveryId& id) {
    return std::find(values.begin(), values.end(), id) != values.end();
}

bool contains(const std::vector<WakeupObligationId>& values,
              const WakeupObligationId& id) {
    return std::find(values.begin(), values.end(), id) != values.end();
}

bool next_revision(Revision current, Revision& next) noexcept {
    if (current == std::numeric_limits<Revision>::max()) return false;
    next = current + 1U;
    return true;
}

bool known_transition_kind(CoordinatorTransitionKind kind) noexcept {
    switch (kind) {
        case CoordinatorTransitionKind::BeginWork:
        case CoordinatorTransitionKind::ResolveWork:
        case CoordinatorTransitionKind::DeferWork:
        case CoordinatorTransitionKind::RegisterWakeup:
        case CoordinatorTransitionKind::DeliverWakeup:
        case CoordinatorTransitionKind::PublishSuccessorPlan:
            return true;
    }
    return false;
}

bool contains_work(const std::vector<LogicalWork>& values,
                   const LogicalWorkId& id) {
    return std::find_if(values.begin(), values.end(),
                        [&id](const auto& value) { return value.id == id; }) !=
           values.end();
}

bool same_work(const LogicalWork& lhs, const LogicalWork& rhs) {
    return lhs.id == rhs.id && lhs.definition_node == rhs.definition_node &&
           lhs.required == rhs.required;
}

bool same_dependency(const LogicalDependency& lhs, const LogicalDependency& rhs) {
    return lhs.id == rhs.id && lhs.predecessor == rhs.predecessor &&
           lhs.successor == rhs.successor;
}

bool same_attempt(const std::optional<CoordinatorWorkAttemptRef>& lhs,
                  const std::optional<CoordinatorWorkAttemptRef>& rhs) {
    return lhs.has_value() == rhs.has_value() &&
           (!lhs.has_value() || *lhs == *rhs);
}

bool same_state(const CoordinatorWorkState& lhs,
                const CoordinatorWorkState& rhs) {
    return lhs.work_id == rhs.work_id && lhs.disposition == rhs.disposition &&
           same_attempt(lhs.current_attempt, rhs.current_attempt) &&
           lhs.blocking_dependencies == rhs.blocking_dependencies;
}

bool same_wakeup(const CoordinatorWakeupObligation& lhs,
                 const CoordinatorWakeupObligation& rhs) {
    return lhs.id == rhs.id && lhs.work_id == rhs.work_id &&
           lhs.generation == rhs.generation;
}

bool same_states(const std::vector<CoordinatorWorkState>& lhs,
                 const std::vector<CoordinatorWorkState>& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i)
        if (!same_state(lhs[i], rhs[i])) return false;
    return true;
}

bool same_wakeups(const std::vector<CoordinatorWakeupObligation>& lhs,
                  const std::vector<CoordinatorWakeupObligation>& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i)
        if (!same_wakeup(lhs[i], rhs[i])) return false;
    return true;
}

std::vector<CoordinatorWorkState> fresh_states(const ExecutionPlanRevision& plan) {
    std::vector<CoordinatorWorkState> result;
    result.reserve(plan.work().size());
    for (const auto& work : plan.work())
        result.push_back({work.id, LocalWorkDisposition::PendingBlocked,
                          std::nullopt, {}});
    return result;
}

void recompute_pending_for_shape(
    const std::vector<LogicalWork>& work,
    const std::vector<LogicalDependency>& dependencies,
    std::vector<CoordinatorWorkState>& states) {
    (void)work;
    for (auto& state : states) {
        if (state.disposition != LocalWorkDisposition::PendingBlocked &&
            state.disposition != LocalWorkDisposition::PendingEligible)
            continue;
        state.blocking_dependencies.clear();
        for (const auto& dependency : dependencies) {
            if (dependency.successor != state.work_id) continue;
            const auto* predecessor = state_for(states, dependency.predecessor);
            if (!predecessor ||
                predecessor->disposition != LocalWorkDisposition::CommittedCompleted)
                state.blocking_dependencies.push_back(dependency.predecessor);
        }
        state.disposition = state.blocking_dependencies.empty()
                                ? LocalWorkDisposition::PendingEligible
                                : LocalWorkDisposition::PendingBlocked;
    }
}

void recompute_pending_for(const ExecutionPlanRevision& plan,
                           std::vector<CoordinatorWorkState>& states) {
    recompute_pending_for_shape(plan.work(), plan.dependencies(), states);
}

void set_plan_shape(CoordinatorTransitionRecord& record,
                    const ExecutionPlanRevision& plan) {
    record.successor_work = plan.work();
    record.successor_dependencies = plan.dependencies();
    record.successor_definition_ref = plan.definition_ref();
    record.successor_predecessor_plan_ref = plan.predecessor_plan_ref();
    record.successor_plan_basis_frontier_ref = plan.basis_frontier_ref();
    record.successor_entry_work = plan.entry_work();
    record.successor_terminal_work = plan.terminal_work();
    record.successor_cycle_constraints = plan.cycle_constraints();
}

std::size_t saturated_add(std::size_t lhs, std::size_t rhs) noexcept {
    if (rhs > std::numeric_limits<std::size_t>::max() - lhs)
        return std::numeric_limits<std::size_t>::max();
    return lhs + rhs;
}

std::size_t saturated_mul(std::size_t lhs, std::size_t rhs) noexcept {
    if (lhs != 0 && rhs > std::numeric_limits<std::size_t>::max() / lhs)
        return std::numeric_limits<std::size_t>::max();
    return lhs * rhs;
}

template <typename T>
std::size_t append_capacity(const std::vector<T>& values) noexcept {
    if (values.size() < values.capacity()) return values.capacity();
    if (values.capacity() == 0) return 1;
    if (values.capacity() > std::numeric_limits<std::size_t>::max() / 2U)
        return std::numeric_limits<std::size_t>::max();
    return std::max(values.size() + 1U, values.capacity() * 2U);
}

template <typename T>
void reserve_for_append(std::vector<T>& values) {
    if (values.size() == values.capacity()) values.reserve(append_capacity(values));
}

template <typename Id>
std::size_t id_bytes(const Id& id) noexcept {
    return saturated_add(id.value().capacity(), 1U);
}

// Container storage includes inline members; these helpers add owned dynamic
// storage, conservatively including string capacity even for short strings.
template <typename T, typename Estimate>
std::size_t estimate_vector_bytes(const std::vector<T>& values,
                                  Estimate estimate) noexcept {
    auto bytes = saturated_mul(values.capacity(), sizeof(T));
    for (const auto& value : values)
        bytes = saturated_add(bytes, estimate(value));
    return bytes;
}

template <typename T, typename Estimate>
std::size_t estimate_optional_bytes(const std::optional<T>& value,
                                    Estimate estimate) noexcept {
    return value ? estimate(*value) : 0;
}

std::size_t estimate_plan_ref_bytes(const ExecutionPlanRef& ref) noexcept {
    return saturated_add(id_bytes(ref.run_id), id_bytes(ref.plan_id));
}

std::size_t estimate_frontier_bytes(const ExecutionFrontierRef& ref) noexcept {
    return saturated_add(id_bytes(ref.run_id),
                         estimate_plan_ref_bytes(ref.plan_ref));
}

std::size_t estimate_attempt_bytes(
    const CoordinatorWorkAttemptRef& attempt) noexcept {
    return saturated_add(
        saturated_add(id_bytes(attempt.id), id_bytes(attempt.work_id)),
        saturated_add(estimate_plan_ref_bytes(attempt.plan_ref),
                      estimate_frontier_bytes(attempt.admitted_at)));
}

std::size_t estimate_state_bytes(const CoordinatorWorkState& state) noexcept {
    return saturated_add(
        saturated_add(id_bytes(state.work_id),
                      estimate_optional_bytes(state.current_attempt,
                                              estimate_attempt_bytes)),
        estimate_vector_bytes(state.blocking_dependencies,
                              id_bytes<LogicalWorkId>));
}

std::size_t estimate_wakeup_bytes(
    const CoordinatorWakeupObligation& wakeup) noexcept {
    return saturated_add(id_bytes(wakeup.id), id_bytes(wakeup.work_id));
}

std::size_t estimate_work_bytes(const LogicalWork& work) noexcept {
    return saturated_add(id_bytes(work.id), id_bytes(work.definition_node));
}

std::size_t estimate_dependency_bytes(
    const LogicalDependency& dependency) noexcept {
    return saturated_add(
        saturated_add(id_bytes(dependency.id), id_bytes(dependency.predecessor)),
        id_bytes(dependency.successor));
}

std::size_t estimate_cycle_bytes(const PlanCycleConstraint& constraint) noexcept {
    return saturated_add(id_bytes(constraint.id),
                         estimate_vector_bytes(constraint.members,
                                               id_bytes<LogicalWorkId>));
}

std::size_t estimate_projection_bytes(
    const ExecutionFrontierRef& frontier,
    const std::vector<CoordinatorWorkState>& states,
    const std::vector<CoordinatorWakeupObligation>& wakeups) noexcept {
    auto bytes = estimate_frontier_bytes(frontier);
    bytes = saturated_add(
        bytes, estimate_vector_bytes(states, estimate_state_bytes));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(wakeups, estimate_wakeup_bytes));
    return bytes;
}

std::size_t estimate_plan_bytes(const ExecutionPlanRevision& plan) noexcept {
    auto bytes = saturated_add(plan.canonical_bytes().capacity(), 1U);
    bytes = saturated_add(bytes, estimate_plan_ref_bytes(plan.ref()));
    bytes = saturated_add(bytes, id_bytes(plan.definition_ref().id));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(plan.predecessor_plan_ref(),
                                        estimate_plan_ref_bytes));
    bytes = saturated_add(bytes, estimate_frontier_bytes(plan.basis_frontier_ref()));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(plan.work(), estimate_work_bytes));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(plan.dependencies(), estimate_dependency_bytes));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(plan.entry_work(), id_bytes<LogicalWorkId>));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(plan.terminal_work(), id_bytes<LogicalWorkId>));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(plan.cycle_constraints(), estimate_cycle_bytes));
    return bytes;
}

std::size_t estimate_admission_bytes(
    const CoordinatorPlanAdmission& admission) noexcept {
    auto bytes = saturated_add(admission.decision_id.capacity(), 1U);
    bytes = saturated_add(
        bytes, saturated_add(admission.policy_revision.capacity(), 1U));
    bytes = saturated_add(
        bytes, saturated_add(admission.evidence_digest.capacity(), 1U));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(admission.expected_predecessor_plan_ref,
                                        estimate_plan_ref_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(admission.expected_predecessor_frontier_ref,
                                        estimate_frontier_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(admission.successor_plan_ref,
                                        estimate_plan_ref_bytes));
    const auto& digest = admission.successor_plan_digest;
    bytes = saturated_add(
        bytes, saturated_add(digest.profile.canonical_profile_id.capacity(), 1U));
    bytes = saturated_add(
        bytes, saturated_add(digest.profile.algorithm_id.capacity(), 1U));
    bytes = saturated_add(
        bytes, saturated_add(digest.value_hex.capacity(), 1U));
    return bytes;
}

std::size_t estimate_record_projection_bytes(
    const CoordinatorTransitionRecord& record) noexcept {
    auto bytes = saturated_add(record.successor_plan_canonical_bytes.capacity(), 1U);
    bytes = saturated_add(
        bytes, estimate_plan_ref_bytes(record.predecessor_plan_ref));
    bytes = saturated_add(
        bytes, estimate_frontier_bytes(record.predecessor_frontier_ref));
    bytes = saturated_add(bytes, estimate_plan_ref_bytes(record.successor_plan_ref));
    bytes = saturated_add(
        bytes, estimate_projection_bytes(record.successor_frontier_ref,
                                          record.successor_states,
                                          record.successor_wakeups));
    bytes = saturated_add(bytes, id_bytes(record.successor_definition_ref.id));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.successor_predecessor_plan_ref,
                                        estimate_plan_ref_bytes));
    bytes = saturated_add(
        bytes, estimate_frontier_bytes(record.successor_plan_basis_frontier_ref));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(record.successor_work, estimate_work_bytes));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(record.successor_dependencies,
                                      estimate_dependency_bytes));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(record.successor_entry_work,
                                      id_bytes<LogicalWorkId>));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(record.successor_terminal_work,
                                      id_bytes<LogicalWorkId>));
    bytes = saturated_add(
        bytes, estimate_vector_bytes(record.successor_cycle_constraints,
                                      estimate_cycle_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.attempt, estimate_attempt_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.work_id, id_bytes<LogicalWorkId>));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.wakeup_obligation, estimate_wakeup_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.wakeup_obligation_id,
                                        id_bytes<WakeupObligationId>));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.plan_admission, estimate_admission_bytes));
    bytes = saturated_add(
        bytes, estimate_optional_bytes(record.wakeup_delivery_id,
                                        id_bytes<WakeupDeliveryId>));
    return bytes;
}

std::size_t estimate_internal_capacity_bytes(
    const std::vector<CoordinatorTransitionRecord>& records,
    const std::vector<ExecutionPlanRevision>& plans,
    const std::vector<CoordinatorWorkAttemptId>& attempts,
    const std::vector<WakeupObligationId>& obligations,
    const std::vector<WakeupDeliveryId>& deliveries) noexcept {
    std::size_t bytes = 0;
    bytes = saturated_add(bytes, saturated_mul(append_capacity(records),
                                               sizeof(CoordinatorTransitionRecord)));
    bytes = saturated_add(bytes, saturated_mul(append_capacity(plans),
                                               sizeof(ExecutionPlanRevision)));
    bytes = saturated_add(bytes, saturated_mul(append_capacity(attempts),
                                               sizeof(CoordinatorWorkAttemptId)));
    bytes = saturated_add(bytes, saturated_mul(append_capacity(obligations),
                                               sizeof(WakeupObligationId)));
    bytes = saturated_add(bytes, saturated_mul(append_capacity(deliveries),
                                               sizeof(WakeupDeliveryId)));
    for (const auto& record : records)
        bytes = saturated_add(bytes, estimate_record_projection_bytes(record));
    for (const auto& plan : plans)
        bytes = saturated_add(bytes, estimate_plan_bytes(plan));
    for (const auto& attempt : attempts)
        bytes = saturated_add(bytes, id_bytes(attempt));
    for (const auto& obligation : obligations)
        bytes = saturated_add(bytes, id_bytes(obligation));
    for (const auto& delivery : deliveries)
        bytes = saturated_add(bytes, id_bytes(delivery));
    return bytes;
}

bool exceeds_initial_bounds(const ExecutionPlanRevision& plan,
                            const CoordinatorBounds& bounds) {
    if (plan.work().size() > bounds.max_work_items ||
        plan.dependencies().size() > bounds.max_dependency_edges)
        return true;
    const auto empty_wakeups = std::vector<CoordinatorWakeupObligation>{};
    const auto states = fresh_states(plan);
    return saturated_add(estimate_plan_bytes(plan),
                         estimate_projection_bytes(plan.basis_frontier_ref(),
                                                   states, empty_wakeups)) >
           bounds.max_retained_projection_bytes;
}

bool identity_history_exhausted(const std::vector<CoordinatorWorkAttemptId>& attempts,
                                const std::vector<WakeupObligationId>& obligations,
                                const std::vector<WakeupDeliveryId>& deliveries,
                                std::size_t bound) noexcept {
    const auto used = saturated_add(
        saturated_add(attempts.size(), obligations.size()), deliveries.size());
    return used >= bound;
}

bool known_local_work_disposition(LocalWorkDisposition disposition) noexcept {
    switch (disposition) {
        case LocalWorkDisposition::PendingEligible:
        case LocalWorkDisposition::PendingBlocked:
        case LocalWorkDisposition::InFlight:
        case LocalWorkDisposition::CommittedCompleted:
        case LocalWorkDisposition::Cancelled:
        case LocalWorkDisposition::Failed:
        case LocalWorkDisposition::Deferred:
        case LocalWorkDisposition::Unknown:
            return true;
    }
    return false;
}

bool known_local_work_resolution(LocalWorkResolution resolution) noexcept {
    switch (resolution) {
        case LocalWorkResolution::CommittedCompleted:
        case LocalWorkResolution::Cancelled:
        case LocalWorkResolution::Failed:
        case LocalWorkResolution::Unknown:
            return true;
    }
    return false;
}

bool same_plan_identity(const CoordinatorTransitionRecord& record) {
    ExecutionPlanDraft draft;
    draft.ref = record.successor_plan_ref;
    draft.definition_ref = record.successor_definition_ref;
    draft.predecessor_plan_ref = record.successor_predecessor_plan_ref;
    draft.basis_frontier_ref = record.successor_plan_basis_frontier_ref;
    draft.work = record.successor_work;
    draft.dependencies = record.successor_dependencies;
    draft.entry_work = record.successor_entry_work;
    draft.terminal_work = record.successor_terminal_work;
    draft.cycle_constraints = record.successor_cycle_constraints;
    return !record.successor_plan_canonical_bytes.empty() &&
           canonical_execution_plan_bytes(draft) ==
               record.successor_plan_canonical_bytes;
}

bool has_unexpected_transition_fields(const CoordinatorTransitionRecord& record) {
    const bool has_attempt = record.attempt.has_value();
    const bool has_resolution = record.resolution.has_value();
    const bool has_work_id = record.work_id.has_value();
    const bool has_wakeup = record.wakeup_obligation.has_value();
    const bool has_wakeup_id = record.wakeup_obligation_id.has_value();
    const bool has_generation = record.wakeup_generation.has_value();
    const bool has_admission = record.plan_admission.has_value();
    const bool has_delivery = record.wakeup_delivery_id.has_value();
    switch (record.kind) {
        case CoordinatorTransitionKind::BeginWork:
            return !has_attempt || !has_work_id || has_resolution || has_wakeup ||
                   has_wakeup_id || has_generation || has_admission || has_delivery;
        case CoordinatorTransitionKind::ResolveWork:
            return !has_attempt || !has_resolution || has_work_id || has_wakeup ||
                   has_wakeup_id || has_generation || has_admission || has_delivery;
        case CoordinatorTransitionKind::DeferWork:
            return !has_work_id || has_attempt || has_resolution || has_wakeup ||
                   has_wakeup_id || has_generation || has_admission || has_delivery;
        case CoordinatorTransitionKind::RegisterWakeup:
            return !has_wakeup || has_attempt || has_resolution || has_work_id ||
                   has_wakeup_id || has_generation || has_admission || has_delivery;
        case CoordinatorTransitionKind::DeliverWakeup:
            return !has_wakeup_id || !has_generation || !has_delivery || has_attempt ||
                   has_resolution || has_work_id || has_wakeup || has_admission;
        case CoordinatorTransitionKind::PublishSuccessorPlan:
            return !has_admission || has_attempt || has_resolution || has_work_id ||
                   has_wakeup || has_wakeup_id || has_generation || has_delivery;
    }
    return true;
}

bool same_work_vector(const std::vector<LogicalWork>& lhs,
                      const std::vector<LogicalWork>& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i)
        if (!same_work(lhs[i], rhs[i])) return false;
    return true;
}

bool same_dependency_vector(const std::vector<LogicalDependency>& lhs,
                            const std::vector<LogicalDependency>& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i)
        if (!same_dependency(lhs[i], rhs[i])) return false;
    return true;
}

bool known_local_work_disposition(LocalWorkDisposition disposition) noexcept;
bool known_local_work_resolution(LocalWorkResolution resolution) noexcept;

bool valid_state_shape(const std::vector<LogicalWork>& work,
                       const std::vector<LogicalDependency>& dependencies,
                       const std::vector<CoordinatorWorkState>& states) {
    if (work.size() != states.size()) return false;
    std::set<LogicalWorkId> work_ids;
    for (const auto& item : work) work_ids.insert(item.id);
    if (work_ids.size() != work.size()) return false;
    std::set<LogicalWorkId> state_ids;
    for (const auto& state : states) {
        if (!known_local_work_disposition(state.disposition)) return false;
        if (!work_ids.count(state.work_id) || !state_ids.insert(state.work_id).second)
            return false;
        const bool has_attempt = state.current_attempt.has_value();
        if ((state.disposition == LocalWorkDisposition::InFlight) != has_attempt)
            return false;
        if (state.disposition != LocalWorkDisposition::InFlight && has_attempt)
            return false;
        if (state.disposition != LocalWorkDisposition::PendingBlocked &&
            state.disposition != LocalWorkDisposition::PendingEligible &&
            !state.blocking_dependencies.empty())
            return false;
        if (has_attempt &&
            (state.current_attempt->work_id != state.work_id ||
             state.current_attempt->plan_ref.run_id !=
                 state.current_attempt->admitted_at.run_id ||
             state.current_attempt->plan_ref !=
                 state.current_attempt->admitted_at.plan_ref))
            return false;
        for (const auto& dependency : state.blocking_dependencies)
            if (!work_ids.count(dependency)) return false;
    }
    (void)dependencies;
    return state_ids.size() == work.size();
}

// Replay cannot reconstruct the full WorkflowDefinition, so this check is
// deliberately limited to plan-local structural admissibility. Definition
// semantics, authenticity and declared-node compatibility remain admission
// responsibilities of WorkflowIrValidator and the host-owned plan boundary.
bool valid_plan_shape(const std::vector<LogicalWork>& work,
                      const std::vector<LogicalDependency>& dependencies,
                      const std::vector<LogicalWorkId>& entries,
                      const std::vector<LogicalWorkId>& terminals,
                      const std::vector<PlanCycleConstraint>& cycles) {
    if (work.empty() || entries.empty() || terminals.empty()) return false;

    std::set<LogicalWorkId> work_ids;
    for (const auto& item : work)
        if (item.id.empty() || !work_ids.insert(item.id).second) return false;

    auto valid_unique_known_ids = [&work_ids](const auto& values) {
        std::set<LogicalWorkId> seen;
        for (const auto& id : values)
            if (id.empty() || !work_ids.count(id) || !seen.insert(id).second)
                return false;
        return true;
    };
    if (!valid_unique_known_ids(entries) || !valid_unique_known_ids(terminals))
        return false;

    std::map<LogicalWorkId, std::vector<LogicalWorkId>> adjacency;
    std::map<LogicalWorkId, std::vector<LogicalWorkId>> reverse;
    for (const auto& id : work_ids) {
        adjacency.emplace(id, std::vector<LogicalWorkId>{});
        reverse.emplace(id, std::vector<LogicalWorkId>{});
    }
    std::set<LogicalDependencyId> dependency_ids;
    std::set<std::pair<LogicalWorkId, LogicalWorkId>> dependency_endpoints;
    for (const auto& dependency : dependencies) {
        if (dependency.id.empty() || !dependency_ids.insert(dependency.id).second ||
            !work_ids.count(dependency.predecessor) ||
            !work_ids.count(dependency.successor) ||
            !dependency_endpoints
                 .emplace(dependency.predecessor, dependency.successor)
                 .second)
            return false;
        adjacency[dependency.predecessor].push_back(dependency.successor);
        reverse[dependency.successor].push_back(dependency.predecessor);
    }

    auto reachable_from = [](const std::vector<LogicalWorkId>& roots,
                             const auto& graph) {
        std::set<LogicalWorkId> reached;
        std::vector<LogicalWorkId> pending = roots;
        for (std::size_t index = 0; index < pending.size(); ++index) {
            const auto& current = pending[index];
            if (!reached.insert(current).second) continue;
            const auto found = graph.find(current);
            if (found == graph.end()) continue;
            pending.insert(pending.end(), found->second.begin(), found->second.end());
        }
        return reached;
    };
    const auto reachable = reachable_from(entries, adjacency);
    const auto terminal_reachable = reachable_from(terminals, reverse);
    for (const auto& item : work) {
        if (item.required &&
            (reachable.count(item.id) == 0 || terminal_reachable.count(item.id) == 0))
            return false;
    }

    std::set<CycleConstraintId> cycle_ids;
    for (const auto& cycle : cycles) {
        if (cycle.id.empty() || !cycle_ids.insert(cycle.id).second ||
            cycle.members.empty() || cycle.maximum_iterations == 0)
            return false;
        std::set<LogicalWorkId> members;
        for (const auto& member : cycle.members)
            if (member.empty() || !work_ids.count(member) ||
                !members.insert(member).second)
                return false;
    }
    return true;
}

}  // namespace

bool operator==(const CoordinatorWorkAttemptRef& lhs,
                const CoordinatorWorkAttemptRef& rhs) noexcept {
    return lhs.id == rhs.id && lhs.work_id == rhs.work_id &&
           lhs.plan_ref == rhs.plan_ref && lhs.admitted_at == rhs.admitted_at;
}

bool operator!=(const CoordinatorWorkAttemptRef& lhs,
                const CoordinatorWorkAttemptRef& rhs) noexcept {
    return !(lhs == rhs);
}

const char* to_string(LocalWorkDisposition value) noexcept {
    switch (value) {
        case LocalWorkDisposition::PendingEligible: return "pending_eligible";
        case LocalWorkDisposition::PendingBlocked: return "pending_blocked";
        case LocalWorkDisposition::InFlight: return "in_flight";
        case LocalWorkDisposition::CommittedCompleted: return "committed_completed";
        case LocalWorkDisposition::Cancelled: return "cancelled";
        case LocalWorkDisposition::Failed: return "failed";
        case LocalWorkDisposition::Deferred: return "deferred";
        case LocalWorkDisposition::Unknown: return "unknown";
    }
    return "unknown";
}

const char* to_string(CoordinatorOperationDisposition value) noexcept {
    switch (value) {
        case CoordinatorOperationDisposition::Committed: return "committed";
        case CoordinatorOperationDisposition::Stale: return "stale";
        case CoordinatorOperationDisposition::Rejected: return "rejected";
        case CoordinatorOperationDisposition::PublicationConflict:
            return "publication_conflict";
        case CoordinatorOperationDisposition::PublicationFailed:
            return "publication_failed";
        case CoordinatorOperationDisposition::PublicationUnknown:
            return "publication_unknown";
    }
    return "unknown";
}

LocalWorkflowCoordinator::LocalWorkflowCoordinator(
    ExecutionPlanRevision initial_plan,
    CoordinatorPublicationBoundary& publication,
    CoordinatorBounds bounds)
    : m_publication(&publication),
      m_frontier(initial_plan.basis_frontier_ref()),
      m_bounds(bounds) {
    // The admission estimate constructs a temporary state projection and may
    // allocate. Keep it outside any noexcept path and evaluate it once so a
    // constructor failure propagates as an exception instead of terminating.
    const bool initial_bounds_exceeded =
        m_bounds.max_cumulative_projection_bytes == 0 ||
        exceeds_initial_bounds(initial_plan, m_bounds);
    m_invalid_initial_plan = initial_bounds_exceeded;
    m_plan_history.push_back(std::move(initial_plan));
    if (!m_invalid_initial_plan) {
        m_states = initial_states(m_plan_history.back(), nullptr);
        recompute_pending(m_plan_history.back(), m_states);
        m_retained_projection_bytes = saturated_add(
            estimate_projection_bytes(m_frontier, m_states, m_wakeups),
            estimate_internal_capacity_bytes(
                m_records, m_plan_history, m_used_attempts,
                m_used_wakeup_obligations, m_deliveries));
        m_cumulative_projection_bytes = m_retained_projection_bytes;
        m_initial_projection_bytes = m_retained_projection_bytes;
        if (m_retained_projection_bytes >
                m_bounds.max_retained_projection_bytes ||
            m_cumulative_projection_bytes >
                m_bounds.max_cumulative_projection_bytes) {
            m_invalid_initial_plan = true;
            m_states.clear();
            m_retained_projection_bytes = 0;
            m_cumulative_projection_bytes = 0;
            m_initial_projection_bytes = 0;
        }
    }
}

const ExecutionPlanRevision& LocalWorkflowCoordinator::current_plan() const noexcept {
    return m_plan_history.back();
}

const ExecutionFrontierRef& LocalWorkflowCoordinator::current_frontier_ref() const noexcept {
    return m_frontier;
}

ExecutionPlanPreconditions LocalWorkflowCoordinator::observe_preconditions() const {
    return {current_plan().ref(), m_frontier};
}

const CoordinatorWorkState* LocalWorkflowCoordinator::find_work_state(
    const LogicalWorkId& work_id) const noexcept {
    const auto found = std::find_if(m_states.begin(), m_states.end(),
                                  [&work_id](const auto& state) {
                                      return state.work_id == work_id;
                                  });
    return found == m_states.end() ? nullptr : &*found;
}

std::optional<CoordinatorWorkAttemptRef> LocalWorkflowCoordinator::current_attempt(
    const LogicalWorkId& work_id) const {
    const auto* state = find_work_state(work_id);
    return state ? state->current_attempt : std::nullopt;
}

CoordinatorEligibleWork LocalWorkflowCoordinator::eligible_work(std::size_t limit) const {
    CoordinatorEligibleWork result;
    result.observed = observe_preconditions();
    result.is_mutation_blocked = m_invalid_initial_plan || m_publication_in_progress ||
                                 m_uncertain_record.has_value();
    if (result.is_mutation_blocked) return result;
    result.work_ids.reserve(std::min(limit, m_states.size()));
    for (const auto& state : m_states) {
        if (state.disposition != LocalWorkDisposition::PendingEligible) continue;
        if (result.work_ids.size() == limit) {
            result.has_more = true;
            break;
        }
        result.work_ids.push_back(state.work_id);
    }
    return result;
}

const std::vector<CoordinatorWorkState>& LocalWorkflowCoordinator::states() const noexcept {
    return m_states;
}

const std::vector<CoordinatorWakeupObligation>&
LocalWorkflowCoordinator::wakeup_obligations() const noexcept {
    return m_wakeups;
}

const std::vector<CoordinatorTransitionRecord>&
LocalWorkflowCoordinator::committed_records() const noexcept {
    return m_records;
}

std::size_t LocalWorkflowCoordinator::retained_projection_bytes() const noexcept {
    return m_retained_projection_bytes;
}

std::size_t LocalWorkflowCoordinator::cumulative_projection_bytes() const noexcept {
    return m_cumulative_projection_bytes;
}

bool LocalWorkflowCoordinator::publication_uncertain() const noexcept {
    return m_uncertain_record.has_value();
}

const std::optional<CoordinatorTransitionRecord>&
LocalWorkflowCoordinator::uncertain_record() const noexcept {
    return m_uncertain_record;
}

std::optional<CoordinatorOperationResult>
LocalWorkflowCoordinator::stale_or_blocked(
    const ExecutionPlanPreconditions& expected) const {
    CoordinatorOperationResult result;
    result.observed_plan_ref = current_plan().ref();
    result.observed_frontier_ref = m_frontier;
    if (m_invalid_initial_plan) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "initial plan exceeds coordinator work-item bound";
    } else if (m_publication_in_progress) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator publication is already in progress";
    } else if (m_uncertain_record) {
        result.disposition = CoordinatorOperationDisposition::PublicationUnknown;
        result.diagnostic = "publication outcome is unknown; recovery is required";
    } else if (!same_expected(expected, current_plan().ref(), m_frontier)) {
        result.disposition = CoordinatorOperationDisposition::Stale;
        result.diagnostic = "expected plan/frontier reference is stale";
    } else {
        return std::nullopt;
    }
    return result;
}

std::vector<CoordinatorWorkState> LocalWorkflowCoordinator::initial_states(
    const ExecutionPlanRevision& plan,
    const std::vector<CoordinatorWorkState>* predecessor) const {
    // A matching LogicalWorkId is not sufficient evidence for prior-outcome
    // reuse. Until PriorWorkReuseAssessment is represented by this slice, a
    // successor starts pending and never inherits terminal or in-flight state.
    (void)predecessor;
    return fresh_states(plan);
}

void LocalWorkflowCoordinator::recompute_pending(
    const ExecutionPlanRevision& plan,
    std::vector<CoordinatorWorkState>& states) const {
    recompute_pending_for(plan, states);
}

CoordinatorOperationResult LocalWorkflowCoordinator::publish_candidate(
    CoordinatorTransitionRecord record,
    std::size_t pending_history_bytes) {
    CoordinatorOperationResult result;
    result.observed_plan_ref = current_plan().ref();
    result.observed_frontier_ref = m_frontier;
    if (m_publication_in_progress) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator publication is already in progress";
        return result;
    }
    if (m_records.size() >= m_bounds.max_committed_records ||
        record.successor_states.size() > m_bounds.max_work_items ||
        record.successor_dependencies.size() > m_bounds.max_dependency_edges ||
        record.successor_wakeups.size() > m_bounds.max_wakeups) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator bounded profile exhausted";
        return result;
    }
    // Everything that may allocate is completed before the external commit.
    // After `Committed`, installation is limited to noexcept moves/swaps and
    // vector pushes whose capacities are already reserved. Geometric growth
    // avoids forcing a reallocation for every committed transition.
    try {
        reserve_for_append(m_records);
    } catch (...) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator transition storage cannot be reserved";
        return result;
    }
    ExecutionFrontierRef next_frontier;
    std::optional<ExecutionFrontierRef> successor_frontier;
    std::vector<CoordinatorWorkState> next_states;
    std::vector<CoordinatorWakeupObligation> next_wakeups;
    try {
        next_frontier = record.successor_frontier_ref;
        successor_frontier = next_frontier;
        next_states = record.successor_states;
        next_wakeups = record.successor_wakeups;
    } catch (...) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator state staging failed before publication";
        return result;
    }
    // Unknown retains the old live projection; Committed installs the new one.
    // Include record storage and histories installed by callers after commit.
    const auto estimated_projection_bytes = saturated_add(
        saturated_add(estimate_record_projection_bytes(record),
                      std::max(estimate_projection_bytes(next_frontier, next_states,
                                                         next_wakeups),
                               estimate_projection_bytes(m_frontier, m_states,
                                                         m_wakeups))),
        saturated_add(pending_history_bytes,
                      estimate_internal_capacity_bytes(
                          m_records, m_plan_history, m_used_attempts,
                          m_used_wakeup_obligations, m_deliveries)));
    const auto candidate_projection_bytes =
        std::max(estimated_projection_bytes, m_recovery_retained_floor);
    if (m_recovery_retained_floor != 0 &&
        estimated_projection_bytes > m_recovery_retained_floor) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "saved projection charge is below current accounting estimate";
        return result;
    }
    if (candidate_projection_bytes > m_bounds.max_retained_projection_bytes ||
        candidate_projection_bytes >
            m_bounds.max_cumulative_projection_bytes -
                std::min(m_cumulative_projection_bytes,
                         m_bounds.max_cumulative_projection_bytes)) {
        result.disposition = CoordinatorOperationDisposition::Rejected;
        result.diagnostic = "coordinator projection resource budget exhausted";
        return result;
    }
    record.sequence = static_cast<Sequence>(m_records.size() + 1U);
    record.retained_projection_bytes = candidate_projection_bytes;
    record.cumulative_projection_bytes = m_cumulative_projection_bytes + candidate_projection_bytes;
    CoordinatorPublicationResult publication;
    m_publication_in_progress = true;
    try {
        publication = m_publication->publish(record);
    } catch (...) {
        m_publication_in_progress = false;
        // The callback may have committed externally before throwing. Treat
        // the outcome as unknown and retain the exact candidate for recovery.
        m_uncertain_record.emplace(std::move(record));
        result.disposition = CoordinatorOperationDisposition::PublicationUnknown;
        result.diagnostic = "publication boundary threw; recovery is required";
        return result;
    }
    m_publication_in_progress = false;
    switch (publication.disposition) {
        case CoordinatorPublicationDisposition::Committed:
            m_frontier = std::move(next_frontier);
            m_states.swap(next_states);
            m_wakeups.swap(next_wakeups);
            m_records.push_back(std::move(record));
            m_retained_projection_bytes = candidate_projection_bytes;
            m_cumulative_projection_bytes += candidate_projection_bytes;
            result.disposition = CoordinatorOperationDisposition::Committed;
            result.successor_frontier_ref = std::move(successor_frontier);
            result.diagnostic = std::move(publication.diagnostic);
            return result;
        case CoordinatorPublicationDisposition::Conflict:
            result.disposition = CoordinatorOperationDisposition::PublicationConflict;
            result.diagnostic = publication.diagnostic.empty()
                                    ? "publication boundary reported conflict"
                                    : publication.diagnostic;
            return result;
        case CoordinatorPublicationDisposition::Failed:
            result.disposition = CoordinatorOperationDisposition::PublicationFailed;
            result.diagnostic = publication.diagnostic.empty()
                                    ? "publication boundary failed"
                                    : publication.diagnostic;
            return result;
        case CoordinatorPublicationDisposition::Unknown:
            m_uncertain_record.emplace(std::move(record));
            result.disposition = CoordinatorOperationDisposition::PublicationUnknown;
            result.diagnostic = publication.diagnostic.empty()
                                    ? "publication outcome is unknown"
                                    : publication.diagnostic;
            return result;
    }
    result.diagnostic = "invalid publication disposition";
    return result;
}

CoordinatorOperationResult LocalWorkflowCoordinator::begin_work(
    const ExecutionPlanPreconditions& expected,
    const LogicalWorkId& work_id,
    CoordinatorWorkAttemptId attempt_id) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    if (attempt_id.empty()) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "empty work-attempt identity";
        return gate;
    }
    if (contains(m_used_attempts, attempt_id)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "duplicate work-attempt identity";
        return gate;
    }
    if (identity_history_exhausted(m_used_attempts,
                                   m_used_wakeup_obligations, m_deliveries,
                                   m_bounds.max_identity_history)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "work-attempt identity history bound exhausted";
        return gate;
    }
    const auto* state = state_for(m_states, work_id);
    if (!state || state->disposition != LocalWorkDisposition::PendingEligible) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "work is not pending and eligible";
        return gate;
    }
    auto next = m_states;
    auto* mutable_state = state_for(next, work_id);
    Revision next_frontier_revision = 0;
    if (!next_revision(m_frontier.revision, next_frontier_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "frontier revision is exhausted";
        return gate;
    }
    CoordinatorWorkAttemptRef attempt{attempt_id, work_id, current_plan().ref(), m_frontier};
    mutable_state->disposition = LocalWorkDisposition::InFlight;
    mutable_state->current_attempt = attempt;
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::BeginWork;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = current_plan().ref();
    record.successor_frontier_ref = {m_frontier.run_id, m_frontier.plan_ref,
                                     next_frontier_revision};
    record.successor_plan_canonical_bytes = current_plan().canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = m_wakeups;
    record.attempt = attempt;
    record.work_id = work_id;
    set_plan_shape(record, current_plan());
    try {
        reserve_for_append(m_used_attempts);
    } catch (...) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "work-attempt identity storage cannot be reserved";
        return gate;
    }
    auto result = publish_candidate(std::move(record), id_bytes(attempt_id));
    if (result.disposition == CoordinatorOperationDisposition::Committed)
        m_used_attempts.push_back(std::move(attempt_id));
    return result;
}

CoordinatorOperationResult LocalWorkflowCoordinator::resolve_work(
    const ExecutionPlanPreconditions& expected,
    const CoordinatorWorkAttemptRef& attempt,
    LocalWorkResolution resolution) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    if (!known_local_work_resolution(resolution)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "unknown local work resolution rejected";
        return gate;
    }
    const auto* state = state_for(m_states, attempt.work_id);
    if (!state || !state->current_attempt || *state->current_attempt != attempt ||
        state->disposition != LocalWorkDisposition::InFlight) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "late or superseded work result rejected";
        return gate;
    }
    auto next = m_states;
    auto* mutable_state = state_for(next, attempt.work_id);
    Revision next_frontier_revision = 0;
    if (!next_revision(m_frontier.revision, next_frontier_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "frontier revision is exhausted";
        return gate;
    }
    mutable_state->current_attempt.reset();
    mutable_state->disposition = resolution == LocalWorkResolution::CommittedCompleted
                                      ? LocalWorkDisposition::CommittedCompleted
                                  : resolution == LocalWorkResolution::Cancelled
                                      ? LocalWorkDisposition::Cancelled
                                  : resolution == LocalWorkResolution::Failed
                                      ? LocalWorkDisposition::Failed
                                      : LocalWorkDisposition::Unknown;
    recompute_pending(current_plan(), next);
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::ResolveWork;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = current_plan().ref();
    record.successor_frontier_ref = {m_frontier.run_id, m_frontier.plan_ref,
                                     next_frontier_revision};
    record.successor_plan_canonical_bytes = current_plan().canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = m_wakeups;
    record.attempt = attempt;
    record.resolution = resolution;
    set_plan_shape(record, current_plan());
    return publish_candidate(std::move(record));
}

CoordinatorOperationResult LocalWorkflowCoordinator::defer_work(
    const ExecutionPlanPreconditions& expected, const LogicalWorkId& work_id) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    const auto* state = state_for(m_states, work_id);
    if (!state || (state->disposition != LocalWorkDisposition::PendingEligible &&
                   state->disposition != LocalWorkDisposition::PendingBlocked)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "only pending work may be deferred";
        return gate;
    }
    auto next = m_states;
    state_for(next, work_id)->disposition = LocalWorkDisposition::Deferred;
    Revision next_frontier_revision = 0;
    if (!next_revision(m_frontier.revision, next_frontier_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "frontier revision is exhausted";
        return gate;
    }
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::DeferWork;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = current_plan().ref();
    record.successor_frontier_ref = {m_frontier.run_id, m_frontier.plan_ref,
                                     next_frontier_revision};
    record.successor_plan_canonical_bytes = current_plan().canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = m_wakeups;
    record.work_id = work_id;
    set_plan_shape(record, current_plan());
    return publish_candidate(std::move(record));
}

CoordinatorOperationResult LocalWorkflowCoordinator::register_wakeup(
    const ExecutionPlanPreconditions& expected,
    CoordinatorWakeupObligation obligation) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    if (obligation.id.empty() || obligation.work_id.empty() || obligation.generation == 0) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "invalid wakeup obligation";
        return gate;
    }
    if (contains(m_used_wakeup_obligations, obligation.id)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup obligation identity was already used";
        return gate;
    }
    if (identity_history_exhausted(m_used_attempts,
                                   m_used_wakeup_obligations, m_deliveries,
                                   m_bounds.max_identity_history)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup-obligation identity history bound exhausted";
        return gate;
    }
    if (std::find_if(m_wakeups.begin(), m_wakeups.end(),
                     [&obligation](const auto& value) { return value.id == obligation.id; }) !=
        m_wakeups.end()) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "duplicate wakeup obligation";
        return gate;
    }
    auto next = m_states;
    recompute_pending(current_plan(), next);
    const auto* state = state_for(next, obligation.work_id);
    if (!state || state->disposition != LocalWorkDisposition::PendingBlocked) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup requires currently blocked work";
        return gate;
    }
    auto wakeups = m_wakeups;
    wakeups.push_back(obligation);
    Revision next_frontier_revision = 0;
    if (!next_revision(m_frontier.revision, next_frontier_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "frontier revision is exhausted";
        return gate;
    }
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::RegisterWakeup;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = current_plan().ref();
    record.successor_frontier_ref = {m_frontier.run_id, m_frontier.plan_ref,
                                     next_frontier_revision};
    record.successor_plan_canonical_bytes = current_plan().canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = std::move(wakeups);
    record.wakeup_obligation = obligation;
    set_plan_shape(record, current_plan());
    try {
        reserve_for_append(m_used_wakeup_obligations);
    } catch (...) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup-obligation identity storage cannot be reserved";
        return gate;
    }
    auto result = publish_candidate(std::move(record), id_bytes(obligation.id));
    if (result.disposition == CoordinatorOperationDisposition::Committed)
        m_used_wakeup_obligations.push_back(std::move(obligation.id));
    return result;
}

CoordinatorOperationResult LocalWorkflowCoordinator::deliver_wakeup(
    const ExecutionPlanPreconditions& expected,
    const WakeupObligationId& obligation_id,
    Revision generation,
    WakeupDeliveryId delivery_id) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    if (delivery_id.empty() || contains(m_deliveries, delivery_id)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "duplicate wakeup delivery";
        return gate;
    }
    if (identity_history_exhausted(m_used_attempts,
                                   m_used_wakeup_obligations, m_deliveries,
                                   m_bounds.max_identity_history)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup-delivery identity history bound exhausted";
        return gate;
    }
    const auto found = std::find_if(m_wakeups.begin(), m_wakeups.end(),
                                    [&obligation_id](const auto& value) {
                                        return value.id == obligation_id;
                                    });
    if (found == m_wakeups.end() || found->generation != generation) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "stale wakeup generation";
        return gate;
    }
    auto wakeups = m_wakeups;
    wakeups.erase(std::remove_if(wakeups.begin(), wakeups.end(),
                                 [&obligation_id](const auto& value) {
                                     return value.id == obligation_id;
                                 }),
                  wakeups.end());
    auto next = m_states;
    recompute_pending(current_plan(), next);
    Revision next_frontier_revision = 0;
    if (!next_revision(m_frontier.revision, next_frontier_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "frontier revision is exhausted";
        return gate;
    }
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::DeliverWakeup;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = current_plan().ref();
    record.successor_frontier_ref = {m_frontier.run_id, m_frontier.plan_ref,
                                     next_frontier_revision};
    record.successor_plan_canonical_bytes = current_plan().canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = std::move(wakeups);
    record.wakeup_obligation_id = obligation_id;
    record.wakeup_generation = generation;
    record.wakeup_delivery_id = delivery_id;
    set_plan_shape(record, current_plan());
    try {
        reserve_for_append(m_deliveries);
    } catch (...) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "wakeup-delivery identity storage cannot be reserved";
        return gate;
    }
    auto result = publish_candidate(std::move(record), id_bytes(delivery_id));
    if (result.disposition == CoordinatorOperationDisposition::Committed)
        m_deliveries.push_back(std::move(delivery_id));
    return result;
}

CoordinatorOperationResult LocalWorkflowCoordinator::publish_successor_plan(
    const ExecutionPlanPreconditions& expected,
    ExecutionPlanRevision successor_plan,
    CoordinatorPlanAdmission admission) {
    if (const auto blocked = stale_or_blocked(expected)) return *blocked;
    CoordinatorOperationResult gate;
    gate.observed_plan_ref = current_plan().ref();
    gate.observed_frontier_ref = m_frontier;
    Revision next_plan_revision = 0;
    if (!next_revision(current_plan().ref().revision, next_plan_revision)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "plan revision is exhausted";
        return gate;
    }
    if (successor_plan.predecessor_plan_ref() != std::optional<ExecutionPlanRef>{current_plan().ref()} ||
        successor_plan.basis_frontier_ref() != m_frontier ||
        successor_plan.ref().run_id != current_plan().ref().run_id ||
        successor_plan.ref().plan_id != current_plan().ref().plan_id ||
        successor_plan.ref().revision != next_plan_revision) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor plan is not based on current plan/frontier";
        return gate;
    }
    if (successor_plan.definition_ref() != current_plan().definition_ref()) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor plan changes immutable workflow definition";
        return gate;
    }
    if (!valid_plan_shape(successor_plan.work(), successor_plan.dependencies(),
                          successor_plan.entry_work(), successor_plan.terminal_work(),
                          successor_plan.cycle_constraints())) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor plan has invalid local structural shape";
        return gate;
    }
    if (!m_wakeups.empty()) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor adaptation with active wakeup obligations is unsupported";
        return gate;
    }
    for (const auto& state : m_states) {
        if (state.disposition == LocalWorkDisposition::InFlight ||
            state.disposition == LocalWorkDisposition::Unknown) {
            gate.disposition = CoordinatorOperationDisposition::Rejected;
            gate.diagnostic = "successor adaptation requires disposition of active or unknown work";
            return gate;
        }
        if (state.disposition == LocalWorkDisposition::CommittedCompleted &&
            contains_work(successor_plan.work(), state.work_id)) {
            gate.disposition = CoordinatorOperationDisposition::Rejected;
            gate.diagnostic =
                "successor reintroduces completed work without prior-outcome assessment";
            return gate;
        }
    }
    if (!admission.accepted || admission.decision_id.empty() ||
        admission.policy_revision.empty() || admission.evidence_digest.empty() ||
        !admission.successor_plan_digest.valid() ||
        !admission.expected_predecessor_plan_ref ||
        !admission.expected_predecessor_frontier_ref ||
        !admission.successor_plan_ref ||
        *admission.expected_predecessor_plan_ref != current_plan().ref() ||
        *admission.expected_predecessor_frontier_ref != m_frontier ||
        *admission.successor_plan_ref != successor_plan.ref()) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor plan lacks host admission bound to exact identities";
        return gate;
    }
    const auto expected_digest = digest_plan_bytes(successor_plan.canonical_bytes());
    if (!expected_digest ||
        !same_digest(*expected_digest, admission.successor_plan_digest)) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "successor plan admission is not bound to canonical content";
        return gate;
    }
    auto next = initial_states(successor_plan, &m_states);
    recompute_pending(successor_plan, next);
    CoordinatorTransitionRecord record;
    record.kind = CoordinatorTransitionKind::PublishSuccessorPlan;
    record.predecessor_plan_ref = current_plan().ref();
    record.predecessor_frontier_ref = m_frontier;
    record.successor_plan_ref = successor_plan.ref();
    record.successor_frontier_ref = {m_frontier.run_id, successor_plan.ref(), 0};
    record.successor_plan_canonical_bytes = successor_plan.canonical_bytes();
    record.successor_states = std::move(next);
    record.successor_wakeups = {};
    record.plan_admission = std::move(admission);
    set_plan_shape(record, successor_plan);
    try {
        reserve_for_append(m_plan_history);
    } catch (...) {
        gate.disposition = CoordinatorOperationDisposition::Rejected;
        gate.diagnostic = "plan history storage cannot be reserved";
        return gate;
    }
    auto result = publish_candidate(std::move(record),
                                    estimate_plan_bytes(successor_plan));
    if (result.disposition == CoordinatorOperationDisposition::Committed) {
        m_plan_history.push_back(std::move(successor_plan));
    }
    return result;
}

CoordinatorReplayResult LocalWorkflowCoordinator::replay(
    const ExecutionPlanRevision& initial_plan,
    const std::vector<CoordinatorTransitionRecord>& committed_records) {
    CoordinatorReplayResult result;
    CoordinatorReplayProjection projection;
    projection.plan_ref = initial_plan.ref();
    projection.frontier_ref = initial_plan.basis_frontier_ref();
    projection.definition_ref = initial_plan.definition_ref();
    projection.plan_canonical_bytes = initial_plan.canonical_bytes();
    projection.work = initial_plan.work();
    projection.dependencies = initial_plan.dependencies();
    projection.states = fresh_states(initial_plan);
    recompute_pending_for(initial_plan, projection.states);
    if (!valid_plan_shape(initial_plan.work(), initial_plan.dependencies(),
                          initial_plan.entry_work(), initial_plan.terminal_work(),
                          initial_plan.cycle_constraints()) ||
        !valid_state_shape(projection.work, projection.dependencies,
                           projection.states)) {
        result.diagnostic = "initial coordinator projection is invalid";
        return result;
    }
    Sequence expected_sequence = 1;
    std::set<CoordinatorWorkAttemptId> seen_attempts;
    std::set<WakeupObligationId> seen_wakeup_obligations;
    std::set<WakeupDeliveryId> seen_deliveries;
    for (const auto& record : committed_records) {
        if (!known_transition_kind(record.kind)) {
            result.diagnostic = "transition record kind is unknown";
            return result;
        }
        if (has_unexpected_transition_fields(record)) {
            result.diagnostic = "transition record contains unexpected metadata";
            return result;
        }
        if (record.sequence != expected_sequence) {
            result.diagnostic = "transition record sequence is not contiguous";
            return result;
        }
        if (record.predecessor_plan_ref != projection.plan_ref ||
            record.predecessor_frontier_ref != projection.frontier_ref ||
            record.successor_definition_ref != projection.definition_ref ||
            (record.successor_work.empty() && !projection.work.empty())) {
            result.diagnostic = "transition record chain is not contiguous";
            return result;
        }

        const bool successor_plan =
            record.kind == CoordinatorTransitionKind::PublishSuccessorPlan;
        if (!successor_plan &&
            (record.successor_plan_ref != record.predecessor_plan_ref ||
             record.successor_plan_canonical_bytes != projection.plan_canonical_bytes ||
             record.successor_frontier_ref.plan_ref != record.successor_plan_ref ||
             record.successor_frontier_ref.run_id != record.predecessor_frontier_ref.run_id ||
             record.predecessor_frontier_ref.revision ==
                 std::numeric_limits<Revision>::max() ||
             record.successor_frontier_ref.revision !=
                 record.predecessor_frontier_ref.revision + 1U)) {
            result.diagnostic = "invalid local frontier revision progression";
            return result;
        }
        if (successor_plan &&
            (record.successor_plan_ref.run_id != record.predecessor_plan_ref.run_id ||
             record.successor_plan_ref.plan_id != record.predecessor_plan_ref.plan_id ||
             record.predecessor_plan_ref.revision ==
                 std::numeric_limits<Revision>::max() ||
             record.successor_plan_ref.revision !=
                 record.predecessor_plan_ref.revision + 1U ||
             record.successor_frontier_ref.run_id != record.successor_plan_ref.run_id ||
             record.successor_frontier_ref.plan_ref != record.successor_plan_ref ||
             record.successor_frontier_ref.revision != 0 ||
             record.successor_predecessor_plan_ref != record.predecessor_plan_ref ||
             record.successor_plan_basis_frontier_ref !=
                 record.predecessor_frontier_ref)) {
            result.diagnostic = "invalid successor plan revision progression";
            return result;
        }

        if (!same_plan_identity(record)) {
            result.diagnostic = "transition plan canonical identity does not match its shape";
            return result;
        }

        if (!successor_plan &&
            (!same_work_vector(record.successor_work, projection.work) ||
             !same_dependency_vector(record.successor_dependencies,
                                      projection.dependencies))) {
            result.diagnostic = "non-plan transition changed plan shape";
            return result;
        }
        if (successor_plan &&
            (!record.plan_admission || !record.plan_admission->accepted ||
             record.plan_admission->decision_id.empty() ||
             record.plan_admission->policy_revision.empty() ||
             record.plan_admission->evidence_digest.empty() ||
             !record.plan_admission->successor_plan_digest.valid() ||
             !record.plan_admission->expected_predecessor_plan_ref ||
             !record.plan_admission->expected_predecessor_frontier_ref ||
             !record.plan_admission->successor_plan_ref ||
             *record.plan_admission->expected_predecessor_plan_ref !=
                 record.predecessor_plan_ref ||
             *record.plan_admission->expected_predecessor_frontier_ref !=
                 record.predecessor_frontier_ref ||
             *record.plan_admission->successor_plan_ref !=
                 record.successor_plan_ref)) {
            result.diagnostic = "successor plan lacks adaptive-admission evidence";
            return result;
        }
        if (successor_plan) {
            const auto digest =
                digest_plan_bytes(record.successor_plan_canonical_bytes);
            if (!digest ||
                !same_digest(*digest,
                             record.plan_admission->successor_plan_digest)) {
                result.diagnostic =
                    "successor plan admission is not bound to canonical content";
                return result;
            }
        }

        std::vector<CoordinatorWorkState> expected_states = projection.states;
        std::vector<CoordinatorWakeupObligation> expected_wakeups =
            projection.wakeups;
        if (successor_plan) {
            if (!valid_plan_shape(record.successor_work,
                                  record.successor_dependencies,
                                  record.successor_entry_work,
                                  record.successor_terminal_work,
                                  record.successor_cycle_constraints)) {
                result.diagnostic = "successor plan has invalid local structural shape";
                return result;
            }
            for (const auto& state : projection.states) {
                if (state.disposition == LocalWorkDisposition::InFlight ||
                    state.disposition == LocalWorkDisposition::Unknown) {
                    result.diagnostic =
                        "successor replay hides unresolved predecessor work";
                    return result;
                }
                if (state.disposition == LocalWorkDisposition::CommittedCompleted &&
                    contains_work(record.successor_work, state.work_id)) {
                    result.diagnostic =
                        "successor replay reintroduces completed work without prior-outcome assessment";
                    return result;
                }
            }
            if (!projection.wakeups.empty()) {
                result.diagnostic =
                    "successor replay hides outstanding wakeup obligations";
                return result;
            }
            expected_states.clear();
            for (const auto& item : record.successor_work)
                expected_states.push_back({item.id,
                                           LocalWorkDisposition::PendingBlocked,
                                           std::nullopt, {}});
            // Recompute against a small shape adapter only after validating the
            // recorded dependency endpoints below.
            for (const auto& dependency : record.successor_dependencies) {
                if (!contains_work(record.successor_work, dependency.predecessor) ||
                    !contains_work(record.successor_work, dependency.successor)) {
                    result.diagnostic = "successor dependency references unknown work";
                    return result;
                }
            }
        } else {
            switch (record.kind) {
                case CoordinatorTransitionKind::BeginWork: {
                    if (!record.attempt) {
                        result.diagnostic = "begin transition lacks attempt binding";
                        return result;
                    }
                    if (record.attempt->admitted_at != record.predecessor_frontier_ref ||
                        record.attempt->plan_ref != record.predecessor_plan_ref) {
                        result.diagnostic = "begin attempt is not bound to predecessor frontier";
                        return result;
                    }
                    auto* state = state_for(expected_states, record.attempt->work_id);
                    if (!state || state->disposition != LocalWorkDisposition::PendingEligible ||
                        !record.work_id || *record.work_id != record.attempt->work_id) {
                        result.diagnostic = "invalid begin transition binding";
                        return result;
                    }
                    if (record.attempt->id.empty() ||
                        !seen_attempts.insert(record.attempt->id).second) {
                        result.diagnostic = "work-attempt identity is reused";
                        return result;
                    }
                    state->disposition = LocalWorkDisposition::InFlight;
                    state->current_attempt = record.attempt;
                    break;
                }
                case CoordinatorTransitionKind::ResolveWork: {
                    if (!record.attempt || !record.resolution) {
                        result.diagnostic = "resolve transition lacks resolution binding";
                        return result;
                    }
                    if (!known_local_work_resolution(*record.resolution)) {
                        result.diagnostic = "resolve transition has an unknown resolution";
                        return result;
                    }
                    auto* state = state_for(expected_states, record.attempt->work_id);
                    if (!state || !state->current_attempt ||
                        *state->current_attempt != *record.attempt ||
                        state->disposition != LocalWorkDisposition::InFlight) {
                        result.diagnostic = "invalid resolve transition binding";
                        return result;
                    }
                    state->current_attempt.reset();
                    state->disposition =
                        *record.resolution == LocalWorkResolution::CommittedCompleted
                            ? LocalWorkDisposition::CommittedCompleted
                        : *record.resolution == LocalWorkResolution::Cancelled
                            ? LocalWorkDisposition::Cancelled
                        : *record.resolution == LocalWorkResolution::Failed
                            ? LocalWorkDisposition::Failed
                            : LocalWorkDisposition::Unknown;
                    break;
                }
                case CoordinatorTransitionKind::DeferWork: {
                    if (!record.work_id) {
                        result.diagnostic = "defer transition lacks work identity";
                        return result;
                    }
                    auto* state = state_for(expected_states, *record.work_id);
                    if (!state || (state->disposition != LocalWorkDisposition::PendingEligible &&
                                   state->disposition != LocalWorkDisposition::PendingBlocked)) {
                        result.diagnostic = "invalid defer transition binding";
                        return result;
                    }
                    state->disposition = LocalWorkDisposition::Deferred;
                    break;
                }
                case CoordinatorTransitionKind::RegisterWakeup: {
                    if (!record.wakeup_obligation ||
                        record.wakeup_obligation->id.empty() ||
                        record.wakeup_obligation->work_id.empty() ||
                        record.wakeup_obligation->generation == 0 ||
                        std::find_if(expected_wakeups.begin(), expected_wakeups.end(),
                                     [&](const auto& item) {
                                         return item.id == record.wakeup_obligation->id;
                                     }) != expected_wakeups.end() ||
                        !seen_wakeup_obligations
                             .insert(record.wakeup_obligation->id)
                             .second) {
                        result.diagnostic = "invalid wakeup registration";
                        return result;
                    }
                    const auto* state = state_for(expected_states,
                                                  record.wakeup_obligation->work_id);
                    if (!state || state->disposition != LocalWorkDisposition::PendingBlocked) {
                        result.diagnostic = "wakeup registration was not blocked";
                        return result;
                    }
                    expected_wakeups.push_back(*record.wakeup_obligation);
                    break;
                }
                case CoordinatorTransitionKind::DeliverWakeup: {
                    if (!record.wakeup_obligation_id || !record.wakeup_generation ||
                        !record.wakeup_delivery_id || record.wakeup_obligation_id->empty() ||
                        *record.wakeup_generation == 0) {
                        result.diagnostic = "invalid wakeup delivery metadata";
                        return result;
                    }
                    const auto found = std::find_if(
                        expected_wakeups.begin(), expected_wakeups.end(),
                        [&](const auto& item) {
                            return item.id == *record.wakeup_obligation_id &&
                                   item.generation == *record.wakeup_generation;
                        });
                    if (found == expected_wakeups.end()) {
                        result.diagnostic = "wakeup delivery is stale";
                        return result;
                    }
                    if (record.wakeup_delivery_id->empty() ||
                        !seen_deliveries.insert(*record.wakeup_delivery_id).second) {
                        result.diagnostic = "wakeup delivery identity is reused";
                        return result;
                    }
                    expected_wakeups.erase(found);
                    break;
                }
                case CoordinatorTransitionKind::PublishSuccessorPlan:
                    result.diagnostic = "invalid transition dispatch";
                    return result;
            }
        }
        recompute_pending_for_shape(record.successor_work,
                                    record.successor_dependencies,
                                    expected_states);
        if (!valid_state_shape(record.successor_work, record.successor_dependencies,
                               record.successor_states) ||
            !same_states(expected_states, record.successor_states) ||
            !same_wakeups(expected_wakeups, record.successor_wakeups)) {
            result.diagnostic = "transition projection does not match its operation";
            return result;
        }
        projection.plan_ref = record.successor_plan_ref;
        projection.frontier_ref = record.successor_frontier_ref;
        projection.definition_ref = record.successor_definition_ref;
        projection.plan_canonical_bytes = record.successor_plan_canonical_bytes;
        projection.work = record.successor_work;
        projection.dependencies = record.successor_dependencies;
        projection.states = record.successor_states;
        projection.wakeups = record.successor_wakeups;
        ++expected_sequence;
    }
    result.value = std::move(projection);
    return result;
}

}  // namespace adelia::workflow
