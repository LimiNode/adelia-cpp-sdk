#include "test.hpp"

#include <adelia/authority.hpp>
#include <adelia/core/time.hpp>

#include <type_traits>
#include <vector>

using namespace adelia;

static_assert(!std::is_same_v<AuthorityId, AuthorityHolderId>);
static_assert(!std::is_same_v<AuthorityId, CharacterId>);
static_assert(!std::is_same_v<AuthorityId, PerspectiveId>);
static_assert(!std::is_same_v<AuthorityId, AgentId>);
static_assert(!std::is_copy_constructible_v<AuthorityLedger>);
static_assert(!std::is_copy_assignable_v<AuthorityLedger>);
static_assert(!std::is_move_constructible_v<AuthorityLedger>);
static_assert(!std::is_move_assignable_v<AuthorityLedger>);
static_assert(!std::is_copy_constructible_v<PartitionSimulator>);
static_assert(!std::is_copy_assignable_v<PartitionSimulator>);
static_assert(!std::is_move_constructible_v<PartitionSimulator>);
static_assert(!std::is_move_assignable_v<PartitionSimulator>);
static_assert(!std::is_same_v<AuthorityTime, LogicalTime>);
static_assert(!std::is_convertible_v<LogicalTime, AuthorityTime>);
static_assert(!std::is_convertible_v<AuthorityTime, LogicalTime>);

namespace {

constexpr AuthorityTime at(
    AuthorityTime::representation_type value) noexcept {
    return AuthorityTime{value};
}

const AuthorityId authority_id{"deploy-production"};
const AuthorityLedgerId ledger_id{"authority-ledger-a"};
const AuthorityOperationId operation_id{"deploy"};
const FaultDomainId authority_domain{"control-plane"};
const FaultDomainId holder_domain{"worker-a"};
const AuthorityHolderId holder_id{"operator-session-1"};
const AuthorityScopeId scope_id{"deployment/service-a"};

AuthorityLeaseGrant initial_grant(
    AuthorityTime valid_from = at(10),
    AuthorityTime expires_at = at(30)) {
    return {authority_id, holder_id, holder_domain, scope_id, 0, valid_from,
            expires_at};
}

AuthorityPermissionRequest request_for(
    const AuthorityLease& lease,
    AuthorityRequestId request_id = AuthorityRequestId{"request-1"}) {
    return {std::move(request_id),
            1,
            lease.ledger,
            lease.authority,
            operation_id,
            lease.holder,
            lease.holder_fault_domain,
            lease.id,
            lease.epoch,
            lease.scope};
}

AuthorityEvaluationContext reachable_at(AuthorityTime checked_at) {
    return {PartitionTopologyId{"test-topology"}, holder_domain, 1,
            checked_at, {authority_domain, holder_domain}};
}

AuthorityDecision evaluate_or_throw(
    AuthorityLedger& ledger,
    AuthorityPermissionRequest request,
    AuthorityEvaluationContext context) {
    auto result = ledger.evaluate(std::move(request), std::move(context));
    REQUIRE(result);
    return result.take_value();
}

}  // namespace

TEST_CASE("authority lease lifecycle rotates immutable epochs") {
    AuthorityLedger ledger{ledger_id};
    REQUIRE(ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));

    auto granted = ledger.grant_lease(initial_grant(), at(10));
    REQUIRE(granted);
    const auto first = granted.take_value();
    REQUIRE(first.id == AuthorityLeaseId{"authority-lease-1"});
    REQUIRE(first.epoch == 1);
    REQUIRE(ledger.current_epoch(authority_id) == 1);
    REQUIRE(ledger.current_lease(authority_id) == first);

    const auto admitted = evaluate_or_throw(
        ledger, request_for(first),
        {PartitionTopologyId{"test-topology"}, holder_domain, 1, at(10),
         {authority_domain, holder_domain, authority_domain}});
    REQUIRE(admitted.admitted());
    REQUIRE(admitted.reason == AuthorityRejectionReason::none);
    REQUIRE(admitted.evaluated_lease == first);
    const std::vector<FaultDomainId> canonical_reachability{
        authority_domain, holder_domain};
    REQUIRE(admitted.evaluation_context.reachable_authority_domains ==
            canonical_reachability);

    AuthorityLeaseGrant renewal{authority_id, holder_id, holder_domain,
                                scope_id, first.epoch, at(12), at(40)};
    auto renewed = ledger.grant_lease(renewal, at(12));
    REQUIRE(renewed);
    const auto second = renewed.take_value();
    REQUIRE(second.id == AuthorityLeaseId{"authority-lease-2"});
    REQUIRE(second.epoch == 2);
    REQUIRE(second.id != first.id);

    const auto stale = evaluate_or_throw(
        ledger, request_for(first, AuthorityRequestId{"stale"}),
        reachable_at(at(13)));
    REQUIRE(!stale.admitted());
    REQUIRE(stale.reason == AuthorityRejectionReason::stale_epoch);

    auto current_request = request_for(second, AuthorityRequestId{"current"});
    const auto current =
        evaluate_or_throw(ledger, current_request, reachable_at(at(13)));
    REQUIRE(current.admitted());

    auto revoked = ledger.revoke_lease(authority_id, second.epoch, at(14));
    REQUIRE(revoked);
    REQUIRE(revoked.value() == 3);
    REQUIRE(!ledger.current_lease(authority_id));

    const auto revoked_request = evaluate_or_throw(
        ledger, std::move(current_request), reachable_at(at(14)));
    REQUIRE(revoked_request.reason == AuthorityRejectionReason::stale_epoch);
}

TEST_CASE("exclusive authority blocks an overlapping holder transfer") {
    AuthorityLedger ledger{ledger_id};
    REQUIRE(ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));
    auto granted = ledger.grant_lease(initial_grant(), at(10));
    REQUIRE(granted);
    const auto first = granted.take_value();
    const auto evidence_before = ledger.evidence().size();

    AuthorityLeaseGrant conflicting{
        authority_id, AuthorityHolderId{"operator-session-2"},
        FaultDomainId{"worker-b"}, scope_id, first.epoch, at(12), at(35)};
    const auto rejected = ledger.grant_lease(conflicting, at(12));
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::validation_failed);
    REQUIRE(ledger.evidence().size() == evidence_before);
    REQUIRE(ledger.current_lease(authority_id) == first);

    conflicting.valid_from = at(30);
    conflicting.expires_at = at(50);
    const auto transferred = ledger.grant_lease(conflicting, at(30));
    REQUIRE(transferred);
    REQUIRE(transferred.value().epoch == 2);
    REQUIRE(transferred.value().holder ==
            AuthorityHolderId{"operator-session-2"});
}

TEST_CASE("authority occurrence identity is ledger scoped") {
    AuthorityLedger first{AuthorityLedgerId{"ledger-first"}};
    AuthorityLedger second{AuthorityLedgerId{"ledger-second"}};
    REQUIRE(first.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));
    REQUIRE(second.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));
    auto first_lease = first.grant_lease(initial_grant(), at(10));
    auto second_lease = second.grant_lease(initial_grant(), at(10));
    REQUIRE(first_lease);
    REQUIRE(second_lease);
    REQUIRE(first_lease.value().id == second_lease.value().id);
    REQUIRE(first_lease.value().ledger != second_lease.value().ledger);

    auto cross_ledger = second.evaluate(
        request_for(first_lease.value(), AuthorityRequestId{"cross-ledger"}),
        reachable_at(at(10)));
    REQUIRE(cross_ledger);
    REQUIRE(cross_ledger.value().ledger ==
            AuthorityLedgerId{"ledger-second"});
    REQUIRE(cross_ledger.value().reason ==
            AuthorityRejectionReason::authority_ledger_mismatch);
}

TEST_CASE("authority evaluation rejects distinct invalid authority evidence") {
    AuthorityLedger ledger{ledger_id};
    REQUIRE(ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));
    auto granted =
        ledger.grant_lease(initial_grant(at(10), at(20)), at(5));
    REQUIRE(granted);
    const auto lease = granted.take_value();

    const auto future = evaluate_or_throw(
        ledger, request_for(lease, AuthorityRequestId{"future"}),
        reachable_at(at(9)));
    REQUIRE(future.reason == AuthorityRejectionReason::not_yet_valid);

    const auto unreachable = evaluate_or_throw(
        ledger, request_for(lease, AuthorityRequestId{"unreachable"}),
        {PartitionTopologyId{"test-topology"}, holder_domain, 1, at(10),
         {holder_domain, FaultDomainId{"other"}}});
    REQUIRE(unreachable.reason ==
            AuthorityRejectionReason::authority_domain_unreachable);

    const auto wrong_requester = evaluate_or_throw(
        ledger, request_for(lease, AuthorityRequestId{"requester-domain"}),
        {PartitionTopologyId{"test-topology"}, FaultDomainId{"other"}, 1,
         at(11),
         {authority_domain, FaultDomainId{"other"}}});
    REQUIRE(wrong_requester.reason ==
            AuthorityRejectionReason::requester_fault_domain_mismatch);

    auto wrong_epoch = request_for(lease, AuthorityRequestId{"epoch"});
    ++wrong_epoch.epoch;
    const auto epoch = evaluate_or_throw(
        ledger, wrong_epoch, reachable_at(at(12)));
    REQUIRE(epoch.reason == AuthorityRejectionReason::epoch_mismatch);

    auto wrong_operation = request_for(lease, AuthorityRequestId{"operation"});
    wrong_operation.operation = AuthorityOperationId{"delete"};
    const auto operation = evaluate_or_throw(
        ledger, wrong_operation, reachable_at(at(13)));
    REQUIRE(operation.reason == AuthorityRejectionReason::operation_mismatch);

    auto wrong_lease = request_for(lease, AuthorityRequestId{"lease"});
    wrong_lease.lease = AuthorityLeaseId{"other"};
    const auto lease_mismatch = evaluate_or_throw(
        ledger, wrong_lease, reachable_at(at(14)));
    REQUIRE(lease_mismatch.reason == AuthorityRejectionReason::lease_mismatch);

    auto wrong_holder = request_for(lease, AuthorityRequestId{"holder"});
    wrong_holder.holder = AuthorityHolderId{"other"};
    const auto holder = evaluate_or_throw(
        ledger, wrong_holder, reachable_at(at(15)));
    REQUIRE(holder.reason == AuthorityRejectionReason::holder_mismatch);

    auto wrong_domain = request_for(lease, AuthorityRequestId{"domain"});
    wrong_domain.holder_fault_domain = FaultDomainId{"other"};
    const auto domain = evaluate_or_throw(
        ledger, wrong_domain,
        {PartitionTopologyId{"test-topology"}, FaultDomainId{"other"}, 1,
         at(16),
         {authority_domain, FaultDomainId{"other"}}});
    REQUIRE(domain.reason == AuthorityRejectionReason::fault_domain_mismatch);

    auto wrong_scope = request_for(lease, AuthorityRequestId{"scope"});
    wrong_scope.scope = AuthorityScopeId{"other"};
    const auto scope = evaluate_or_throw(
        ledger, wrong_scope, reachable_at(at(17)));
    REQUIRE(scope.reason == AuthorityRejectionReason::scope_mismatch);

    const auto expired = evaluate_or_throw(
        ledger, request_for(lease, AuthorityRequestId{"expired"}),
        reachable_at(at(20)));
    REQUIRE(expired.reason == AuthorityRejectionReason::expired);

    AuthorityPermissionRequest unknown{
        AuthorityRequestId{"unknown"}, 1, ledger_id, AuthorityId{"unknown"},
        operation_id, holder_id, holder_domain, lease.id, lease.epoch, scope_id};
    const auto unknown_decision = evaluate_or_throw(
        ledger, unknown,
        {PartitionTopologyId{"test-topology"}, holder_domain, 1, at(21),
         {authority_domain, holder_domain}});
    REQUIRE(unknown_decision.reason ==
            AuthorityRejectionReason::unknown_authority);
}

TEST_CASE("authority boundary rejects malformed and backward-time mutation") {
    AuthorityLedger ledger{ledger_id};
    REQUIRE(ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(5)));
    const auto evidence_before = ledger.evidence().size();

    REQUIRE(!ledger.register_authority({}, at(5)));
    REQUIRE(!ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(5)));
    REQUIRE(!ledger.grant_lease(initial_grant(), at(4)));
    REQUIRE(ledger.evidence().size() == evidence_before);

    AuthorityPermissionRequest malformed;
    REQUIRE(!ledger.evaluate(malformed, reachable_at(at(5))));
    REQUIRE(ledger.evidence().size() == evidence_before);
}

TEST_CASE("authority evidence is ordered and internally consistent") {
    AuthorityLedger ledger{ledger_id};
    REQUIRE(ledger.register_authority(
        {authority_id, operation_id, authority_domain}, at(0)));
    auto granted = ledger.grant_lease(initial_grant(), at(10));
    REQUIRE(granted);
    REQUIRE(
        ledger.evaluate(request_for(granted.value()), reachable_at(at(10))));
    REQUIRE(
        ledger.revoke_lease(authority_id, granted.value().epoch, at(11)));

    const auto& evidence = ledger.evidence();
    REQUIRE(evidence.size() == 4);
    for (std::size_t index = 0; index < evidence.size(); ++index) {
        REQUIRE(evidence[index].sequence == index + 1);
        REQUIRE(evidence[index].valid());
        if (index != 0) {
            REQUIRE(evidence[index - 1].recorded_at <=
                    evidence[index].recorded_at);
        }
    }
}

TEST_CASE("partition simulator records canonical topology and supervisors") {
    PartitionSimulator invalid_topology{PartitionTopologyId{}};
    REQUIRE(!invalid_topology.register_domain(
        {FaultDomainId{"invalid"}, std::nullopt}, at(0)));

    PartitionSimulator topology{PartitionTopologyId{"topology-canonical"}};
    const FaultDomainId control{"control"};
    const FaultDomainId worker{"worker"};
    const FaultDomainId edge{"edge"};

    REQUIRE(topology.register_domain({control, std::nullopt}, at(0)));
    REQUIRE(topology.register_domain({worker, control}, at(0)));
    REQUIRE(topology.register_domain({edge, worker}, at(0)));
    REQUIRE(!topology.register_domain(
        {FaultDomainId{"orphan"}, FaultDomainId{"missing"}}, at(0)));
    REQUIRE(topology.evidence().size() == 3);

    REQUIRE(topology.connect(worker, control, at(1)));
    REQUIRE(topology.connect(edge, worker, at(1)));
    REQUIRE(topology.can_reach(edge, control));
    REQUIRE(topology.can_reach_supervisor(worker));
    REQUIRE(topology.can_reach_supervisor(edge));

    auto context = topology.observe_reachability(edge, at(1));
    REQUIRE(context);
    REQUIRE(context.value().topology ==
            PartitionTopologyId{"topology-canonical"});
    REQUIRE(context.value().requester_fault_domain == edge);
    REQUIRE(context.value().through_partition_evidence_sequence == 5);
    const std::vector<FaultDomainId> expected_reachable{control, edge, worker};
    REQUIRE(context.value().reachable_authority_domains == expected_reachable);

    REQUIRE(topology.disconnect(control, worker, at(2)));
    REQUIRE(!topology.observe_reachability(edge, at(1)));
    REQUIRE(!topology.can_reach(edge, control));
    REQUIRE(!topology.can_reach_supervisor(worker));
    REQUIRE(topology.can_reach_supervisor(edge));
    REQUIRE(!topology.disconnect(control, worker, at(2)));
    REQUIRE(!topology.connect(worker, worker, at(2)));
    REQUIRE(!topology.connect(worker, FaultDomainId{"missing"}, at(2)));
    REQUIRE(!topology.connect(control, worker, at(1)));

    REQUIRE(topology.connect(control, worker, at(3)));
    REQUIRE(topology.can_reach(edge, control));
    const auto& evidence = topology.evidence();
    REQUIRE(evidence.size() == 7);
    for (std::size_t index = 0; index < evidence.size(); ++index) {
        REQUIRE(evidence[index].sequence == index + 1);
        REQUIRE(evidence[index].valid());
        REQUIRE(evidence[index].topology ==
                PartitionTopologyId{"topology-canonical"});
        if (index != 0) {
            REQUIRE(evidence[index - 1].recorded_at <=
                    evidence[index].recorded_at);
        }
    }
}

TEST_CASE("reachability observation prevents topology time backfill") {
    const FaultDomainId control{"control"};
    const FaultDomainId worker{"worker"};
    const FaultDomainId late_domain{"late-domain"};
    PartitionSimulator topology{PartitionTopologyId{"topology-time"}};

    REQUIRE(topology.register_domain({control, std::nullopt}, at(0)));
    REQUIRE(topology.register_domain({worker, control}, at(0)));
    REQUIRE(topology.connect(control, worker, at(1)));

    auto observed = topology.observe_reachability(worker, at(100));
    REQUIRE(observed);
    const auto prior_observation = observed.value();
    REQUIRE(prior_observation.through_partition_evidence_sequence == 3);
    const std::vector<FaultDomainId> connected{control, worker};
    REQUIRE(prior_observation.reachable_authority_domains == connected);

    REQUIRE(
        !topology.observe_reachability(FaultDomainId{"unknown"}, at(200)));
    REQUIRE(!topology.observe_reachability(worker, at(99)));
    REQUIRE(!topology.register_domain({late_domain, std::nullopt}, at(99)));
    REQUIRE(!topology.disconnect(control, worker, at(99)));
    REQUIRE(topology.evidence().size() == 3);

    REQUIRE(topology.disconnect(control, worker, at(100)));
    REQUIRE(!topology.connect(control, worker, at(99)));
    REQUIRE(topology.connect(control, worker, at(100)));
    REQUIRE(topology.register_domain({late_domain, std::nullopt}, at(100)));

    auto current = topology.observe_reachability(worker, at(100));
    REQUIRE(current);
    REQUIRE(current.value().through_partition_evidence_sequence == 6);
    REQUIRE(current.value().reachable_authority_domains == connected);
    REQUIRE(prior_observation.through_partition_evidence_sequence == 3);
    REQUIRE(prior_observation.reachable_authority_domains == connected);
}

TEST_CASE("partition safety blocks remote authority and preserves local work") {
    const FaultDomainId control{"control"};
    const FaultDomainId worker{"worker"};
    const AuthorityHolderId holder{"worker-incarnation-1"};
    const AuthorityScopeId remote_scope{"remote-scope"};
    const AuthorityScopeId local_scope{"local-scope"};
    const AuthorityId remote_authority{"remote-authority"};
    const AuthorityId local_authority{"local-authority"};
    const AuthorityOperationId remote_operation{"remote-operation"};
    const AuthorityOperationId local_operation{"local-operation"};

    PartitionSimulator topology{PartitionTopologyId{"topology-safety"}};
    REQUIRE(topology.register_domain({control, std::nullopt}, at(0)));
    REQUIRE(topology.register_domain({worker, control}, at(0)));
    REQUIRE(topology.connect(control, worker, at(0)));

    AuthorityLedger ledger{AuthorityLedgerId{"partition-ledger"}};
    REQUIRE(ledger.register_authority(
        {remote_authority, remote_operation, control}, at(0)));
    REQUIRE(ledger.register_authority(
        {local_authority, local_operation, worker}, at(0)));
    auto remote_lease = ledger.grant_lease(
        {remote_authority, holder, worker, remote_scope, 0, at(1), at(50)},
        at(1));
    auto local_lease = ledger.grant_lease(
        {local_authority, holder, worker, local_scope, 0, at(1), at(50)},
        at(1));
    REQUIRE(remote_lease);
    REQUIRE(local_lease);

    auto remote_request = AuthorityPermissionRequest{
        AuthorityRequestId{"remote-before-split"}, 1,
        remote_lease.value().ledger, remote_authority, remote_operation, holder,
        worker, remote_lease.value().id, remote_lease.value().epoch,
        remote_scope};
    auto local_request = AuthorityPermissionRequest{
        AuthorityRequestId{"local-before-split"}, 1,
        local_lease.value().ledger, local_authority, local_operation, holder,
        worker, local_lease.value().id, local_lease.value().epoch, local_scope};
    auto connected = topology.observe_reachability(worker, at(1));
    REQUIRE(connected);
    auto remote_connected = ledger.evaluate(remote_request, connected.value());
    REQUIRE(remote_connected);
    REQUIRE(remote_connected.value().admitted());
    REQUIRE(remote_connected.value().evaluation_context.topology ==
            PartitionTopologyId{"topology-safety"});
    REQUIRE(remote_connected.value().evaluation_context.requester_fault_domain ==
            worker);
    REQUIRE(remote_connected.value().evaluation_context
                .through_partition_evidence_sequence == 3);
    REQUIRE(ledger.evaluate(local_request, connected.value()).value().admitted());

    REQUIRE(topology.disconnect(control, worker, at(2)));
    auto partitioned = topology.observe_reachability(worker, at(2));
    REQUIRE(partitioned);
    remote_request.id = AuthorityRequestId{"remote-during-split"};
    local_request.id = AuthorityRequestId{"local-during-split"};
    auto remote_blocked = ledger.evaluate(remote_request, partitioned.value());
    auto local_continues = ledger.evaluate(local_request, partitioned.value());
    REQUIRE(remote_blocked);
    REQUIRE(local_continues);
    REQUIRE(remote_blocked.value().reason ==
            AuthorityRejectionReason::authority_domain_unreachable);
    REQUIRE(local_continues.value().admitted());

    AuthorityLeaseGrant conflicting{
        remote_authority, AuthorityHolderId{"worker-incarnation-2"}, worker,
        remote_scope, remote_lease.value().epoch, at(2), at(60)};
    const auto conflicting_holder = ledger.grant_lease(conflicting, at(2));
    REQUIRE(!conflicting_holder);
    REQUIRE(ledger.current_lease(remote_authority) == remote_lease.value());

    AuthorityLeaseGrant renewal{
        remote_authority, holder, worker, remote_scope,
        remote_lease.value().epoch, at(3), at(60)};
    auto renewed = ledger.grant_lease(renewal, at(3));
    REQUIRE(renewed);
    REQUIRE(topology.connect(control, worker, at(3)));
    auto reconnected = topology.observe_reachability(worker, at(3));
    REQUIRE(reconnected);

    remote_request.id = AuthorityRequestId{"stale-after-reconnect"};
    auto stale = ledger.evaluate(remote_request, reconnected.value());
    REQUIRE(stale);
    REQUIRE(stale.value().reason == AuthorityRejectionReason::stale_epoch);

    AuthorityPermissionRequest current{
        AuthorityRequestId{"current-after-reconnect"}, 1,
        renewed.value().ledger, remote_authority, remote_operation, holder,
        worker, renewed.value().id, renewed.value().epoch, remote_scope};
    auto admitted = ledger.evaluate(current, reconnected.value());
    REQUIRE(admitted);
    REQUIRE(admitted.value().admitted());
    REQUIRE(!remote_blocked.value().admitted());
}

int main() { return adelia::test::run_all(); }
