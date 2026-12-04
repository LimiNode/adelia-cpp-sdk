#include "observability.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace adelia::observability {
namespace {

struct OutputLimit {};

Failure invalid(const char* message) {
    return {FailureCode::invalid_argument, message, false};
}

Failure budget() {
    return {FailureCode::budget_exceeded, "diagnostic export limit exceeded", false};
}

bool valid_limits(const ExportLimits& limits) noexcept {
    return limits.max_output_bytes != 0U && limits.max_string_bytes != 0U &&
           limits.max_graph_records != 0U && limits.max_trace_records != 0U;
}

class Writer final {
public:
    explicit Writer(std::size_t limit) : m_limit(limit) {}

    void text(std::string_view value) {
        if (value.size() > m_limit - m_text.size()) throw OutputLimit{};
        m_text.append(value);
    }

    void json(std::string_view value) {
        constexpr char hex[] = "0123456789abcdef";
        text("\"");
        for (const char raw : value) {
            const auto byte = static_cast<unsigned char>(raw);
            if (byte == '"') text("\\\"");
            else if (byte == '\\') text("\\\\");
            else if (byte < 0x20U || byte >= 0x7fU) {
                const char escaped[]{'\\', 'u', '0', '0', hex[byte >> 4U], hex[byte & 15U]};
                text({escaped, sizeof(escaped)});
            } else text({&raw, 1U});
        }
        text("\"");
    }

    void dot(std::initializer_list<std::string_view> parts) {
        constexpr char hex[] = "0123456789abcdef";
        text("\"");
        for (const auto part : parts) for (const char raw : part) {
            const auto byte = static_cast<unsigned char>(raw);
            if (byte == '"') text("\\\"");
            else if (byte == '\\') text("\\\\");
            else if (byte == '\n') text("\\n");
            else if (byte < 0x20U || byte >= 0x7fU) {
                // DOT has no JSON-style byte escape; display a literal ASCII \xHH.
                const char escaped[]{'\\', '\\', 'x', hex[byte >> 4U], hex[byte & 15U]};
                text({escaped, sizeof(escaped)});
            } else text({&raw, 1U});
        }
        text("\"");
    }

    template <typename Integer> void number(Integer value) {
        char buffer[32];
        const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value);
        text({buffer, static_cast<std::size_t>(converted.ptr - buffer)});
    }

    void boolean(bool value) { text(value ? "true" : "false"); }
    std::string take() { return std::move(m_text); }

private:
    std::size_t m_limit;
    std::string m_text;
};

template <typename Render>
Result<std::string> render(const ExportLimits& limits, Render&& body) {
    if (!valid_limits(limits))
        return Result<std::string>::failure(invalid("export limits must be positive"));
    try {
        Writer output{limits.max_output_bytes};
        body(output);
        return Result<std::string>::success(output.take());
    } catch (const OutputLimit&) {
        return Result<std::string>::failure(budget());
    }
}

bool graph_within_limits(const graph_config::GraphConfigurationDocument& document,
                         const ExportLimits& limits) {
    const auto& graph = document.topology;
    auto remaining = limits.max_graph_records;
    for (const auto size : {graph.schemas.size(), graph.nodes.size(), graph.ports.size(),
                            graph.links.size(), document.node_configurations.size(),
                            document.bindings.size()}) {
        if (size > remaining) return false;
        remaining -= size;
    }
    const auto fits = [&limits](std::string_view value) {
        return value.size() <= limits.max_string_bytes;
    };
    if (!fits(document.format.id) || !fits(document.definition.id)) return false;
    for (const auto& schema : graph.schemas) if (!fits(schema.id.value())) return false;
    for (const auto& node : graph.nodes) {
        if (!fits(node.id.value()) || !fits(node.kind) || !fits(node.state_schema.value()) ||
            (node.ownership_parent && !fits(node.ownership_parent->value()))) return false;
    }
    for (const auto& port : graph.ports) {
        if (!fits(port.id.value()) || !fits(port.node.value()) || !fits(port.schema.value())) return false;
    }
    for (const auto& link : graph.links) {
        if (!fits(link.id.value()) || !fits(link.source.value()) || !fits(link.destination.value())) return false;
    }
    for (const auto& config : document.node_configurations) {
        if (!fits(config.node.value()) || !fits(config.configuration_ref)) return false;
    }
    for (const auto& binding : document.bindings) {
        if (!fits(binding.id) || !fits(binding.source) || !fits(binding.destination.value()) ||
            !fits(binding.schema.value())) return false;
    }
    return true;
}

Result<void> preflight_graph(const graph_config::GraphConfigurationDocument& document,
                              const ExportLimits& limits) {
    if (!valid_limits(limits)) return Result<void>::failure(invalid("export limits must be positive"));
    if (!graph_within_limits(document, limits)) return Result<void>::failure(budget());
    return Result<void>::success();
}

template <typename T> std::vector<const T*> sorted(const std::vector<T>& values) {
    std::vector<const T*> pointers;
    pointers.reserve(values.size());
    for (const auto& value : values) pointers.push_back(&value);
    std::sort(pointers.begin(), pointers.end(), [](const auto* left, const auto* right) {
        return left->id < right->id;
    });
    return pointers;
}

const char* stop_name(RunStopReason reason) noexcept {
    switch (reason) {
    case RunStopReason::Idle: return "Idle";
    case RunStopReason::FuturePending: return "FuturePending";
    case RunStopReason::Paused: return "Paused";
    case RunStopReason::StepLimit: return "StepLimit";
    case RunStopReason::OperationalFailure: return "OperationalFailure";
    }
    return nullptr;
}

const char* failure_name(FailureCode code) noexcept {
    switch (code) {
    case FailureCode::invalid_argument: return "invalid_argument";
    case FailureCode::duplicate_id: return "duplicate_id";
    case FailureCode::not_found: return "not_found";
    case FailureCode::schema_mismatch: return "schema_mismatch";
    case FailureCode::validation_failed: return "validation_failed";
    case FailureCode::mailbox_full: return "mailbox_full";
    case FailureCode::budget_exceeded: return "budget_exceeded";
    case FailureCode::sequence_exhausted: return "sequence_exhausted";
    case FailureCode::transition_rejected: return "transition_rejected";
    case FailureCode::backend_unavailable: return "backend_unavailable";
    case FailureCode::internal_error: return "internal_error";
    }
    return nullptr;
}

bool valid_failure(const std::optional<FailureObservation>& failure,
                    const ExportLimits& limits) noexcept {
    return !failure || (failure_name(failure->code) &&
        failure->message_size <= failure->message_bytes.size() &&
        failure->message_size <= limits.max_string_bytes);
}

void failure_json(Writer& output, const std::optional<FailureObservation>& failure) {
    if (!failure) { output.text("null"); return; }
    output.text("{\"code\":"); output.json(failure_name(failure->code));
    output.text(",\"retryable\":"); output.boolean(failure->retryable);
    output.text(",\"message\":"); output.json(failure->message());
    output.text(",\"message_truncated\":"); output.boolean(failure->message_truncated);
    output.text("}");
}

bool valid_page(const JournalPage& page, const ExportLimits& limits) noexcept {
    if (page.runtime_instance.empty() || page.next_sequence == 0U ||
        page.runtime_instance.value().size() > limits.max_string_bytes ||
        page.records.size() > limits.max_trace_records) return false;
    if (page.through_journal_sequence != std::numeric_limits<Sequence>::max() &&
        page.next_sequence > page.through_journal_sequence + 1U) return false;
    if (page.records.empty()) {
        return page.through_journal_sequence != std::numeric_limits<Sequence>::max() &&
               page.next_sequence == page.through_journal_sequence + 1U;
    }
    Sequence previous = 0U;
    for (const auto& record : page.records) {
        if (record.runtime_instance != page.runtime_instance || record.journal_sequence == 0U ||
            record.journal_sequence > page.through_journal_sequence ||
            (previous != 0U && record.journal_sequence != previous + 1U) ||
            std::string_view{to_string(record.kind)} == "unknown") return false;
        previous = record.journal_sequence;
        for (const auto value : {std::string_view{record.event_id.value()},
                std::string_view{record.trace_id.value()}, std::string_view{record.origin.value()},
                std::string_view{record.source_port.value()}, std::string_view{record.destination.value()},
                std::string_view{record.destination_port.value()}, std::string_view{record.node.value()},
                std::string_view{record.detail}}) {
            if (value.size() > limits.max_string_bytes) return false;
        }
        if (record.cause && record.cause->value().size() > limits.max_string_bytes) return false;
    }
    return previous != std::numeric_limits<Sequence>::max() && page.next_sequence == previous + 1U;
}

}  // namespace

Result<std::string> export_graph_dot(
    const graph_config::GraphConfigurationDocument& document, const ExportLimits& limits) {
    const auto checked = preflight_graph(document, limits);
    if (!checked) return Result<std::string>::failure(checked.error());
    if (!graph_config::validate(document).empty())
        return Result<std::string>::failure(invalid("graph configuration is invalid"));
    const auto nodes = sorted(document.topology.nodes);
    const auto ports = sorted(document.topology.ports);
    const auto links = sorted(document.topology.links);
    const auto port_node = [&ports](const PortId& id) -> const NodeId& {
        const auto position = std::lower_bound(ports.begin(), ports.end(), id,
            [](const PortDescriptor* port, const PortId& key) { return port->id < key; });
        return (*position)->node; // Validated above, so every link endpoint exists.
    };
    return render(limits, [&](Writer& output) {
        output.text("digraph adelia {\n");
        for (const auto* node : nodes) {
            output.text("  "); output.dot({"node:", node->id.value()}); output.text(" [label=");
            output.dot({node->id.value(), "\n", node->kind}); output.text("];\n");
        }
        for (const auto* link : links) {
            output.text("  "); output.dot({"node:", port_node(link->source).value()});
            output.text(" -> "); output.dot({"node:", port_node(link->destination).value()});
            output.text(" [id="); output.dot({"link:", link->id.value()}); output.text(",label=");
            output.dot({link->id.value(), "\n", link->source.value(), " -> ", link->destination.value()});
            output.text("];\n");
        }
        output.text("}\n");
    });
}

Result<std::string> export_graph_json(
    const graph_config::GraphConfigurationDocument& document, const ExportLimits& limits) {
    const auto checked = preflight_graph(document, limits);
    if (!checked) return Result<std::string>::failure(checked.error());
    auto encoded = graph_config::encode(document);
    if (encoded && encoded.value().size() > limits.max_output_bytes)
        return Result<std::string>::failure(budget());
    return encoded;
}

Result<std::string> export_run_report_json(const RunReport& report, const ExportLimits& limits) {
    if (!stop_name(report.stop_reason) || report.committed > report.processed ||
        report.rejected != report.processed - report.committed ||
        (report.current_step_uncertain && report.stop_reason != RunStopReason::OperationalFailure) ||
        (report.operational_failure.has_value() != (report.stop_reason == RunStopReason::OperationalFailure)) ||
        !valid_failure(report.last_rejection, limits) || !valid_failure(report.operational_failure, limits))
        return Result<std::string>::failure(invalid("run report is invalid"));
    return render(limits, [&](Writer& output) {
        output.text("{\"format\":\"adelia.run-report\",\"version\":1,\"text_encoding\":\"bytewise-u00\",\"processed\":");
        output.number(report.processed); output.text(",\"committed\":"); output.number(report.committed);
        output.text(",\"rejected\":"); output.number(report.rejected);
        output.text(",\"stop_reason\":"); output.json(stop_name(report.stop_reason));
        output.text(",\"last_rejection\":"); failure_json(output, report.last_rejection);
        output.text(",\"operational_failure\":"); failure_json(output, report.operational_failure);
        output.text(",\"current_step_uncertain\":"); output.boolean(report.current_step_uncertain);
        output.text("}");
    });
}

Result<std::string> export_trace_json(const JournalPage& page, const ExportLimits& limits) {
    if (!valid_limits(limits)) return Result<std::string>::failure(invalid("export limits must be positive"));
    if (page.records.size() > limits.max_trace_records) return Result<std::string>::failure(budget());
    if (!valid_page(page, limits)) return Result<std::string>::failure(invalid("journal page is invalid"));
    return render(limits, [&](Writer& output) {
        output.text("{\"format\":\"adelia.trace-page\",\"version\":1,\"text_encoding\":\"bytewise-u00\",\"runtime_instance\":");
        output.json(page.runtime_instance.value()); output.text(",\"logical_time\":"); output.number(page.logical_time);
        output.text(",\"from_sequence\":");
        output.number(page.records.empty() ? page.next_sequence : page.records.front().journal_sequence);
        output.text(",\"through_journal_sequence\":"); output.number(page.through_journal_sequence);
        output.text(",\"next_sequence\":"); output.number(page.next_sequence);
        output.text(",\"more_records\":"); output.boolean(page.next_sequence <= page.through_journal_sequence);
        output.text(",\"omitted\":[\"payloads\",\"perspectives\"],\"records\":[");
        bool first = true;
        for (const auto& record : page.records) {
            if (!first) output.text(",");
            first = false;
            output.text("{\"journal_sequence\":"); output.number(record.journal_sequence);
            output.text(",\"kind\":"); output.json(to_string(record.kind));
            output.text(",\"time\":"); output.number(record.time);
            output.text(",\"accepted_at\":"); output.number(record.accepted_at);
            output.text(",\"deliver_at\":"); output.number(record.deliver_at);
            output.text(",\"event_sequence\":"); output.number(record.event_sequence);
            output.text(",\"enqueue_sequence\":"); output.number(record.enqueue_sequence);
            output.text(",\"event_id\":"); output.json(record.event_id.value());
            output.text(",\"trace_id\":"); output.json(record.trace_id.value());
            output.text(",\"cause\":"); if (record.cause) output.json(record.cause->value()); else output.text("null");
            output.text(",\"origin\":"); output.json(record.origin.value());
            output.text(",\"source_port\":"); output.json(record.source_port.value());
            output.text(",\"destination\":"); output.json(record.destination.value());
            output.text(",\"destination_port\":"); output.json(record.destination_port.value());
            output.text(",\"node\":"); output.json(record.node.value());
            output.text(",\"state_revision\":"); output.number(record.state_revision);
            output.text(",\"detail\":"); output.json(record.detail);
            output.text(",\"perspective_omitted\":"); output.boolean(record.perspective.has_value());
            output.text("}");
        }
        output.text("]}");
    });
}

Result<ReviewerBundle> make_reviewer_bundle(
    const graph_config::GraphConfigurationDocument& document, const RunReport& report,
    const JournalPage& page, std::string_view source_revision, const ExportLimits& limits) {
    if (source_revision.empty() || source_revision.size() > limits.max_string_bytes)
        return Result<ReviewerBundle>::failure(invalid("source revision label is invalid"));
    ReviewerBundle bundle;
    auto remaining = limits;
    auto graph_json = export_graph_json(document, remaining);
    if (!graph_json) return Result<ReviewerBundle>::failure(graph_json.error());
    bundle.graph_json = graph_json.take_value(); remaining.max_output_bytes -= bundle.graph_json.size();
    if (remaining.max_output_bytes == 0U)
        return Result<ReviewerBundle>::failure(budget());
    auto dot = export_graph_dot(document, remaining);
    if (!dot) return Result<ReviewerBundle>::failure(dot.error());
    bundle.graph_dot = dot.take_value(); remaining.max_output_bytes -= bundle.graph_dot.size();
    if (remaining.max_output_bytes == 0U)
        return Result<ReviewerBundle>::failure(budget());
    auto run = export_run_report_json(report, remaining);
    if (!run) return Result<ReviewerBundle>::failure(run.error());
    bundle.run_report_json = run.take_value(); remaining.max_output_bytes -= bundle.run_report_json.size();
    if (remaining.max_output_bytes == 0U)
        return Result<ReviewerBundle>::failure(budget());
    auto trace = export_trace_json(page, remaining);
    if (!trace) return Result<ReviewerBundle>::failure(trace.error());
    bundle.trace_json = trace.take_value(); remaining.max_output_bytes -= bundle.trace_json.size();
    if (remaining.max_output_bytes == 0U)
        return Result<ReviewerBundle>::failure(budget());

    const std::array<std::pair<const char*, const std::string*>, 4> files{
        std::pair<const char*, const std::string*> {"graph.json", &bundle.graph_json},
        {"graph.dot", &bundle.graph_dot},
        {"run-report.json", &bundle.run_report_json},
        {"trace.json", &bundle.trace_json}};
    std::array<std::string, 4> digests;
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto digest = digest_canonical_bytes(
            {"adelia.diagnostic-file", 1, "sha-256", 1}, *files[index].second);
        if (!digest) return Result<ReviewerBundle>::failure(digest.error());
        digests[index] = digest.value().value_hex;
    }
    auto manifest = render(remaining, [&](Writer& output) {
        output.text("{\"format\":\"adelia.reviewer-bundle\",\"version\":1,\"text_encoding\":\"bytewise-u00\",\"source_revision\":");
        output.json(source_revision);
        output.text(",\"atomic_capture_claimed\":false,\"digest_profile\":\"adelia.diagnostic-file/v1/sha-256/v1\",\"files\":[");
        bool first = true;
        for (std::size_t index = 0; index < files.size(); ++index) {
            const auto& file = files[index];
            if (!first) output.text(",");
            first = false;
            output.text("{\"path\":"); output.json(file.first);
            output.text(",\"bytes\":"); output.number(file.second->size());
            output.text(",\"sha256\":"); output.json(digests[index]); output.text("}");
        }
        output.text("]}");
    });
    if (!manifest) return Result<ReviewerBundle>::failure(manifest.error());
    bundle.manifest_json = manifest.take_value();
    return Result<ReviewerBundle>::success(std::move(bundle));
}

}  // namespace adelia::observability
