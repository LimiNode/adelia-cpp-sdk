#include <adelia/embedded_host.hpp>

#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

std::optional<double> parse_threshold(std::string_view configuration_ref) {
    constexpr std::string_view prefix = "threshold://";
    if (configuration_ref.substr(0U, prefix.size()) != prefix ||
        configuration_ref.size() == prefix.size()) {
        return std::nullopt;
    }

    const auto digits = configuration_ref.substr(prefix.size());
    double value = 0.0;
    for (const char digit : digits) {
        if (digit < '0' || digit > '9') return std::nullopt;
        value = value * 10.0 + static_cast<double>(digit - '0');
        if (value > 1000000.0) return std::nullopt;
    }
    return value;
}

std::optional<double> parse_unsigned_sample(std::string_view text) {
    if (text.empty()) return std::nullopt;
    double value = 0.0;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return std::nullopt;
        value = value * 10.0 + static_cast<double>(digit - '0');
        if (value > 1000000.0) return std::nullopt;
    }
    return value;
}

class SourceBehavior final : public adelia::INodeBehavior {
public:
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U) {
            return adelia::Result<adelia::NodeTransitionOutput>::failure({
                adelia::FailureCode::invalid_argument,
                "MGC demo source expects exactly one telemetry sample", false});
        }

        adelia::NodeTransitionOutput output;
        output.next_state = input.local_state;
        adelia::SignalDraft forwarded;
        forwarded.source_port = adelia::PortId{"source-output"};
        forwarded.destination = adelia::NodeId{"threshold"};
        forwarded.destination_port = adelia::PortId{"threshold-input"};
        forwarded.payload = input.delivered_messages.front().payload;
        output.outgoing.push_back(std::move(forwarded));
        return adelia::Result<adelia::NodeTransitionOutput>::success(
            std::move(output));
    }
};

class ThresholdBehavior final : public adelia::INodeBehavior {
public:
    ThresholdBehavior(double threshold, std::string threshold_text)
        : m_threshold(threshold), m_threshold_text(std::move(threshold_text)) {}

    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U) {
            return adelia::Result<adelia::NodeTransitionOutput>::failure({
                adelia::FailureCode::invalid_argument,
                "MGC demo threshold expects exactly one telemetry sample", false});
        }

        const auto value = parse_unsigned_sample(
            input.delivered_messages.front().payload.as_string());
        if (!value) {
            return adelia::Result<adelia::NodeTransitionOutput>::failure({
                adelia::FailureCode::invalid_argument,
                "MGC demo telemetry sample is not a bounded unsigned integer", false});
        }

        // `exceeded` means a strict breach; equality remains `within`.
        adelia::NodeTransitionOutput output;
        output.next_state = adelia::TypedPayload::from_string(
            adelia::SchemaId{"state"},
            "value=" + input.delivered_messages.front().payload.as_string() +
                " threshold=" + m_threshold_text +
                " result=" + (*value > m_threshold ? "exceeded" : "within"));
        return adelia::Result<adelia::NodeTransitionOutput>::success(
            std::move(output));
    }

private:
    double m_threshold;
    std::string m_threshold_text;
};

bool has_runtime_handoff(const adelia::RuntimeInspectionSnapshot& inspection) {
    for (const auto& record : inspection.journal_records) {
        if (record.kind == adelia::JournalKind::outgoing_signal_created &&
            record.origin == adelia::NodeId{"source"} &&
            record.destination == adelia::NodeId{"threshold"} &&
            record.source_port == adelia::PortId{"source-output"} &&
            record.destination_port == adelia::PortId{"threshold-input"}) {
            return true;
        }
    }
    return false;
}

bool same_digest(const adelia::QualifiedDigest& lhs,
                 const adelia::QualifiedDigest& rhs) {
    return lhs.profile.canonical_profile_id == rhs.profile.canonical_profile_id &&
           lhs.profile.canonical_profile_revision ==
               rhs.profile.canonical_profile_revision &&
           lhs.profile.algorithm_id == rhs.profile.algorithm_id &&
           lhs.profile.algorithm_revision == rhs.profile.algorithm_revision &&
           lhs.value_hex == rhs.value_hex;
}

std::optional<std::string> threshold_state(
    const adelia::embedded_host::EmbeddedGraphHost& host) {
    const auto* runtime = host.runtime();
    if (!runtime) return std::nullopt;
    const auto inspection = runtime->inspect();
    if (!inspection) return std::nullopt;
    const auto* node = inspection.value().find_node(adelia::NodeId{"threshold"});
    return node ? std::optional<std::string>{node->state.as_string()}
                : std::nullopt;
}

}  // namespace

int main() {
    // This string stands in for the document emitted by the MGC graph editor.
    // It remains a versioned ADELIA graph configuration, not an MGC runtime
    // object or a provider/effect permission.
    const std::string graph_editor_export =
        R"json({"format":{"id":"adelia.graph-configuration","major":1,"minor":0},"definition":{"id":"mgc-threshold-demo","revision":1},"schemas":[{"id":"state","version":1},{"id":"telemetry","version":1}],"nodes":[{"id":"source","kind":"mgc.synthetic.source","ownership_parent":null,"state_schema":"state","state_schema_version":1},{"id":"threshold","kind":"mgc.threshold","ownership_parent":null,"state_schema":"state","state_schema_version":1}],"ports":[{"id":"source-input","node":"source","direction":"input","schema":"telemetry","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":true},{"id":"source-output","node":"source","direction":"output","schema":"telemetry","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":false},{"id":"threshold-input","node":"threshold","direction":"input","schema":"telemetry","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":false}],"links":[{"id":"source-threshold","source":"source-output","destination":"threshold-input"}],"node_configurations":[{"node":"source","contract_version":1,"configuration_ref":"synthetic://market-data","configuration_revision":1},{"node":"threshold","contract_version":1,"configuration_ref":"threshold://50","configuration_revision":1}],"bindings":[{"id":"market-data","source":"synthetic.market-data","destination":"source-input","schema":"telemetry","schema_version":1,"delivery":"push","capacity":4,"overflow":"drop_oldest"}]})json";

    auto decoded = adelia::graph_config::decode(graph_editor_export);
    if (!decoded || !adelia::graph_config::validate(decoded.value()).empty()) {
        std::cerr << "graph editor configuration rejected\n";
        return 1;
    }
    auto document = decoded.take_value();

    const auto encoded = adelia::graph_config::encode(document);
    const auto roundtrip = encoded ? adelia::graph_config::decode(encoded.value())
                                   : adelia::Result<adelia::graph_config::GraphConfigurationDocument>::failure(
                                         {adelia::FailureCode::internal_error,
                                          "graph configuration encode failed", false});
    const auto reencoded = roundtrip ? adelia::graph_config::encode(roundtrip.value())
                                      : adelia::Result<std::string>::failure(
                                            {adelia::FailureCode::internal_error,
                                             "graph configuration round-trip decode failed", false});
    const auto topology_id = adelia::graph_config::topology_fingerprint(document);
    const auto roundtrip_topology_id = roundtrip
                                           ? adelia::graph_config::topology_fingerprint(roundtrip.value())
                                           : adelia::Result<std::string>::failure(
                                                 {adelia::FailureCode::internal_error,
                                                  "round-trip topology identity unavailable", false});
    const auto host_id = adelia::graph_config::host_configuration_fingerprint(document);
    const auto roundtrip_host_id = roundtrip
                                       ? adelia::graph_config::host_configuration_fingerprint(roundtrip.value())
                                       : adelia::Result<adelia::QualifiedDigest>::failure(
                                             {adelia::FailureCode::internal_error,
                                              "round-trip host identity unavailable", false});
    if (!encoded || !roundtrip || !reencoded || encoded.value() != reencoded.value() ||
        !topology_id || !roundtrip_topology_id ||
        topology_id.value() != roundtrip_topology_id.value() || !host_id ||
        !roundtrip_host_id || !same_digest(host_id.value(), roundtrip_host_id.value())) {
        std::cerr << "graph configuration round-trip identity check failed\n";
        return 1;
    }

    adelia::graph_config::NodeImplementationRegistry registry;
    if (!registry.register_implementation({
            "mgc.synthetic.source", 1, "mgc.synthetic.source.v1", std::nullopt,
            std::nullopt,
            [](const adelia::NodeDescriptor&,
               const std::vector<adelia::PortDescriptor>& ports,
               std::string_view configuration, std::uint64_t revision) {
                return ports.size() == 2U && revision == 1U &&
                               configuration == "synthetic://market-data"
                           ? adelia::Result<void>::success()
                           : adelia::Result<void>::failure({
                                 adelia::FailureCode::invalid_argument,
                                 "MGC source configuration is incompatible", false});
            }}) ||
        !registry.register_implementation({
            "mgc.threshold", 1, "mgc.threshold.v1", std::nullopt, std::nullopt,
            [](const adelia::NodeDescriptor&,
               const std::vector<adelia::PortDescriptor>& ports,
               std::string_view configuration, std::uint64_t revision) {
                return ports.size() == 1U && revision == 1U &&
                               parse_threshold(configuration).has_value()
                           ? adelia::Result<void>::success()
                           : adelia::Result<void>::failure({
                                 adelia::FailureCode::invalid_argument,
                                 "MGC threshold configuration is incompatible", false});
            }})) {
        std::cerr << "registry registration failed\n";
        return 1;
    }

    adelia::embedded_host::HostFactory factory;
    factory.create_behavior = [](const adelia::NodeDescriptor& node,
                                 std::string_view token,
                                 const adelia::graph_config::NodeConfiguration& configuration) {
        if (node.id == adelia::NodeId{"source"} &&
            token == "mgc.synthetic.source.v1") {
            return adelia::Result<adelia::NodeBehaviorPtr>::success(
                adelia::NodeBehaviorPtr{std::make_unique<SourceBehavior>()});
        }
        if (node.id == adelia::NodeId{"threshold"} && token == "mgc.threshold.v1") {
            const auto threshold = parse_threshold(configuration.configuration_ref);
            if (threshold) {
                constexpr std::string_view prefix = "threshold://";
                return adelia::Result<adelia::NodeBehaviorPtr>::success(
                    adelia::NodeBehaviorPtr{
                        std::make_unique<ThresholdBehavior>(
                            *threshold,
                            std::string{configuration.configuration_ref.substr(prefix.size())})});
            }
        }
        return adelia::Result<adelia::NodeBehaviorPtr>::failure({
            adelia::FailureCode::backend_unavailable,
            "MGC demo implementation token is unavailable", false});
    };

    adelia::embedded_host::EmbeddedGraphHost host{
        std::move(document), std::move(registry), std::move(factory),
        adelia::RuntimeInstanceId{"mgc-integration-demo"},
        std::make_shared<adelia::ManualClock>(0)};
    const auto declarations = std::vector<adelia::embedded_host::StreamBindingDeclaration>{
        {"market-data", {}, adelia::embedded_host::ExecutionProfile::managed_transition,
         adelia::embedded_host::RecordingPolicy::none, 10}};
    if (!host.prepare(declarations)) {
        std::cerr << "host preparation failed\n";
        return 1;
    }
    const auto generation = host.start();
    if (!generation) {
        std::cerr << "host start failed\n";
        return 1;
    }

    const auto delivered = host.deliver({
        "market-data",
        adelia::TypedPayload::from_string(adelia::SchemaId{"telemetry"}, "42"),
        0,
        generation.value()});
    const auto inspection = host.runtime() ? host.runtime()->inspect()
                                            : adelia::Result<adelia::RuntimeInspectionSnapshot>::failure(
                                                  {adelia::FailureCode::internal_error,
                                                   "managed runtime is unavailable", false});
    const auto* threshold_node = inspection
                                     ? inspection.value().find_node(adelia::NodeId{"threshold"})
                                     : nullptr;
    if (!delivered || !inspection || !threshold_node ||
        threshold_node->state.as_string() != "value=42 threshold=50 result=within" ||
        !has_runtime_handoff(inspection.value()) ||
        !inspection.value().pending_signals.empty()) {
        std::cerr << "MGC integration path failed\n";
        return 1;
    }

    const auto equality_delivered = host.deliver({
        "market-data",
        adelia::TypedPayload::from_string(adelia::SchemaId{"telemetry"}, "50"),
        0,
        generation.value()});
    const auto equality_state = threshold_state(host);
    if (!equality_delivered || !equality_state ||
        *equality_state != "value=50 threshold=50 result=within") {
        std::cerr << "MGC threshold equality semantics failed\n";
        return 1;
    }

    const auto stopped = host.stop();
    const auto stale_delivery = host.deliver({
        "market-data",
        adelia::TypedPayload::from_string(adelia::SchemaId{"telemetry"}, "60"),
        0,
        generation.value()});
    if (!stopped || stale_delivery || !host.shutdown() ||
        !host.prepare(declarations)) {
        std::cerr << "MGC lifecycle negative path failed\n";
        return 1;
    }
    const auto next_generation = host.start();
    if (!next_generation || next_generation.value() == generation.value()) {
        std::cerr << "MGC generation restart failed\n";
        return 1;
    }
    const auto old_generation_delivery = host.deliver({
        "market-data",
        adelia::TypedPayload::from_string(adelia::SchemaId{"telemetry"}, "60"),
        0,
        generation.value()});
    const auto second_delivered = host.deliver({
        "market-data",
        adelia::TypedPayload::from_string(adelia::SchemaId{"telemetry"}, "60"),
        0,
        next_generation.value()});
    const auto second_state = threshold_state(host);
    if (old_generation_delivery || !second_delivered || !second_state ||
        *second_state != "value=60 threshold=50 result=exceeded" ||
        !host.stop() || !host.shutdown()) {
        std::cerr << "MGC stale-generation check failed\n";
        return 1;
    }

    std::cout << "MGC demo: graph editor -> registry -> EmbeddedGraphHost -> "
                 "synthetic market-data -> threshold result\n"
              << threshold_node->state.as_string() << '\n';
    return 0;
}
