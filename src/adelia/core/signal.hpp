#pragma once

#include "ids.hpp"
#include "payload.hpp"
#include "time.hpp"

#include <optional>
#include <utility>

namespace adelia {

/// \brief Signal proposal before runtime admission assigns event and queue identities.
struct SignalDraft {
    NodeId origin;
    PortId source_port;
    NodeId destination;
    PortId destination_port;
    TypedPayload payload;
    std::optional<LogicalTime> deliver_at;
    std::optional<EventId> cause;
    std::optional<TraceId> trace;

    /// \brief Construct an owned external-input proposal without admitting it.
    /// \details Origin/source port, cause and trace remain unset. An absent time
    /// uses submit's existing clock rule; explicit zero stays explicit zero.
    /// The node and port are independent identities, checked by runtime submit
    /// together with schema, ingress and mailbox rules. No event ID, routing or
    /// authority is assigned. Value construction/allocation exceptions propagate.
    static SignalDraft for_ingress(
        NodeId destination, PortId destination_port, TypedPayload payload,
        std::optional<LogicalTime> deliver_at = std::nullopt) {
        return {{}, {}, std::move(destination), std::move(destination_port),
                std::move(payload), deliver_at, {}, {}};
    }
};

/// \brief Admitted signal with runtime ordering, timing and causal evidence.
struct SignalEnvelope {
    Sequence event_sequence{0};
    EventId event_id;
    TraceId trace_id;
    std::optional<EventId> cause;
    NodeId origin;
    PortId source_port;
    NodeId destination;
    PortId destination_port;
    TypedPayload payload;
    LogicalTime accepted_at{0};
    LogicalTime deliver_at{0};
    Sequence enqueue_sequence{0};
};

}  // namespace adelia
