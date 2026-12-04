#pragma once

#include "coordinator.hpp"
#include "checkpoint_limits.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace adelia::workflow {

/// \brief Encode complete supported fixed-plan history with exact plan binding and charges.
/// \details Rejects unsupported operations, malformed semantics and inconsistent
/// accounting/limits. New length-prefixed owner v1 bytes do not change D0 or D1
/// formats. Allocation exceptions propagate without modifying the input.
Result<std::string> encode_fixed_plan_checkpoint(
    const ExecutionPlanRevision& initial_plan,
    const FixedPlanCoordinatorCheckpoint& checkpoint,
    FixedPlanCheckpointLimits limits = {});

/// \brief Decode bounded canonical owner bytes against an exact validated initial plan.
/// \details Restores static shape only from that pinned plan, then runs native
/// coordinator replay. Decode is not live recovery or storage/authority admission;
/// use recover_fixed_plan only after the complete participating cut is verified.
/// Unsupported profiles/kinds, noncanonical integers, trailing bytes and limits
/// fail closed. Allocation exceptions propagate without modifying external state.
Result<FixedPlanCoordinatorCheckpoint> decode_fixed_plan_checkpoint(
    std::string_view bytes,
    const ExecutionPlanRevision& initial_plan,
    FixedPlanCheckpointLimits limits = {});

}  // namespace adelia::workflow
