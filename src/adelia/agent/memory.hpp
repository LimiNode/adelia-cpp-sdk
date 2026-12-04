#pragma once

#include "../core/ids.hpp"
#include "../core/payload.hpp"
#include "../core/result.hpp"
#include "../core/runtime_event.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace adelia {

/// \brief One stored typed memory value with runtime-event provenance.
struct MemoryRecord {
    MemoryId id;
    std::string scope;
    TypedPayload content;
    std::vector<RuntimeEventRef> provenance;
};

/// \brief Host-side request to store a typed value in a named scope.
struct MemoryWriteRequest {
    std::string scope;
    TypedPayload content;
    std::vector<RuntimeEventRef> provenance;
};

/// \brief Backend identity and storage disposition for one write.
struct MemoryWriteResult {
    MemoryId id;
    bool stored{false};
};

/// \brief Distinguishes matching, empty and unavailable recall outcomes.
enum class MemoryRecallStatus {
    matches,
    no_matches,
    backend_unavailable
};

/// \brief Scope, query and result-count bound for host-side recall.
struct MemoryRecallRequest {
    std::string scope;
    std::string query;
    std::size_t limit{10};
};

/// \brief Recall disposition and copied matching records.
struct MemoryRecallResult {
    MemoryRecallStatus status{MemoryRecallStatus::no_matches};
    std::vector<MemoryRecord> matches;
};

/// \brief Host/adapter-side memory boundary, never a node transition service.
/// \details A node transition must not call this interface directly: such a
/// call would be an unjournaled external effect and could be repeated during
/// deterministic re-execution.
class IMemoryBackend {
public:
    virtual ~IMemoryBackend() = default;
    /// \brief Store a host-supplied request according to the backend-specific contract.
    virtual Result<MemoryWriteResult> write(
        const MemoryWriteRequest& request) = 0;
    /// \brief Recall bounded matches without granting nodes direct backend access.
    virtual Result<MemoryRecallResult> recall(
        const MemoryRecallRequest& request) const = 0;
};

/// \brief Deterministic in-memory test double; it provides no durable storage.
class FakeMemoryBackend final : public IMemoryBackend {
public:
    /// \brief Writes one record without publishing a partial record or advancing the
    /// identity sequence when preparation or append allocation throws. This is
    /// a deterministic test-double guarantee; it is not durable persistence.
    /// See `docs/RESULT_AND_EXCEPTION_POLICY.md`.
    Result<MemoryWriteResult> write(
        const MemoryWriteRequest& request) override;
    /// \brief Return matching scoped records from the available in-memory test double.
    Result<MemoryRecallResult> recall(
        const MemoryRecallRequest& request) const override;

    /// \brief Control the test double availability disposition without changing records.
    void set_available(bool available) noexcept { m_available = available; }
    bool available() const noexcept { return m_available; }
    /// \brief Borrow stored test records until mutation or destruction of this backend.
    const std::vector<MemoryRecord>& records() const noexcept { return m_records; }
    /// \brief Discard records while preserving availability and the next identity.
    /// Identities assigned before clear are not reused by later writes.
    void clear() noexcept;

private:
    bool m_available{true};
    Sequence m_next_id{1};
    std::vector<MemoryRecord> m_records;
};

}  // namespace adelia
