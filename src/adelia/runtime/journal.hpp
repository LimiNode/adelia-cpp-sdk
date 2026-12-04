#pragma once

#include "../core/ids.hpp"
#include "../core/runtime_event.hpp"
#include "../core/time.hpp"
#include "node.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace adelia {

/// \brief Semantic event category retained by the deterministic runtime.
enum class JournalKind {
    signal_accepted,
    signal_enqueued,
    signal_delivered,
    transition_completed,
    transition_rejected,
    state_committed,
    outgoing_signal_created,
    perspective_initialized,
    perspective_updated
};

/// \brief Runtime-qualified ordering and transition evidence for replay/reconstruction.
struct JournalRecord {
    Sequence journal_sequence{0};
    JournalKind kind{JournalKind::signal_accepted};
    LogicalTime time{0};
    LogicalTime accepted_at{0};
    LogicalTime deliver_at{0};
    Sequence event_sequence{0};
    Sequence enqueue_sequence{0};
    EventId event_id;
    TraceId trace_id;
    std::optional<EventId> cause;
    NodeId origin;
    PortId source_port;
    NodeId destination;
    PortId destination_port;
    NodeId node;
    Revision state_revision{0};
    std::string detail;
    std::optional<PermittedPerspective> perspective;
    RuntimeInstanceId runtime_instance;

    friend bool operator==(const JournalRecord& lhs, const JournalRecord& rhs) {
        return lhs.runtime_instance == rhs.runtime_instance &&
               lhs.journal_sequence == rhs.journal_sequence &&
               lhs.kind == rhs.kind && lhs.time == rhs.time &&
               lhs.accepted_at == rhs.accepted_at &&
               lhs.deliver_at == rhs.deliver_at &&
               lhs.event_sequence == rhs.event_sequence &&
               lhs.enqueue_sequence == rhs.enqueue_sequence &&
               lhs.event_id == rhs.event_id && lhs.trace_id == rhs.trace_id &&
               lhs.cause == rhs.cause && lhs.origin == rhs.origin &&
               lhs.source_port == rhs.source_port &&
               lhs.destination == rhs.destination &&
               lhs.destination_port == rhs.destination_port &&
               lhs.node == rhs.node &&
               lhs.state_revision == rhs.state_revision &&
               lhs.detail == rhs.detail && lhs.perspective == rhs.perspective;
    }
};

/// \brief Process-local record container; it is not a durable journal adapter.
class InMemoryJournal {
public:
    /// \brief Append an owned record; allocation failure propagates to the caller.
    void append(JournalRecord record) { m_records.push_back(std::move(record)); }
    /// \brief Borrow records until mutation or destruction of this process-local journal.
    const std::vector<JournalRecord>& records() const noexcept { return m_records; }
    void clear() noexcept { m_records.clear(); }
    /// \brief Replace the complete in-memory record sequence with caller-owned data.
    void replace(std::vector<JournalRecord> records) noexcept {
        m_records = std::move(records);
    }

private:
    std::vector<JournalRecord> m_records;
};

/// \brief Return a stable diagnostic spelling, including an unknown-value fallback.
const char* to_string(JournalKind kind) noexcept;
/// \brief Render deterministic semantic journal text for comparison and diagnostics.
std::string semantic_journal(const std::vector<JournalRecord>& records);

}  // namespace adelia
