#pragma once

#include "core/digest.hpp"
#include "core/graph.hpp"
#include "core/result.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace adelia::graph_config {

/// \brief Versioned identifier for the supported source document.
///
/// The source format is a bounded interchange representation. It is not the
/// D0 canonical byte profile and it does not grant authority or activate a
/// host. See `docs/EMBEDDED_GRAPH_CONFIGURATION.md`.
struct FormatVersion {
    std::string id; ///< Stable wire-format identifier.
    std::uint32_t major{0}; ///< Major compatibility revision.
    std::uint32_t minor{0}; ///< Minor revision accepted by this implementation.
};

/// \brief A persistent definition identity, independent from topology identity.
struct DefinitionIdentity {
    std::string id; ///< Application-owned definition identifier.
    Revision revision{0}; ///< Monotonic source revision selected by the application.
};

/// \brief Host-owned configuration reference for one published topology node.
struct NodeConfiguration {
    NodeId node; ///< Topology node receiving this host configuration.
    std::uint32_t contract_version{0}; ///< Published node contract revision required by the host.
    std::string configuration_ref; ///< Opaque host-owned configuration reference.
    std::uint64_t configuration_revision{0}; ///< Monotonic immutable revision of the referenced configuration content.
};

/// \brief Supported delivery profiles for a declared external input binding.
enum class DeliveryMode { push, pull, sampled, replayed };

/// \brief Supported bounded-queue overflow profiles for an external binding.
enum class OverflowPolicy { reject_newest, drop_oldest, coalesce_latest };

/// \brief A host-managed external input declaration.
///
/// This record describes a boundary only; it does not subscribe to a provider,
/// write a durable journal or authorize an effect.
struct ExternalBinding {
    std::string id; ///< Binding identity in the document namespace.
    std::string source; ///< Host/provider source identity.
    PortId destination; ///< External-ingress destination port.
    SchemaId schema; ///< Declared payload schema.
    std::uint32_t schema_version{0}; ///< Declared payload schema revision.
    DeliveryMode delivery{DeliveryMode::push}; ///< Host delivery profile.
    std::uint64_t capacity{0}; ///< Positive bounded queue capacity.
    OverflowPolicy overflow{OverflowPolicy::reject_newest}; ///< Host overflow policy.
    std::uint64_t generation{0}; ///< Host-assigned provider/session fence; transient and not serialized in v1.0 JSON.
};

/// \brief The complete supported v1 source document.
struct GraphConfigurationDocument {
    FormatVersion format; ///< Source format revision.
    DefinitionIdentity definition; ///< Persistent source identity.
    SystemDefinition topology; ///< Existing ADELIA topology model; no parallel graph is introduced.
    /// \brief Host configuration envelope, separate from topology descriptors.
    std::vector<NodeConfiguration> node_configurations;
    std::vector<ExternalBinding> bindings; ///< Host-managed input boundary declarations.
};

/// \brief Stable diagnostic categories emitted by decode, validation and resolution.
enum class DiagnosticCode {
    malformed_document,
    duplicate_key,
    missing_field,
    invalid_value,
    unsupported_format,
    duplicate_identity,
    missing_reference,
    schema_mismatch,
    topology_invalid,
    numeric_range,
    size_limit,
    depth_limit,
    unknown_node_kind,
    unsupported_node_contract,
    invalid_node_configuration,
    missing_node_configuration,
    binding_invalid
};

/// \brief A deterministic, human-readable validation result for one subject.
struct ConfigurationDiagnostic {
    DiagnosticCode code{DiagnosticCode::invalid_value}; ///< Stable machine-readable category.
    std::string subject; ///< Stable graph/configuration subject.
    std::string message; ///< Human-readable remediation context.

    friend bool operator==(const ConfigurationDiagnostic& lhs,
                           const ConfigurationDiagnostic& rhs) {
        return lhs.code == rhs.code && lhs.subject == rhs.subject &&
               lhs.message == rhs.message;
    }
};

/// \brief Resource limits applied before allocating an untrusted source document.
struct DecodeLimits {
    std::size_t max_document_bytes{1024U * 1024U}; ///< Maximum source byte count accepted by `decode`.
    std::size_t max_depth{32U}; ///< Maximum nested object/array depth.
    std::size_t max_total_elements{10000U}; ///< Maximum parsed object members and array elements.
    std::size_t max_schemas{1024U}; ///< Maximum schema records.
    std::size_t max_nodes{1024U}; ///< Maximum node records.
    std::size_t max_ports{4096U}; ///< Maximum port records.
    std::size_t max_links{4096U}; ///< Maximum link records.
    std::size_t max_node_configurations{1024U}; ///< Maximum node configuration records.
    std::size_t max_bindings{1024U}; ///< Maximum binding records.
    std::size_t max_string_bytes{16384U}; ///< Maximum decoded string size.
};

/// \brief Parses the supported strict JSON document shape.
///
/// Duplicate keys, unknown fields, unsupported format versions and resource
/// limit violations fail closed. Parsing does not activate a host; call
/// `validate()` and, where needed, `NodeImplementationRegistry::resolve()`.
Result<GraphConfigurationDocument> decode(
    std::string_view source,
    const DecodeLimits& limits = {});

/// \brief Validates topology, references, schemas, bindings and configuration identity.
///
/// The existing `GraphValidator` owns structural graph rules. Returned
/// diagnostics are sorted by stable code, subject and message.
std::vector<ConfigurationDiagnostic> validate(
    const GraphConfigurationDocument& document);

/// \brief Emits the normalized v1 JSON form after validation.
///
/// Collection order and object field order are canonicalized; layout or other
/// unknown presentation data is not accepted by this codec.
Result<std::string> encode(const GraphConfigurationDocument& document);

/// \brief Returns the existing validated `SystemDefinition` canonical bytes.
Result<std::string> topology_fingerprint(
    const GraphConfigurationDocument& document);

/// \brief Computes a qualified identity for definition metadata, node configuration
/// references and external bindings. It is distinct from topology identity.
Result<QualifiedDigest> host_configuration_fingerprint(
    const GraphConfigurationDocument& document);

/// \brief Host-side compatibility callback; it owns application-specific checks.
/// The callback is evaluated during validation and must be pure/idempotent:
/// it must not mutate registry, graph or external authority state. Exceptions
/// are converted into deterministic validation diagnostics.
using CompatibilityCheck = std::function<Result<void>(
    const NodeDescriptor& node,
    const std::vector<PortDescriptor>& ports,
    std::string_view configuration_ref,
    std::uint64_t configuration_revision)>;

/// \brief A host-provided mapping from a published node kind/version to an opaque
/// implementation token. The token has no ADELIA authority or lifetime meaning.
struct NodeImplementationDescriptor {
    std::string kind; ///< Published node kind selected from `NodeDescriptor::kind`.
    std::uint32_t contract_version{0}; ///< Published contract revision.
    std::string implementation_id; ///< Opaque host token used by the embedding application.
    std::optional<SchemaId> state_schema; ///< Optional state-schema compatibility assertion.
    std::optional<std::uint32_t> state_schema_version; ///< Optional state-schema revision assertion.
    CompatibilityCheck compatibility; ///< Optional host-owned state/port/configuration compatibility check.
};

/// \brief Result of resolving one topology node to a host implementation token.
struct ResolvedNodeImplementation {
    NodeId node; ///< Topology node that was resolved.
    std::string implementation_id; ///< Host-owned opaque implementation token.
};

/// \brief Minimal host registry for published node kind/version resolution.
///
/// Registration is process-local and non-durable. It does not create a plugin
/// system, instantiate objects or authorize transitions/effects.
class NodeImplementationRegistry final {
public:
    /// \brief Registers one unique kind/version pair.
    Result<void> register_implementation(NodeImplementationDescriptor descriptor);

    /// \brief Returns deterministic registry/document diagnostics.
    std::vector<ConfigurationDiagnostic> validate(
        const GraphConfigurationDocument& document) const;

    /// \brief Resolves every configured topology node, or fails closed.
    Result<std::vector<ResolvedNodeImplementation>> resolve(
        const GraphConfigurationDocument& document) const;

private:
    struct Entry {
        NodeImplementationDescriptor descriptor;
    };
    std::vector<Entry> m_entries;
};

}  // namespace adelia::graph_config
