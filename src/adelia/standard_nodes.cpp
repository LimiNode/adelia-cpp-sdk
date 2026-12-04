#include "standard_nodes.hpp"

#include <exception>
#include <new>
#include <string>

namespace adelia::standard_nodes {
namespace {

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}
Failure mismatch(std::string message) {
    return {FailureCode::schema_mismatch, std::move(message), false};
}
Failure over_limit(std::string message) {
    return {FailureCode::budget_exceeded, std::move(message), false};
}
Result<void> validate_schema_ref(SchemaRef schema, const char* name) {
    if (!schema.valid()) return Result<void>::failure(invalid(std::string{name} + " schema identity is invalid"));
    return Result<void>::success();
}
std::size_t input_limit(ResourceBounds bounds) {
    return bounds.max_input_payload_bytes == 0 ? bounds.max_payload_bytes
                                               : bounds.max_input_payload_bytes;
}
std::size_t output_limit(ResourceBounds bounds) {
    return bounds.max_output_payload_bytes == 0 ? bounds.max_payload_bytes
                                                : bounds.max_output_payload_bytes;
}
std::size_t state_limit(ResourceBounds bounds) {
    return bounds.max_state_bytes == 0 ? bounds.max_payload_bytes
                                       : bounds.max_state_bytes;
}
Result<void> validate_payload_size(const TypedPayload& payload, std::size_t limit,
                                   const char* label) {
    if (limit == 0 || payload.bytes.size() > limit)
        return Result<void>::failure(over_limit(std::string{label} + " exceeds the payload bound"));
    return Result<void>::success();
}
Result<void> validate_payload_shape(const TypedPayload& payload,
                                    const char* label) {
    if (payload.schema.empty() || payload.version == 0) {
        return Result<void>::failure(
            invalid(std::string{label} + " payload schema identity is invalid"));
    }
    return Result<void>::success();
}
Result<void> validate_bounds(ResourceBounds bounds) {
    if (input_limit(bounds) == 0 || output_limit(bounds) == 0 ||
        state_limit(bounds) == 0) {
        return Result<void>::failure(
            invalid("resource bounds must provide positive effective limits"));
    }
    return Result<void>::success();
}

}  // namespace

Result<void> schema_compatibility_check(const TypedPayload& payload, SchemaRef expected) {
    const auto valid = validate_schema_ref(expected, "expected");
    if (!valid) return valid;
    if (payload.schema != expected.id || payload.version != expected.version)
        return Result<void>::failure(mismatch("payload schema does not match the declared schema"));
    return Result<void>::success();
}

Result<TypedPayload> typed_transform(const TypedPayload& input, SchemaRef expected_input,
                                     SchemaRef expected_output, const PayloadTransform& transform,
                                     ResourceBounds bounds) try {
    const auto input_valid = validate_schema_ref(expected_input, "input");
    if (!input_valid) return Result<TypedPayload>::failure(input_valid.error());
    const auto output_valid = validate_schema_ref(expected_output, "output");
    if (!output_valid) return Result<TypedPayload>::failure(output_valid.error());
    const auto bounds_valid = validate_bounds(bounds);
    if (!bounds_valid) return Result<TypedPayload>::failure(bounds_valid.error());
    const auto input_size = validate_payload_size(input, input_limit(bounds), "input");
    if (!input_size) return Result<TypedPayload>::failure(input_size.error());
    const auto compatible = schema_compatibility_check(input, expected_input);
    if (!compatible) return Result<TypedPayload>::failure(compatible.error());
    if (!transform) return Result<TypedPayload>::failure(invalid("transform is empty"));
    auto transformed = transform(input);
    if (!transformed) return transformed;
    const auto output_size = validate_payload_size(transformed.value(), output_limit(bounds), "transform output");
    if (!output_size) return Result<TypedPayload>::failure(output_size.error());
    const auto output_schema = schema_compatibility_check(transformed.value(), expected_output);
    if (!output_schema) return Result<TypedPayload>::failure(output_schema.error());
    return transformed;
} catch (const std::bad_alloc&) {
    return Result<TypedPayload>::failure({FailureCode::internal_error, "transform allocation failed", false});
} catch (const std::exception& exception) {
    return Result<TypedPayload>::failure({FailureCode::transition_rejected, exception.what(), false});
} catch (...) {
    return Result<TypedPayload>::failure({FailureCode::transition_rejected, "transform threw a non-standard exception", false});
}

Result<bool> predicate_gate(const TypedPayload& input, SchemaRef expected_input,
                            const PayloadPredicate& predicate, ResourceBounds bounds) try {
    const auto bounds_valid = validate_bounds(bounds);
    if (!bounds_valid) return Result<bool>::failure(bounds_valid.error());
    const auto input_size = validate_payload_size(input, input_limit(bounds), "input");
    if (!input_size) return Result<bool>::failure(input_size.error());
    const auto compatible = schema_compatibility_check(input, expected_input);
    if (!compatible) return Result<bool>::failure(compatible.error());
    if (!predicate) return Result<bool>::failure(invalid("predicate is empty"));
    return predicate(input);
} catch (const std::bad_alloc&) {
    return Result<bool>::failure({FailureCode::internal_error, "predicate allocation failed", false});
} catch (const std::exception& exception) {
    return Result<bool>::failure({FailureCode::transition_rejected, exception.what(), false});
} catch (...) {
    return Result<bool>::failure({FailureCode::transition_rejected, "predicate threw a non-standard exception", false});
}

Result<ArtifactComparison> artifact_compare(const TypedPayload& left, const TypedPayload& right,
                                            ResourceBounds bounds) {
    const auto bounds_valid = validate_bounds(bounds);
    if (!bounds_valid) return Result<ArtifactComparison>::failure(bounds_valid.error());
    const auto left_shape = validate_payload_shape(left, "left artifact");
    if (!left_shape) return Result<ArtifactComparison>::failure(left_shape.error());
    const auto right_shape = validate_payload_shape(right, "right artifact");
    if (!right_shape) return Result<ArtifactComparison>::failure(right_shape.error());
    const auto left_size = validate_payload_size(left, input_limit(bounds), "left artifact");
    if (!left_size) return Result<ArtifactComparison>::failure(left_size.error());
    const auto right_size = validate_payload_size(right, input_limit(bounds), "right artifact");
    if (!right_size) return Result<ArtifactComparison>::failure(right_size.error());
    if (left.schema != right.schema || left.version != right.version)
        return Result<ArtifactComparison>::failure(mismatch("artifacts have incompatible schema identities"));
    return Result<ArtifactComparison>::success(left.bytes == right.bytes ? ArtifactComparison::equal : ArtifactComparison::different);
}

Result<std::unique_ptr<LocalFunctionAdapter>> LocalFunctionAdapter::create(LocalFunctionAdapterConfig config) {
    const bool addressed = config.output_key.empty();
    if (config.node.empty() || config.input_port.empty() ||
        (addressed && (config.output_port.empty() || config.destination.empty() || config.destination_port.empty())) ||
        (!addressed && (!config.destination.empty() || !config.destination_port.empty() || !config.output_port.empty())))
        return Result<std::unique_ptr<LocalFunctionAdapter>>::failure(invalid("adapter graph identities must not be empty"));
    for (const auto& schema : {config.state_schema, config.input_schema, config.output_schema}) {
        const auto valid = validate_schema_ref(schema, "adapter");
        if (!valid) return Result<std::unique_ptr<LocalFunctionAdapter>>::failure(valid.error());
    }
    if (!config.function) return Result<std::unique_ptr<LocalFunctionAdapter>>::failure(invalid("adapter function is empty"));
    const auto bounds_valid = validate_bounds(config.bounds);
    if (!bounds_valid) {
        return Result<std::unique_ptr<LocalFunctionAdapter>>::failure(
            bounds_valid.error());
    }
    try {
        return Result<std::unique_ptr<LocalFunctionAdapter>>::success(std::unique_ptr<LocalFunctionAdapter>(new LocalFunctionAdapter(std::move(config))));
    } catch (const std::bad_alloc&) {
        return Result<std::unique_ptr<LocalFunctionAdapter>>::failure({FailureCode::internal_error, "adapter allocation failed", false});
    }
}

Result<NodeTransitionOutput> LocalFunctionAdapter::transition(const NodeTransitionInput& input) const try {
    if (input.budget.max_messages != 1U)
        return Result<NodeTransitionOutput>::failure(
            invalid("local function adapter supports exactly one message per transition"));
    if (input.local_state.schema != m_config.state_schema.id || input.local_state.version != m_config.state_schema.version)
        return Result<NodeTransitionOutput>::failure(mismatch("adapter state schema does not match its declaration"));
    const auto state_size = validate_payload_size(input.local_state,
                                                  state_limit(m_config.bounds), "adapter state");
    if (!state_size) return Result<NodeTransitionOutput>::failure(state_size.error());
    if (input.budget.max_state_bytes == 0 ||
        input.local_state.bytes.size() > input.budget.max_state_bytes)
        return Result<NodeTransitionOutput>::failure(over_limit("adapter state exceeds execution budget"));
    if (input.delivered_messages.size() != 1U)
        return Result<NodeTransitionOutput>::failure(invalid("local function adapter requires exactly one message"));
    const auto& message = input.delivered_messages.front();
    if (message.destination != m_config.node ||
        message.destination_port != m_config.input_port)
        return Result<NodeTransitionOutput>::failure(invalid("adapter received a message for a different node or input port"));
    auto transformed = typed_transform(message.payload, m_config.input_schema, m_config.output_schema,
                                       m_config.function, m_config.bounds);
    if (!transformed) return Result<NodeTransitionOutput>::failure(transformed.error());
    if (m_config.output_key.empty() && input.budget.max_outgoing_signals == 0)
        return Result<NodeTransitionOutput>::failure(over_limit("adapter output exceeds execution budget"));
    NodeTransitionOutput output;
    output.next_state = input.local_state;
    if (!m_config.output_key.empty()) {
        output.emit(m_config.output_key, transformed.take_value());
    } else {
        output.outgoing.push_back({m_config.node, m_config.output_port, m_config.destination,
                                  m_config.destination_port, transformed.take_value(), std::nullopt,
                                  message.event_id, message.trace_id});
    }
    return Result<NodeTransitionOutput>::success(std::move(output));
} catch (const std::bad_alloc&) {
    return Result<NodeTransitionOutput>::failure({FailureCode::internal_error, "adapter transition allocation failed", false});
} catch (const std::exception& exception) {
    return Result<NodeTransitionOutput>::failure({FailureCode::transition_rejected, exception.what(), false});
} catch (...) {
    return Result<NodeTransitionOutput>::failure({FailureCode::transition_rejected, "adapter threw a non-standard exception", false});
}

Result<NodeBehaviorPtr> make_local_function_adapter(LocalFunctionAdapterConfig config) {
    auto adapter = LocalFunctionAdapter::create(std::move(config));
    if (!adapter) return Result<NodeBehaviorPtr>::failure(adapter.error());
    return Result<NodeBehaviorPtr>::success(NodeBehaviorPtr{adapter.take_value().release()});
}

}  // namespace adelia::standard_nodes
