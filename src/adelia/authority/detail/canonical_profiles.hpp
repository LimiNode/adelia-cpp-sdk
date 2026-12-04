#pragma once

#include "../PartitionSimulator.hpp"
#include "../types.hpp"
#include "../../core/digest.hpp"
#include "../../core/result.hpp"

#include <string>

namespace adelia::detail {

Result<std::string> canonical_authority_evaluation_context_bytes(
    const AuthorityEvaluationContext& context);

Result<QualifiedDigest> canonical_authority_evaluation_context_digest(
    const AuthorityEvaluationContext& context);

Result<std::string> canonical_partition_evidence_bytes(
    const PartitionEvidenceRecord& record);

Result<QualifiedDigest> canonical_partition_evidence_digest(
    const PartitionEvidenceRecord& record);

Result<std::string> canonical_authority_evidence_bytes(
    const AuthorityEvidenceRecord& record);

Result<QualifiedDigest> canonical_authority_evidence_digest(
    const AuthorityEvidenceRecord& record);

}  // namespace adelia::detail
