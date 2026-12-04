#pragma once

#include <cstddef>

namespace adelia::workflow {

/// \brief Materialization limits for the fixed-plan coordinator checkpoint v1 owner codec.
/// \details Counts are checked before allocation and aggregate collection entries
/// are charged across the entire checkpoint. These are not process RSS bounds.
struct FixedPlanCheckpointLimits final {
    std::size_t max_bytes{64U * 1024U * 1024U}; ///< Entire framed owner checkpoint.
    std::size_t max_plan_bytes{4U * 1024U * 1024U}; ///< Exact initial plan's canonical bytes.
    /// \brief Aggregate canonical plan bytes reconstructed across all native records.
    std::size_t max_plan_copy_bytes{64U * 1024U * 1024U};
    std::size_t max_string_bytes{64U * 1024U}; ///< One identity or diagnostic string.
    std::size_t max_records{4096}; ///< Number of supported committed transitions.
    std::size_t max_work_items{4096}; ///< Work items in the pinned initial plan.
    std::size_t max_dependency_edges{16384}; ///< Dependency edges in the pinned plan.
    std::size_t max_collection_items{1024U * 1024U}; ///< Aggregate decoded and reconstructed collection entries.
};

}  // namespace adelia::workflow
