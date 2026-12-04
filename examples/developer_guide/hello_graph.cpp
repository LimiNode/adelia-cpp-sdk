#include "graph_support.hpp"

#include <iostream>

namespace {

std::string uppercase(const std::string& input) {
    auto result = input;
    for (auto& character : result) if (character >= 'a' && character <= 'z') {
        character = static_cast<char>(character - 'a' + 'A');
    }
    return result;
}

void demonstrate(const char* recipient) {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const GraphNodeSpec operation{"uppercase", text_schema};
    const auto upper_node = checked(graph.add_node(NodeId{"upper"}, operation));
    const auto second_node = checked(graph.add_node(NodeId{"second"}, operation));
    const auto sink_node = checked(graph.add_node(NodeId{recipient}, {"sink", text_schema}));
    const auto upper_in = checked(graph.add_external_input(upper_node, "in", text_schema));
    const auto second_in = checked(graph.add_external_input(second_node, "in", text_schema));
    const auto upper_result_out = checked(graph.add_output(upper_node, "result", text_schema));
    const auto second_result_out = checked(graph.add_output(second_node, "result", text_schema));
    const auto sink_in = checked(graph.add_required_input(sink_node, "in", text_schema));
    checked(graph.connect(LinkId{"first-sink"}, upper_result_out, sink_in));
    checked(graph.connect(LinkId{"second-sink"}, second_result_out, sink_in));
    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"hello"},
                                 std::make_shared<ManualClock>(0));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, upper_in, upper_result_out, uppercase, guide::text("")));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, second_in, second_result_out, uppercase, guide::text("")));
    checked(runtime.register_node({sink_node.id(), std::make_unique<guide::TextSink>()}, guide::text("")));
    checked(runtime.seal());
    for (const auto& endpoint : {std::make_pair(upper_node.id(), upper_in.id()),
                                 std::make_pair(second_node.id(), second_in.id())}) {
        checked(runtime.submit(SignalDraft::for_ingress(
            endpoint.first, endpoint.second, guide::text("hello adelia"))));
    }
    const auto report = runtime.run();
    guide::require(report.committed == 4U && report.rejected == 0U, "graph did not commit four steps");
    const auto result = checked(runtime.inspect_node(sink_node.id()));
    guide::require(result.state.state.as_string() == "HELLO ADELIA", "unexpected sink result");
    guide::require(upper_result_out.id() != second_result_out.id(), "local keys collided");
    auto wrong_payload = guide::text("wrong revision");
    wrong_payload.version = 2;
    guide::require(!decode_payload<std::string>(wrong_payload, {text_schema.id, text_schema.version}), "wrong codec revision accepted");
    std::cout << recipient << ": " << result.state.state.as_string() << "; committed=4\n";
}

}  // namespace

int main() try {
    demonstrate("display");
    demonstrate("alarm");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
