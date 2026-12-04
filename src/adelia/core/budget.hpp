#pragma once

#include "time.hpp"

#include <cstddef>
#include <optional>

namespace adelia {

/// \brief Resource envelope supplied to one deterministic node transition.
///
/// \details The reference runtime copies this value into each transition input. Its
/// bounded profile currently admits exactly one delivered message, so
/// `max_messages` must be `1`; larger or zero values are rejected before the
/// behavior callback. `max_state_bytes` also bounds initial state admission and
/// snapshot preparation for restore/replay in the receiving runtime. Other
/// fields bound transition output and its logical deadline. The envelope is
/// per-runtime, not a node-wide authority or a durable resource reservation.
struct ExecutionBudget {
    // The deterministic runtime delivers one mailbox message per transition.
    // Values other than one are rejected until a batched-delivery contract is
    // implemented; this field is not a latent batching promise.
    std::size_t max_messages{1};
    std::size_t max_outgoing_signals{64}; ///< Maximum number of outgoing signals emitted by one transition.
    /// \brief Maximum number of structured action-intent drafts emitted by one transition.
    std::size_t max_action_intents{16};
    std::size_t max_action_intent_payload_bytes{1024 * 1024}; ///< Maximum bytes in one action-intent request payload.
    std::size_t max_state_bytes{1024 * 1024}; ///< Inclusive payload-byte limit for each initial, next or restored node state.
    std::optional<LogicalTime> deadline; ///< Optional logical deadline checked before and after the transition.
    std::size_t max_signal_payload_bytes{1024 * 1024}; ///< Inclusive byte limit for ingress, output and restored signals; zero permits empty bytes only.
};

}  // namespace adelia
