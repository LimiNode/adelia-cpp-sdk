#include "memory.hpp"

#include <algorithm>
#include <limits>

namespace adelia {

Result<MemoryWriteResult> FakeMemoryBackend::write(
    const MemoryWriteRequest& request) {
    if (!m_available) {
        return Result<MemoryWriteResult>::failure(
            {FailureCode::backend_unavailable,
             "fake memory backend is unavailable", true});
    }
    if (request.scope.empty() || request.content.schema.empty() ||
        request.content.version == 0) {
        return Result<MemoryWriteResult>::failure(
            {FailureCode::invalid_argument,
             "memory write requires scope and typed content", false});
    }
    for (const auto& provenance : request.provenance) {
        if (!provenance.valid()) {
            return Result<MemoryWriteResult>::failure(
                {FailureCode::invalid_argument,
                 "memory provenance requires runtime, event, and sequence",
                 false});
        }
    }

    if (m_next_id == std::numeric_limits<Sequence>::max()) {
        return Result<MemoryWriteResult>::failure(
            {FailureCode::sequence_exhausted,
             "fake memory identity sequence is exhausted", false});
    }

    // Build every potentially-throwing value before publishing either the
    // record or the next identity.  This gives write() a strong exception
    // guarantee without pretending that the Result type is a universal
    // allocation-exception boundary.
    const Sequence next_id = m_next_id;
    MemoryRecord record;
    record.id = MemoryId{"memory-" + std::to_string(next_id)};
    record.scope = request.scope;
    record.content = request.content;
    record.provenance = request.provenance;
    MemoryWriteResult result{record.id, true};
    m_records.push_back(std::move(record));
    ++m_next_id;
    return Result<MemoryWriteResult>::success(std::move(result));
}

Result<MemoryRecallResult> FakeMemoryBackend::recall(
    const MemoryRecallRequest& request) const {
    if (!m_available) {
        MemoryRecallResult result;
        result.status = MemoryRecallStatus::backend_unavailable;
        return Result<MemoryRecallResult>::success(std::move(result));
    }
    if (request.scope.empty()) {
        return Result<MemoryRecallResult>::failure(
            {FailureCode::invalid_argument,
             "memory recall requires a scope", false});
    }

    MemoryRecallResult result;
    if (request.limit == 0) {
        result.status = MemoryRecallStatus::no_matches;
        return Result<MemoryRecallResult>::success(std::move(result));
    }
    for (const auto& record : m_records) {
        if (record.scope != request.scope) {
            continue;
        }
        const auto text = record.content.as_string();
        if (!request.query.empty() &&
            text.find(request.query) == std::string::npos) {
            continue;
        }
        result.matches.push_back(record);
        if (result.matches.size() >= request.limit) {
            break;
        }
    }
    result.status = result.matches.empty() ? MemoryRecallStatus::no_matches
                                           : MemoryRecallStatus::matches;
    return Result<MemoryRecallResult>::success(std::move(result));
}

void FakeMemoryBackend::clear() noexcept {
    m_records.clear();
}

}  // namespace adelia
