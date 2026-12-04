#pragma once

#include "ids.hpp"
#include "result.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace adelia {

/// \brief Whether a declared graph port receives or emits signals.
enum class PortDirection { input, output };

/// \brief Registered payload schema identity and supported revision.
struct SchemaDescriptor {
    SchemaId id;
    std::uint32_t version{1};
};

/// \brief Node identity, kind, ownership parent and local-state schema.
struct NodeDescriptor {
    NodeId id;
    std::string kind;
    std::optional<NodeId> ownership_parent;
    SchemaId state_schema;
    std::uint32_t state_schema_version{1};
};

/// \brief Typed graph endpoint and its ingress, binding and timeout constraints.
struct PortDescriptor {
    PortId id;
    NodeId node;
    PortDirection direction{PortDirection::input};
    SchemaId schema;
    std::uint32_t schema_version{1};
    bool required{false};
    /// \brief Reserved for a future materialized default-value contract.
    /// The baseline does not treat this marker as satisfying a required input.
    bool has_default{false};
    bool external_call{false};
    bool has_timeout_policy{false};
    bool external_ingress{false};
};

/// \brief Directed connection from an output port to an input port.
struct LinkRecord {
    LinkId id;
    PortId source;
    PortId destination;
};

/// \brief Unvalidated graph declarations supplied to GraphValidator.
struct SystemDefinition {
    std::vector<SchemaDescriptor> schemas;
    std::vector<NodeDescriptor> nodes;
    std::vector<PortDescriptor> ports;
    std::vector<LinkRecord> links;
};

/// \brief Owned graph and fingerprint produced only by successful validation.
/// \details Assignment or moving this value can invalidate borrowed graph data.
/// Copy assignment stages the complete value; if copying throws, the target's
/// graph and fingerprint remain unchanged. Concurrent mutation requires host
/// synchronization.
class ValidatedSystemDefinition final {
public:
    /// \brief Copy an owned graph and its canonical identity.
    ValidatedSystemDefinition(const ValidatedSystemDefinition&) = default;
    /// \brief Move the owned value; replace the source before using its identity.
    ValidatedSystemDefinition(ValidatedSystemDefinition&&) noexcept = default;
    /// \brief Replace the graph and its identity together, or retain the old value.
    ValidatedSystemDefinition& operator=(const ValidatedSystemDefinition& other) {
        if (this != &other) {
            ValidatedSystemDefinition staged(other);
            *this = std::move(staged);
        }
        return *this;
    }
    /// \brief Move both fields without allocation; self-assignment is a no-op.
    ValidatedSystemDefinition& operator=(ValidatedSystemDefinition&& other) noexcept {
        if (this != &other) {
            m_definition = std::move(other.m_definition);
            m_fingerprint = std::move(other.m_fingerprint);
        }
        return *this;
    }

    /// \brief Borrow the immutable graph owned by this validated value.
    const SystemDefinition& definition() const noexcept {
        return m_definition;
    }
    /// \brief Borrow the canonical structural fingerprint of this graph.
    const std::string& fingerprint() const noexcept {
        return m_fingerprint;
    }

private:
    friend class GraphValidator;

    ValidatedSystemDefinition(
        SystemDefinition definition,
        std::string fingerprint);

    SystemDefinition m_definition;
    std::string m_fingerprint;
};

/// \brief Structural or binding rule violated by a graph definition.
enum class GraphIssueCode {
    duplicate_schema,
    duplicate_node,
    duplicate_port,
    duplicate_link,
    duplicate_link_endpoint,
    empty_id,
    empty_node_kind,
    unknown_schema,
    missing_node,
    missing_port,
    invalid_port_direction,
    invalid_port_flags,
    direction_mismatch,
    schema_mismatch,
    ownership_cycle,
    required_input_unbound,
    external_call_without_timeout,
    invalid_schema_version
};

/// \brief One validation issue with its subject identity and diagnostic.
struct GraphIssue {
    GraphIssueCode code;
    std::string subject;
    std::string message;
};

/// \brief Checks graph identities, schemas, ownership and port/link constraints.
/// \details Validation establishes the local structural contract; it does not
/// authorize effects or activate node behaviors.
class GraphValidator {
public:
    /// \brief Collect structural issues without activating or modifying the graph.
    /// \param definition Caller-owned declarations inspected for this call only.
    /// \return All observed issues; an empty collection means structural validation passed.
    std::vector<GraphIssue> validate(const SystemDefinition& definition) const;
    /// \brief Validate an owned graph and return its immutable fingerprinted form.
    /// \details Invalid declarations return a validation failure instead of a usable graph.
    /// \param definition Graph value transferred into the validated result on success.
    /// \return Immutable graph/fingerprint or an operational validation failure.
    Result<ValidatedSystemDefinition> validate_definition(
        SystemDefinition definition) const;
};

}  // namespace adelia
