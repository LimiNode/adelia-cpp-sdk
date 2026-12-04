#include "test.hpp"

#include <adelia/integration.hpp>
#include <adelia/integration/session_test_support.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {
bool allocation_armed = false;
std::size_t allocation_failures = 0;
}

#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    // Permit MSVC Debug iterator proxies inside standard-library noexcept moves.
    if (allocation_armed && size >= 128U) { ++allocation_failures; throw std::bad_alloc{}; }
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
// Keep STL nothrow temporary buffers in the same allocation family.
ADELIA_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new(size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new[](size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void operator delete(void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
ADELIA_TEST_NOINLINE void operator delete[](void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
#undef ADELIA_TEST_NOINLINE

using namespace adelia;
using namespace adelia::workflow;
using namespace adelia::integration;

namespace {

struct TemporaryLog {
    std::filesystem::path path;
    TemporaryLog() {
        const auto directory = std::filesystem::path{".temp"} / "durable-session-tests";
        std::filesystem::create_directories(directory);
        path = directory / ("session-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".log");
    }
    ~TemporaryLog() { std::error_code error; std::filesystem::remove(path, error); }
};

ValidatedSystemDefinition graph(const std::string& input_name = "input", bool idle_node = false) {
    SystemDefinition draft;
    draft.schemas = {{SchemaId{"text"}, 1}};
    draft.nodes = {{NodeId{"node"}, "pure.test", {}, SchemaId{"text"}, 1}};
    draft.ports = {{PortId{input_name}, NodeId{"node"}, PortDirection::input, SchemaId{"text"},
                    1, false, false, false, false, true},
                   {PortId{"output"}, NodeId{"node"}, PortDirection::output, SchemaId{"text"},
                    1, false, false, false, false, false}};
    draft.links = {{LinkId{"loop"}, PortId{"output"}, PortId{input_name}}};
    if (idle_node) {
        draft.nodes.push_back({NodeId{"idle"}, "pure.test", {}, SchemaId{"text"}, 1});
        draft.ports.push_back({PortId{"idle-input"}, NodeId{"idle"}, PortDirection::input,
                               SchemaId{"text"}, 1, false, false, false, false, true});
    }
    auto validated = GraphValidator{}.validate_definition(std::move(draft));
    REQUIRE(validated);
    return validated.take_value();
}

ExecutionPlanRevision plan(const std::string& run = "session-run", std::size_t work_capacity = 2U) {
    WorkflowDefinitionDraft definition;
    definition.ref = {WorkflowDefinitionId{"definition"}, 1};
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{WorkflowNodeId{"first"}, "first", SchemaId{"text"}, 1},
                        {WorkflowNodeId{"second"}, "second", SchemaId{"text"}, 1}};
    definition.ports = {
        {WorkflowPortId{"first-out"}, WorkflowNodeId{"first"}, PortDirection::output, SchemaId{"text"}, 1, false},
        {WorkflowPortId{"second-in"}, WorkflowNodeId{"second"}, PortDirection::input, SchemaId{"text"}, 1, true}};
    definition.links = {{WorkflowLinkId{"link"}, WorkflowPortId{"first-out"}, WorkflowPortId{"second-in"}}};
    definition.entry_nodes = {WorkflowNodeId{"first"}};
    definition.terminal_nodes = {WorkflowNodeId{"second"}};
    definition.required_nodes = {WorkflowNodeId{"first"}, WorkflowNodeId{"second"}};
    auto validated = WorkflowIrValidator{}.validate_definition(std::move(definition));
    REQUIRE(validated);
    ExecutionPlanDraft draft;
    draft.ref = {WorkflowRunId{run}, ExecutionPlanId{"plan"}, 0};
    draft.definition_ref = validated.value->ref();
    draft.basis_frontier_ref = {draft.ref.run_id, draft.ref, 0};
    draft.work.reserve(work_capacity);
    draft.work = {{LogicalWorkId{"first-work"}, WorkflowNodeId{"first"}, true},
                  {LogicalWorkId{"second-work"}, WorkflowNodeId{"second"}, true}};
    draft.dependencies = {{LogicalDependencyId{"dependency"}, LogicalWorkId{"first-work"}, LogicalWorkId{"second-work"}}};
    draft.entry_work = {LogicalWorkId{"first-work"}};
    draft.terminal_work = {LogicalWorkId{"second-work"}};
    auto result = WorkflowIrValidator{}.validate_plan(std::move(draft), *validated.value);
    REQUIRE(result);
    return std::move(*result.value);
}

SessionConfiguration configuration(bool idle_node = false) {
    SessionConfiguration value;
    value.session_id = "pure-session";
    value.runtime_instance = RuntimeInstanceId{"session-runtime"};
    value.behavior_profile = "pure-text-test/v1";
    value.nodes = {{NodeId{"node"}, TypedPayload::from_string(SchemaId{"text"}, "", 1),
                    8, {{"result", PortId{"output"}, false}}}};
    value.max_steps = 4;
    if (idle_node) value.nodes.push_back({NodeId{"idle"},
        TypedPayload::from_string(SchemaId{"text"}, "original", 1), 8, {}});
    return value;
}

class Behavior final : public INodeBehavior {
public:
    explicit Behavior(std::size_t& calls) : m_calls(calls) {}
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        ++m_calls;
        const auto& payload = input.delivered_messages.front().payload;
        const auto text = payload.as_string();
        if (text == "reject") return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected, "expected pure rejection", false});
        NodeTransitionOutput output;
        output.next_state = payload;
        if (text == "future") output.emit("result", payload, 5000);
        if (text == "loop") output.emit("result", payload);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    std::size_t& m_calls;
};

BoundedWorkflowSession::BehaviorFactory factory(std::size_t& calls) {
    return [&calls](const NodeDescriptor&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<Behavior>(calls));
    };
}

std::unique_ptr<BoundedWorkflowSession> open(const TemporaryLog& log, std::size_t& calls,
                                           SessionConfiguration config = configuration()) {
    auto result = BoundedWorkflowSession::open(log.path, graph(), plan(), std::move(config), factory(calls));
    if (!result) throw std::runtime_error(result.error().message);
    return result.take_value();
}

ExecutionPlanPreconditions observed(const BoundedWorkflowSession& session) {
    auto result = session.observe_preconditions();
    REQUIRE(result);
    return result.take_value();
}

SessionInput input(const std::string& text = "done") {
    return {NodeId{"node"}, PortId{"input"}, TypedPayload::from_string(SchemaId{"text"}, text, 1)};
}

CoordinatorWorkState state(const BoundedWorkflowSession& session, const std::string& work) {
    auto result = session.inspect_work(LogicalWorkId{work});
    REQUIRE(result && result.value());
    return std::move(*result.value());
}

CoordinatorWorkAttemptRef begin(BoundedWorkflowSession& session, const std::string& work = "first-work",
                                const std::string& text = "done") {
    const auto result = session.begin_work(observed(session), LogicalWorkId{work},
                                          CoordinatorWorkAttemptId{work + "-attempt"}, input(text));
    REQUIRE(result.coordinator.disposition == CoordinatorOperationDisposition::Committed);
    auto work_state = state(session, work);
    REQUIRE(work_state.current_attempt);
    return std::move(*work_state.current_attempt);
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream stream{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

template <typename T> T checked_value(Result<T> value) {
    REQUIRE(value);
    return value.take_value();
}

std::vector<std::string> checkpoint_tokens(const std::string& bytes) {
    std::vector<std::string> result;
    std::size_t cursor = 0;
    while (cursor < bytes.size()) {
        const auto colon = bytes.find(':', cursor);
        REQUIRE(colon != std::string::npos);
        const auto count = static_cast<std::size_t>(std::stoull(bytes.substr(cursor, colon - cursor)));
        cursor = colon + 1U;
        REQUIRE(count <= bytes.size() - cursor);
        result.push_back(bytes.substr(cursor, count));
        cursor += count;
    }
    return result;
}

std::string checkpoint_bytes(const std::vector<std::string>& tokens) {
    std::string bytes;
    for (const auto& token : tokens) bytes += std::to_string(token.size()) + ":" + token;
    return bytes;
}

durable::DurableBatchId session_batch_id(Sequence cut) {
    const auto identity = checkpoint_bytes({"pure-session", std::to_string(cut)});
    return durable::DurableBatchId{"fixed-session-" + checked_value(digest_canonical_bytes(
        {"adelia.fixed-session-batch", 1, "sha-256", 1}, identity)).value_hex};
}

void reframe_completed_runtime(const TemporaryLog& original, const TemporaryLog& replacement,
                              const RuntimeSnapshot& snapshot) {
    using namespace adelia::durable;
    LocalFileDurableStore source{original.path}, target{replacement.path};
    REQUIRE(source.recover());
    REQUIRE(target.recover());
    const DurableStreamId runtime_stream{"adelia.fixed-session.runtime"};
    const DurableStreamId workflow_stream{"adelia.fixed-session.workflow"};
    const auto read = [&](const DurableStreamId& stream, Sequence sequence) {
        auto result = checked_value(source.read({stream, sequence}));
        REQUIRE(result.record);
        return std::move(*result.record);
    };
    auto completed_runtime = read(runtime_stream, 3);
    auto completed_workflow = read(workflow_stream, 2);
    const auto raw = checked_value(encode_runtime_checkpoint(snapshot));
    auto workflow_tokens = checkpoint_tokens(completed_workflow.canonical_payload);
    auto runtime_tokens = checkpoint_tokens(completed_runtime.canonical_payload);
    workflow_tokens.at(4) = checked_value(digest_canonical_bytes(
        {"adelia.runtime-checkpoint", 1, "sha-256", 1}, raw)).value_hex;
    completed_workflow.canonical_payload = checkpoint_bytes(workflow_tokens);
    completed_workflow.qualified_content_digest = checked_value(digest_canonical_bytes(
        completed_workflow.canonical_profile, completed_workflow.canonical_payload));
    runtime_tokens.at(5) = completed_workflow.qualified_content_digest.value_hex;
    runtime_tokens.at(6) = raw;
    completed_runtime.canonical_payload = checkpoint_bytes(runtime_tokens);
    completed_runtime.qualified_content_digest = checked_value(digest_canonical_bytes(
        completed_runtime.canonical_profile, completed_runtime.canonical_payload));
    const auto append = [&](std::vector<DurableRecordEnvelope> records, Sequence cut) {
        const auto rh = checked_value(target.head(runtime_stream));
        const auto wh = checked_value(target.head(workflow_stream));
        auto result = checked_value(target.append({session_batch_id(cut),
            {{runtime_stream, rh.next_sequence, rh.last_digest},
             {workflow_stream, wh.next_sequence, wh.last_digest}}, std::move(records)}));
        REQUIRE(result.status == MutationStatus::Committed);
    };
    append({read(runtime_stream, 1)}, 0);
    append({read(runtime_stream, 2), read(workflow_stream, 1)}, 1);
    append({std::move(completed_runtime), std::move(completed_workflow)}, 2);
    REQUIRE(checked_value(target.recover()).status == RecoveryStatus::Complete);
}

class ChainBehavior final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& value) const override {
        const auto previous = value.local_state.as_string();
        const auto count = previous.empty() ? 1U : std::stoull(previous) + 1U;
        NodeTransitionOutput output;
        output.next_state = TypedPayload::from_string(SchemaId{"text"}, std::to_string(count));
        if (count < 5U) output.emit("result", value.delivered_messages.front().payload);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

RuntimeSnapshot completed_snapshot(const std::vector<std::string>& inputs, bool chain = false) {
    const auto config = configuration();
    std::size_t calls = 0;
    DeterministicRuntime runtime{graph(), config.runtime_instance,
        std::make_shared<ManualClock>(0), config.transition_budget};
    NodeBehaviorPtr behavior = chain ? NodeBehaviorPtr{std::make_unique<ChainBehavior>()}
                                     : NodeBehaviorPtr{std::make_unique<Behavior>(calls)};
    REQUIRE(runtime.register_node({NodeId{"node"}, std::move(behavior), config.nodes[0].output_bindings},
        config.nodes[0].initial_state, config.nodes[0].mailbox_capacity));
    REQUIRE(runtime.seal());
    for (const auto& text : inputs) {
        SignalDraft draft;
        draft.destination = NodeId{"node"};
        draft.destination_port = PortId{"input"};
        draft.payload = input(text).payload;
        REQUIRE(runtime.submit(std::move(draft)));
    }
    REQUIRE(runtime.resume());
    REQUIRE(runtime.run(100).stop_reason == RunStopReason::Idle);
    auto snapshot = checked_value(runtime.snapshot());
    return snapshot;
}

}  // namespace

TEST_CASE("durable session restarts completed work and continues next work without callbacks on reopen") {
    TemporaryLog log;
    std::size_t calls = 0;
    {
        auto session = open(log, calls);
        const auto attempt = begin(*session);
        const auto completed = session->continue_work(observed(*session), attempt);
        REQUIRE(completed.coordinator.disposition == CoordinatorOperationDisposition::Committed);
        REQUIRE(completed.candidate_run && completed.candidate_run->committed == 1U);
        REQUIRE(calls == 1U);
    }
    {
        auto session = open(log, calls);
        REQUIRE(calls == 1U);
        REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::CommittedCompleted);
        REQUIRE(state(*session, "second-work").disposition == LocalWorkDisposition::PendingEligible);
        const auto attempt = begin(*session, "second-work", "second result");
        REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
                CoordinatorOperationDisposition::Committed);
        REQUIRE(calls == 2U);
        auto node = session->inspect_node(NodeId{"node"});
        REQUIRE(node);
        REQUIRE(node.value().state.state.as_string() == "second result");
    }
    auto session = open(log, calls);
    REQUIRE(calls == 2U);
    const auto denied = session->begin_work(observed(*session), LogicalWorkId{"first-work"},
                                           CoordinatorWorkAttemptId{"new-attempt"}, input());
    REQUIRE(denied.coordinator.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(calls == 2U);
}

TEST_CASE("durable session recovers in-flight input and only explicitly continues the exact attempt") {
    TemporaryLog log;
    std::size_t calls = 0;
    std::optional<CoordinatorWorkAttemptRef> attempt;
    {
        auto session = open(log, calls);
        attempt = begin(*session);
        REQUIRE(calls == 0U);
    }
    auto session = open(log, calls);
    REQUIRE(calls == 0U);
    auto wrong = *attempt;
    wrong.id = CoordinatorWorkAttemptId{"wrong"};
    REQUIRE(session->continue_work(observed(*session), wrong).coordinator.disposition ==
            CoordinatorOperationDisposition::Rejected);
    auto stale = observed(*session);
    --stale.expected_frontier_ref.revision;
    REQUIRE(session->continue_work(stale, *attempt).coordinator.disposition == CoordinatorOperationDisposition::Stale);
    REQUIRE(calls == 0U);
    REQUIRE(session->continue_work(observed(*session), *attempt).coordinator.disposition ==
            CoordinatorOperationDisposition::Committed);
    REQUIRE(calls == 1U);
}

TEST_CASE("durable session reopens configured workflow string limits") {
    TemporaryLog log;
    std::size_t calls = 0;
    auto config = configuration();
    config.workflow_checkpoint_limits.max_string_bytes = 128U * 1024U;
    const auto attempt_id = CoordinatorWorkAttemptId{std::string(65537U, 'a')};
    {
        auto session = open(log, calls, config);
        const auto begun = session->begin_work(
            observed(*session), LogicalWorkId{"first-work"}, attempt_id, input());
        REQUIRE(begun.coordinator.disposition == CoordinatorOperationDisposition::Committed);
    }
    {
        auto session = open(log, calls, config);
        const auto current = state(*session, "first-work");
        REQUIRE(current.current_attempt);
        const auto resolved = session->continue_work(observed(*session), *current.current_attempt);
        REQUIRE(resolved.coordinator.disposition == CoordinatorOperationDisposition::Committed);
    }
    auto session = open(log, calls, config);
    REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::CommittedCompleted);
    REQUIRE(calls == 1U);
}

TEST_CASE("durable session enforces configured workflow string boundaries") {
    struct Boundary final {
        std::size_t limit;
        std::size_t length;
        bool accepted;
    };
    for (const auto boundary : {
             Boundary{64U * 1024U, 65535U, true},
             Boundary{64U * 1024U, 65536U, true},
             Boundary{64U * 1024U, 65537U, false},
             Boundary{128U * 1024U, 65537U, true},
             Boundary{65534U, 65535U, false}}) {
        TemporaryLog log;
        std::size_t calls = 0;
        auto config = configuration();
        config.workflow_checkpoint_limits.max_string_bytes = boundary.limit;
        const auto id = CoordinatorWorkAttemptId{std::string(boundary.length, 'a')};
        {
            auto session = open(log, calls, config);
            const auto before = file_bytes(log.path);
            const auto begun = session->begin_work(
                observed(*session), LogicalWorkId{"first-work"}, id, input());
            REQUIRE((begun.coordinator.disposition == CoordinatorOperationDisposition::Committed) ==
                    boundary.accepted);
            if (!boundary.accepted) {
                REQUIRE(file_bytes(log.path) == before);
                REQUIRE(!state(*session, "first-work").current_attempt);
            }
        }
        auto session = open(log, calls, config);
        if (boundary.accepted) {
            const auto current = state(*session, "first-work");
            REQUIRE(current.current_attempt);
            REQUIRE(session->continue_work(observed(*session), *current.current_attempt)
                        .coordinator.disposition == CoordinatorOperationDisposition::Committed);
            session.reset();
            session = open(log, calls, config);
            REQUIRE(state(*session, "first-work").disposition ==
                    LocalWorkDisposition::CommittedCompleted);
        } else {
            REQUIRE(!state(*session, "first-work").current_attempt);
        }
    }
}

TEST_CASE("durable session reserves resolve against every record owner limit") {
    for (const bool coordinator_owner : {false, true}) {
        for (const std::size_t limit : {0U, 1U, 2U, 3U}) {
            TemporaryLog log;
            std::size_t calls = 0;
            auto config = configuration();
            if (coordinator_owner) config.coordinator_bounds.max_committed_records = limit;
            else config.workflow_checkpoint_limits.max_records = limit;
            auto session = open(log, calls, config);
            const auto before = file_bytes(log.path);
            const auto begun = session->begin_work(
                observed(*session), LogicalWorkId{"first-work"},
                CoordinatorWorkAttemptId{"attempt"}, input());
            if (limit < 2U) {
                REQUIRE(begun.coordinator.disposition == CoordinatorOperationDisposition::Rejected);
                REQUIRE(file_bytes(log.path) == before);
                REQUIRE(!state(*session, "first-work").current_attempt);
            } else {
                REQUIRE(begun.coordinator.disposition == CoordinatorOperationDisposition::Committed);
                const auto current = state(*session, "first-work");
                REQUIRE(current.current_attempt);
                REQUIRE(session->continue_work(observed(*session), *current.current_attempt)
                            .coordinator.disposition == CoordinatorOperationDisposition::Committed);
                const auto before_second = file_bytes(log.path);
                const auto second = session->begin_work(
                    observed(*session), LogicalWorkId{"second-work"},
                    CoordinatorWorkAttemptId{"second-attempt"}, input("second"));
                REQUIRE(second.coordinator.disposition == CoordinatorOperationDisposition::Rejected);
                REQUIRE(file_bytes(log.path) == before_second);
            }
            session.reset();
            session = open(log, calls, config);
            if (limit < 2U)
                REQUIRE(!state(*session, "first-work").current_attempt);
            else
                REQUIRE(state(*session, "first-work").disposition ==
                        LocalWorkDisposition::CommittedCompleted);
        }
    }
}

TEST_CASE("durable session refuses overlapping work and invalid native ingress before durable begin") {
    TemporaryLog log;
    std::size_t calls = 0;
    auto session = open(log, calls);
    auto invalid_input = input();
    invalid_input.payload.version = 2;
    const auto before = file_bytes(log.path);
    REQUIRE(session->begin_work(observed(*session), LogicalWorkId{"first-work"},
                                CoordinatorWorkAttemptId{"bad"}, std::move(invalid_input))
                .coordinator.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(file_bytes(log.path) == before);
    const auto attempt = begin(*session);
    REQUIRE(session->begin_work(observed(*session), LogicalWorkId{"second-work"},
                                CoordinatorWorkAttemptId{"overlap"}, input())
                .coordinator.disposition == CoordinatorOperationDisposition::Rejected);
    REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
            CoordinatorOperationDisposition::Committed);
}

TEST_CASE("durable session never declares rejected future or limited candidates completed") {
    for (const std::string mode : {"reject", "future", "loop"}) {
        TemporaryLog log;
        std::size_t calls = 0;
        auto session = open(log, calls);
        const auto attempt = begin(*session, "first-work", mode);
        const auto before = file_bytes(log.path);
        const auto result = session->continue_work(observed(*session), attempt);
        REQUIRE(result.coordinator.disposition == CoordinatorOperationDisposition::Rejected);
        REQUIRE(result.candidate_run);
        REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::InFlight);
        REQUIRE(file_bytes(log.path) == before);
        auto node = session->inspect_node(NodeId{"node"});
        REQUIRE(node && node.value().state.state.as_string().empty());
        REQUIRE(!session->recovery_required());
    }
}

TEST_CASE("durable session refuses policy identity graph and plan drift without changing bytes") {
    TemporaryLog log;
    std::size_t calls = 0;
    { auto session = open(log, calls); (void)begin(*session); }
    const auto before = file_bytes(log.path);
    for (unsigned choice = 0; choice < 5U; ++choice) {
        auto config = configuration();
        if (choice == 0) config.runtime_instance = RuntimeInstanceId{"other-runtime"};
        if (choice == 1) config.behavior_profile = "different-behavior";
        if (choice == 2) ++config.transition_budget.max_state_bytes;
        if (choice == 3) ++config.nodes.front().mailbox_capacity;
        if (choice == 4) ++config.coordinator_bounds.max_cumulative_projection_bytes;
        REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan(), std::move(config), factory(calls)));
        REQUIRE(file_bytes(log.path) == before);
    }
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph("other-input"), plan(), configuration(), factory(calls)));
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan("other-run"), configuration(), factory(calls)));
    REQUIRE(file_bytes(log.path) == before);
    REQUIRE(calls == 0U);
}

TEST_CASE("durable session freezes uncertain publication and adopts actual recovered head") {
    using durable::test_support::LocalFileFaultPoint;
    for (const auto fault : {LocalFileFaultPoint::BeforeFrameWrite,
                            LocalFileFaultPoint::AfterFrameBodyBeforeCommit,
                            LocalFileFaultPoint::AfterCommitBeforeAcknowledgement}) {
        TemporaryLog log;
        std::size_t calls = 0;
        std::optional<CoordinatorWorkAttemptRef> attempt;
        {
            auto session = open(log, calls);
            attempt = begin(*session);
            detail::BoundedWorkflowSessionTestAccess::fail_next_append(*session, fault);
            const auto result = session->continue_work(observed(*session), *attempt);
            REQUIRE(result.coordinator.disposition == CoordinatorOperationDisposition::PublicationUnknown);
            REQUIRE(result.recovery_required);
            REQUIRE(session->recovery_required());
            REQUIRE(!session->observe_preconditions());
            REQUIRE(calls == 1U);
        }
        auto session = open(log, calls);
        REQUIRE(calls == 1U);
        if (fault == LocalFileFaultPoint::AfterCommitBeforeAcknowledgement) {
            REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::CommittedCompleted);
            REQUIRE(session->continue_work(observed(*session), *attempt).coordinator.disposition ==
                    CoordinatorOperationDisposition::Rejected);
            REQUIRE(calls == 1U);
        } else {
            REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::InFlight);
            REQUIRE(session->continue_work(observed(*session), *attempt).coordinator.disposition ==
                    CoordinatorOperationDisposition::Committed);
            REQUIRE(calls == 2U);
        }
    }
}

TEST_CASE("durable session installs and returns completed evidence without allocating after D1 commit") {
    TemporaryLog log;
    std::size_t calls = 0;
    auto session = open(log, calls);
    const auto attempt = begin(*session);
    allocation_failures = 0;
    detail::BoundedWorkflowSessionTestAccess::after_commit(*session, []() noexcept { allocation_armed = true; });
    const auto result = session->continue_work(observed(*session), attempt);
    allocation_armed = false;
    detail::BoundedWorkflowSessionTestAccess::after_commit(*session, nullptr);
    REQUIRE(result.coordinator.disposition == CoordinatorOperationDisposition::Committed);
    REQUIRE(allocation_failures == 0U);
    REQUIRE(!result.recovery_required);
    REQUIRE(state(*session, "first-work").disposition == LocalWorkDisposition::CommittedCompleted);
}

TEST_CASE("durable session preserves corrupt committed log bytes instead of adopting an older cut") {
    TemporaryLog log;
    std::size_t calls = 0;
    { auto session = open(log, calls); (void)begin(*session); }
    auto bytes = file_bytes(log.path);
    REQUIRE(!bytes.empty());
    bytes.back() = static_cast<char>(bytes.back() ^ 1);
    { std::ofstream stream{log.path, std::ios::binary | std::ios::trunc}; stream.write(bytes.data(),
          static_cast<std::streamsize>(bytes.size())); }
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), factory(calls)));
    REQUIRE(file_bytes(log.path) == bytes);
    REQUIRE(calls == 0U);
}

TEST_CASE("durable session preserves initial accounting across equal-canonical plan capacity changes") {
    TemporaryLog log;
    std::size_t calls = 0;
    std::size_t initial_charge = 0;
    {
        auto opened = BoundedWorkflowSession::open(log.path, graph(), plan("session-run", 256U),
                                                   configuration(), factory(calls));
        REQUIRE(opened);
        initial_charge = detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(*opened.value());
    }
    auto session = open(log, calls);
    REQUIRE(detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(*session) >= initial_charge);
    const auto attempt = begin(*session);
    REQUIRE(detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(*session) > initial_charge);
    REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
            CoordinatorOperationDisposition::Committed);
    const auto saved_charge = detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(*session);
    session.reset();
    session = open(log, calls);
    REQUIRE(detail::BoundedWorkflowSessionTestAccess::cumulative_bytes(*session) >= saved_charge);
    REQUIRE(calls == 1U);
}

TEST_CASE("durable session freezes original head conflict and refuses an unpaired newer tail") {
    TemporaryLog log;
    std::size_t calls = 0;
    auto session = open(log, calls);
    const auto attempt = begin(*session);
    detail::BoundedWorkflowSessionTestAccess::append_unpaired(*session);
    const auto before = file_bytes(log.path);
    const auto result = session->continue_work(observed(*session), attempt);
    REQUIRE(result.coordinator.disposition == CoordinatorOperationDisposition::PublicationConflict);
    REQUIRE(result.recovery_required);
    REQUIRE(session->recovery_required());
    REQUIRE(file_bytes(log.path) == before);
    session.reset();
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), factory(calls)));
    REQUIRE(file_bytes(log.path) == before);
    REQUIRE(calls == 1U);
}

TEST_CASE("durable session rejects digest-valid malformed latest owner cut without older fallback") {
    TemporaryLog log;
    std::size_t calls = 0;
    {
        auto session = open(log, calls);
        (void)begin(*session);
        detail::BoundedWorkflowSessionTestAccess::append_malformed_pair(*session);
    }
    const auto before = file_bytes(log.path);
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), factory(calls)));
    REQUIRE(file_bytes(log.path) == before);
    REQUIRE(calls == 0U);
}

TEST_CASE("durable session factory exceptions release ownership and guard reentrant preparation") {
    TemporaryLog log;
    std::size_t calls = 0;
    bool should_throw = true;
    bool guarded = false;
    BoundedWorkflowSession* handle = nullptr;
    auto provider = [&calls, &should_throw, &guarded, &handle](const NodeDescriptor&) -> Result<NodeBehaviorPtr> {
        if (should_throw) throw std::runtime_error("factory preparation failure");
        if (handle) guarded = !handle->observe_preconditions();
        return Result<NodeBehaviorPtr>::success(std::make_unique<Behavior>(calls));
    };
    bool threw = false;
    try { (void)BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), provider); }
    catch (const std::runtime_error&) { threw = true; }
    REQUIRE(threw);
    should_throw = false;
    auto opened = BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), provider);
    REQUIRE(opened);
    auto session = opened.take_value();
    handle = session.get();
    const auto attempt = begin(*session);
    REQUIRE(guarded);
    should_throw = true;
    const auto before = file_bytes(log.path);
    threw = false;
    try { (void)session->continue_work(observed(*session), attempt); }
    catch (const std::runtime_error&) { threw = true; }
    REQUIRE(threw);
    REQUIRE(!session->recovery_required());
    REQUIRE(session->observe_preconditions());
    REQUIRE(file_bytes(log.path) == before);
    should_throw = false;
    REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
            CoordinatorOperationDisposition::Committed);
}

TEST_CASE("durable session refuses foreign D1 v1 owner logs without damaging compatibility") {
    TemporaryLog log;
    const durable::DurableStreamId stream_id{"original-owner"};
    const CanonicalDigestProfile profile{"original-payload", 1, "sha-256", 1};
    const auto digest = digest_canonical_bytes(profile, "historical data");
    REQUIRE(digest);
    {
        durable::LocalFileDurableStore store{log.path};
        REQUIRE(store.recover());
        durable::DurableRecordEnvelope record{stream_id, 1, profile, digest.value(), "historical data", {}};
        durable::DurableBatch batch{durable::DurableBatchId{"original-batch"}, {{stream_id, 1, {}}}, {record}};
        const auto appended = store.append(batch);
        REQUIRE(appended && appended.value().status == durable::MutationStatus::Committed);
    }
    const auto before = file_bytes(log.path);
    std::size_t calls = 0;
    REQUIRE(!BoundedWorkflowSession::open(log.path, graph(), plan(), configuration(), factory(calls)));
    REQUIRE(file_bytes(log.path) == before);
    durable::LocalFileDurableStore old_reader{log.path};
    const auto recovered = old_reader.recover();
    REQUIRE(recovered && recovered.value().status == durable::RecoveryStatus::Complete);
    const auto read = old_reader.read({stream_id, 1});
    REQUIRE(read && read.value().record);
    REQUIRE(read.value().record->canonical_payload == "historical data");
    REQUIRE(file_bytes(log.path) == before);
}

TEST_CASE("durable session rejects digest valid completed cuts outside its saved ingress and clean run") {
    TemporaryLog original;
    std::size_t calls = 0;
    {
        auto session = open(original, calls);
        const auto attempt = begin(*session);
        REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
                CoordinatorOperationDisposition::Committed);
    }
    std::vector<RuntimeSnapshot> alternatives;
    alternatives.push_back(completed_snapshot({"reject"}));
    alternatives.push_back(completed_snapshot({"done", "extra external input"}));
    alternatives.push_back(completed_snapshot({"done"}, true));
    auto foreign_trace = completed_snapshot({"done"});
    for (auto& record : foreign_trace.journal_records) {
        if (record.event_sequence != 0U) record.trace_id = TraceId{"foreign-trace"};
    }
    alternatives.push_back(std::move(foreign_trace));
    for (const auto& snapshot : alternatives) {
        const auto config = configuration();
        DeterministicRuntime native{graph(), config.runtime_instance,
            std::make_shared<ManualClock>(0), config.transition_budget};
        REQUIRE(native.register_node({NodeId{"node"}, std::make_unique<Behavior>(calls), config.nodes[0].output_bindings},
            config.nodes[0].initial_state, config.nodes[0].mailbox_capacity));
        REQUIRE(native.seal());
        REQUIRE(native.restore(snapshot));
        TemporaryLog replacement;
        reframe_completed_runtime(original, replacement, snapshot);
        const auto bytes = file_bytes(replacement.path);
        const auto before_calls = calls;
        REQUIRE(!BoundedWorkflowSession::open(replacement.path, graph(), plan(), configuration(), factory(calls)));
        REQUIRE(calls == before_calls);
        REQUIRE(file_bytes(replacement.path) == bytes);
    }
}

TEST_CASE("durable session requires actual D1 cut membership and canonical transaction identities") {
    using namespace adelia::durable;
    TemporaryLog original;
    std::size_t calls = 0;
    {
        auto session = open(original, calls);
        const auto attempt = begin(*session);
        REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
                CoordinatorOperationDisposition::Committed);
    }
    const DurableStreamId runtime_stream{"adelia.fixed-session.runtime"};
    const DurableStreamId workflow_stream{"adelia.fixed-session.workflow"};
    std::vector<DurableRecordEnvelope> records;
    {
        LocalFileDurableStore source{original.path};
        REQUIRE(checked_value(source.recover()).status == RecoveryStatus::Complete);
        for (const auto& request : std::vector<ReadRequest>{{runtime_stream, 1}, {runtime_stream, 2},
                 {workflow_stream, 1}, {runtime_stream, 3}, {workflow_stream, 2}}) {
            auto read = checked_value(source.read(request));
            REQUIRE(read.record);
            records.push_back(std::move(*read.record));
        }
    }
    // All layouts are valid D1 journals with the same owner bytes, counts and heads.
    const std::vector<std::vector<std::vector<std::size_t>>> layouts{
        {{0}, {1, 2}, {3, 4}}, {{0}, {1}, {2, 3, 4}}, {{0, 1}, {2, 3}, {4}}};
    for (std::size_t variant = 0; variant < 4U; ++variant) {
        TemporaryLog replacement;
        const auto& layout = layouts[variant == 3U ? 0U : variant];
        {
            LocalFileDurableStore target{replacement.path};
            REQUIRE(target.recover());
            for (std::size_t cut = 0; cut < layout.size(); ++cut) {
                std::vector<DurableRecordEnvelope> members;
                for (const auto index : layout[cut]) members.push_back(records[index]);
                const auto rh = checked_value(target.head(runtime_stream));
                const auto wh = checked_value(target.head(workflow_stream));
                const auto id = variant == 3U && cut == 2U ? DurableBatchId{"foreign-cut"}
                                                                         : session_batch_id(cut);
                REQUIRE(checked_value(target.append({id,
                    {{runtime_stream, rh.next_sequence, rh.last_digest},
                     {workflow_stream, wh.next_sequence, wh.last_digest}}, std::move(members)})).status ==
                    MutationStatus::Committed);
            }
            const auto report = checked_value(target.recover());
            REQUIRE(report.status == RecoveryStatus::Complete);
            REQUIRE(report.committed_batches == 3U && report.committed_records == 5U);
            REQUIRE(checked_value(target.head(runtime_stream)).next_sequence == 4U);
            REQUIRE(checked_value(target.head(workflow_stream)).next_sequence == 3U);
        }
        const auto before = file_bytes(replacement.path);
        const auto before_calls = calls;
        auto reopened = BoundedWorkflowSession::open(replacement.path, graph(), plan(),
                                                     configuration(), factory(calls));
        REQUIRE(calls == before_calls);
        REQUIRE(file_bytes(replacement.path) == before);
        if (variant == 0U) REQUIRE(reopened);
        else REQUIRE(!reopened);
    }
}

TEST_CASE("durable session preserves uncommitted node state across a completed cut") {
    using namespace adelia::durable;
    TemporaryLog original;
    std::size_t calls = 0;
    {
        auto session = checked_value(BoundedWorkflowSession::open(original.path, graph("input", true),
            plan(), configuration(true), factory(calls)));
        const auto attempt = begin(*session);
        REQUIRE(session->continue_work(observed(*session), attempt).coordinator.disposition ==
                CoordinatorOperationDisposition::Committed);
    }
    RuntimeSnapshot saved;
    {
        LocalFileDurableStore source{original.path};
        REQUIRE(source.recover());
        auto record = checked_value(source.read({DurableStreamId{"adelia.fixed-session.runtime"}, 3}));
        REQUIRE(record.record);
        saved = checked_value(decode_runtime_checkpoint(
            checkpoint_tokens(record.record->canonical_payload).at(6)));
    }
    for (const bool altered : {false, true}) {
        auto snapshot = saved;
        auto idle = std::find_if(snapshot.node_states.begin(), snapshot.node_states.end(),
            [](const auto& node) { return node.node == NodeId{"idle"}; });
        REQUIRE(idle != snapshot.node_states.end() && idle->revision == 0U);
        REQUIRE(idle->state.as_string() == "original");
        if (altered) idle->state = TypedPayload::from_string(SchemaId{"text"}, "changed");
        // Native restore validates this checkpoint: the violation is cross-cut continuity.
        const auto config = configuration(true);
        DeterministicRuntime native{graph("input", true), config.runtime_instance,
            std::make_shared<ManualClock>(0), config.transition_budget};
        for (const auto& node : config.nodes) {
            REQUIRE(native.register_node({node.node, std::make_unique<Behavior>(calls), node.output_bindings},
                                          node.initial_state, node.mailbox_capacity));
        }
        REQUIRE(native.seal());
        REQUIRE(native.restore(snapshot));
        TemporaryLog replacement;
        reframe_completed_runtime(original, replacement, snapshot);
        const auto before = file_bytes(replacement.path);
        const auto before_calls = calls;
        auto reopened = BoundedWorkflowSession::open(replacement.path, graph("input", true),
            plan(), configuration(true), factory(calls));
        REQUIRE(calls == before_calls);
        REQUIRE(file_bytes(replacement.path) == before);
        if (altered) REQUIRE(!reopened);
        else REQUIRE(reopened);
    }
}

int main() { return adelia::test::run_all(); }
