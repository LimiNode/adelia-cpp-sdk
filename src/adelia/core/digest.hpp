#pragma once

#include "ids.hpp"
#include "result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace adelia {

/// \brief A canonical profile names the semantic field order and normalization rules.
/// It is not a storage format and does not grant authority.
struct CanonicalDigestProfile {
    std::string canonical_profile_id;
    Revision canonical_profile_revision{0};
    std::string algorithm_id;
    Revision algorithm_revision{0};

    bool valid() const noexcept {
        return !canonical_profile_id.empty() &&
               canonical_profile_revision != 0 && !algorithm_id.empty() &&
               algorithm_revision != 0;
    }
};

/// \brief Content digest together with the profile needed to interpret it.
struct QualifiedDigest {
    CanonicalDigestProfile profile;
    // Lower-case hexadecimal digest bytes. Encoding is part of the profile,
    // not an implicit global convention.
    std::string value_hex;

    bool valid() const noexcept {
        if (!profile.valid() || value_hex.size() != 64) return false;
        for (const char value : value_hex) {
            const bool digit = value >= '0' && value <= '9';
            const bool letter = value >= 'a' && value <= 'f';
            if (!digit && !letter) return false;
        }
        return true;
    }
};

/// \brief Computes the explicitly named digest algorithm over already canonical bytes.
/// The current D0 implementation provides only sha-256/v1. A digest proves
/// content identity under the named profile; it is not authenticity, authority,
/// freshness, truth or provider-outcome evidence.
Result<QualifiedDigest> digest_canonical_bytes(
    CanonicalDigestProfile profile,
    std::string_view canonical_bytes);

}  // namespace adelia
