#pragma once

#include "core/payload.hpp"
#include "core/result.hpp"
#include "runtime/node.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

namespace adelia::standard_nodes {

/// \brief A schema identity used by the pure starter-pack operations.
struct SchemaRef {
    SchemaId id; ///< Declared schema identity; empty is invalid.
    std::uint32_t version{0}; ///< Declared schema revision; zero is invalid.
    bool valid() const noexcept { return !id.empty() && version != 0; }
};

/// \brief Maximum input/output size enforced by a pure operation or adapter.
struct ResourceBounds {
    /// \brief Backward-compatible shared payload bound when specific bounds are zero.
    std::size_t max_payload_bytes{1024U * 1024U};
    /// \brief Maximum bytes accepted from one input payload; zero uses max_payload_bytes.
    std::size_t max_input_payload_bytes{0};
    /// \brief Maximum bytes produced by one output payload; zero uses max_payload_bytes.
    std::size_t max_output_payload_bytes{0};
    std::size_t max_state_bytes{0}; ///< Maximum bytes retained in adapter local state; zero uses max_payload_bytes.
};

/// \brief Checks only declared schema identity; it does not validate payload bytes.
Result<void> schema_compatibility_check(const TypedPayload& payload, SchemaRef expected);

using PayloadTransform = std::function<Result<TypedPayload>(const TypedPayload&)>;
using PayloadPredicate = std::function<Result<bool>(const TypedPayload&)>;

/// \brief Applies a pure transform after checking input and output schema identities.
Result<TypedPayload> typed_transform(
    const TypedPayload& input, SchemaRef expected_input, SchemaRef expected_output,
    const PayloadTransform& transform, ResourceBounds bounds = {});

/// \brief Evaluates a bounded predicate without converting its result into authority.
Result<bool> predicate_gate(
    const TypedPayload& input, SchemaRef expected_input,
    const PayloadPredicate& predicate, ResourceBounds bounds = {});

/// \brief Byte-and-schema equality result for two typed artifacts.
enum class ArtifactComparison { equal, different };

/// \brief Compares two typed artifacts by schema identity and bytes.
Result<ArtifactComparison> artifact_compare(
    const TypedPayload& left, const TypedPayload& right,
    ResourceBounds bounds = {});

/// \brief Configuration for a pure synchronous adapter bound to one graph node.
struct LocalFunctionAdapterConfig {
    NodeId node; ///< Runtime node identity used as signal origin.
    PortId output_port; ///< Declared output port owned by `node`.
    PortId input_port; ///< Input port on `node` from which the callable may consume a message.
    NodeId destination; ///< Legacy addressed target; empty in port-publication mode.
    PortId destination_port; ///< Legacy addressed input; empty in port-publication mode.
    SchemaRef state_schema; ///< Local state schema preserved across the transition.
    SchemaRef input_schema; ///< Input message schema accepted by the callable.
    SchemaRef output_schema; ///< Output message schema produced by the callable.
    /// \brief Per-call payload and retained-state bounds; zero specific fields fall back to max_payload_bytes.
    ResourceBounds bounds{};
    /// \brief Trusted-host pure synchronous typed callable; empty callables are rejected.
    /// The adapter does not sandbox side effects, enforce a wall-clock timeout or
    /// cap allocations performed internally by the callable.
    PayloadTransform function;
    /// Local output binding key; requires both legacy destination fields to be empty.
    std::string output_key;
};

/// \brief Adapts a caller-supplied pure synchronous function to `INodeBehavior`.
///
/// The adapter consumes exactly one delivered message, preserves the node's
/// state payload, and emits at most one typed signal. It owns no scheduler,
/// registry, capability, durable record or effect admission. The callable is
/// invoked synchronously and must be deterministic for replay-safe behavior.
/// Purity, bounded execution time and internal allocation discipline are
/// trusted-host preconditions, not guarantees supplied by this adapter.
class LocalFunctionAdapter final : public INodeBehavior {
public:
    /// \brief Validate configuration and transfer ownership of a pure callable adapter.
    static Result<std::unique_ptr<LocalFunctionAdapter>> create(
        LocalFunctionAdapterConfig config);

    /// \brief Validate one input, call the trusted pure function and propose at most one signal.
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override;

private:
    explicit LocalFunctionAdapter(LocalFunctionAdapterConfig config)
        : m_config(std::move(config)) {}
    LocalFunctionAdapterConfig m_config;
};

/// \brief Factory form useful for host-owned implementation registries.
Result<NodeBehaviorPtr> make_local_function_adapter(LocalFunctionAdapterConfig config);

}  // namespace adelia::standard_nodes
