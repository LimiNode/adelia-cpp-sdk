#include "digest.hpp"

#include "detail/sha256.hpp"

#include <utility>

namespace adelia {

Result<QualifiedDigest> digest_canonical_bytes(
    CanonicalDigestProfile profile,
    std::string_view canonical_bytes) {
    if (!profile.valid()) {
        return Result<QualifiedDigest>::failure(
            {FailureCode::invalid_argument,
             "canonical digest profile is incomplete", false});
    }
    if (profile.algorithm_id != "sha-256" || profile.algorithm_revision != 1) {
        return Result<QualifiedDigest>::failure(
            {FailureCode::validation_failed,
             "unsupported canonical digest algorithm profile", false});
    }
    QualifiedDigest result;
    result.profile = std::move(profile);
    result.value_hex = detail::sha256_hex(canonical_bytes);
    return Result<QualifiedDigest>::success(std::move(result));
}

}  // namespace adelia
