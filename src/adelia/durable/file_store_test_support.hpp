#pragma once

#include "file_store.hpp"

#include <cstdint>
#include <mutex>

namespace adelia::durable::test_support {

/// \brief Test-only failure boundaries for the bounded process-crash profile.
enum class LocalFileFaultPoint : std::uint8_t {
    None,
    BeforeFrameWrite,
    AfterFrameBodyBeforeCommit,
    AfterCommitBeforeAcknowledgement,
    ExceptionAfterMemoryPublication,
    ExceptionAfterFrameBodyBeforeCommit,
    ExceptionAfterCommitBeforeAcknowledgement,
    AllocationAfterMemoryPublication,
};

}  // namespace adelia::durable::test_support

namespace adelia::durable::detail {

struct LocalFileDurableStoreTestAccess final {
    // Same-thread allocator fixtures only; the caller must exclude concurrency.
    static const InMemoryConformanceStore* memory_projection(
        const LocalFileDurableStore& store) noexcept {
        return store.m_store.get();
    }

    static void fail_next_append(
        LocalFileDurableStore& store,
        test_support::LocalFileFaultPoint point) noexcept {
        std::lock_guard<std::mutex> lock(store.m_mutex);
        switch (point) {
            case test_support::LocalFileFaultPoint::None:
                store.m_next_fault =
                    LocalFileDurableStore::FaultInjectionPoint::None;
                break;
            case test_support::LocalFileFaultPoint::BeforeFrameWrite:
                store.m_next_fault =
                    LocalFileDurableStore::FaultInjectionPoint::BeforeFrameWrite;
                break;
            case test_support::LocalFileFaultPoint::AfterFrameBodyBeforeCommit:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    AfterFrameBodyBeforeCommit;
                break;
            case test_support::LocalFileFaultPoint::AfterCommitBeforeAcknowledgement:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    AfterCommitBeforeAcknowledgement;
                break;
            case test_support::LocalFileFaultPoint::ExceptionAfterMemoryPublication:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    ExceptionAfterMemoryPublication;
                break;
            case test_support::LocalFileFaultPoint::ExceptionAfterFrameBodyBeforeCommit:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    ExceptionAfterFrameBodyBeforeCommit;
                break;
            case test_support::LocalFileFaultPoint::ExceptionAfterCommitBeforeAcknowledgement:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    ExceptionAfterCommitBeforeAcknowledgement;
                break;
            case test_support::LocalFileFaultPoint::AllocationAfterMemoryPublication:
                store.m_next_fault = LocalFileDurableStore::FaultInjectionPoint::
                    AllocationAfterMemoryPublication;
                break;
        }
    }
};

}  // namespace adelia::durable::detail

namespace adelia::durable::test_support {

/// \brief Select one failure boundary for the next append only.
inline void fail_next_append(
    LocalFileDurableStore& store,
    LocalFileFaultPoint point) noexcept {
    detail::LocalFileDurableStoreTestAccess::fail_next_append(store, point);
}

}  // namespace adelia::durable::test_support
