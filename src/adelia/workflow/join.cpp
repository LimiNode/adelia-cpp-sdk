#include "join.hpp"

#include <algorithm>

namespace adelia::workflow {

namespace {

bool terminal(JoinMemberDisposition disposition) noexcept {
    switch (disposition) {
        case JoinMemberDisposition::Pending:
            return false;
        case JoinMemberDisposition::Completed:
        case JoinMemberDisposition::Failed:
        case JoinMemberDisposition::Cancelled:
        case JoinMemberDisposition::Unknown:
        case JoinMemberDisposition::SkippedByPolicy:
            return true;
    }
    return false;
}

bool valid_disposition(JoinMemberDisposition disposition) noexcept {
    switch (disposition) {
        case JoinMemberDisposition::Pending:
        case JoinMemberDisposition::Completed:
        case JoinMemberDisposition::Failed:
        case JoinMemberDisposition::Cancelled:
        case JoinMemberDisposition::Unknown:
        case JoinMemberDisposition::SkippedByPolicy:
            return true;
    }
    return false;
}

}  // namespace

JoinEvaluator::JoinEvaluator(JoinScopeRef scope, std::vector<JoinMember> members,
                             JoinReleasePolicy policy,
                             JoinCompletionPolicy completion, JoinBounds bounds)
    : m_scope(std::move(scope)),
      m_members(std::move(members)),
      m_policy(policy),
      m_completion(completion),
      m_bounds(bounds) {
    std::sort(m_members.begin(), m_members.end(),
              [](const JoinMember& lhs, const JoinMember& rhs) {
                  return lhs.work_id < rhs.work_id;
              });
}

JoinEvaluationResult JoinEvaluator::evaluate(
    const JoinObservationBatch& batch) const {
    if (m_scope.id.empty()) return {std::nullopt, "join scope id is empty"};
    if (m_scope.epoch == 0) return {std::nullopt, "join epoch must be non-zero"};
    if (m_scope.plan_ref.run_id.empty() || m_scope.plan_ref.plan_id.empty())
        return {std::nullopt, "join plan identity is incomplete"};
    if (m_scope.basis_frontier_ref.run_id.empty() ||
        m_scope.basis_frontier_ref.plan_ref.run_id.empty() ||
        m_scope.basis_frontier_ref.plan_ref.plan_id.empty())
        return {std::nullopt, "join basis frontier identity is incomplete"};
    if (m_scope.basis_frontier_ref.plan_ref != m_scope.plan_ref ||
        m_scope.basis_frontier_ref.run_id != m_scope.plan_ref.run_id)
        return {std::nullopt, "join basis frontier belongs to a different plan"};
    if (m_scope.basis_frontier_ref.revision == 0)
        return {std::nullopt, "join basis frontier revision must be non-zero"};
    if (m_members.empty())
        return {std::nullopt, "join membership must not be empty"};
    if (m_members.size() > m_bounds.max_members)
        return {std::nullopt, "join membership exceeds configured bound"};
    if (batch.observations.size() > m_members.size())
        return {std::nullopt, "observation batch exceeds declared membership"};
    if (batch.source_frontier != m_scope.basis_frontier_ref)
        return {std::nullopt, "observation batch belongs to a different frontier"};
    if (batch.epoch == 0 || batch.epoch != m_scope.epoch)
        return {std::nullopt, "observation batch belongs to a different join epoch"};
    if (m_policy != JoinReleasePolicy::AllRequired)
        return {std::nullopt, "unsupported join release policy"};
    if (m_completion != JoinCompletionPolicy::TerminalAny)
        return {std::nullopt, "unsupported join completion policy"};

    bool has_required_member = false;
    for (const auto& member : m_members) {
        if (member.required) has_required_member = true;
    }
    if (!has_required_member)
        return {std::nullopt, "AllRequired join needs a required member"};
    for (std::size_t i = 1; i < m_members.size(); ++i) {
        if (m_members[i - 1].work_id == m_members[i].work_id)
            return {std::nullopt, "join membership contains duplicate work id"};
    }
    for (const auto& member : m_members) {
        if (member.work_id.empty())
            return {std::nullopt, "join membership contains empty work id"};
    }

    JoinProjection projection{m_scope,
                              batch.source_frontier,
                              m_policy,
                              m_completion,
                              JoinReleaseDisposition::Waiting,
                              JoinOutcomeDisposition::Indeterminate,
                              {}};
    projection.members.reserve(m_members.size());
    std::vector<bool> observed(m_members.size(), false);
    for (const auto& member : m_members)
        projection.members.push_back(
            {member.work_id, member.required, JoinMemberDisposition::Pending});

    for (const auto& observation : batch.observations) {
        if (!valid_disposition(observation.disposition))
            return {std::nullopt, "observation has an unknown member disposition"};
        const auto found = std::lower_bound(
            m_members.begin(), m_members.end(), observation.work_id,
            [](const JoinMember& member, const LogicalWorkId& id) {
                return member.work_id < id;
            });
        if (found == m_members.end() || found->work_id != observation.work_id)
            return {std::nullopt, "observation is outside declared membership"};
        const auto index = static_cast<std::size_t>(found - m_members.begin());
        if (observed[index])
            return {std::nullopt, "duplicate observation for join member"};
        if (m_members[index].required &&
            observation.disposition == JoinMemberDisposition::SkippedByPolicy)
            return {std::nullopt, "required member cannot be skipped by policy"};
        observed[index] = true;
        projection.members[index].disposition = observation.disposition;
    }

    bool all_required_terminal = true;
    for (std::size_t i = 0; i < m_members.size(); ++i) {
        if (m_members[i].required && !terminal(projection.members[i].disposition)) {
            all_required_terminal = false;
            break;
        }
    }
    if (all_required_terminal) {
        projection.release = JoinReleaseDisposition::Released;
        projection.outcome = JoinOutcomeDisposition::Complete;
        for (std::size_t i = 0; i < m_members.size(); ++i) {
            if (m_members[i].required &&
                projection.members[i].disposition !=
                    JoinMemberDisposition::Completed) {
                projection.outcome = JoinOutcomeDisposition::Indeterminate;
                break;
            }
        }
    }
    return {std::move(projection), {}};
}

}  // namespace adelia::workflow
