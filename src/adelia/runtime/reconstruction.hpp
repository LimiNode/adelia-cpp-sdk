#pragma once

#include "../core/runtime_event.hpp"
#include "node.hpp"

#include <vector>

namespace adelia {

/// \brief The baseline projects frames from the validated runtime journal. This does
/// not classify the provenance or truth of opaque facts inside a perspective.
enum class ReconstructionFrameSource { runtime_journal };

/// \brief Whether each requested node has a frame at the chosen frontier.
enum class ReconstructionCoverage { complete, incomplete };

/// \brief Assessed states require a named rule and evidence basis, neither of which is
/// part of the local baseline result.
enum class ReconstructionConsistency { not_assessed };

/// \brief Confidence remains unassessed in the local reconstruction profile.
enum class ReconstructionConfidence { not_assessed };

/// \brief Why a requested node lacks an admissible historical frame.
enum class ReconstructionUnreachableReason {
    no_admissible_frame_at_frontier
};

/// \brief Recorded journal position and age of a perspective at reconstruction time.
struct PerspectiveFreshness {
    Sequence perspective_recorded_journal_sequence{0};
    LogicalTime perspective_recorded_at{0};
    LogicalTime age_at_frontier{0};
};

/// \brief Read-only operator reconstruction of one node's permitted perspective at an
/// inclusive semantic-journal frontier. It is copied evidence, not a node API.
struct HistoricalPerspectiveView {
    RuntimeInstanceId runtime_instance;
    NodeId node;
    Sequence through_journal_sequence{0};
    LogicalTime frontier_time{0};
    PermittedPerspective perspective;
    PerspectiveFreshness freshness;
    ReconstructionFrameSource frame_source{
        ReconstructionFrameSource::runtime_journal};
    std::vector<RuntimeEventRef> delivered_events;
};

/// \brief Inclusive frontier in one local semantic journal, not a distributed cut.
struct ReconstructionFrontier {
    // One local runtime journal order, not a distributed causal frontier.
    RuntimeInstanceId runtime_instance;
    Sequence through_journal_sequence{0};
    LogicalTime frontier_time{0};
};

/// \brief Requested node and the reason it is absent from the projection.
struct ReconstructionUnreachableNode {
    NodeId node;
    ReconstructionUnreachableReason reason{
        ReconstructionUnreachableReason::no_admissible_frame_at_frontier};
};

/// \brief Read-only ordered node projections and explicit coverage limitations.
struct SystemReconstruction {
    ReconstructionFrontier frontier;
    std::vector<NodeId> requested_nodes;
    // Canonically ordered by HistoricalPerspectiveView::node.
    std::vector<HistoricalPerspectiveView> represented_nodes;
    // Canonically ordered by ReconstructionUnreachableNode::node.
    std::vector<ReconstructionUnreachableNode> unreachable_nodes;
    ReconstructionCoverage coverage{ReconstructionCoverage::incomplete};
    ReconstructionConsistency consistency{
        ReconstructionConsistency::not_assessed};
    ReconstructionConfidence confidence{
        ReconstructionConfidence::not_assessed};
};

}  // namespace adelia
