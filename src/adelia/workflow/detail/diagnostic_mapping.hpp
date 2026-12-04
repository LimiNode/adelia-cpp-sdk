#pragma once

#include "../ir.hpp"

namespace adelia::workflow::ir_detail {

/// \brief Internal mapping seam used by workflow validation and focused tests.
WorkflowDiagnosticCode map_graph_issue_code(GraphIssueCode code) noexcept;

}  // namespace adelia::workflow::ir_detail
