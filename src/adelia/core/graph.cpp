#include "graph.hpp"
#include "detail/canonical_bytes.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <set>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace adelia {
namespace {

template <typename Id>
bool insert_unique(std::unordered_set<Id>& ids, const Id& id) {
    return ids.insert(id).second;
}

char direction_marker(PortDirection direction) noexcept {
    switch (direction) {
        case PortDirection::input:
            return 'I';
        case PortDirection::output:
            return 'O';
    }
    return '?';
}

void append_string_field(
    detail::CanonicalByteWriter& stream,
    std::string_view label,
    std::string_view value) {
    stream.append_token(label);
    stream.append_token(value);
}

void append_uint_field(
    detail::CanonicalByteWriter& stream,
    std::string_view label,
    std::uint64_t value) {
    stream.append_token(label);
    stream.append_integer_token(value);
}

void append_bool_field(
    detail::CanonicalByteWriter& stream,
    std::string_view label,
    bool value) {
    stream.append_token(label);
    stream.append_token(value ? "1" : "0");
}

void append_optional_node_field(
    detail::CanonicalByteWriter& stream,
    std::string_view label,
    const std::optional<NodeId>& value) {
    stream.append_token(label);
    append_bool_field(stream, "present", value.has_value());
    stream.append_token(value ? value->value() : std::string_view{});
}

std::string make_fingerprint(const SystemDefinition& definition) {
    auto schemas = definition.schemas;
    auto nodes = definition.nodes;
    auto ports = definition.ports;
    auto links = definition.links;

    std::sort(schemas.begin(), schemas.end(),
              [](const SchemaDescriptor& lhs, const SchemaDescriptor& rhs) {
                  return lhs.id < rhs.id;
              });
    std::sort(nodes.begin(), nodes.end(),
              [](const NodeDescriptor& lhs, const NodeDescriptor& rhs) {
                  return lhs.id < rhs.id;
              });
    std::sort(ports.begin(), ports.end(),
              [](const PortDescriptor& lhs, const PortDescriptor& rhs) {
                  return lhs.id < rhs.id;
              });
    std::sort(links.begin(), links.end(),
              [](const LinkRecord& lhs, const LinkRecord& rhs) {
                  return lhs.id < rhs.id;
              });

    detail::CanonicalByteWriter stream;
    stream.append_token("adelia-definition-v4");
    append_uint_field(stream, "schema-count", schemas.size());
    for (const auto& schema : schemas) {
        stream.append_token("schema");
        append_string_field(stream, "id", schema.id.value());
        append_uint_field(stream, "version", schema.version);
    }
    append_uint_field(stream, "node-count", nodes.size());
    for (const auto& node : nodes) {
        stream.append_token("node");
        append_string_field(stream, "id", node.id.value());
        append_string_field(stream, "kind", node.kind);
        append_optional_node_field(stream, "ownership-parent",
                                   node.ownership_parent);
        append_string_field(stream, "state-schema", node.state_schema.value());
        append_uint_field(stream, "state-schema-version",
                          node.state_schema_version);
    }
    append_uint_field(stream, "port-count", ports.size());
    for (const auto& port : ports) {
        stream.append_token("port");
        append_string_field(stream, "id", port.id.value());
        append_string_field(stream, "node", port.node.value());
        append_string_field(stream, "direction",
                            std::string{direction_marker(port.direction)});
        append_string_field(stream, "schema", port.schema.value());
        append_uint_field(stream, "schema-version", port.schema_version);
        append_bool_field(stream, "required", port.required);
        append_bool_field(stream, "has-default", port.has_default);
        append_bool_field(stream, "external-call", port.external_call);
        append_bool_field(stream, "has-timeout-policy",
                          port.has_timeout_policy);
        append_bool_field(stream, "external-ingress", port.external_ingress);
    }
    append_uint_field(stream, "link-count", links.size());
    for (const auto& link : links) {
        stream.append_token("link");
        append_string_field(stream, "id", link.id.value());
        append_string_field(stream, "source", link.source.value());
        append_string_field(stream, "destination", link.destination.value());
    }
    return std::move(stream).take();
}

}  // namespace

ValidatedSystemDefinition::ValidatedSystemDefinition(
    SystemDefinition definition,
    std::string fingerprint)
    : m_definition(std::move(definition)),
      m_fingerprint(std::move(fingerprint)) {}

std::vector<GraphIssue> GraphValidator::validate(
    const SystemDefinition& definition) const {
    std::vector<GraphIssue> issues;
    std::unordered_set<SchemaId> schemas;
    std::unordered_map<SchemaId, std::uint32_t> schema_versions;
    std::unordered_set<NodeId> nodes;
    std::unordered_set<PortId> ports;
    std::unordered_set<LinkId> links;
    std::set<std::pair<PortId, PortId>> link_endpoints;
    std::unordered_map<PortId, const PortDescriptor*> port_by_id;
    std::unordered_map<NodeId, std::optional<NodeId>> parents;
    std::unordered_set<PortId> produced_inputs;

    for (const auto& schema : definition.schemas) {
        if (schema.id.empty()) {
            issues.push_back({GraphIssueCode::empty_id, "schema",
                              "schema id must not be empty"});
        } else {
            if (!insert_unique(schemas, schema.id)) {
                issues.push_back({GraphIssueCode::duplicate_schema,
                                  schema.id.value(), "duplicate schema id"});
            } else {
                schema_versions.emplace(schema.id, schema.version);
            }
            if (schema.version == 0U) {
                issues.push_back({GraphIssueCode::invalid_schema_version,
                                  schema.id.value(),
                                  "schema version must be positive"});
            }
        }
    }

    for (const auto& node : definition.nodes) {
        if (node.id.empty()) {
            issues.push_back({GraphIssueCode::empty_id, "node",
                              "node id must not be empty"});
        } else if (!insert_unique(nodes, node.id)) {
            issues.push_back({GraphIssueCode::duplicate_node, node.id.value(),
                              "duplicate node id"});
        }
        if (node.kind.empty()) {
            issues.push_back({GraphIssueCode::empty_node_kind,
                              node.id.value(), "node kind must not be empty"});
        }
        if (node.state_schema.empty()) {
            issues.push_back({GraphIssueCode::empty_id, node.id.value(),
                              "node state schema must not be empty"});
        } else if (node.state_schema_version == 0U) {
            issues.push_back({GraphIssueCode::invalid_schema_version,
                              node.id.value(),
                              "node state schema version must be positive"});
        }
        if (!node.state_schema.empty() &&
            schemas.find(node.state_schema) == schemas.end()) {
            issues.push_back({GraphIssueCode::unknown_schema, node.id.value(),
                              "node state references an unknown schema"});
        } else if (!node.state_schema.empty() &&
                   node.state_schema_version != 0U &&
                   schema_versions.at(node.state_schema) !=
                   node.state_schema_version) {
            issues.push_back({GraphIssueCode::schema_mismatch, node.id.value(),
                              "node state references an unsupported schema version"});
        }
        parents[node.id] = node.ownership_parent;
    }

    for (const auto& port : definition.ports) {
        if (port.id.empty()) {
            issues.push_back({GraphIssueCode::empty_id, "port",
                              "port id must not be empty"});
        } else if (!insert_unique(ports, port.id)) {
            issues.push_back({GraphIssueCode::duplicate_port, port.id.value(),
                              "duplicate port id"});
        } else {
            port_by_id.emplace(port.id, &port);
        }
        switch (port.direction) {
            case PortDirection::input:
            case PortDirection::output:
                break;
            default:
                issues.push_back(
                    {GraphIssueCode::invalid_port_direction, port.id.value(),
                     "port direction is invalid"});
                break;
        }
        if (port.direction == PortDirection::output &&
            (port.required || port.has_default || port.external_ingress)) {
            issues.push_back(
                {GraphIssueCode::invalid_port_flags, port.id.value(),
                  "required, default, and external ingress flags require an input port"});
        }
        if (port.direction == PortDirection::input && port.required &&
            port.external_ingress) {
            issues.push_back(
                {GraphIssueCode::invalid_port_flags, port.id.value(),
                 "a required input must have an internal producer and cannot be external ingress"});
        }
        if (port.external_call && port.direction != PortDirection::output) {
            issues.push_back(
                {GraphIssueCode::invalid_port_flags, port.id.value(),
                 "external call flag requires an output port"});
        }
        if (port.has_timeout_policy && !port.external_call) {
            issues.push_back(
                {GraphIssueCode::invalid_port_flags, port.id.value(),
                 "timeout policy requires an external call port"});
        }
        if (nodes.find(port.node) == nodes.end()) {
            issues.push_back({GraphIssueCode::missing_node, port.id.value(),
                              "port references an unknown node"});
        }
        if (schemas.find(port.schema) == schemas.end()) {
            issues.push_back({GraphIssueCode::unknown_schema, port.id.value(),
                              "port references an unknown schema"});
        }
        if (port.schema_version == 0U) {
            issues.push_back({GraphIssueCode::invalid_schema_version,
                              port.id.value(),
                              "port schema version must be positive"});
        } else if (schemas.find(port.schema) != schemas.end() &&
                   schema_versions.at(port.schema) != port.schema_version) {
            issues.push_back({GraphIssueCode::schema_mismatch, port.id.value(),
                              "port references an unsupported schema version"});
        }
        if (port.external_call && !port.has_timeout_policy) {
            issues.push_back(
                {GraphIssueCode::external_call_without_timeout, port.id.value(),
                 "external call port requires a timeout policy"});
        }
    }

    for (const auto& link : definition.links) {
        if (link.id.empty()) {
            issues.push_back({GraphIssueCode::empty_id, "link",
                              "link id must not be empty"});
        } else if (!insert_unique(links, link.id)) {
            issues.push_back({GraphIssueCode::duplicate_link, link.id.value(),
                              "duplicate link id"});
        }
        if (!link.source.empty() && !link.destination.empty() &&
            !link_endpoints.emplace(link.source, link.destination).second) {
            issues.push_back(
                {GraphIssueCode::duplicate_link_endpoint, link.id.value(),
                 "duplicate link endpoint pair"});
        }

        const auto source_it = port_by_id.find(link.source);
        const auto destination_it = port_by_id.find(link.destination);
        if (source_it == port_by_id.end()) {
            issues.push_back({GraphIssueCode::missing_port, link.id.value(),
                              "link source port is missing"});
        }
        if (destination_it == port_by_id.end()) {
            issues.push_back({GraphIssueCode::missing_port, link.id.value(),
                              "link destination port is missing"});
        }
        if (source_it == port_by_id.end() ||
            destination_it == port_by_id.end()) {
            continue;
        }

        const auto& source = *source_it->second;
        const auto& destination = *destination_it->second;
        bool valid_link = true;
        if (source.direction != PortDirection::output ||
            destination.direction != PortDirection::input) {
            valid_link = false;
            issues.push_back({GraphIssueCode::direction_mismatch, link.id.value(),
                              "link must connect output to input"});
        }
        if (source.schema != destination.schema ||
            source.schema_version != destination.schema_version) {
            valid_link = false;
            issues.push_back({GraphIssueCode::schema_mismatch, link.id.value(),
                              "linked ports have incompatible schemas"});
        }
        if (valid_link) {
            produced_inputs.insert(destination.id);
        }
    }

    for (const auto& port : definition.ports) {
        if (port.direction == PortDirection::input && port.required &&
            produced_inputs.find(port.id) == produced_inputs.end()) {
            issues.push_back({GraphIssueCode::required_input_unbound,
                               port.id.value(),
                               "required input has no producer"});
        }
    }

    for (const auto& node : definition.nodes) {
        if (node.ownership_parent &&
            nodes.find(*node.ownership_parent) == nodes.end()) {
            issues.push_back({GraphIssueCode::missing_node, node.id.value(),
                              "ownership parent is missing"});
        }
    }

    enum class Visit { unseen, active, done };
    std::unordered_map<NodeId, Visit> visits;
    for (const auto& node : definition.nodes) {
        if (visits.find(node.id) != visits.end()) {
            continue;
        }

        std::vector<NodeId> path;
        NodeId current = node.id;
        while (true) {
            const auto state_it = visits.find(current);
            if (state_it != visits.end()) {
                if (state_it->second == Visit::active) {
                    issues.push_back({GraphIssueCode::ownership_cycle,
                                      current.value(),
                                      "ownership graph contains a cycle"});
                }
                break;
            }

            visits.emplace(current, Visit::active);
            path.push_back(current);

            const auto parent_it = parents.find(current);
            if (parent_it == parents.end() || !parent_it->second ||
                nodes.find(*parent_it->second) == nodes.end()) {
                break;
            }
            current = *parent_it->second;
        }

        for (auto path_it = path.rbegin(); path_it != path.rend();
             ++path_it) {
            visits[*path_it] = Visit::done;
        }
    }

    return issues;
}

Result<ValidatedSystemDefinition> GraphValidator::validate_definition(
    SystemDefinition definition) const {
    const auto issues = validate(definition);
    if (!issues.empty()) {
        return Result<ValidatedSystemDefinition>::failure(
            {FailureCode::validation_failed,
             "system definition is invalid: " + issues.front().message,
             false});
    }

    auto fingerprint = make_fingerprint(definition);
    return Result<ValidatedSystemDefinition>::success(
        ValidatedSystemDefinition{
            std::move(definition), std::move(fingerprint)});
}

}  // namespace adelia
