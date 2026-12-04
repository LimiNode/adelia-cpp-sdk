#include <adelia/embedded_host.hpp>

#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace {

class EchoBehavior final : public adelia::INodeBehavior {
public:
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        adelia::NodeTransitionOutput output;
        output.next_state = input.local_state;
        return adelia::Result<adelia::NodeTransitionOutput>::success(
            std::move(output));
    }
};

}  // namespace

int main() {
    const std::string source =
        R"json({"format":{"id":"adelia.graph-configuration","major":1,"minor":0},"definition":{"id":"synthetic-host","revision":1},"schemas":[{"id":"state","version":1},{"id":"sample","version":1}],"nodes":[{"id":"node","kind":"synthetic.node","ownership_parent":null,"state_schema":"state","state_schema_version":1}],"ports":[{"id":"input","node":"node","direction":"input","schema":"sample","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":true}],"links":[],"node_configurations":[{"node":"node","contract_version":1,"configuration_ref":"synthetic://node","configuration_revision":1}],"bindings":[{"id":"sample","source":"synthetic.samples","destination":"input","schema":"sample","schema_version":1,"delivery":"push","capacity":4,"overflow":"drop_oldest"}]})json";
    auto document = adelia::graph_config::decode(source);
    if (!document || !adelia::graph_config::validate(document.value()).empty()) return 1;

    adelia::graph_config::NodeImplementationRegistry registry;
    if (!registry.register_implementation(
            {"synthetic.node", 1, "synthetic.node.v1", std::nullopt,
             std::nullopt, {}})) return 1;
    adelia::embedded_host::HostFactory factory;
    factory.create_behavior = [](const adelia::NodeDescriptor&, std::string_view,
                                 const adelia::graph_config::NodeConfiguration&) {
        return adelia::Result<adelia::NodeBehaviorPtr>::success(
            adelia::NodeBehaviorPtr{std::make_unique<EchoBehavior>()});
    };
    auto clock = std::make_shared<adelia::ManualClock>(0);
    adelia::embedded_host::EmbeddedGraphHost host{
        document.take_value(), std::move(registry), std::move(factory),
        adelia::RuntimeInstanceId{"synthetic-host"}, clock};
    if (!host.prepare({{"sample", {},
                       adelia::embedded_host::ExecutionProfile::managed_transition,
                       adelia::embedded_host::RecordingPolicy::none, 10}})) return 1;
    const auto generation = host.start();
    if (!generation) return 1;
    const auto delivered = host.deliver({
        "sample", adelia::TypedPayload::from_string(
                       adelia::SchemaId{"sample"}, "42", 1),
        0, generation.value()});
    if (!delivered) return 1;
    adelia::embedded_host::SyntheticSample future{
        "sample", adelia::TypedPayload::from_string(adelia::SchemaId{"sample"}, "43", 1),
        0, generation.value()};
    future.deliver_at = 1000;
    const auto admitted = host.deliver_report(std::move(future));
    if (!admitted.run || admitted.run->stop_reason != adelia::RunStopReason::FuturePending) return 1;
    if (!host.advance_time_to(999) || host.run_pending().processed != 0U) return 1;
    if (!host.advance_time_to(1000) || host.run_pending().committed != 1U) return 1;
    if (host.run_pending().processed != 0U || !host.stop() || !host.shutdown()) return 1;
    std::cout << "embedded host delivered immediate and scheduled samples\n";
    return 0;
}
