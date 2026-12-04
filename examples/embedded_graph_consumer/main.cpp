#include <adelia/graph_config.hpp>
#include "consumer_support.hpp"

#include <iostream>
#include <string>

int main() {
    const std::string source =
        R"json({"format":{"id":"adelia.graph-configuration","major":1,"minor":0},"definition":{"id":"synthetic-telemetry","revision":1},"schemas":[{"id":"state","version":1},{"id":"number","version":1}],"nodes":[{"id":"source","kind":"telemetry-source","ownership_parent":null,"state_schema":"state","state_schema_version":1},{"id":"threshold","kind":"threshold-evaluator","ownership_parent":null,"state_schema":"state","state_schema_version":1}],"ports":[{"id":"source-input","node":"source","direction":"input","schema":"number","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":true},{"id":"source-output","node":"source","direction":"output","schema":"number","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":false},{"id":"threshold-input","node":"threshold","direction":"input","schema":"number","schema_version":1,"required":true,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":false}],"links":[{"id":"source-threshold","source":"source-output","destination":"threshold-input"}],"node_configurations":[{"node":"source","contract_version":1,"configuration_ref":"synthetic://temperature","configuration_revision":1},{"node":"threshold","contract_version":1,"configuration_ref":"threshold://50","configuration_revision":1}],"bindings":[{"id":"temperature","source":"synthetic.temperature","destination":"source-input","schema":"number","schema_version":1,"delivery":"push","capacity":8,"overflow":"drop_oldest"}]})json";
    const auto document = adelia::graph_config::decode(source);
    if (!document) return 1;
    if (!adelia::graph_config::validate(document.value()).empty()) return 1;

    adelia::graph_config::NodeImplementationRegistry registry;
    using namespace adelia::examples::embedded_graph;
    if (!registry.register_implementation({"telemetry-source", 1, "synthetic.source", std::nullopt, std::nullopt, telemetry_compatibility})) return 1;
    if (!registry.register_implementation({"threshold-evaluator", 1, "synthetic.threshold", std::nullopt, std::nullopt, threshold_compatibility})) return 1;
    const auto evaluation = evaluate(document.value(), registry);
    if (!evaluation) return 1;
    std::cout << "synthetic.temperature=" << evaluation.value().sample
              << " threshold=" << evaluation.value().threshold << ' '
              << (evaluation.value().exceeded ? "exceeded" : "within")
              << '\n';
    return 0;
}
