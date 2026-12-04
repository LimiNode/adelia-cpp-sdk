#pragma once

#include "../core/ids.hpp"
#include "../core/payload.hpp"
#include "../core/signal.hpp"
#include "../core/time.hpp"
#include "journal.hpp"
#include "node.hpp"

#include <string>
#include <vector>

namespace adelia {

/// \brief One node state, revision and permitted perspective at a checkpoint.
struct NodeStateSnapshot {
    NodeId node;
    TypedPayload state;
    Revision revision{0};
    PermittedPerspective perspective;
};

/// \brief Owned checkpoint material for validated local replay or restoration.
/// \details Caller-constructed values require runtime validation before adoption.
struct RuntimeSnapshot {
    RuntimeInstanceId runtime_instance;
    std::string definition_fingerprint;
    LogicalTime logical_time{0};
    Sequence next_enqueue_sequence{1};
    Sequence next_event_number{1};
    Sequence next_journal_sequence{1};
    std::vector<NodeStateSnapshot> node_states;
    std::vector<SignalEnvelope> pending_signals;
    std::vector<JournalRecord> journal_records;
};

/// \brief Explicit A3 replay contract. Playback validates and projects a recorded
/// snapshot without mutating runtime state. Deterministic re-execution prepares
/// the runtime at the checkpoint but does not run transitions implicitly. The
/// remaining modes fail closed until their later contracts exist.
enum class ReplayMode {
    playback,
    deterministic_reexecution,
    reuse_recorded_external_result,
    execute_external_effect
};

}  // namespace adelia
