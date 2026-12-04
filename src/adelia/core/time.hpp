#pragma once

#include "result.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>

namespace adelia {

using LogicalTime = std::int64_t;

class DeterministicRuntime;

/// \brief Clock source consulted by the runtime for its current logical time.
class IClock {
public:
    virtual ~IClock() = default;
    /// \brief Read the current clock value without advancing it.
    virtual LogicalTime now() const noexcept = 0;
};

/// \brief Steady-clock millisecond adapter for host-managed execution.
class SystemClock final : public IClock {
public:
    /// \brief Read steady-clock elapsed milliseconds; the epoch is implementation-defined.
    LogicalTime now() const noexcept override;
};

/// \brief Runtime-controlled logical clock used for deterministic execution.
/// \details Only the runtime may advance or restore its stored time. Assignment
/// is disabled; copying or moving into a new clock captures its current value.
/// One live runtime exclusively binds a clock; destruction releases that binding.
/// New value construction does not copy the source's binding. The host must
/// serialize value reads/construction against runtime mutation of the source.
class ManualClock final : public IClock {
public:
    /// \brief Initialize a new logical-clock value.
    explicit ManualClock(LogicalTime initial = 0) : m_current(initial) {}

    /// \brief Initialize a new clock from the source's current value.
    ManualClock(const ManualClock& other) noexcept : ManualClock(other.now()) {}
    /// \brief Initialize a new clock without modifying the source's time.
    ManualClock(ManualClock&& other) noexcept : ManualClock(other.now()) {}
    /// \brief Replacing an existing clock would bypass runtime time controls.
    ManualClock& operator=(const ManualClock&) = delete;
    /// \brief Replacing an existing clock would bypass runtime time controls.
    ManualClock& operator=(ManualClock&&) = delete;

    /// \brief Read the current logical time without advancing it.
    LogicalTime now() const noexcept override { return m_current; }

private:
    friend class DeterministicRuntime;

    Result<void> advance(LogicalTime delta) {
        if (delta < 0) {
            return Result<void>::failure(
                {FailureCode::invalid_argument,
                 "manual clock cannot advance backward", false});
        }
        if (delta > 0 &&
            m_current > std::numeric_limits<LogicalTime>::max() - delta) {
            return Result<void>::failure(
                {FailureCode::sequence_exhausted,
                 "manual clock advance would overflow logical time", false});
        }
        m_current += delta;
        return Result<void>::success();
    }
    Result<void> advance_to(LogicalTime value) {
        if (value < m_current) {
            return Result<void>::failure(
                {FailureCode::invalid_argument,
                 "manual clock cannot advance backward", false});
        }
        if (m_current < 0 &&
            value > std::numeric_limits<LogicalTime>::max() + m_current) {
            return Result<void>::failure(
                {FailureCode::sequence_exhausted,
                 "manual clock advance would overflow logical time", false});
        }
        return advance(value - m_current);
    }

    void restore_to(LogicalTime value) noexcept { m_current = value; }

    LogicalTime m_current;
    std::atomic<bool> m_runtime_bound{false};
};

}  // namespace adelia
