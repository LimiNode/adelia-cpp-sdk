#pragma once

#include "graph_config.hpp"
#include "runtime/DeterministicRuntime.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace adelia::observability {

/// \brief Inclusive bounds for diagnostic exports, independent from recovery limits.
struct ExportLimits {
    std::size_t max_output_bytes{1024U * 1024U}; ///< Returned text, or total text in one bundle.
    std::size_t max_string_bytes{16384U}; ///< Each source identity, label or diagnostic string.
    std::size_t max_graph_records{10000U}; ///< Total schema/node/port/link/configuration/binding records.
    std::size_t max_trace_records{256U}; ///< Journal records in one trace page; no silent truncation.
};

/// \brief Owned diagnostic files; the host chooses storage, disclosure and publication.
/// \details These files are observations, not checkpoints, effect receipts or proof
/// that the graph, report and page were captured atomically. No file is written here.
struct ReviewerBundle {
    std::string manifest_json; ///< Source label, coverage, omissions and qualified content digests.
    std::string graph_json; ///< Existing graph_config v1 JSON, not a second graph format.
    std::string graph_dot; ///< Deterministically ordered topology with stable identity-based DOT IDs.
    std::string run_report_json; ///< adelia.run-report v1 observation.
    std::string trace_json; ///< adelia.trace-page v1 projection; payloads/perspectives omitted.
};

/// \brief Export validated topology as ASCII DOT without invoking Graphviz.
/// \details Ports are labelled endpoints; ownership links are not execution edges.
/// Inputs are borrowed only for this call. Invalid graphs and exceeded limits
/// return failure; allocation exceptions propagate with inputs unchanged.
Result<std::string> export_graph_dot(
    const graph_config::GraphConfigurationDocument& document,
    const ExportLimits& limits = {});

/// \brief Export the existing normalized graph_config JSON after bounded preflight.
/// \details Input counts/strings are bounded before the existing encoder runs;
/// returned bytes are bounded afterwards. This is not an allocator/RSS cap.
/// Allocation exceptions propagate; caller-owned configuration is unchanged.
Result<std::string> export_graph_json(
    const graph_config::GraphConfigurationDocument& document,
    const ExportLimits& limits = {});

/// \brief Encode a versioned run observation; it never means causal completion.
/// \details JSON text fields use reversible bytewise U+00XX escaping for non-ASCII
/// bytes; diagnostic bytes may contain incomplete UTF-8. Invalid report counters,
/// enum values and exceeded limits fail. Allocation exceptions propagate.
Result<std::string> export_run_report_json(
    const RunReport& report, const ExportLimits& limits = {});

/// \brief Export one ordered journal page with explicit coverage and omissions.
/// \details Rejects mixed runtime namespaces, gaps, duplicates and invalid cursors.
/// Detail/identity fields use the same bytewise JSON convention as report text.
/// Payloads and perspectives are omitted; this projection cannot drive replay.
/// Allocation exceptions propagate with the borrowed page unchanged.
Result<std::string> export_trace_json(
    const JournalPage& page, const ExportLimits& limits = {});

/// \brief Compose bounded diagnostic files and a content-identity manifest in memory.
/// \details source_revision is an application label, not independently verified.
/// max_output_bytes bounds the sum of all five returned strings. Digests identify
/// bytes only; they do not authenticate their source. Inputs are borrowed only
/// during the call; failure/exception publishes no bundle and mutates no runtime.
Result<ReviewerBundle> make_reviewer_bundle(
    const graph_config::GraphConfigurationDocument& document,
    const RunReport& report, const JournalPage& page,
    std::string_view source_revision, const ExportLimits& limits = {});

}  // namespace adelia::observability
