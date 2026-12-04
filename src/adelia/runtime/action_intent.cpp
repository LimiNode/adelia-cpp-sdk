#include "detail/canonical_profiles.hpp"

#include "../core/detail/canonical_bytes.hpp"

#include <utility>

namespace adelia::detail {

namespace {

constexpr std::string_view kActionProfile = "adelia-action-intent-draft-v1";

CanonicalDigestProfile action_digest_profile() {
    return {std::string{kActionProfile}, 1, "sha-256", 1};
}

}  // namespace

Result<std::string> canonical_action_intent_draft_bytes(
    const ActionIntentDraft& draft) {
    if (!draft.valid()) {
        return Result<std::string>::failure(
            {FailureCode::validation_failed,
             "action-intent draft is not structurally valid", false});
    }
    CanonicalByteWriter encoded;
    encoded.append_token(kActionProfile);
    encoded.append_token(draft.kind.value());
    encoded.append_token(draft.idempotency_key.value());
    encoded.append_token(draft.request.schema.value());
    encoded.append_integer_token(draft.request.version);
    encoded.append_token(std::string_view{
        reinterpret_cast<const char*>(draft.request.bytes.data()),
        draft.request.bytes.size()});
    return Result<std::string>::success(std::move(encoded).take());
}

Result<QualifiedDigest> canonical_action_intent_draft_digest(
    const ActionIntentDraft& draft) {
    auto bytes = canonical_action_intent_draft_bytes(draft);
    if (!bytes) {
        return Result<QualifiedDigest>::failure(bytes.error());
    }
    return digest_canonical_bytes(action_digest_profile(), bytes.value());
}

}  // namespace adelia::detail
