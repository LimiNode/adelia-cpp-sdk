#include "test.hpp"

#include <adelia/graph_config.hpp>
#include "consumer_support.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

using namespace adelia;
using namespace adelia::graph_config;

namespace {

GraphConfigurationDocument document_fixture() {
    GraphConfigurationDocument document;
    document.format = {"adelia.graph-configuration", 1, 0};
    document.definition = {"telemetry-pipeline", 1};
    document.topology.schemas = {{SchemaId{"state"}, 1}, {SchemaId{"number"}, 1}};
    document.topology.nodes = {
        {NodeId{"source"}, "telemetry-source", std::nullopt, SchemaId{"state"}, 1},
        {NodeId{"processor"}, "processing-node", std::nullopt, SchemaId{"state"}, 1}};
    document.topology.ports = {
        {PortId{"source-input"}, NodeId{"source"}, PortDirection::input,
         SchemaId{"number"}, 1, false, false, false, false, true},
        {PortId{"source-output"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"number"}, 1, false, false, false, false, false},
        {PortId{"processor-input"}, NodeId{"processor"}, PortDirection::input,
         SchemaId{"number"}, 1, true, false, false, false, false}};
    document.topology.links = {{LinkId{"source-processor"},
                                PortId{"source-output"},
                                PortId{"processor-input"}}};
    document.node_configurations = {
        {NodeId{"source"}, 1, "host://telemetry/source", 1},
        {NodeId{"processor"}, 1, "host://processor/default", 1}};
    document.bindings = {{"temperature", "synthetic.temperature",
                          PortId{"source-input"}, SchemaId{"number"}, 1,
                          DeliveryMode::push, 16, OverflowPolicy::drop_oldest,
                          1}};
    return document;
}

GraphConfigurationDocument consumer_document_fixture(std::string threshold_ref) {
    auto document = document_fixture();
    document.definition = {"threshold-example", 1};
    document.topology.nodes.back().id = NodeId{"threshold"};
    document.topology.nodes.back().kind = "threshold-evaluator";
    document.topology.ports.back().id = PortId{"threshold-input"};
    document.topology.ports.back().node = NodeId{"threshold"};
    document.topology.links.back().destination = PortId{"threshold-input"};
    document.node_configurations.front() = {NodeId{"source"}, 1, "synthetic://temperature", 1};
    document.node_configurations.back() = {NodeId{"threshold"}, 1, std::move(threshold_ref), 1};
    return document;
}

NodeImplementationRegistry consumer_registry(
    std::string threshold_implementation = "synthetic.threshold") {
    using namespace adelia::examples::embedded_graph;
    NodeImplementationRegistry registry;
    static_cast<void>(registry.register_implementation(
        {"telemetry-source", 1, "synthetic.source", std::nullopt,
         std::nullopt, telemetry_compatibility}));
    static_cast<void>(registry.register_implementation(
        {"threshold-evaluator", 1, std::move(threshold_implementation),
         std::nullopt, std::nullopt, threshold_compatibility}));
    return registry;
}

bool has_code(const std::vector<ConfigurationDiagnostic>& diagnostics,
              DiagnosticCode code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [code](const auto& diagnostic) {
                           return diagnostic.code == code;
                       });
}

}  // namespace

TEST_CASE("graph configuration round-trips and canonicalizes unordered collections") {
    auto first = document_fixture();
    auto second = first;
    std::reverse(second.topology.schemas.begin(), second.topology.schemas.end());
    std::reverse(second.topology.nodes.begin(), second.topology.nodes.end());
    std::reverse(second.topology.ports.begin(), second.topology.ports.end());
    std::reverse(second.topology.links.begin(), second.topology.links.end());
    std::reverse(second.node_configurations.begin(), second.node_configurations.end());

    const auto encoded_first = encode(first);
    const auto encoded_second = encode(second);
    REQUIRE(encoded_first);
    REQUIRE(encoded_second);
    REQUIRE(encoded_first.value() == encoded_second.value());

    const auto decoded = decode(encoded_first.value());
    REQUIRE(decoded);
    const auto reencoded = encode(decoded.value());
    REQUIRE(reencoded);
    REQUIRE(reencoded.value() == encoded_first.value());
}

TEST_CASE("graph and host identities have separate change surfaces") {
    auto first = document_fixture();
    auto second = first;
    second.node_configurations.front().configuration_ref = "host://telemetry/alternate";
    const auto topology_a = topology_fingerprint(first);
    const auto topology_b = topology_fingerprint(second);
    const auto host_a = host_configuration_fingerprint(first);
    const auto host_b = host_configuration_fingerprint(second);
    REQUIRE(topology_a);
    REQUIRE(topology_b);
    REQUIRE(host_a);
    REQUIRE(host_b);
    REQUIRE(topology_a.value() == topology_b.value());
    REQUIRE(host_a.value().value_hex != host_b.value().value_hex);

    auto revised = first;
    revised.node_configurations.front().configuration_revision = 2;
    const auto host_revision = host_configuration_fingerprint(revised);
    REQUIRE(host_revision);
    REQUIRE(host_revision.value().value_hex != host_a.value().value_hex);

    auto generation = first;
    generation.bindings.front().generation = 2;
    const auto host_generation = host_configuration_fingerprint(generation);
    REQUIRE(host_generation);
    REQUIRE(host_generation.value().value_hex == host_a.value().value_hex);
}

TEST_CASE("graph configuration rejects malformed, duplicate and presentation-only input") {
    REQUIRE(!decode("{", {}).has_value());
    auto encoded = encode(document_fixture());
    REQUIRE(encoded);
    const auto layout = encoded.value().substr(0, encoded.value().size() - 1U) + ",\"layout\":{}}";
    REQUIRE(!decode(layout).has_value());
    const auto duplicate = encoded.value().substr(0, encoded.value().size() - 1U) + ",\"format\":{}}";
    REQUIRE(!decode(duplicate).has_value());
    auto unsupported = encoded.value();
    const auto marker = std::string{"\"major\":1"};
    const auto position = unsupported.find(marker);
    REQUIRE(position != std::string::npos);
    unsupported.replace(position, marker.size(), "\"major\":2");
    REQUIRE(!decode(unsupported).has_value());
}

TEST_CASE("graph configuration validation reports references, schemas and numeric bounds") {
    auto duplicate = document_fixture();
    duplicate.topology.schemas.push_back(duplicate.topology.schemas.front());
    duplicate.topology.nodes.push_back(duplicate.topology.nodes.front());
    duplicate.topology.ports.push_back(duplicate.topology.ports.front());
    duplicate.topology.links.push_back(duplicate.topology.links.front());
    duplicate.bindings.push_back(duplicate.bindings.front());
    auto diagnostics = validate(duplicate);
    REQUIRE(has_code(diagnostics, DiagnosticCode::duplicate_identity));
    auto permuted = duplicate;
    std::reverse(permuted.topology.nodes.begin(), permuted.topology.nodes.end());
    std::reverse(permuted.topology.ports.begin(), permuted.topology.ports.end());
    std::reverse(permuted.topology.links.begin(), permuted.topology.links.end());
    REQUIRE(diagnostics == validate(permuted));

    auto missing = document_fixture();
    missing.bindings.front().destination = PortId{"missing-port"};
    REQUIRE(has_code(validate(missing), DiagnosticCode::missing_reference));

    auto mismatch = document_fixture();
    mismatch.bindings.front().schema_version = 2;
    REQUIRE(has_code(validate(mismatch), DiagnosticCode::schema_mismatch));

    auto numeric = document_fixture();
    numeric.bindings.front().capacity = 0;
    REQUIRE(has_code(validate(numeric), DiagnosticCode::numeric_range));

    auto invalid_schema_revision = document_fixture();
    invalid_schema_revision.topology.schemas.front().version = 0;
    REQUIRE(has_code(validate(invalid_schema_revision),
                     DiagnosticCode::schema_mismatch));
}

TEST_CASE("host registry resolves published kind and version without authority") {
    auto document = document_fixture();
    NodeImplementationRegistry registry;
    REQUIRE(registry.register_implementation({
        "processing-node", 1, "host.processing.v1",
        std::nullopt, std::nullopt,
        [](const NodeDescriptor&, const std::vector<PortDescriptor>& ports,
           std::string_view configuration, std::uint64_t revision) {
            return (configuration == "host://processor/default" && revision == 1U && ports.size() == 1U)
                       ? Result<void>::success()
                       : Result<void>::failure({FailureCode::invalid_argument,
                                                "host contract mismatch", false});
        }}));
    REQUIRE(registry.register_implementation({
        "telemetry-source", 1, "host.telemetry.v1",
        std::nullopt, std::nullopt, {}}));
    const auto resolved = registry.resolve(document);
    REQUIRE(resolved);
    REQUIRE(resolved.value().size() == 2U);
    REQUIRE(resolved.value().front().node == NodeId{"processor"});

    auto wrong_revision = document;
    wrong_revision.node_configurations.back().configuration_revision = 2;
    REQUIRE(has_code(registry.validate(wrong_revision), DiagnosticCode::invalid_node_configuration));

    auto unknown = document;
    unknown.topology.nodes.front().kind = "unknown-kind";
    REQUIRE(has_code(registry.validate(unknown), DiagnosticCode::unknown_node_kind));
    auto unsupported = document;
    unsupported.node_configurations.front().contract_version = 2;
    REQUIRE(has_code(registry.validate(unsupported), DiagnosticCode::unsupported_node_contract));
    NodeImplementationRegistry incompatible_registry;
    REQUIRE(incompatible_registry.register_implementation({
        "processing-node", 1, "host.processing.incompatible",
        SchemaId{"other-state"}, 1, {}}));
    REQUIRE(has_code(incompatible_registry.validate(document), DiagnosticCode::schema_mismatch));
}

TEST_CASE("host compatibility exceptions become deterministic diagnostics") {
    auto document = document_fixture();
    NodeImplementationRegistry registry;
    REQUIRE(registry.register_implementation({
        "processing-node", 1, "host.processing.throwing", std::nullopt,
        std::nullopt,
        [](const NodeDescriptor&, const std::vector<PortDescriptor>&,
           std::string_view, std::uint64_t) -> Result<void> { throw 7; }}));
    REQUIRE(registry.register_implementation({
        "telemetry-source", 1, "host.telemetry.v1", std::nullopt,
        std::nullopt,
        [](const NodeDescriptor&, const std::vector<PortDescriptor>&,
           std::string_view, std::uint64_t) -> Result<void> {
            throw std::runtime_error("compatibility failure");
        }}));
    const auto first = registry.validate(document);
    const auto second = registry.validate(document);
    REQUIRE(has_code(first, DiagnosticCode::invalid_node_configuration));
    REQUIRE(first == second);
}

TEST_CASE("decoded limits fail closed before large allocation") {
    auto encoded = encode(document_fixture());
    REQUIRE(encoded);
    DecodeLimits limits;
    limits.max_document_bytes = 8U;
    REQUIRE(!decode(encoded.value(), limits));
    limits = {};
    limits.max_total_elements = 2U;
    REQUIRE(!decode(encoded.value(), limits));

    limits = {};
    limits.max_depth = 1U;
    REQUIRE(!decode(encoded.value(), limits));
    limits = {};
    limits.max_string_bytes = 2U;
    REQUIRE(!decode(encoded.value(), limits));
    for (const auto setter : std::vector<void (*)(DecodeLimits&)>{
             [](DecodeLimits& value) { value.max_schemas = 0U; },
             [](DecodeLimits& value) { value.max_nodes = 0U; },
             [](DecodeLimits& value) { value.max_ports = 0U; },
             [](DecodeLimits& value) { value.max_links = 0U; },
             [](DecodeLimits& value) { value.max_node_configurations = 0U; },
             [](DecodeLimits& value) { value.max_bindings = 0U; }}) {
        limits = {};
        setter(limits);
        REQUIRE(!decode(encoded.value(), limits));
    }

    auto overflow = encoded.value();
    const auto capacity_marker = std::string{"\"capacity\":16"};
    const auto capacity_position = overflow.find(capacity_marker);
    REQUIRE(capacity_position != std::string::npos);
    overflow.replace(capacity_position, capacity_marker.size(), "\"capacity\":18446744073709551616");
    REQUIRE(!decode(overflow));

    auto version_overflow = encoded.value();
    const auto version_marker = std::string{"\"schema_version\":1"};
    const auto version_position = version_overflow.find(version_marker);
    REQUIRE(version_position != std::string::npos);
    version_overflow.replace(version_position, version_marker.size(), "\"schema_version\":4294967296");
    REQUIRE(!decode(version_overflow));
}

TEST_CASE("graph configuration handles Unicode and rejects malformed UTF-8") {
    auto document = document_fixture();
    document.definition.id = "телеметрия 😀";
    const auto encoded = encode(document);
    REQUIRE(encoded);
    const auto decoded = decode(encoded.value());
    REQUIRE(decoded);
    REQUIRE(decoded.value().definition.id == document.definition.id);

    auto escaped = encoded.value();
    const std::string emoji = "😀";
    const auto emoji_position = escaped.find(emoji);
    REQUIRE(emoji_position != std::string::npos);
    escaped.replace(emoji_position, emoji.size(), "\\uD83D\\uDE00");
    const auto escaped_decoded = decode(escaped);
    REQUIRE(escaped_decoded);
    REQUIRE(escaped_decoded.value().definition.id == document.definition.id);

    auto malformed = encoded.value();
    const auto marker = std::string{"телеметрия"};
    const auto position = malformed.find(marker);
    REQUIRE(position != std::string::npos);
    malformed.replace(position, marker.size(), std::string("\xC3\x28", 2));
    REQUIRE(!decode(malformed));
    REQUIRE(!decode("{\"format\":{\"id\":\"adelia.graph-configuration\",\"major\":1,\"minor\":0},\"definition\":{\"id\":\"\\uD83D\",\"revision\":1},\"schemas\":[],\"nodes\":[],\"ports\":[],\"links\":[],\"node_configurations\":[],\"bindings\":[]}"));
}

TEST_CASE("registry does not invoke host callbacks after structural failure") {
    auto document = document_fixture();
    document.topology.nodes.front().state_schema = SchemaId{"missing"};
    std::size_t calls = 0U;
    NodeImplementationRegistry registry;
    REQUIRE(registry.register_implementation({
        "telemetry-source", 1, "host.telemetry.v1", std::nullopt, std::nullopt,
        [&calls](const NodeDescriptor&, const std::vector<PortDescriptor>&, std::string_view, std::uint64_t) {
            ++calls;
            return Result<void>::success();
        }}));
    const auto diagnostics = registry.validate(document);
    REQUIRE(!diagnostics.empty());
    REQUIRE(calls == 0U);

    auto registry_invalid = document_fixture();
    registry_invalid.topology.nodes.back().kind = "unregistered-kind";
    calls = 0U;
    const auto registry_diagnostics = registry.validate(registry_invalid);
    REQUIRE(has_code(registry_diagnostics, DiagnosticCode::unknown_node_kind));
    REQUIRE(calls == 0U);
}

TEST_CASE("programmatic enum values are rejected deterministically") {
    auto invalid_delivery = document_fixture();
    invalid_delivery.bindings.front().delivery = static_cast<DeliveryMode>(99);
    REQUIRE(has_code(validate(invalid_delivery), DiagnosticCode::invalid_value));
    auto invalid_overflow = document_fixture();
    invalid_overflow.bindings.front().overflow = static_cast<OverflowPolicy>(99);
    REQUIRE(has_code(validate(invalid_overflow), DiagnosticCode::invalid_value));
}

TEST_CASE("encode enforces the decoder resource profile") {
    auto oversized = document_fixture();
    oversized.topology.nodes.clear();
    oversized.topology.ports.clear();
    oversized.topology.links.clear();
    oversized.node_configurations.clear();
    oversized.bindings.clear();
    for (std::size_t index = 0U; index < 1024U; ++index) {
        const auto id = NodeId{"node-" + std::to_string(index)};
        oversized.topology.nodes.push_back({id, "processing-node", std::nullopt, SchemaId{"state"}, 1});
        oversized.node_configurations.push_back({id, 1, "host://node", 1});
    }
    const auto encoded = encode(oversized);
    REQUIRE(!encoded);
}

TEST_CASE("embedded consumer resolves strict thresholds and preserves identity boundaries") {
    using namespace adelia::examples::embedded_graph;
    const auto at_fifty = consumer_document_fixture("threshold://50");
    const auto at_forty = consumer_document_fixture("threshold://40");
    const auto topology_fifty = topology_fingerprint(at_fifty);
    const auto topology_forty = topology_fingerprint(at_forty);
    const auto host_fifty = host_configuration_fingerprint(at_fifty);
    const auto host_forty = host_configuration_fingerprint(at_forty);
    REQUIRE(topology_fifty);
    REQUIRE(topology_forty);
    REQUIRE(host_fifty);
    REQUIRE(host_forty);
    REQUIRE(topology_fifty.value() == topology_forty.value());
    REQUIRE(host_fifty.value().value_hex != host_forty.value().value_hex);

    const auto fifty = evaluate(at_fifty, consumer_registry());
    const auto forty = evaluate(at_forty, consumer_registry());
    REQUIRE(fifty);
    REQUIRE(forty);
    REQUIRE(fifty.value().sample == 42.0);
    REQUIRE(fifty.value().threshold == 50.0);
    REQUIRE(!fifty.value().exceeded);
    REQUIRE(forty.value().threshold == 40.0);
    REQUIRE(forty.value().exceeded);
}

TEST_CASE("embedded consumer rejects malformed thresholds before component creation") {
    for (const auto& value : {"threshold://abc", "threshold://40junk",
                              "threshold://NaN", "threshold://inf", "threshold://"}) {
        const auto document = consumer_document_fixture(value);
        REQUIRE(!adelia::examples::embedded_graph::evaluate(document, consumer_registry()));
    }

    auto wrong_revision = consumer_document_fixture("threshold://50");
    wrong_revision.node_configurations.back().configuration_revision = 2;
    REQUIRE(!adelia::examples::embedded_graph::evaluate(wrong_revision, consumer_registry()));

    auto unknown = consumer_document_fixture("threshold://50");
    REQUIRE(!adelia::examples::embedded_graph::evaluate(
        unknown, consumer_registry("unavailable.threshold")));
}

int main() { return adelia::test::run_all(); }
