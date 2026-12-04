#pragma once

#include <adelia/graph_config.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace adelia::examples::embedded_graph {

using graph_config::GraphConfigurationDocument;
using graph_config::NodeImplementationRegistry;

struct TelemetrySource {
    double read() const noexcept { return 42.0; }
};

struct ThresholdEvaluator {
    explicit ThresholdEvaluator(double threshold_value) : threshold(threshold_value) {}
    bool evaluate(double value) const noexcept { return value >= threshold; }
    double threshold;
};

struct Evaluation {
    double sample{0.0};
    double threshold{0.0};
    bool exceeded{false};
};

inline std::optional<double> threshold_from_ref(std::string_view configuration_ref) {
    constexpr std::string_view prefix = "threshold://";
    constexpr double maximum = 1000000.0;
    if (configuration_ref.substr(0U, prefix.size()) != prefix ||
        configuration_ref.size() == prefix.size()) return std::nullopt;
    const auto value = configuration_ref.substr(prefix.size());
    bool decimal_seen = false;
    double result = 0.0;
    double fraction = 0.1;
    for (std::size_t index = 0U; index < value.size(); ++index) {
        const char ch = value[index];
        if (ch == '.') {
            if (decimal_seen || index == 0U || index + 1U == value.size()) return std::nullopt;
            decimal_seen = true;
            continue;
        }
        if (ch < '0' || ch > '9') return std::nullopt;
        const double digit = static_cast<double>(ch - '0');
        if (!decimal_seen) {
            if (result > (maximum - digit) / 10.0) return std::nullopt;
            result = result * 10.0 + digit;
        } else {
            result += digit * fraction;
            fraction *= 0.1;
        }
    }
    return result <= maximum ? std::optional<double>{result} : std::nullopt;
}

inline Result<void> telemetry_compatibility(
    const NodeDescriptor&, const std::vector<PortDescriptor>&,
    std::string_view configuration, std::uint64_t revision) {
    return (configuration == "synthetic://temperature" && revision == 1U)
               ? Result<void>::success()
               : Result<void>::failure({FailureCode::invalid_argument,
                                        "invalid telemetry configuration", false});
}

inline Result<void> threshold_compatibility(
    const NodeDescriptor&, const std::vector<PortDescriptor>& ports,
    std::string_view configuration, std::uint64_t revision) {
    return (ports.size() == 1U && revision == 1U && threshold_from_ref(configuration))
               ? Result<void>::success()
               : Result<void>::failure({FailureCode::invalid_argument,
                                        "invalid threshold configuration", false});
}

inline Result<Evaluation> evaluate(
    const GraphConfigurationDocument& document,
    const NodeImplementationRegistry& registry) {
    const auto resolved = registry.resolve(document);
    if (!resolved) return Result<Evaluation>::failure(resolved.error());
    const auto source = std::find_if(
        resolved.value().begin(), resolved.value().end(),
        [](const auto& implementation) { return implementation.node == NodeId{"source"}; });
    const auto threshold = std::find_if(
        resolved.value().begin(), resolved.value().end(),
        [](const auto& implementation) { return implementation.node == NodeId{"threshold"}; });
    if (source == resolved.value().end() || threshold == resolved.value().end() ||
        source->implementation_id != "synthetic.source" ||
        threshold->implementation_id != "synthetic.threshold") {
        return Result<Evaluation>::failure({FailureCode::backend_unavailable,
                                            "resolved implementation is unavailable to the consumer", false});
    }
    const auto configuration = std::find_if(
        document.node_configurations.begin(), document.node_configurations.end(),
        [](const auto& item) { return item.node == NodeId{"threshold"}; });
    if (configuration == document.node_configurations.end()) {
        return Result<Evaluation>::failure({FailureCode::not_found,
                                            "threshold configuration is missing", false});
    }
    const auto threshold_value = threshold_from_ref(configuration->configuration_ref);
    if (!threshold_value) {
        return Result<Evaluation>::failure({FailureCode::invalid_argument,
                                            "threshold configuration is invalid", false});
    }
    const TelemetrySource source_component;
    const ThresholdEvaluator threshold_component{*threshold_value};
    const double sample = source_component.read();
    return Result<Evaluation>::success(
        {sample, *threshold_value, threshold_component.evaluate(sample)});
}

}  // namespace adelia::examples::embedded_graph
