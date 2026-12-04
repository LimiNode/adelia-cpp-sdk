#pragma once

#include "BoundedWorkflowSession.hpp"
#include "../durable/file_store_test_support.hpp"

namespace adelia::integration::detail {

// Source-only fault seam, excluded from the installed/public SDK.
struct BoundedWorkflowSessionTestAccess {
    static void fail_next_append(BoundedWorkflowSession& session,
                                durable::test_support::LocalFileFaultPoint point);
    static void after_commit(BoundedWorkflowSession& session, void (*hook)() noexcept);
    static std::size_t cumulative_bytes(const BoundedWorkflowSession& session);
    static void append_unpaired(BoundedWorkflowSession& session);
    static void append_malformed_pair(BoundedWorkflowSession& session);
};

}  // namespace adelia::integration::detail
