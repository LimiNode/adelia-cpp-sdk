#pragma once

#include "core/graph.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace adelia {

/// \brief Reusable node declaration without an instance identity or behavior.
struct GraphNodeSpec {
    std::string kind; ///< Host-resolved implementation kind, not executable code.
    SchemaDescriptor state_schema; ///< Registered schema/revision for each instance's state.
};

/// \brief Build the existing graph IR with checked instance-local port handles.
/// \details This cold configuration helper owns declarations only. It does not
/// own behaviors, runtime, clocks, routing or authority. build/validate use the
/// existing GraphValidator; canonical graph bytes are unchanged. Handles own
/// their identities and an opaque builder token, so another builder cannot
/// accept them even after the original builder is destroyed. Callers serialize
/// all access. Copy/move is disabled; create a separate builder for another graph.
/// Mutator rejection or an allocation exception leaves declarations unchanged.
/// Allocation/copy exceptions propagate; no runtime transition is involved.
class GraphBuilder final {
public:
    /// \brief Owned identity of one node added by this builder.
    class NodeHandle final {
    public:
        /// \brief Copy identity and share its unforgeable builder ownership token.
        NodeHandle(const NodeHandle&) = default;
        /// \brief Transfer identity/token; the source can no longer bind to a builder.
        NodeHandle(NodeHandle&&) noexcept = default;
        /// \brief Replace identity and ownership together, preserving this handle if copying throws.
        NodeHandle& operator=(const NodeHandle& other) {
            if (this != &other) {
                NodeHandle staged(other);
                *this = std::move(staged);
            }
            return *this;
        }
        /// \brief Transfer both identity and ownership together; self-move preserves the handle.
        NodeHandle& operator=(NodeHandle&& other) noexcept {
            if (this != &other) {
                m_owner = std::move(other.m_owner);
                m_id = std::move(other.m_id);
            }
            return *this;
        }
        /// \brief Borrow this handle's identity; valid until handle mutation/destruction.
        const NodeId& id() const noexcept { return m_id; }

    private:
        friend class GraphBuilder;
        NodeHandle(std::shared_ptr<const int> owner, NodeId id)
            : m_owner(std::move(owner)), m_id(std::move(id)) {}
        std::shared_ptr<const int> m_owner;
        NodeId m_id;
    };

    /// \brief Owned identity and instance-local key of one input or output port.
    /// \details Repeated keys on different nodes have different global PortIds.
    /// The key can be used in a runtime-owned OutputPortBinding at registration;
    /// this handle does not register a behavior or make an output optional.
    class PortHandle final {
    public:
        /// \brief Copy endpoint/key and share its builder ownership token.
        PortHandle(const PortHandle&) = default;
        /// \brief Transfer endpoint/key/token; the source cannot be used for graph mutation.
        PortHandle(PortHandle&&) noexcept = default;
        /// \brief Replace all handle fields together, preserving this handle if copying throws.
        PortHandle& operator=(const PortHandle& other) {
            if (this != &other) {
                PortHandle staged(other);
                *this = std::move(staged);
            }
            return *this;
        }
        /// \brief Transfer the complete binding identity; self-move preserves the handle.
        PortHandle& operator=(PortHandle&& other) noexcept {
            if (this != &other) {
                m_owner = std::move(other.m_owner);
                m_id = std::move(other.m_id);
                m_key = std::move(other.m_key);
                m_direction = other.m_direction;
            }
            return *this;
        }
        /// \brief Borrow the generated global endpoint identity.
        const PortId& id() const noexcept { return m_id; }
        /// \brief Borrow the declared instance-local port name.
        const std::string& local_key() const noexcept { return m_key; }
        /// \brief Observe whether this handle names an input or output.
        PortDirection direction() const noexcept { return m_direction; }

    private:
        friend class GraphBuilder;
        PortHandle(std::shared_ptr<const int> owner, PortId id,
                   std::string key, PortDirection direction)
            : m_owner(std::move(owner)), m_id(std::move(id)),
              m_key(std::move(key)), m_direction(direction) {}
        std::shared_ptr<const int> m_owner;
        PortId m_id;
        std::string m_key;
        PortDirection m_direction;
    };

    /// \brief Create an empty declaration set with a distinct handle namespace.
    GraphBuilder();
    GraphBuilder(const GraphBuilder&) = delete;
    GraphBuilder& operator=(const GraphBuilder&) = delete;
    GraphBuilder(GraphBuilder&&) = delete;
    GraphBuilder& operator=(GraphBuilder&&) = delete;

    /// \brief Register a nonempty schema with a positive version; reject duplicates.
    /// \return Owned schema declaration usable by repeated node/port specifications.
    Result<SchemaDescriptor> add_schema(SchemaDescriptor schema);

    /// \brief Add an instance of a reusable node specification.
    /// \details The state schema must already be registered with the same version.
    /// An optional ownership parent must be a handle from this builder. It does
    /// not grant runtime access to that parent's state.
    Result<NodeHandle> add_node(NodeId id, GraphNodeSpec spec,
                                std::optional<NodeHandle> parent = std::nullopt);

    /// \brief Add a typed input; external_ingress permits host-submitted messages.
    /// \details Required inputs still follow GraphValidator's binding rules.
    /// The same local key may name an input and an output, but each direction's
    /// keys are unique per node. Foreign handles/schema mismatches are rejected.
    Result<PortHandle> add_input(const NodeHandle& node, std::string local_key,
                                 SchemaDescriptor schema, bool external_ingress = false,
                                 bool required = false);

    /// \brief Declare an optional input that admits externally submitted messages.
    /// \details Equivalent to add_input(node, key, schema, true, false), including
    /// ownership/schema checks, exception policy and owned handle lifetime.
    Result<PortHandle> add_external_input(const NodeHandle& node, std::string local_key,
                                         SchemaDescriptor schema);

    /// \brief Declare a required input that needs an internal producer link.
    /// \details Equivalent to add_input(node, key, schema, false, true). build()
    /// rejects an unconnected required input. Ownership, schema, exception and
    /// handle lifetime contracts are those of add_input; no behavior is installed.
    Result<PortHandle> add_required_input(const NodeHandle& node, std::string local_key,
                                         SchemaDescriptor schema);

    /// \brief Add a typed output without selecting any recipient.
    /// \details Whether an unconnected emission is permitted is an explicit
    /// runtime registration decision, not hidden graph-builder behavior.
    Result<PortHandle> add_output(const NodeHandle& node, std::string local_key,
                                  SchemaDescriptor schema);

    /// \brief Connect same-builder compatible output/input endpoints with a stable link ID.
    /// \details Duplicate IDs and duplicate endpoint pairs are rejected. Existing
    /// graph rules permit self-links/cycles; they do not imply recursive execution.
    Result<void> connect(LinkId id, const PortHandle& output, const PortHandle& input);

    /// \brief Borrow declarations until the next successful mutator or destruction.
    /// \details The returned IR has no builder metadata and is usable by existing
    /// configuration/validation tooling. Copy it before modifying this builder.
    const SystemDefinition& definition() const noexcept { return m_definition; }

    /// \brief Check whether a node handle belongs to this builder and is still usable.
    /// \details A moved-from or foreign handle returns false. This checks the
    /// builder ownership token and nonempty identity; callers that need a
    /// declaration should still use definition() or build() for structural
    /// validation. The operation does not mutate the builder.
    bool owns(const NodeHandle& node) const noexcept;

    /// \brief Check whether a port handle belongs to this builder and is still usable.
    /// \details A moved-from or foreign handle returns false. This operation
    /// does not validate direction or schema compatibility and does not mutate
    /// the builder.
    bool owns(const PortHandle& port) const noexcept;

    /// \brief Return all GraphValidator issues without consuming or changing declarations.
    std::vector<GraphIssue> validate() const;

    /// \brief Copy and validate declarations into the existing immutable graph value.
    /// \details On failure, validate() supplies the full detailed issue list.
    /// Runtime registration/sealing remains an explicit separate operation.
    Result<ValidatedSystemDefinition> build() const;

private:
    bool has_schema(const SchemaDescriptor& schema) const;
    Result<PortHandle> add_port(const NodeHandle& node, std::string local_key,
                                SchemaDescriptor schema, PortDirection direction,
                                bool external_ingress, bool required);

    std::shared_ptr<const int> m_owner;
    SystemDefinition m_definition;
};

}  // namespace adelia
