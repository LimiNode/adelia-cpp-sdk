#include "graph_support.hpp"

#include <adelia/integration.hpp>

#include <iostream>
#include <sstream>
#include <string_view>
#include <vector>

namespace {

using guide::checked;
using guide::require;
constexpr std::size_t max_field = 4096;
constexpr std::size_t max_observation = 8192;
constexpr std::size_t max_context = 16384;
constexpr unsigned max_decisions = 8;
const adelia::standard_nodes::SchemaRef event_schema_ref{adelia::SchemaId{"guide.coding.event"}, 1};
const adelia::standard_nodes::SchemaRef state_schema_ref{adelia::SchemaId{"guide.coding.state"}, 1};
const adelia::standard_nodes::SchemaRef command_schema_ref{adelia::SchemaId{"guide.coding.command"}, 1};
const std::string task = "Fix calculator.py: add(a, b) must add its arguments. Read the file, "
    "inspect the failing tests, replace the bug, run_tests, then finish.";
const std::string broken = "def add(a, b):\n    return a - b\n";
const std::string fixed = "def add(a, b):\n    return a + b\n";

std::string hex(std::string_view bytes) {
    if (bytes.empty()) return "-";
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2U);
    for (const auto byte : bytes) {
        const auto value = static_cast<unsigned char>(byte);
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 15U]);
    }
    return result;
}

std::string unhex(const std::string& value, std::size_t bound) {
    if (value == "-") return {};
    require(value.size() % 2U == 0U && value.size() / 2U <= bound, "invalid hex field size");
    auto digit = [](char item) -> unsigned {
        if (item >= '0' && item <= '9') return static_cast<unsigned>(item - '0');
        if (item >= 'a' && item <= 'f') return static_cast<unsigned>(item - 'a') + 10U;
        throw std::runtime_error("invalid lowercase hex field");
    };
    std::string bytes;
    bytes.reserve(value.size() / 2U);
    for (std::size_t index = 0; index < value.size(); index += 2U) {
        bytes.push_back(static_cast<char>((digit(value[index]) << 4U) | digit(value[index + 1U])));
    }
    return bytes;
}

std::vector<std::string> fields(const std::string& line, std::size_t count) {
    require(line.size() <= 65536U, "protocol frame too large");
    std::istringstream input(line);
    std::vector<std::string> result;
    std::string item;
    while (input >> item) {
        require(result.size() < count, "too many protocol fields");
        result.push_back(std::move(item));
    }
    require(result.size() == count, "missing protocol fields");
    return result;
}

struct Proposal {
    std::string action;
    std::string path;
    std::string old_text;
    std::string new_text;
};

Proposal proposal(const std::string& line) {
    const auto parts = fields(line, 5);
    require(parts[0] == "DECISION", "expected DECISION frame");
    require(parts[1].size() <= max_field, "action name too large");
    return {parts[1], unhex(parts[2], max_field), unhex(parts[3], max_field),
        unhex(parts[4], max_field)};
}

std::string frame(const char* kind, const Proposal& value) {
    return std::string(kind) + " " + value.action + " " + hex(value.path) + " " +
        hex(value.old_text) + " " + hex(value.new_text);
}

bool authorized(const Proposal& value) {
    if (value.action == "read_file") return
        (value.path == "calculator.py" || value.path == "test_calculator.py") &&
        value.old_text.empty() && value.new_text.empty();
    if (value.action == "replace_text") return value.path == "calculator.py" &&
        !value.old_text.empty() && value.old_text != value.new_text;
    if (value.action == "run_tests") return value.path.empty() &&
        value.old_text.empty() && value.new_text.empty();
    return value.action == "finish" && value.path.empty() && value.old_text.empty();
}

adelia::TypedPayload payload(std::string bytes, const adelia::standard_nodes::SchemaRef& schema) {
    return checked(adelia::standard_nodes::encode_payload(bytes, schema, 65536));
}

struct State {
    char phase{'I'}; // Initial, Model, Tool, Done or Stopped.
    unsigned decisions{0};
    bool tests_passed{false};
    char pending{'-'};
    std::string context;
};

std::string encode(const State& value) {
    return std::string{value.phase, static_cast<char>('0' + value.decisions),
        value.tests_passed ? '1' : '0', value.pending} + value.context;
}

State decode(const std::string& bytes) {
    require(bytes.size() >= 4U && bytes.size() <= max_context + 4U, "invalid loop state size");
    require(bytes[1] >= '0' && bytes[1] <= '8', "invalid decision counter");
    require(bytes[2] == '0' || bytes[2] == '1', "invalid test state");
    return {bytes[0], static_cast<unsigned>(bytes[1] - '0'), bytes[2] == '1', bytes[3], bytes.substr(4)};
}

// This application node computes the next request; it never calls a model or tool.
class Controller final : public adelia::INodeBehavior {
public:
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        using namespace adelia;
        if (input.delivered_messages.size() != 1U) return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected, "expected one loop event", false});
        auto next = decode(checked(standard_nodes::decode_payload<std::string>(input.local_state, state_schema_ref)));
        const auto event = checked(standard_nodes::decode_payload<std::string>(
            input.delivered_messages.front().payload, event_schema_ref));
        std::string command;
        auto stop = [&](const char* reason) { next.phase = 'S'; command = std::string("STOP ") + reason; };
        if (next.phase == 'I' && event == "START") {
            next.context = task;
            next.phase = 'M';
            command = "MODEL " + hex(next.context);
        } else if (next.phase == 'M' && event.rfind("DECISION ", 0) == 0U) {
            const auto chosen = proposal(event);
            if (next.decisions == max_decisions) stop("decision_budget_exhausted");
            else {
                ++next.decisions;
                if (!authorized(chosen)) stop("tool_denied");
                else if (chosen.action == "finish") {
                    if (!next.tests_passed) stop("finish_requires_passing_tests");
                    else { next.phase = 'D'; command = "DONE " + hex(chosen.new_text); }
                } else {
                    next.phase = 'T';
                    next.pending = chosen.action == "run_tests" ? 't' :
                        (chosen.action == "replace_text" ? 'w' : 'r');
                    if (next.pending == 'w') next.tests_passed = false;
                    command = frame("TOOL", chosen);
                    next.context += "\nAction: " + chosen.action;
                }
            }
        } else if (next.phase == 'T' && event.rfind("RESULT ", 0) == 0U) {
            const auto parts = fields(event, 3);
            require(parts[1] == "0" || parts[1] == "1", "invalid tool result status");
            const auto observation = unhex(parts[2], max_observation);
            if (next.pending == 't') next.tests_passed = parts[1] == "1";
            next.pending = '-';
            next.context += "\nTool " + parts[1] + ": " + observation;
            if (next.decisions == max_decisions) stop("decision_budget_exhausted");
            else { next.phase = 'M'; command = "MODEL " + hex(next.context); }
        } else return Result<NodeTransitionOutput>::failure(
            {FailureCode::transition_rejected, "event does not match pending phase", false});
        if (next.context.size() > max_context) {
            next.context.resize(max_context);
            stop("context_budget_exhausted");
        }
        NodeTransitionOutput output;
        output.next_state = payload(encode(next), state_schema_ref);
        output.emit("request", payload(std::move(command), command_schema_ref));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class Loop {
public:
    Loop() {
        using namespace adelia;
        GraphBuilder graph;
        const auto event_schema = checked(graph.add_schema({event_schema_ref.id, event_schema_ref.version}));
        const auto state_schema = checked(graph.add_schema({state_schema_ref.id, state_schema_ref.version}));
        const auto command_schema = checked(graph.add_schema({command_schema_ref.id, command_schema_ref.version}));
        const auto controller_node = checked(graph.add_node(NodeId{"controller"}, {"coding-loop", state_schema}));
        const auto outbox_node = checked(graph.add_node(NodeId{"outbox"}, {"host-request", command_schema}));
        m_controller_node_id = controller_node.id();
        m_outbox_node_id = outbox_node.id();
        m_controller_event_in_id = checked(graph.add_external_input(controller_node, "event", event_schema)).id();
        const auto controller_request_out = checked(graph.add_output(controller_node, "request", command_schema));
        const auto outbox_in = checked(graph.add_input(outbox_node, "in", command_schema));
        checked(graph.connect(LinkId{"controller-host"}, controller_request_out, outbox_in));
        m_runtime = std::make_unique<DeterministicRuntime>(checked(graph.build()),
            RuntimeInstanceId{"coding-agent"}, std::make_shared<ManualClock>(0));
        checked(m_runtime->register_node({controller_node.id(), std::make_unique<Controller>(),
            {{controller_request_out.local_key(), controller_request_out.id(), false}}}, payload(encode({}), state_schema_ref)));
        checked(m_runtime->register_node({outbox_node.id(), std::make_unique<guide::TextSink>()},
            payload("", command_schema_ref)));
        checked(m_runtime->seal());
    }
    std::string send(std::string event) {
        checked(m_runtime->submit(adelia::SignalDraft::for_ingress(
            m_controller_node_id, m_controller_event_in_id, payload(std::move(event), event_schema_ref))));
        const auto result = m_runtime->run(4);
        require(result.committed == 2U && result.rejected == 0U &&
            result.stop_reason == adelia::RunStopReason::Idle, "loop event refused");
        return checked(m_runtime->inspect_node(m_outbox_node_id)).state.state.as_string();
    }
    std::uint64_t revision() const {
        return checked(m_runtime->inspect_node(m_controller_node_id)).state.revision;
    }
private:
    std::unique_ptr<adelia::DeterministicRuntime> m_runtime;
    adelia::NodeId m_controller_node_id;
    adelia::NodeId m_outbox_node_id;
    adelia::PortId m_controller_event_in_id;
};

struct FakeTools {
    std::string source{broken};
    unsigned calls{0};
    std::string invoke(const Proposal& chosen) {
        require(authorized(chosen) && chosen.action != "finish", "unauthorized tool dispatch");
        ++calls;
        // The host records one bounded provider observation around the local
        // tool call.  The adapter does not authorize the tool or retry it;
        // it only binds the returned observation to this logical submission.
        using namespace adelia::integration;
        const auto attempt_id = "tool-" + std::to_string(calls);
        std::string delivered;
        auto attempt = guide::checked(ProviderAttempt::create(
            {attempt_id, "coding-tool", chosen.action, 100, 1},
            [&](const ProviderAttemptCompletion& completion) {
                delivered = completion.payload;
                return adelia::Result<void>::success();
            }));
        bool success = true;
        std::string observation;
        if (chosen.action == "read_file") observation = chosen.path == "calculator.py" ? source :
            "assert add(2, 3) == 5; assert add(-4, 1) == -3";
        else if (chosen.action == "replace_text") {
            const auto first = source.find(chosen.old_text);
            success = first != std::string::npos &&
                source.find(chosen.old_text, first + chosen.old_text.size()) == std::string::npos;
            if (success) source.replace(first, chosen.old_text.size(), chosen.new_text);
            observation = success ? "one replacement applied" : "replacement precondition failed";
        } else {
            success = source == fixed;
            observation = success ? "2 tests passed" : "2 tests failed: add subtracts";
        }
        const auto accepted = attempt.accept(
            {attempt_id, 1, static_cast<adelia::LogicalTime>(calls),
             success ? ProviderAttemptOutcome::success : ProviderAttemptOutcome::failure,
             observation},
            static_cast<adelia::LogicalTime>(calls));
        require(accepted && accepted.value().admitted() &&
                    accepted.value().delivery == ProviderAttemptDeliveryState::delivered,
                "tool observation was not accepted");
        require(delivered == observation, "tool observation was not recorded");
        return std::string("RESULT ") + (success ? "1 " : "0 ") + hex(observation);
    }
};

template <typename Function>
void must_refuse(Function&& operation) {
    bool refused = false;
    try { operation(); } catch (const std::exception&) { refused = true; }
    require(refused, "negative fixture unexpectedly succeeded");
}

void recorded() {
    Loop loop;
    FakeTools tools;
    const std::vector<Proposal> model{
        {"read_file", "calculator.py", "", ""}, {"run_tests", "", "", ""},
        {"replace_text", "calculator.py", "return a - b", "return a + b"},
        {"run_tests", "", "", ""}, {"finish", "", "", "fixed and tested"}};
    auto command = loop.send("START");
    for (const auto& chosen : model) {
        require(command.rfind("MODEL ", 0) == 0U, "expected another model request");
        command = loop.send(frame("DECISION", chosen));
        if (chosen.action != "finish") {
            require(command == frame("TOOL", chosen), "authorized proposal changed");
            command = loop.send(tools.invoke(chosen));
        }
    }
    require(command == "DONE " + hex("fixed and tested") && tools.calls == 4 && tools.source == fixed,
        "recorded coding task did not finish with verified fixture");
    std::cout << "task -> model -> read_file -> failing tests -> replace_text -> passing tests -> finish\n";

    for (const auto& denied : std::vector<Proposal>{{"shell", "", "", ""},
            {"read_file", "../secret", "", ""}, {"replace_text", "test_calculator.py", "a", "b"}}) {
        Loop guarded;
        require(guarded.send("START").rfind("MODEL ", 0) == 0U, "missing initial request");
        require(guarded.send(frame("DECISION", denied)) == "STOP tool_denied", "tool policy bypassed");
    }
    Loop premature;
    premature.send("START");
    require(premature.send(frame("DECISION", {"finish", "", "", "done"})) ==
        "STOP finish_requires_passing_tests", "unverified finish accepted");
    Loop pending;
    pending.send("START");
    const auto before = pending.revision();
    must_refuse([&] { pending.send("RESULT 1 " + hex("stale")); });
    require(pending.revision() == before, "stale result changed controller state");
    must_refuse([&] { proposal("DECISION read_file 7g - -"); });
    must_refuse([&] { proposal("DECISION run_tests - - - extra"); });
    must_refuse([&] { proposal("DECISION read_file " + hex(std::string(max_field + 1U, 'a')) + " - -"); });
    Loop modified;
    FakeTools dirty;
    dirty.source = fixed;
    modified.send("START");
    const Proposal tests{"run_tests", "", "", ""};
    modified.send(frame("DECISION", tests));
    modified.send(dirty.invoke(tests));
    const Proposal edit{"replace_text", "calculator.py", "return a + b", "return a - b"};
    modified.send(frame("DECISION", edit));
    modified.send(dirty.invoke(edit));
    require(modified.send(frame("DECISION", {"finish", "", "", "done"})) ==
        "STOP finish_requires_passing_tests", "edit reused an old passing verdict");

    Loop bounded;
    FakeTools repeated;
    bounded.send("START");
    for (unsigned index = 0; index < max_decisions; ++index) {
        const Proposal read{"read_file", "calculator.py", "", ""};
        require(bounded.send(frame("DECISION", read)).rfind("TOOL ", 0) == 0U, "early budget stop");
        command = bounded.send(repeated.invoke(read));
    }
    require(command == "STOP decision_budget_exhausted" && repeated.calls == max_decisions,
        "model/tool loop exceeded decision budget");
    must_refuse([&] { bounded.send(frame("DECISION", model.front())); });
    std::cout << "recorded model calls=5; fake tool calls=4; network calls=0\n"
        << "tool/path/phase/finish refusals and decision budget checked\n";
}

int interactive() {
    Loop loop;
    auto command = loop.send("START");
    while (true) {
        std::cout << command << std::endl;
        if (command.rfind("DONE ", 0) == 0U) return 0;
        if (command.rfind("STOP ", 0) == 0U) return 2;
        std::string line;
        char byte = 0;
        while (std::cin.get(byte) && byte != '\n') {
            require(line.size() < 65536U, "protocol input too large");
            if (byte != '\r') line.push_back(byte);
        }
        require(!line.empty() && (std::cin || std::cin.eof()), "missing external response");
        command = loop.send(std::move(line));
    }
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--stdio") return interactive();
    require(argc == 1, "usage: adelia_coding_agent [--stdio]");
    recorded();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
