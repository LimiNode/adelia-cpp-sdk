#include <adelia/observability.hpp>

#include <iostream>

int main() {
    using namespace adelia;
    using namespace adelia::graph_config;
    using namespace adelia::observability;

    GraphConfigurationDocument document;
    document.format = {"adelia.graph-configuration", 1, 0};
    document.definition = {"observability-example", 1};
    document.topology.schemas = {{SchemaId{"state"}, 1}};
    document.topology.nodes = {
        {NodeId{"node"}, "example", std::nullopt, SchemaId{"state"}, 1}};
    document.node_configurations = {
        {NodeId{"node"}, 1, "host://example", 1}};

    RunReport report;
    JournalPage page;
    page.runtime_instance = RuntimeInstanceId{"example-runtime"};
    page.through_journal_sequence = 0;
    page.next_sequence = 1;

    const auto before_graph = export_graph_json(document);
    const auto before_report = export_run_report_json(report);
    const auto before_trace = export_trace_json(page);
    if (!before_graph || !before_report || !before_trace) {
        std::cerr << "unable to prepare observation inputs\n";
        return 1;
    }
    const auto bundle = make_reviewer_bundle(
        document, report, page, "local-example");
    if (!bundle) {
        std::cerr << bundle.error().message << '\n';
        return 1;
    }
    if (export_graph_json(document).value() != before_graph.value() ||
        export_run_report_json(report).value() != before_report.value() ||
        export_trace_json(page).value() != before_trace.value()) {
        std::cerr << "observation export mutated its inputs\n";
        return 1;
    }
    std::cout << bundle.value().graph_dot;
    std::cout << "observations: " << bundle.value().run_report_json.size()
              << " report bytes, " << bundle.value().trace_json.size()
              << " trace bytes\n";
    return 0;
}
