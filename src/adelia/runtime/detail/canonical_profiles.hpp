#pragma once

#include "../../core/digest.hpp"
#include "../../core/result.hpp"
#include "../action_intent.hpp"
#include "../node.hpp"

#include <string>

namespace adelia {
struct RuntimeInspectionSnapshot;
}

namespace adelia::detail {

// Internal conformance-test seam for the existing perspective profile. Field
// order and framing remain owned by the runtime profile; this is not a
// cross-owner extension API or a general serialization interface.
std::string canonical_perspective_bytes(
    const PermittedPerspective& perspective);

// Canonical bytes for the validated semantic state returned by A3 snapshot
// preparation. The frame must come from the runtime's owner-controlled
// playback/restore preparation path; caller-constructed projections fail
// closed. Raw checkpoint field ordering is not this profile.
Result<std::string> canonical_prepared_runtime_state_bytes(
    const RuntimeInspectionSnapshot& prepared_state);

Result<QualifiedDigest> canonical_prepared_runtime_state_digest(
    const RuntimeInspectionSnapshot& prepared_state);

Result<std::string> canonical_action_intent_draft_bytes(
    const ActionIntentDraft& draft);

Result<QualifiedDigest> canonical_action_intent_draft_digest(
    const ActionIntentDraft& draft);

}  // namespace adelia::detail
