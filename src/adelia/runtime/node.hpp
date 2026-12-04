#pragma once

#include "../core/budget.hpp"
#include "../core/ids.hpp"
#include "../core/payload.hpp"
#include "../core/result.hpp"
#include "../core/signal.hpp"
#include "action_intent.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace adelia {

/// \brief Node-scoped copied facts and accessible-node evidence at one logical time.
struct PermittedPerspective {
    PerspectiveId id;
    NodeId owner;
    std::vector<NodeId> accessible_nodes;
    std::vector<TypedPayload> facts;
    LogicalTime valid_at{0};

    friend bool operator==(const PermittedPerspective& lhs,
                           const PermittedPerspective& rhs) {
        return lhs.id == rhs.id && lhs.owner == rhs.owner &&
               lhs.accessible_nodes == rhs.accessible_nodes &&
               lhs.facts == rhs.facts && lhs.valid_at == rhs.valid_at;
    }
};

/// \brief Copied local state, delivered messages, perspective and budget for a callback.
struct NodeTransitionInput {
    TypedPayload local_state;
    Revision state_revision{0};
    std::vector<SignalEnvelope> delivered_messages;
    PermittedPerspective perspective;
    LogicalTime transition_time{0};
    ExecutionBudget budget;
};

/// \brief One publication on a behavior-local output key, expanded by the runtime.
/// \details The runtime supplies origin, cause, trace and destination identities.
/// A missing time means the current logical time. Multiple emissions preserve
/// proposal order; each emission fans out in ascending destination PortId order.
struct PortEmission {
    std::string output_key; ///< Key resolved within the executing node's bindings.
    TypedPayload payload; ///< Owned proposal bytes, validated against the bound output.
    std::optional<LogicalTime> deliver_at; ///< Omission selects the current logical time.
};

/// \brief Host-owned binding from a local key to this instance's graph output.
struct OutputPortBinding {
    std::string key; ///< Unique local key for this registration.
    PortId port; ///< Globally unique output endpoint owned by this node.
    /// Explicitly permit a declared output with no links to consume emissions.
    bool allow_unconnected{false};
};

/// \brief Proposed next state and drafts validated before runtime commit.
struct NodeTransitionOutput {
    TypedPayload next_state;
    std::vector<SignalDraft> outgoing;
    /// \brief Contributions remain deferred; non-empty drafts fail closed.
    std::vector<TypedPayload> contribution_drafts;
    /// \brief Structured A3 requests; fail closed until governed receipt handling exists.
    std::vector<ActionIntentDraft> action_intent_drafts;
    /// Port publications and addressed outgoing drafts cannot be mixed.
    std::vector<PortEmission> emissions;

    /// \brief Append a local publication proposal; allocation exceptions propagate.
    void emit(std::string output_key, TypedPayload payload,
              std::optional<LogicalTime> deliver_at = std::nullopt) {
        emissions.push_back({std::move(output_key), std::move(payload), deliver_at});
    }
};

/// \brief A behavior is deliberately identity-free. The runtime owns node identity
/// separately and supplies local state, mailbox, and perspective through the
/// transition input.
class INodeBehavior {
public:
    virtual ~INodeBehavior() = default;

    /// \brief Propose a deterministic transition from copied local input.
    /// \details The runtime validates drafts before committing; callbacks must not perform
    /// unjournaled effects or directly query host-side memory/provider interfaces.
    /// \param input Input borrowed for this synchronous call; do not retain references.
    /// \return Proposed output or a rejection; returning output does not commit it.
    virtual Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const = 0;
};

using NodeBehaviorPtr = std::unique_ptr<INodeBehavior>;

/// \brief Transfers ownership of one behavior to its declared runtime node.
struct NodeRegistration {
    NodeId node_id;
    NodeBehaviorPtr behavior;
    std::vector<OutputPortBinding> outputs; ///< Host-owned local output declarations.
    /// \brief Transfer a behavior and its output declarations for runtime validation.
    NodeRegistration(NodeId id, NodeBehaviorPtr value,
                     std::vector<OutputPortBinding> bindings = {})
        : node_id(std::move(id)), behavior(std::move(value)), outputs(std::move(bindings)) {}
};

}  // namespace adelia
