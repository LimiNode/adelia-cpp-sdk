#pragma once

#include "../core/ids.hpp"
#include "../core/payload.hpp"
#include "../core/runtime_event.hpp"

namespace adelia {

/// \brief Pure node output. It requests one logical effect but grants no authority and
/// cannot execute anything. The idempotency key remains stable across all
/// future physical retries of this logical request.
struct ActionIntentDraft {
    ActionKindId kind;
    IdempotencyKey idempotency_key;
    TypedPayload request;

    // An action request must carry a typed, non-empty payload. Empty payloads
    // are not a generic no-argument action convention in this profile.
    bool valid() const noexcept {
        return !kind.empty() && !idempotency_key.empty() &&
               !request.schema.empty() && request.version != 0 &&
               !request.bytes.empty();
    }

    friend bool operator==(const ActionIntentDraft& lhs,
                           const ActionIntentDraft& rhs) {
        return lhs.kind == rhs.kind &&
               lhs.idempotency_key == rhs.idempotency_key &&
               lhs.request == rhs.request;
    }
};

/// \brief Future host-recorded logical request. Structural validity does not mean that
/// A5 has granted authority or that A5b has dispatched an effect. The current
/// runtime deliberately does not construct this value.
struct ActionIntent {
    ActionIntentId id;
    NodeId requester;
    RuntimeEventRef requested_by;
    ActionIntentDraft draft;

    bool valid() const noexcept {
        return !id.empty() && !requester.empty() && requested_by.valid() &&
               draft.valid();
    }
};

}  // namespace adelia
