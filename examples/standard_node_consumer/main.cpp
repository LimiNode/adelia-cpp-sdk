#include <adelia/embedded_host.hpp>
#include <adelia/standard_nodes.hpp>

#include <iostream>
#include <memory>
#include <string_view>

namespace {

class SinkBehavior final : public adelia::INodeBehavior {
public:
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U) {
            return adelia::Result<adelia::NodeTransitionOutput>::failure(
                {adelia::FailureCode::invalid_argument,
                 "sink expects one message", false});
        }
        adelia::NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return adelia::Result<adelia::NodeTransitionOutput>::success(
            std::move(output));
    }
};

}  // namespace

int main() {
    using namespace adelia;
    using namespace adelia::embedded_host;
    using namespace adelia::standard_nodes;

    graph_config::GraphConfigurationDocument document;
    document.format = {"adelia.graph-configuration", 1, 0};
    document.definition = {"standard-node-consumer", 1};
    document.topology.schemas = {
        {SchemaId{"state"}, 1}, {SchemaId{"text"}, 1},
        {SchemaId{"upper"}, 1}};
    document.topology.nodes = {
        {NodeId{"transform"}, "local-transform", std::nullopt,
         SchemaId{"state"}, 1},
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"upper"}, 1}};
    document.topology.ports = {
        {PortId{"transform-in"}, NodeId{"transform"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true},
        {PortId{"transform-out"}, NodeId{"transform"}, PortDirection::output,
         SchemaId{"upper"}, 1, false, false, false, false, false},
        {PortId{"sink-in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"upper"}, 1, true, false, false, false, false}};
    document.topology.links = {
        {LinkId{"transform-sink"}, PortId{"transform-out"},
         PortId{"sink-in"}}};
    document.node_configurations = {
        {NodeId{"transform"}, 1, "local-transform-v1", 1},
        {NodeId{"sink"}, 1, "sink-v1", 1}};
    document.bindings = {{"input", "example", PortId{"transform-in"},
                          SchemaId{"text"}, 1, graph_config::DeliveryMode::push,
                          4, graph_config::OverflowPolicy::drop_oldest, 0}};

    graph_config::NodeImplementationRegistry registry;
    if (!registry.register_implementation(
            {"local-transform", 1, "local-transform-v1", std::nullopt,
             std::nullopt, {}}) ||
        !registry.register_implementation(
            {"sink", 1, "sink-v1", std::nullopt, std::nullopt, {}})) {
        return 1;
    }

    embedded_host::HostFactory factory;
    factory.create_behavior = [](const NodeDescriptor& node,
                                 std::string_view token,
                                 const graph_config::NodeConfiguration&) {
        if (token == "local-transform-v1") {
            LocalFunctionAdapterConfig config;
            config.node = node.id;
            config.output_key = "result";
            config.input_port = PortId{"transform-in"};
            config.state_schema = {SchemaId{"state"}, 1};
            config.input_schema = {SchemaId{"text"}, 1};
            config.output_schema = {SchemaId{"upper"}, 1};
            config.function = [](const TypedPayload& input) {
                auto output = TypedPayload::from_string(
                    SchemaId{"upper"}, input.as_string(), 1);
                for (auto& byte : output.bytes) {
                    if (byte >= 'a' && byte <= 'z') byte = static_cast<std::uint8_t>(byte - 'a' + 'A');
                }
                return Result<TypedPayload>::success(std::move(output));
            };
            return make_local_function_adapter(std::move(config));
        }
        if (token == "sink-v1") {
            return Result<NodeBehaviorPtr>::success(
                NodeBehaviorPtr{std::make_unique<SinkBehavior>()});
        }
        return Result<NodeBehaviorPtr>::failure(
            {FailureCode::not_found, "unknown host implementation token", false});
    };
    factory.create_output_bindings = [](const NodeDescriptor& node, std::string_view,
                                        const graph_config::NodeConfiguration&) {
        std::vector<OutputPortBinding> outputs;
        if (node.id == NodeId{"transform"}) outputs.push_back({"result", PortId{"transform-out"}, false});
        return Result<std::vector<OutputPortBinding>>::success(std::move(outputs));
    };

    auto clock = std::make_shared<ManualClock>(0);
    EmbeddedGraphHost host{std::move(document), std::move(registry),
                           std::move(factory), RuntimeInstanceId{"consumer"},
                           clock};
    auto prepared = host.prepare({{"input", {}, ExecutionProfile::managed_transition,
                       RecordingPolicy::none, 10}});
    if (!prepared) { std::cerr << "prepare: " << prepared.error().message << '\n'; return 1; }
    const auto generation = host.start();
    if (!generation) { std::cerr << "start: " << generation.error().message << '\n'; return 1; }
    auto delivery = host.deliver({"input", TypedPayload::from_string(
                                  SchemaId{"text"}, "adelia", 1),
                       0, generation.value()});
    if (!delivery) { std::cerr << "deliver: " << delivery.error().message << '\n'; return 1; }

    const auto inspection = host.runtime()->inspect();
    if (!inspection) { std::cerr << "inspect: " << inspection.error().message << '\n'; return 1; }
    const auto* sink = inspection.value().find_node(NodeId{"sink"});
    if (sink == nullptr || sink->state.as_string() != "ADELIA") { std::cerr << "sink mismatch\n"; return 1; }
    std::cout << sink->state.as_string() << '\n';
    return host.shutdown() ? 0 : 1;
}
