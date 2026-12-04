#include "test.hpp"

#include <adelia/workflow/join.hpp>

using namespace adelia;
using namespace adelia::workflow;

namespace {

JoinScopeRef scope() {
    const ExecutionPlanRef plan{{WorkflowRunId{"run-1"}},
                                {ExecutionPlanId{"plan-1"}}, 2};
    return {JoinScopeId{"join-1"}, plan,
            {plan.run_id, plan, 11}, 7};
}

ExecutionFrontierRef frontier() { return scope().basis_frontier_ref; }

JoinObservationBatch batch(
    std::initializer_list<JoinMemberObservation> observations,
    Revision epoch = 7,
    ExecutionFrontierRef source = frontier()) {
    return {source, epoch, observations};
}

}  // namespace

TEST_CASE("A8 J0 releases exact required membership in canonical order") {
    JoinEvaluator evaluator(
        scope(),
        {{LogicalWorkId{"work-b"}, true},
         {LogicalWorkId{"work-a"}, true},
         {LogicalWorkId{"optional"}, false}});

    const auto result = evaluator.evaluate(
        batch({{LogicalWorkId{"work-b"}, JoinMemberDisposition::Completed},
               {LogicalWorkId{"work-a"}, JoinMemberDisposition::Completed}}));
    REQUIRE(result);
    REQUIRE(result.value->release == JoinReleaseDisposition::Released);
    REQUIRE(result.value->outcome == JoinOutcomeDisposition::Complete);
    REQUIRE(result.value->observed_frontier == frontier());
    REQUIRE(result.value->members.size() == 3);
    REQUIRE(result.value->members[0].work_id == LogicalWorkId{"optional"});
    REQUIRE(!result.value->members[0].required);
    REQUIRE(result.value->members[1].work_id == LogicalWorkId{"work-a"});
    REQUIRE(result.value->members[2].work_id == LogicalWorkId{"work-b"});
}

TEST_CASE("A8 J0 preserves canonical projection independent of observation order") {
    JoinEvaluator evaluator(
        scope(), {{LogicalWorkId{"work-b"}, true}, {LogicalWorkId{"work-a"}, true}});
    const auto first = evaluator.evaluate(
        batch({{LogicalWorkId{"work-b"}, JoinMemberDisposition::Completed},
               {LogicalWorkId{"work-a"}, JoinMemberDisposition::Failed}}));
    const auto second = evaluator.evaluate(
        batch({{LogicalWorkId{"work-a"}, JoinMemberDisposition::Failed},
               {LogicalWorkId{"work-b"}, JoinMemberDisposition::Completed}}));
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(first.value->members[0].work_id == second.value->members[0].work_id);
    REQUIRE(first.value->members[0].disposition ==
            second.value->members[0].disposition);
    REQUIRE(first.value->members[1].work_id == second.value->members[1].work_id);
    REQUIRE(first.value->members[1].disposition ==
            second.value->members[1].disposition);
}

TEST_CASE("A8 J0 releases terminal non-success with indeterminate outcome") {
    for (const auto disposition : {JoinMemberDisposition::Failed,
                                   JoinMemberDisposition::Cancelled,
                                   JoinMemberDisposition::Unknown}) {
        JoinEvaluator evaluator(
            scope(), {{LogicalWorkId{"required"}, true}});
        const auto result = evaluator.evaluate(
            batch({{LogicalWorkId{"required"}, disposition}}));
        REQUIRE(result);
        REQUIRE(result.value->release == JoinReleaseDisposition::Released);
        REQUIRE(result.value->outcome == JoinOutcomeDisposition::Indeterminate);
    }
}

TEST_CASE("A8 J0 leaves missing required members waiting") {
    JoinEvaluator evaluator(
        scope(), {{LogicalWorkId{"required"}, true},
                  {LogicalWorkId{"optional"}, false}});
    const auto result = evaluator.evaluate(
        batch({{LogicalWorkId{"optional"}, JoinMemberDisposition::Pending}}));
    REQUIRE(result);
    REQUIRE(result.value->release == JoinReleaseDisposition::Waiting);
    REQUIRE(result.value->outcome == JoinOutcomeDisposition::Indeterminate);
}

TEST_CASE("A8 J0 rejects required skipped and accepts optional skipped") {
    JoinEvaluator required(scope(), {{LogicalWorkId{"required"}, true}});
    REQUIRE(!required
                  .evaluate(batch({{LogicalWorkId{"required"},
                                    JoinMemberDisposition::SkippedByPolicy}}))
                  .value.has_value());

    JoinEvaluator optional(scope(), {{LogicalWorkId{"required"}, true},
                                     {LogicalWorkId{"optional"}, false}});
    const auto result = optional.evaluate(
        batch({{LogicalWorkId{"required"}, JoinMemberDisposition::Completed},
               {LogicalWorkId{"optional"}, JoinMemberDisposition::SkippedByPolicy}}));
    REQUIRE(result);
    REQUIRE(result.value->release == JoinReleaseDisposition::Released);
    REQUIRE(result.value->outcome == JoinOutcomeDisposition::Complete);
}

TEST_CASE("A8 J0 rejects malformed scope, membership and bounds") {
    auto invalid = scope();
    invalid.id = {};
    REQUIRE(!JoinEvaluator(invalid, {{LogicalWorkId{"required"}, true}})
                  .evaluate(batch({}))
                  .value.has_value());

    auto zero_epoch = scope();
    zero_epoch.epoch = 0;
    REQUIRE(!JoinEvaluator(zero_epoch, {{LogicalWorkId{"required"}, true}})
                  .evaluate(batch({}))
                  .value.has_value());

    REQUIRE(!JoinEvaluator(scope(), {}).evaluate(batch({})).value.has_value());
    REQUIRE(!JoinEvaluator(scope(), {{LogicalWorkId{"required"}, true}},
                           JoinReleasePolicy::AllRequired,
                           JoinCompletionPolicy::TerminalAny, {0})
                  .evaluate(batch({}))
                  .value.has_value());

    REQUIRE(!JoinEvaluator(scope(), {{LogicalWorkId{""}, true}})
                  .evaluate(batch({}))
                  .value.has_value());
    REQUIRE(!JoinEvaluator(scope(), {{LogicalWorkId{"required"}, true},
                                     {LogicalWorkId{"required"}, false}})
                  .evaluate(batch({}))
                  .value.has_value());
    REQUIRE(!JoinEvaluator(scope(), {{LogicalWorkId{"optional"}, false}})
                  .evaluate(batch({}))
                  .value.has_value());
}

TEST_CASE("A8 J0 rejects cross-plan, frontier, epoch, unknown and duplicate observations") {
    JoinEvaluator evaluator(
        scope(), {{LogicalWorkId{"required"}, true}});

    auto wrong_plan = frontier();
    wrong_plan.plan_ref.revision++;
    REQUIRE(!evaluator.evaluate(batch({}, 7, wrong_plan)).value.has_value());

    auto wrong_run = frontier();
    wrong_run.run_id = WorkflowRunId{"run-2"};
    REQUIRE(!evaluator.evaluate(batch({}, 7, wrong_run)).value.has_value());

    REQUIRE(!evaluator.evaluate(batch({}, 8)).value.has_value());
    REQUIRE(!evaluator
                  .evaluate(batch({{LogicalWorkId{"other"},
                                    JoinMemberDisposition::Completed}}))
                  .value.has_value());
    REQUIRE(!evaluator
                  .evaluate(batch({{LogicalWorkId{"required"},
                                    JoinMemberDisposition::Completed},
                                   {LogicalWorkId{"required"},
                                    JoinMemberDisposition::Completed}}))
                  .value.has_value());
}

TEST_CASE("A8 J0 rejects oversized observation batches before projection") {
    JoinEvaluator evaluator(
        scope(), {{LogicalWorkId{"required"}, true}});
    const auto result = evaluator.evaluate(
        batch({{LogicalWorkId{"required"}, JoinMemberDisposition::Completed},
               {LogicalWorkId{"unexpected"}, JoinMemberDisposition::Completed}}));
    REQUIRE(!result.value.has_value());
    REQUIRE(!result.diagnostic.empty());
}

TEST_CASE("A8 J0 rejects forged member dispositions") {
    JoinEvaluator evaluator(scope(), {{LogicalWorkId{"required"}, true}});
    const auto forged = static_cast<JoinMemberDisposition>(255);
    const auto result = evaluator.evaluate(
        batch({{LogicalWorkId{"required"}, forged}}));
    REQUIRE(!result);
    REQUIRE(!result.diagnostic.empty());
}

int main() { return adelia::test::run_all(); }
