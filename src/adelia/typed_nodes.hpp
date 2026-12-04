#pragma once

#include "GraphBuilder.hpp"
#include "standard_nodes.hpp"
#include "runtime/DeterministicRuntime.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace adelia::standard_nodes {

/// \brief Application-specializable conversion between a value and canonical bytes.
/// \details A specialization supplies static `encode(const T&, size_t)` returning
/// `Result<vector<uint8_t>>` and `decode(const vector<uint8_t>&, size_t)` returning
/// `Result<T>`. Both must validate their format and bound before allocating from
/// untrusted lengths; decode rejects malformed/trailing bytes. The application
/// binds this byte contract to a schema through encode_payload/decode_payload.
/// Codecs own neither schema registration nor authority. Exceptions propagate
/// from direct calls; the existing local-function adapter owns its call boundary.
template <typename T>
struct PayloadCodec;

/// \brief Opaque string octets, with no terminator, length prefix or UTF-8 claim.
template <>
struct PayloadCodec<std::string> {
    /// \brief Copy all octets if they fit the positive byte limit.
    static Result<std::vector<std::uint8_t>> encode(
        const std::string& value, std::size_t max_bytes) {
        if (max_bytes == 0U || value.size() > max_bytes) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::budget_exceeded, "string exceeds codec bound", false});
        }
        std::vector<std::uint8_t> bytes(value.size());
        if (!bytes.empty()) std::memcpy(bytes.data(), value.data(), bytes.size());
        return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
    }

    /// \brief Copy all bytes, including embedded zeros; every bounded byte string is valid.
    static Result<std::string> decode(
        const std::vector<std::uint8_t>& bytes, std::size_t max_bytes) {
        if (max_bytes == 0U || bytes.size() > max_bytes) {
            return Result<std::string>::failure(
                {FailureCode::budget_exceeded, "string exceeds codec bound", false});
        }
        std::string value(bytes.size(), '\0');
        if (!bytes.empty()) std::memcpy(value.data(), bytes.data(), bytes.size());
        return Result<std::string>::success(std::move(value));
    }
};

/// \brief Exactly eight big-endian octets encoding a signed two's-complement integer.
/// \details All int64 values have one representation. No native object bytes,
/// locale, padding, floating-point assumptions or host endianness are used.
template <>
struct PayloadCodec<std::int64_t> {
    /// \brief Encode one signed value, rejecting a limit smaller than eight.
    static Result<std::vector<std::uint8_t>> encode(
        const std::int64_t& value, std::size_t max_bytes) {
        if (max_bytes < 8U) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::budget_exceeded, "integer requires eight codec bytes", false});
        }
        auto bits = static_cast<std::uint64_t>(value);
        std::vector<std::uint8_t> bytes(8U);
        for (std::size_t index = bytes.size(); index != 0U; --index) {
            bytes[index - 1U] = static_cast<std::uint8_t>(bits & 0xffU);
            bits >>= 8U;
        }
        return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
    }

    /// \brief Decode exactly eight bytes; truncated and trailing data are rejected.
    static Result<std::int64_t> decode(
        const std::vector<std::uint8_t>& bytes, std::size_t max_bytes) {
        if (max_bytes < 8U || bytes.size() > max_bytes) {
            return Result<std::int64_t>::failure(
                {FailureCode::budget_exceeded, "integer exceeds codec bound", false});
        }
        if (bytes.size() != 8U) {
            return Result<std::int64_t>::failure(
                {FailureCode::invalid_argument, "integer requires exactly eight bytes", false});
        }
        std::uint64_t bits = 0U;
        for (const auto byte : bytes) bits = (bits << 8U) | byte;
        if (bits <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return Result<std::int64_t>::success(static_cast<std::int64_t>(bits));
        }
        // The subtraction remains in range even for INT64_MIN.
        return Result<std::int64_t>::success(
            -1 - static_cast<std::int64_t>(std::numeric_limits<std::uint64_t>::max() - bits));
    }
};

/// \brief Encode an owned payload under the caller's explicit schema contract.
/// \details Invalid bindings and zero/exceeded limits fail without invoking the
/// codec. A custom codec must enforce its own pre-allocation bounds; the wrapper
/// also checks the resulting size. A binding is a representation agreement, not
/// proof that the source value is true. Inputs are borrowed only for this call.
/// \throws Codec, allocation and value-move exceptions are not translated here.
template <typename T>
Result<TypedPayload> encode_payload(
    const T& value, SchemaRef schema, std::size_t max_bytes = 1024U * 1024U) {
    if (!schema.valid() || max_bytes == 0U) {
        return Result<TypedPayload>::failure(
            {FailureCode::invalid_argument, "codec schema and bound must be valid", false});
    }
    auto encoded = PayloadCodec<T>::encode(value, max_bytes);
    if (!encoded) return Result<TypedPayload>::failure(encoded.error());
    if (encoded.value().size() > max_bytes) {
        return Result<TypedPayload>::failure(
            {FailureCode::budget_exceeded, "codec output exceeds payload bound", false});
    }
    return Result<TypedPayload>::success(
        {std::move(schema.id), schema.version, encoded.take_value()});
}

/// \brief Validate exact schema/revision and bound before decoding an owned value.
/// \details No schema registry, revision conversion or byte reinterpretation is
/// implicit. Custom format/range validation belongs to PayloadCodec<T>. A
/// move-only decoded value is supported; the payload remains unchanged.
/// \throws Codec, allocation and value-move exceptions are not translated here.
template <typename T>
Result<T> decode_payload(
    const TypedPayload& payload, SchemaRef expected,
    std::size_t max_bytes = 1024U * 1024U) {
    const auto compatible = schema_compatibility_check(payload, expected);
    if (!compatible) return Result<T>::failure(compatible.error());
    if (max_bytes == 0U) {
        return Result<T>::failure(
            {FailureCode::invalid_argument, "codec bound must be positive", false});
    }
    if (payload.bytes.size() > max_bytes) {
        return Result<T>::failure(
            {FailureCode::budget_exceeded, "codec input exceeds payload bound", false});
    }
    return PayloadCodec<T>::decode(payload.bytes, max_bytes);
}

/// \brief Build the existing local adapter around a typed, pure synchronous function.
/// \details The callable accepts `const In&` and returns exactly Out or
/// Result<Out>. It must be copy-constructible and const-invocable, following the
/// existing std::function ownership model; move-only DTOs remain supported.
/// Input/output schemas and bounds come from config. A nonempty output_key is
/// required, and addressing follows LocalFunctionAdapterConfig's emission mode;
/// no routing, state or runtime is duplicated.
/// A pre-existing config.function is rejected rather than silently overwritten.
/// Decode/call/encode failures reject the proposal. During transition, exceptions
/// use the existing adapter policy (bad_alloc internal_error, other exceptions
/// transition_rejected); construction/allocation exceptions may propagate here.
/// Callers serialize behavior use and supply a deterministic, effect-free callable.
template <typename In, typename Out, typename Function,
          typename Callable = std::decay_t<Function>,
          typename Return = std::invoke_result_t<const Callable&, const In&>,
          std::enable_if_t<std::is_copy_constructible_v<Callable> &&
                           (std::is_same_v<Return, Out> ||
                            std::is_same_v<Return, Result<Out>>), int> = 0>
Result<NodeBehaviorPtr> make_typed_transform(
    LocalFunctionAdapterConfig config, Function&& function) {
    if (config.output_key.empty()) {
        return Result<NodeBehaviorPtr>::failure(
            {FailureCode::invalid_argument, "typed adapter requires a local output key", false});
    }
    if (config.function) {
        return Result<NodeBehaviorPtr>::failure(
            {FailureCode::invalid_argument, "typed adapter already has a raw function", false});
    }
    if constexpr (std::is_pointer_v<std::remove_reference_t<Function>> ||
                  std::is_member_pointer_v<std::remove_reference_t<Function>>) {
        if (function == nullptr) {
            return Result<NodeBehaviorPtr>::failure(
                {FailureCode::invalid_argument, "typed adapter function is null", false});
        }
    }
    const auto input_schema = config.input_schema;
    const auto output_schema = config.output_schema;
    const auto input_limit = config.bounds.max_input_payload_bytes == 0U
        ? config.bounds.max_payload_bytes : config.bounds.max_input_payload_bytes;
    const auto output_limit = config.bounds.max_output_payload_bytes == 0U
        ? config.bounds.max_payload_bytes : config.bounds.max_output_payload_bytes;
    auto transform = [callable = std::forward<Function>(function),
                       input_schema, output_schema, input_limit, output_limit](
                          const TypedPayload& payload) -> Result<TypedPayload> {
        auto decoded = decode_payload<In>(payload, input_schema, input_limit);
        if (!decoded) return Result<TypedPayload>::failure(decoded.error());
        if constexpr (std::is_same_v<Return, Result<Out>>) {
            auto transformed = std::invoke(callable, decoded.value());
            if (!transformed) return Result<TypedPayload>::failure(transformed.error());
            return encode_payload<Out>(transformed.value(), output_schema, output_limit);
        } else {
            const auto transformed = std::invoke(callable, decoded.value());
            return encode_payload<Out>(transformed, output_schema, output_limit);
        }
    };
    if constexpr (std::is_move_constructible_v<Callable>) {
        config.function = std::move(transform);
    } else {
        // MSVC must not instantiate a closure move for a copy-only callable.
        config.function = transform;
    }
    return make_local_function_adapter(std::move(config));
}

namespace detail {

/// \brief Resolve checked handles into an owned existing-adapter configuration.
inline Result<LocalFunctionAdapterConfig> resolve_typed_transform(
    const GraphBuilder& graph,
    const GraphBuilder::PortHandle& input_port,
    const GraphBuilder::PortHandle& output_port,
    ResourceBounds bounds) {
    if (!graph.owns(input_port) || !graph.owns(output_port)) {
        return Result<LocalFunctionAdapterConfig>::failure(
            {FailureCode::invalid_argument, "typed transform handle is foreign or moved-from", false});
    }
    const auto find_port = [&](const GraphBuilder::PortHandle& handle) {
        return std::find_if(graph.definition().ports.begin(), graph.definition().ports.end(),
            [&](const PortDescriptor& descriptor) { return descriptor.id == handle.id(); });
    };
    const auto input_descriptor = find_port(input_port);
    const auto output_descriptor = find_port(output_port);
    if (input_descriptor == graph.definition().ports.end() ||
        output_descriptor == graph.definition().ports.end()) {
        return Result<LocalFunctionAdapterConfig>::failure(
            {FailureCode::invalid_argument, "typed transform handle is not declared", false});
    }
    if (input_descriptor->direction != PortDirection::input ||
        output_descriptor->direction != PortDirection::output) {
        return Result<LocalFunctionAdapterConfig>::failure(
            {FailureCode::invalid_argument, "typed transform needs input and output handles", false});
    }
    if (input_descriptor->node != output_descriptor->node) {
        return Result<LocalFunctionAdapterConfig>::failure(
            {FailureCode::invalid_argument, "typed transform handles must belong to one node", false});
    }
    const auto node = std::find_if(graph.definition().nodes.begin(), graph.definition().nodes.end(),
        [&](const NodeDescriptor& descriptor) { return descriptor.id == output_descriptor->node; });
    if (node == graph.definition().nodes.end()) {
        return Result<LocalFunctionAdapterConfig>::failure(
            {FailureCode::invalid_argument, "typed transform node is not declared", false});
    }
    LocalFunctionAdapterConfig config;
    config.node = node->id;
    config.input_port = input_descriptor->id;
    config.output_key = output_port.local_key();
    config.state_schema = {node->state_schema, node->state_schema_version};
    config.input_schema = {input_descriptor->schema, input_descriptor->schema_version};
    config.output_schema = {output_descriptor->schema, output_descriptor->schema_version};
    config.bounds = bounds;
    return Result<LocalFunctionAdapterConfig>::success(std::move(config));
}

}  // namespace detail

/// \brief Build a typed transform from two live `GraphBuilder` port handles.
/// \details The handles provide the node, port direction, local output key and
/// schema identities, while the node declaration provides the state schema.
/// The helper only creates the existing `LocalFunctionAdapter`; it does not
/// add declarations, links, behaviors to a runtime or a scheduler. Both
/// handles must belong to `graph`, name ports that are still declared, and
/// refer to the same node. Input and output schemas may differ, as they do for
/// an ordinary typed transform. Foreign, moved-from or wrong-direction handles
/// fail before the callable is captured.
template <typename In, typename Out, typename Function,
          typename Callable = std::decay_t<Function>,
          typename Return = std::invoke_result_t<const Callable&, const In&>,
          std::enable_if_t<std::is_copy_constructible_v<Callable> &&
                           (std::is_same_v<Return, Out> ||
                            std::is_same_v<Return, Result<Out>>), int> = 0>
Result<NodeBehaviorPtr> make_typed_transform(
    const GraphBuilder& graph,
    const GraphBuilder::PortHandle& input_port,
    const GraphBuilder::PortHandle& output_port,
    Function&& function, ResourceBounds bounds = {}) {
    auto config = detail::resolve_typed_transform(graph, input_port, output_port, bounds);
    if (!config) return Result<NodeBehaviorPtr>::failure(config.error());
    return make_typed_transform<In, Out>(config.take_value(),
                                         std::forward<Function>(function));
}

/// \brief Construct and register an ordinary typed function using its graph handles.
/// \details The complete builder definition must validate and have the runtime's
/// canonical fingerprint, before the callable is captured. Existing handle checks,
/// codecs, bounds and register_node validation apply. Initial state is explicit;
/// the derived output binding forbids unconnected publication. Success transfers
/// behavior/state ownership to runtime but does not seal or execute it. Builder
/// and handles are borrowed only during this call; callable ownership follows
/// make_typed_transform. Ordinary rejection leaves runtime registration unchanged.
/// Each call builds/validates/canonicalizes a temporary graph (cold setup cost),
/// then scans handles; use explicit construction for avoiding repeated full builds.
/// Callers serialize graph/runtime access and supply deterministic, pure functions.
/// \throws Construction, validation and allocation exceptions before register_node
/// propagate without runtime mutation. register_node retains its existing poisoned
/// runtime policy on allocation failure; no exception rollback is added.
template <typename In, typename Out, typename Function,
          typename Callable = std::decay_t<Function>,
          typename Return = std::invoke_result_t<const Callable&, const In&>,
          std::enable_if_t<std::is_copy_constructible_v<Callable> &&
                           (std::is_same_v<Return, Out> ||
                            std::is_same_v<Return, Result<Out>>), int> = 0>
Result<void> register_typed_transform(
    DeterministicRuntime& runtime,
    const GraphBuilder& graph,
    const GraphBuilder::PortHandle& input_port,
    const GraphBuilder::PortHandle& output_port,
    Function&& function, TypedPayload initial_state,
    ResourceBounds bounds = {}, std::size_t mailbox_capacity = 64U) {
    const auto definition = graph.build();
    if (!definition) return Result<void>::failure(definition.error());
    if (definition.value().fingerprint() != runtime.definition_fingerprint()) {
        return Result<void>::failure(
            {FailureCode::validation_failed, "typed transform graph differs from runtime definition", false});
    }
    auto resolved = detail::resolve_typed_transform(graph, input_port, output_port, bounds);
    if (!resolved) return Result<void>::failure(resolved.error());
    auto config = resolved.take_value();
    const auto node = config.node;
    OutputPortBinding binding{config.output_key, output_port.id(), false};
    auto behavior = make_typed_transform<In, Out>(std::move(config), std::forward<Function>(function));
    if (!behavior) return Result<void>::failure(behavior.error());
    return runtime.register_node(
        {node, behavior.take_value(), {std::move(binding)}},
        std::move(initial_state), mailbox_capacity);
}

}  // namespace adelia::standard_nodes
