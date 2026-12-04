#include "GraphBuilder.hpp"

#include <algorithm>
#include <type_traits>

namespace adelia {
namespace {

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}

Failure duplicate(std::string message) {
    return {FailureCode::duplicate_id, std::move(message), false};
}

PortId port_id(const NodeId& node, const std::string& key, PortDirection direction) {
    return PortId{"n" + std::to_string(node.value().size()) + ":" + node.value() +
                  (direction == PortDirection::input ? ":i:" : ":o:") + key};
}

}  // namespace

GraphBuilder::GraphBuilder() : m_owner(std::make_shared<const int>(0)) {}

bool GraphBuilder::owns(const NodeHandle& node) const noexcept {
    return node.m_owner == m_owner && !node.m_id.empty();
}

bool GraphBuilder::owns(const PortHandle& port) const noexcept {
    return port.m_owner == m_owner && !port.m_id.empty() && !port.m_key.empty();
}

bool GraphBuilder::has_schema(const SchemaDescriptor& schema) const {
    return std::any_of(m_definition.schemas.begin(), m_definition.schemas.end(),
        [&](const SchemaDescriptor& registered) {
            return registered.id == schema.id && registered.version == schema.version;
        });
}

Result<SchemaDescriptor> GraphBuilder::add_schema(SchemaDescriptor schema) {
    static_assert(std::is_nothrow_move_constructible_v<Result<SchemaDescriptor>>);
    if (schema.id.empty() || schema.version == 0U) {
        return Result<SchemaDescriptor>::failure(invalid("schema identity/version is invalid"));
    }
    if (std::any_of(m_definition.schemas.begin(), m_definition.schemas.end(),
                   [&](const SchemaDescriptor& item) { return item.id == schema.id; })) {
        return Result<SchemaDescriptor>::failure(duplicate("schema identity is already registered"));
    }
    auto result = Result<SchemaDescriptor>::success(schema);
    m_definition.schemas.push_back(std::move(schema));
    return result;
}

Result<GraphBuilder::NodeHandle> GraphBuilder::add_node(
    NodeId id, GraphNodeSpec spec, std::optional<NodeHandle> parent) {
    static_assert(std::is_nothrow_move_constructible_v<Result<NodeHandle>>);
    if (id.empty() || spec.kind.empty()) {
        return Result<NodeHandle>::failure(invalid("node identity/kind must not be empty"));
    }
    if (!has_schema(spec.state_schema)) {
        return Result<NodeHandle>::failure(
            {FailureCode::schema_mismatch, "state schema is not registered at this version", false});
    }
    if (parent && parent->m_owner != m_owner) {
        return Result<NodeHandle>::failure(invalid("ownership parent belongs to another builder"));
    }
    if (std::any_of(m_definition.nodes.begin(), m_definition.nodes.end(),
                   [&](const NodeDescriptor& item) { return item.id == id; })) {
        return Result<NodeHandle>::failure(duplicate("node identity is already registered"));
    }
    NodeDescriptor descriptor{std::move(id), std::move(spec.kind), std::nullopt,
                              std::move(spec.state_schema.id), spec.state_schema.version};
    if (parent) descriptor.ownership_parent = parent->id();
    auto result = Result<NodeHandle>::success(NodeHandle{m_owner, descriptor.id});
    m_definition.nodes.push_back(std::move(descriptor));
    return result;
}

Result<GraphBuilder::PortHandle> GraphBuilder::add_port(
    const NodeHandle& node, std::string local_key, SchemaDescriptor schema,
    PortDirection direction, bool external_ingress, bool required) {
    static_assert(std::is_nothrow_move_constructible_v<Result<PortHandle>>);
    if (node.m_owner != m_owner || local_key.empty()) {
        return Result<PortHandle>::failure(invalid("port key is empty or node belongs to another builder"));
    }
    if (!has_schema(schema)) {
        return Result<PortHandle>::failure(
            {FailureCode::schema_mismatch, "port schema is not registered at this version", false});
    }
    auto id = port_id(node.id(), local_key, direction);
    if (std::any_of(m_definition.ports.begin(), m_definition.ports.end(),
                   [&](const PortDescriptor& item) { return item.id == id; })) {
        return Result<PortHandle>::failure(duplicate("node port key is already registered"));
    }
    PortDescriptor descriptor{std::move(id), node.id(), direction, std::move(schema.id),
                               schema.version};
    descriptor.required = required;
    descriptor.external_ingress = external_ingress;
    auto result = Result<PortHandle>::success(
        PortHandle{m_owner, descriptor.id, std::move(local_key), direction});
    m_definition.ports.push_back(std::move(descriptor));
    return result;
}

Result<GraphBuilder::PortHandle> GraphBuilder::add_input(
    const NodeHandle& node, std::string local_key, SchemaDescriptor schema,
    bool external_ingress, bool required) {
    return add_port(node, std::move(local_key), std::move(schema),
                    PortDirection::input, external_ingress, required);
}

Result<GraphBuilder::PortHandle> GraphBuilder::add_external_input(
    const NodeHandle& node, std::string local_key, SchemaDescriptor schema) {
    return add_input(node, std::move(local_key), std::move(schema), true, false);
}

Result<GraphBuilder::PortHandle> GraphBuilder::add_required_input(
    const NodeHandle& node, std::string local_key, SchemaDescriptor schema) {
    return add_input(node, std::move(local_key), std::move(schema), false, true);
}

Result<GraphBuilder::PortHandle> GraphBuilder::add_output(
    const NodeHandle& node, std::string local_key, SchemaDescriptor schema) {
    return add_port(node, std::move(local_key), std::move(schema),
                    PortDirection::output, false, false);
}

Result<void> GraphBuilder::connect(
    LinkId id, const PortHandle& output, const PortHandle& input) {
    static_assert(std::is_nothrow_move_constructible_v<Result<void>>);
    if (id.empty() || output.m_owner != m_owner || input.m_owner != m_owner ||
        output.direction() != PortDirection::output || input.direction() != PortDirection::input) {
        return Result<void>::failure(invalid("link needs an identity and same-builder output/input handles"));
    }
    const auto source = std::find_if(m_definition.ports.begin(), m_definition.ports.end(),
        [&](const PortDescriptor& port) { return port.id == output.id(); });
    const auto destination = std::find_if(m_definition.ports.begin(), m_definition.ports.end(),
        [&](const PortDescriptor& port) { return port.id == input.id(); });
    if (source == m_definition.ports.end() || destination == m_definition.ports.end()) {
        return Result<void>::failure(invalid("moved-from or invalid port handle"));
    }
    if (source->schema != destination->schema || source->schema_version != destination->schema_version) {
        return Result<void>::failure(
            {FailureCode::schema_mismatch, "link endpoints have different schema contracts", false});
    }
    if (std::any_of(m_definition.links.begin(), m_definition.links.end(),
        [&](const LinkRecord& link) { return link.id == id ||
            (link.source == output.id() && link.destination == input.id()); })) {
        return Result<void>::failure(duplicate("link identity or endpoint pair is already registered"));
    }
    LinkRecord link{std::move(id), output.id(), input.id()};
    auto result = Result<void>::success();
    m_definition.links.push_back(std::move(link));
    return result;
}

std::vector<GraphIssue> GraphBuilder::validate() const {
    return GraphValidator{}.validate(m_definition);
}

Result<ValidatedSystemDefinition> GraphBuilder::build() const {
    return GraphValidator{}.validate_definition(m_definition);
}

}  // namespace adelia
