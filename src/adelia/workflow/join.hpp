#pragma once

#include "ir.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace adelia::workflow {

struct JoinScopeIdTag;
using JoinScopeId = StrongId<JoinScopeIdTag>;

/// \brief The first join profile has one fixed, exact-membership release policy.
enum class JoinReleasePolicy {
    AllRequired,
};

/// \brief Terminal disposition observed for one logical member.
enum class JoinMemberDisposition {
    Pending,
    Completed,
    Failed,
    Cancelled,
    Unknown,
    SkippedByPolicy,
};

/// \brief Release state derived from the exact member projection.
enum class JoinReleaseDisposition {
    Waiting,
    Released,
};

/// \brief Outcome classification retained when release is not equivalent to success.
enum class JoinOutcomeDisposition {
    Complete,
    Indeterminate,
};

/// \brief J0 completion rule: every required member must be terminal, but not all must succeed.
enum class JoinCompletionPolicy {
    TerminalAny,
};

/// \brief Stable join identity, pinned to one plan revision and fixed epoch.
struct JoinScopeRef final {
    JoinScopeId id;
    ExecutionPlanRef plan_ref;
    ExecutionFrontierRef basis_frontier_ref; ///< Fixed frontier snapshot whose observations this J0 scope admits.
    Revision epoch{0};
};

/// \brief Exact declared membership for the bounded J0 profile.
struct JoinMember final {
    LogicalWorkId work_id;
    bool required{true};
};

/// \brief One frontier-derived observation; physical arrival order is not retained.
struct JoinMemberObservation final {
    LogicalWorkId work_id;
    JoinMemberDisposition disposition{JoinMemberDisposition::Pending};
};

/// \brief One explicitly identified batch of observations from a single frontier snapshot.
struct JoinObservationBatch final {
    ExecutionFrontierRef source_frontier;
    Revision epoch{0};
    std::vector<JoinMemberObservation> observations;
};

/// \brief Self-contained member projection, including required/optional classification.
struct JoinMemberProjection final {
    LogicalWorkId work_id;
    bool required{true};
    JoinMemberDisposition disposition{JoinMemberDisposition::Pending};
};

/// \brief Bounds for the first deterministic-local join profile.
struct JoinBounds final {
    std::size_t max_members{1024};
};

/// \brief Canonically ordered projection derived from a single frontier reference.
struct JoinProjection final {
    JoinScopeRef scope;
    ExecutionFrontierRef observed_frontier;
    JoinReleasePolicy release_policy{JoinReleasePolicy::AllRequired};
    JoinCompletionPolicy completion_policy{JoinCompletionPolicy::TerminalAny};
    JoinReleaseDisposition release{JoinReleaseDisposition::Waiting};
    JoinOutcomeDisposition outcome{JoinOutcomeDisposition::Indeterminate};
    std::vector<JoinMemberProjection> members;
};

/// \brief Pure join projection or a diagnostic explaining invalid input.
struct JoinEvaluationResult final {
    std::optional<JoinProjection> value;
    std::string diagnostic;

    explicit operator bool() const noexcept { return value.has_value(); }
};

/// \brief Pure evaluator for the bounded A8 Join J0 profile.
///
/// J0 accepts an exact declared member set, a fixed epoch, one pinned frontier
/// snapshot and `AllRequired` with `TerminalAny` completion. A batch carries one
/// source frontier identity; the evaluator rejects a different plan, revision,
/// run or epoch before allocating the projection. The identity check is not
/// provenance or authenticity proof for each observation: an integrated
/// coordinator/host adapter must construct batches from its trusted frontier
/// snapshot, and arbitrary providers or model output must not inject release
/// observations directly. Failed, cancelled or unknown required members may
/// release the join with an `Indeterminate` outcome; required
/// `SkippedByPolicy` is not admitted by J0. This is not goal success.
/// The evaluator owns no scheduling, provider calls, authority, effects,
/// aggregation or durable recovery. A missing observation remains `Pending`.
class JoinEvaluator final {
public:
    /// \brief Own the fixed scope, exact member set and bounded J0 policies.
    JoinEvaluator(JoinScopeRef scope, std::vector<JoinMember> members,
                  JoinReleasePolicy policy = JoinReleasePolicy::AllRequired,
                  JoinCompletionPolicy completion =
                      JoinCompletionPolicy::TerminalAny,
                  JoinBounds bounds = {});

    /// \brief Validate one pinned frontier batch and derive release without side effects.
    JoinEvaluationResult evaluate(const JoinObservationBatch& batch) const;

    const JoinScopeRef& scope() const noexcept { return m_scope; }
    const std::vector<JoinMember>& members() const noexcept { return m_members; }
    JoinReleasePolicy policy() const noexcept { return m_policy; }
    JoinCompletionPolicy completion_policy() const noexcept {
        return m_completion;
    }
    const JoinBounds& bounds() const noexcept { return m_bounds; }

private:
    JoinScopeRef m_scope;
    std::vector<JoinMember> m_members;
    JoinReleasePolicy m_policy;
    JoinCompletionPolicy m_completion;
    JoinBounds m_bounds;
};

}  // namespace adelia::workflow
