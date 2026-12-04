#include "workflow_support.hpp"

#include <adelia/integration.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>

namespace {

using namespace adelia;
using namespace adelia::workflow;
using namespace adelia::integration;
using guide::checked;
using guide::require;

struct SessionFixture {
    ValidatedSystemDefinition graph;
    NodeId result_node_id;
    PortId result_in_id;
};

SessionFixture fixture() {
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const auto result_node = checked(graph.add_node(NodeId{"result"}, {"pure.text", text_schema}));
    const auto result_in = checked(graph.add_input(result_node, "in", text_schema, true));
    return {checked(graph.build()), result_node.id(), result_in.id()};
}

SessionConfiguration configuration(const SessionFixture& fixed) {
    SessionConfiguration result;
    result.session_id = "guide-pure-session";
    result.runtime_instance = RuntimeInstanceId{"guide-durable-runtime"};
    result.behavior_profile = "guide-text-sink/v1";
    result.nodes = {{fixed.result_node_id, guide::text(""), 8, {}}};
    result.max_steps = 8;
    return result;
}

std::unique_ptr<BoundedWorkflowSession> open(
    const std::filesystem::path& path, const SessionFixture& fixed, std::size_t& calls) {
    const auto definition = guide::workflow_definition();
    auto config = configuration(fixed);
    // The counter observes callbacks only; it never affects the deterministic result.
    auto factory = [&calls](const NodeDescriptor&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<guide::TextSink>(true, &calls));
    };
    return checked(BoundedWorkflowSession::open(path, fixed.graph,
        guide::workflow_plan(definition, "durable"), std::move(config), std::move(factory)));
}

CoordinatorWorkState work(const BoundedWorkflowSession& session, const char* id) {
    auto found = checked(session.inspect_work(LogicalWorkId{id}));
    require(found.has_value(), "missing workflow work");
    return std::move(*found);
}

void committed(const SessionOperationResult& result) {
    if (result.recovery_required ||
        result.coordinator.disposition == CoordinatorOperationDisposition::PublicationUnknown) {
        throw std::runtime_error("publication uncertain: retain log, destroy session and reopen; do not retry");
    }
    guide::committed(result.coordinator);
}

CoordinatorWorkAttemptRef begin(BoundedWorkflowSession& session, const SessionFixture& fixed,
                                const char* id, const char* input) {
    committed(session.begin_work(checked(session.observe_preconditions()), LogicalWorkId{id},
        CoordinatorWorkAttemptId{std::string{id} + "-attempt"},
        {fixed.result_node_id, fixed.result_in_id, guide::text(input)}));
    auto observed = work(session, id);
    require(observed.current_attempt.has_value(), "committed Begin has no current attempt");
    return *observed.current_attempt;
}

void complete(BoundedWorkflowSession& session, const CoordinatorWorkAttemptRef& attempt) {
    const auto result = session.continue_work(checked(session.observe_preconditions()), attempt);
    committed(result);
    require(result.candidate_run && result.candidate_run->committed == 1U &&
        result.candidate_run->rejected == 0U, "unexpected pure execution report");
}

void verify_record(const std::filesystem::path& path) {
    durable::LocalFileDurableStore store(path);
    const auto recovery = checked(store.recover());
    require(recovery.status == durable::RecoveryStatus::Complete &&
        recovery.tail == durable::LocalFileTailDisposition::Clean, "log recovery was not complete");
    const durable::DurableStreamId stream{"adelia.fixed-session.workflow"};
    const auto head = checked(store.head(stream));
    require(head.next_sequence == 4U, "expected Begin, Resolve and next Begin");
    const auto record = checked(store.read({stream, head.next_sequence - 1U}));
    require(record.status == durable::StorageReadStatus::Found && record.record &&
        !record.record->canonical_payload.empty(), "committed record missing");
    // Storage checks integrity; the later session reopen validates owner semantics.
}

}  // namespace

int main() try {
    const auto directory = std::filesystem::path{".temp"} / "developer-guide";
    std::filesystem::create_directories(directory);
    const auto identity = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto log = directory / ("durable-" + identity + ".log");
    const auto rejected_log = directory / ("rejected-" + identity + ".log");
    const auto fixed = fixture();
    std::size_t calls = 0;
    {
        auto session = open(log, fixed, calls);
        complete(*session, begin(*session, fixed, "load-durable", "loaded"));
        (void)begin(*session, fixed, "check-durable", "checked");
        require(calls == 1U, "Begin unexpectedly executed behavior");
    }
    verify_record(log);
    {
        auto session = open(log, fixed, calls);
        require(calls == 1U, "reopen executed a completed callback");
        require(work(*session, "load-durable").disposition == LocalWorkDisposition::CommittedCompleted,
            "completed work lost on restart");
        const auto pending = work(*session, "check-durable");
        require(pending.disposition == LocalWorkDisposition::InFlight && pending.current_attempt,
            "exact pending attempt was not restored");
        complete(*session, *pending.current_attempt);
        complete(*session, begin(*session, fixed, "aggregate-durable", "aggregate ready"));
        require(calls == 3U, "completed work repeated");
        require(checked(session->inspect_node(fixed.result_node_id)).state.state.as_string() == "aggregate ready",
            "runtime result and workflow completion disagree");
    }
    {
        auto session = open(log, fixed, calls);
        require(calls == 3U, "final reopen ran callbacks");
        require(work(*session, "aggregate-durable").disposition == LocalWorkDisposition::CommittedCompleted,
            "final completion was not persisted");
    }
    std::cout << "verified committed record; restart callbacks=0; exact InFlight continued\n";
    {
        auto session = open(rejected_log, fixed, calls);
        const auto attempt = begin(*session, fixed, "load-durable", "reject");
        const auto result = session->continue_work(checked(session->observe_preconditions()), attempt);
        require(result.coordinator.disposition == CoordinatorOperationDisposition::Rejected &&
            result.candidate_run && result.candidate_run->rejected == 1U && !result.recovery_required,
            "rejected candidate was reported as completed or uncertain");
        require(work(*session, "load-durable").disposition == LocalWorkDisposition::InFlight,
            "rejected candidate changed accepted frontier");
        require(checked(session->inspect_node(fixed.result_node_id)).state.state.as_string().empty(),
            "rejected private candidate became accepted state");
    }
    std::cout << "rejected candidate kept InFlight; external effects=0\n";
    std::filesystem::remove(log);
    std::filesystem::remove(rejected_log);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << "; retain .temp/developer-guide logs for recovery\n";
    return 1;
}
