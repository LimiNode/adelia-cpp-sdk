#include "graph_support.hpp"

#include <iostream>

std::string greet(const std::string& name) { return "Hello, " + name + "!"; }

int main() try {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"guide.text"}, 1}));
    const auto hello_node = checked(graph.add_node(NodeId{"hello"}, {"greet", text_schema}));
    const auto display_node = checked(graph.add_node(NodeId{"display"}, {"sink", text_schema}));
    const auto hello_in = checked(graph.add_external_input(hello_node, "in", text_schema));
    const auto hello_result_out = checked(graph.add_output(hello_node, "result", text_schema));
    const auto display_in = checked(graph.add_input(display_node, "in", text_schema));
    checked(graph.connect(LinkId{"hello-display"}, hello_result_out, display_in));

    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"hello-world"},
                                 std::make_shared<ManualClock>(0));
    checked(register_typed_transform<std::string, std::string>(
        runtime, graph, hello_in, hello_result_out, greet, guide::text("")));
    checked(runtime.register_node({display_node.id(), std::make_unique<guide::TextSink>()}, guide::text("")));
    checked(runtime.seal());
    checked(runtime.submit(SignalDraft::for_ingress(
        hello_node.id(), hello_in.id(), guide::text("ADELIA"))));
    const auto report = runtime.run();
    guide::require(report.committed == 2U && report.stop_reason == RunStopReason::Idle,
                   "hello world did not complete");
    const auto result = checked(runtime.inspect_node(display_node.id())).state.state.as_string();
    guide::require(result == "Hello, ADELIA!", "unexpected greeting");
    std::cout << result << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
