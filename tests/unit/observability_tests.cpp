#include "test.hpp"

#include <adelia/observability.hpp>

#include <algorithm>
#include <string>

using namespace adelia;
using namespace adelia::graph_config;
using namespace adelia::observability;

namespace {

GraphConfigurationDocument fixture() {
    GraphConfigurationDocument document;
    document.format = {"adelia.graph-configuration", 1, 0};
    document.definition = {"obs", 1};
    document.topology.schemas = {{SchemaId{"state"}, 1}, {SchemaId{"value"}, 1}};
    document.topology.nodes = {
        {NodeId{"source"}, "source\"node", std::nullopt, SchemaId{"state"}, 1},
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"state"}, 1}};
    document.topology.nodes[1].kind = std::string{"sink\\"} + char{1} +
                                      std::string{"\xc3\xa9"};
    document.topology.ports = {
        {PortId{"source-out"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"value"}, 1, false, false, false, false, false},
        {PortId{"sink-in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"value"}, 1, true, false, false, false, false}};
    document.topology.links = {{LinkId{"source-sink"}, PortId{"source-out"}, PortId{"sink-in"}}};
    document.node_configurations = {
        {NodeId{"source"}, 1, "host://source", 1},
        {NodeId{"sink"}, 1, "host://sink", 1}};
    return document;
}

JournalPage page_fixture() {
    JournalPage page;
    page.runtime_instance = RuntimeInstanceId{"runtime"};
    page.logical_time = 7;
    page.through_journal_sequence = 2;
    page.next_sequence = 3;
    JournalRecord first;
    first.runtime_instance = page.runtime_instance;
    first.journal_sequence = 1;
    first.kind = JournalKind::signal_accepted;
    first.time = 1;
    first.event_id = EventId{"event-1"};
    first.trace_id = TraceId{"trace\"1"};
    first.node = NodeId{"source"};
    first.detail = "line\nvalue";
    JournalRecord second = first;
    second.journal_sequence = 2;
    second.kind = JournalKind::transition_completed;
    second.event_id = EventId{"event-2"};
    page.records = {std::move(first), std::move(second)};
    return page;
}

}  // namespace

TEST_CASE("observability graph exports are stable and escaped") {
    auto first = fixture();
    auto second = first;
    std::reverse(second.topology.nodes.begin(), second.topology.nodes.end());
    std::reverse(second.topology.ports.begin(), second.topology.ports.end());
    REQUIRE(export_graph_dot(first));
    REQUIRE(export_graph_json(first));
    REQUIRE(export_graph_dot(first).value() == export_graph_dot(second).value());
    REQUIRE(export_graph_json(first).value() == export_graph_json(second).value());
    REQUIRE(export_graph_dot(first).value().find("source\\\"node") != std::string::npos);
    const auto escaped_kind = std::string{"sink"} + std::string(4U, '\\') + "x01" +
                              std::string(2U, '\\') + "xc3" + std::string(2U, '\\') + "xa9";
    REQUIRE(export_graph_dot(first).value().find(escaped_kind) != std::string::npos);
    const auto decoded = decode(export_graph_json(first).value());
    REQUIRE(decoded);
    REQUIRE(encode(decoded.value()).value() == export_graph_json(first).value());
}

TEST_CASE("observability graph limits and validation fail closed") {
    const auto document = fixture();
    const auto dot = export_graph_dot(document);
    REQUIRE(dot);
    auto exact = ExportLimits{};
    exact.max_output_bytes = dot.value().size();
    REQUIRE(export_graph_dot(document, exact));
    exact.max_output_bytes = dot.value().size() - 1U;
    REQUIRE((!export_graph_dot(document, exact)));

    auto short_string = ExportLimits{};
    short_string.max_string_bytes = document.topology.nodes[1].kind.size() - 1U;
    REQUIRE((!export_graph_dot(document, short_string)));
    auto short_records = ExportLimits{};
    short_records.max_graph_records = 1U;
    REQUIRE((!export_graph_json(document, short_records)));

    auto invalid = document;
    invalid.topology.links.front().destination = PortId{"missing"};
    const auto rejected = export_graph_dot(invalid);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == FailureCode::invalid_argument);
}

TEST_CASE("observability run report and trace are versioned and bounded") {
    RunReport report;
    report.processed = 1;
    report.rejected = 1;
    report.stop_reason = RunStopReason::Idle;
    report.last_rejection = FailureObservation{FailureCode::invalid_argument, "bad\ninput", false};
    const auto encoded_report = export_run_report_json(report);
    REQUIRE(encoded_report);
    REQUIRE(encoded_report.value().find("adelia.run-report") != std::string::npos);
    FailureObservation bytes{FailureCode::internal_error,
                             std::string_view{"bad\xff", 4U}, false};
    report.operational_failure = bytes;
    report.stop_reason = RunStopReason::OperationalFailure;
    report.current_step_uncertain = true;
    const auto escaped = export_run_report_json(report);
    REQUIRE(escaped);
    REQUIRE(escaped.value().find("\\u00ff") != std::string::npos);
    auto bad_report = report;
    bad_report.stop_reason = static_cast<RunStopReason>(99);
    REQUIRE((!export_run_report_json(bad_report)));
    bad_report = report;
    bad_report.operational_failure->message_size = 193U;
    REQUIRE((!export_run_report_json(bad_report)));
    const auto page = page_fixture();
    const auto trace = export_trace_json(page);
    REQUIRE(trace);
    REQUIRE(trace.value().find("perspectives") != std::string::npos);
    REQUIRE(trace.value().find("trace\\\"1") != std::string::npos);
    REQUIRE((!export_trace_json(page, ExportLimits{32U, 16U, 100U, 2U})));
    auto invalid = page;
    invalid.records[1].journal_sequence = 4;
    REQUIRE((!export_trace_json(invalid)));
    invalid = page;
    invalid.records[0].runtime_instance = RuntimeInstanceId{"other"};
    REQUIRE((!export_trace_json(invalid)));
    invalid = page;
    invalid.next_sequence = 4U;
    REQUIRE((!export_trace_json(invalid)));
}

TEST_CASE("reviewer bundle carries bounded digests and no runtime claim") {
    auto document = fixture();
    RunReport report;
    auto page = page_fixture();
    const auto before_graph = export_graph_json(document).value();
    const auto before_trace = export_trace_json(page).value();
    const auto bundle = make_reviewer_bundle(document, report, page, "candidate");
    REQUIRE(bundle);
    REQUIRE(bundle.value().manifest_json.find("atomic_capture_claimed\":false") != std::string::npos);
    REQUIRE(bundle.value().manifest_json.find("sha256") != std::string::npos);
    const auto total = bundle.value().manifest_json.size() + bundle.value().graph_json.size() +
                       bundle.value().graph_dot.size() + bundle.value().run_report_json.size() +
                       bundle.value().trace_json.size();
    ExportLimits exact{total, 16384U, 10000U, 256U};
    REQUIRE(make_reviewer_bundle(document, report, page_fixture(), "candidate", exact));
    exact.max_output_bytes = total - 1U;
    REQUIRE((!make_reviewer_bundle(document, report, page_fixture(), "candidate", exact)));

    REQUIRE(make_reviewer_bundle(document, report, page, "candidate"));
    REQUIRE(export_graph_json(document).value() == before_graph);
    REQUIRE(export_trace_json(page).value() == before_trace);
    REQUIRE((!make_reviewer_bundle(document, report, page, "candidate",
                                   ExportLimits{128U, 64U, 100U, 10U})));
}

int main() { return adelia::test::run_all(); }
