#pragma once

#include "snapshot.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace adelia {

/// \brief Limits for the version-one runtime checkpoint transport profile.
/// \details Limits bound encoded bytes and collection counts, not process RSS.
struct RuntimeCheckpointLimits {
    std::size_t max_bytes{64U * 1024U * 1024U}; ///< Entire encoded profile, including framing.
    std::size_t max_string_bytes{65536}; ///< One identity or diagnostic text field.
    std::size_t max_payload_bytes{1024U * 1024U}; ///< One typed payload's opaque bytes.
    std::size_t max_nodes{4096}; ///< Node states or one perspective's accessible nodes.
    std::size_t max_pending_signals{16384}; ///< Addressed pending deliveries at the cut.
    std::size_t max_journal_records{65536}; ///< Complete retained semantic journal length.
    std::size_t max_collection_items{1024U * 1024U}; ///< Aggregate entries in all nested collections.
};

/// \brief Encode all checkpoint fields in the bounded runtime-checkpoint v1 profile.
/// \details Length-prefixed bytes and decimal integers are platform independent.
/// Vector order is retained as checkpoint data; this transport is distinct from
/// the D0 prepared semantic-state identity. No live runtime is modified.
/// \return Bytes or a framing/limit failure. Allocation exceptions may propagate.
Result<std::string> encode_runtime_checkpoint(
    const RuntimeSnapshot& snapshot, RuntimeCheckpointLimits limits = {});

/// \brief Decode checkpoint transport without granting semantic recovery authority.
/// \details Reject unknown versions, noncanonical integers, trailing bytes and
/// exceeded bounds. Call native runtime replay/restore to validate the decoded
/// graph, runtime, state, journal and mailbox before adoption. No callbacks run.
/// \return An owned raw checkpoint or failure. Allocation exceptions may propagate.
Result<RuntimeSnapshot> decode_runtime_checkpoint(
    std::string_view bytes, RuntimeCheckpointLimits limits = {});

}  // namespace adelia
