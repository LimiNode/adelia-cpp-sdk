#include "graph_support.hpp"
#include "temperature.hpp"

#include <array>
#include <iostream>

namespace {

class TemperatureNode final : public adelia::INodeBehavior {
public:
    TemperatureNode(bool publish, bool alert) : m_publish(publish), m_alert(alert) {}
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        using namespace adelia;
        using namespace adelia::standard_nodes;
        if (input.delivered_messages.size() != 1U) return Result<NodeTransitionOutput>::failure(
            {FailureCode::invalid_argument, "one temperature required", false});
        auto sample = decode_payload<guide::Temperature>(input.delivered_messages.front().payload,
            {SchemaId{"guide.temperature-milli-celsius"}, 1}, 8);
        if (!sample) return Result<NodeTransitionOutput>::failure(sample.error());
        auto count = decode_payload<std::int64_t>(input.local_state, {SchemaId{"guide.count"}, 1}, 8);
        if (!count) return Result<NodeTransitionOutput>::failure(count.error());
        NodeTransitionOutput output;
        output.next_state = guide::checked(encode_payload(
            count.value() + (!m_alert || sample.value().milli_celsius > 28000 ? 1 : 0),
            {SchemaId{"guide.count"}, 1}, 8));
        if (m_publish) output.emit("sample", input.delivered_messages.front().payload);
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    bool m_publish;
    bool m_alert;
};

}  // namespace

int main() try {
    using namespace adelia;
    using namespace adelia::standard_nodes;
    using guide::checked;
    GraphBuilder graph;
    const auto temperature_schema = checked(graph.add_schema({SchemaId{"guide.temperature-milli-celsius"}, 1}));
    const auto count_schema = checked(graph.add_schema({SchemaId{"guide.count"}, 1}));
    const auto sensor_node = checked(graph.add_node(NodeId{"sensor"}, {"sensor", count_schema}));
    const auto display_node = checked(graph.add_node(NodeId{"display"}, {"display", count_schema}));
    const auto alarm_node = checked(graph.add_node(NodeId{"alarm"}, {"threshold", count_schema}));
    const auto sensor_in = checked(graph.add_external_input(sensor_node, "in", temperature_schema));
    const auto sensor_sample_out = checked(graph.add_output(sensor_node, "sample", temperature_schema));
    const auto display_in = checked(graph.add_input(display_node, "in", temperature_schema));
    const auto alarm_in = checked(graph.add_input(alarm_node, "in", temperature_schema));
    checked(graph.connect(LinkId{"display"}, sensor_sample_out, display_in));
    checked(graph.connect(LinkId{"alarm"}, sensor_sample_out, alarm_in));
    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"temperature"},
                                 std::make_shared<ManualClock>(0));
    const auto count_state = checked(encode_payload(std::int64_t{0}, {count_schema.id, 1}, 8));
    checked(runtime.register_node({sensor_node.id(), std::make_unique<TemperatureNode>(true, false),
        {{"sample", sensor_sample_out.id(), false}}}, count_state));
    checked(runtime.register_node({display_node.id(), std::make_unique<TemperatureNode>(false, false)}, count_state));
    checked(runtime.register_node({alarm_node.id(), std::make_unique<TemperatureNode>(false, true)}, count_state));
    checked(runtime.seal());
    const std::array<std::int64_t, 3> samples{{21000, 22500, 29000}};
    for (std::size_t index = 0; index < samples.size(); ++index) {
        checked(runtime.submit(SignalDraft::for_ingress(sensor_node.id(), sensor_in.id(),
            checked(encode_payload(guide::Temperature{samples[index]}, {temperature_schema.id, 1}, 8)),
            static_cast<LogicalTime>(index) * 1000)));
    }
    for (LogicalTime now : {0, 1000, 2000}) {
        if (now != 0) {
            checked(runtime.advance_time_to(now - 1));
            guide::require(runtime.run().processed == 0U, "temperature arrived early");
        }
        checked(runtime.advance_time_to(now));
        const auto report = runtime.run();
        guide::require(report.committed == 3U && report.rejected == 0U, "fan-out was not committed");
        std::cout << "t=" << now << ": " << (now == 2000 ? "29.0 C ALERT" : now == 1000 ? "22.5 C OK" : "21.0 C OK") << '\n';
    }
    const auto alarm_state = checked(runtime.inspect_node(alarm_node.id())).state.state;
    guide::require(checked(decode_payload<std::int64_t>(alarm_state, {count_schema.id, 1})) == 1, "expected one alert");
    const auto display_state = checked(runtime.inspect_node(display_node.id())).state.state;
    guide::require(checked(decode_payload<std::int64_t>(display_state, {count_schema.id, 1})) == 3, "display missed samples");
    guide::require(!encode_payload(guide::Temperature{-273151}, {temperature_schema.id, 1}), "invalid sample accepted");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
