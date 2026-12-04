#pragma once

#include "ids.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace adelia {

/// \brief Owned bytes qualified by a schema identity and revision.
/// \details The container does not validate or interpret the schema-specific bytes.
struct TypedPayload {
    SchemaId schema;
    std::uint32_t version{1};
    std::vector<std::uint8_t> bytes;

    /// \brief Copy string bytes into an owned payload with the supplied schema.
    /// \details No text encoding or schema-specific validation is performed.
    static TypedPayload from_string(
        SchemaId schema_id,
        std::string value,
        std::uint32_t schema_version = 1) {
        TypedPayload payload;
        payload.schema = std::move(schema_id);
        payload.version = schema_version;
        payload.bytes.assign(value.begin(), value.end());
        return payload;
    }

    /// \brief Copy the stored bytes into a string without decoding or validation.
    std::string as_string() const {
        return std::string(bytes.begin(), bytes.end());
    }

    friend bool operator==(const TypedPayload& lhs, const TypedPayload& rhs) {
        return lhs.schema == rhs.schema && lhs.version == rhs.version &&
               lhs.bytes == rhs.bytes;
    }
};

}  // namespace adelia

