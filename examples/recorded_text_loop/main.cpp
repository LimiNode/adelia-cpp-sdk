#include <adelia/runtime.hpp>
#include <adelia/core/digest.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace ephi_preview {

using namespace adelia;

constexpr std::size_t kMaxContextBytes = 64U;

std::string read_bounded(std::istream& input, std::size_t max_bytes) {
    constexpr std::size_t chunk_bytes = 8192U;
    std::array<char, chunk_bytes> buffer{};
    std::string result;
    result.reserve(std::min(max_bytes, chunk_bytes));

    while (true) {
        const auto remaining = max_bytes - result.size();
        const auto request = remaining < chunk_bytes ? remaining + 1U : chunk_bytes;
        input.read(buffer.data(), static_cast<std::streamsize>(request));
        const auto count = input.gcount();
        if (count > 0) {
            const auto bytes = static_cast<std::size_t>(count);
            if (bytes > remaining)
                throw std::runtime_error("ingress envelope exceeds configured bound");
            result.append(buffer.data(), bytes);
        }
        if (input.eof()) return result;
        if (!input) throw std::runtime_error("cannot read ingress envelope");
    }
}

std::size_t parse_ingress_bound(std::string_view value) {
    if (value.empty() || std::any_of(value.begin(), value.end(), [](char item) {
            return std::isdigit(static_cast<unsigned char>(item)) == 0;
        }))
        throw std::runtime_error("malformed ingress bound");
    std::size_t consumed = 0U;
    const auto parsed = std::stoull(std::string{value}, &consumed);
    if (consumed != value.size() ||
        parsed > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max()))
        throw std::runtime_error("ingress bound does not fit host size type");
    if (parsed == 0U) throw std::runtime_error("ingress bound must be positive");
    return static_cast<std::size_t>(parsed);
}

const SchemaId& text_schema() {
    static const SchemaId value{"ephi.preview.text"};
    return value;
}

const SchemaId& state_schema() {
    static const SchemaId value{"ephi.preview.state"};
    return value;
}

struct ConversationId final { std::string value; };
struct RunId final { std::string value; };
struct ProviderBindingRef final {
    std::string value;
    std::uint64_t generation{0};
};

struct TextRequest final {
    ConversationId conversation;
    RunId run;
    ProviderBindingRef provider;
    std::string text;
};

enum class RecordedProviderStatus { accepted, refused, timeout, malformed, unknown };

struct RecordedObservation final {
    ConversationId conversation;
    RunId run;
    ProviderBindingRef provider;
    std::string context;
    RecordedProviderStatus status{RecordedProviderStatus::unknown};
    std::string text;
};

enum class OutcomeStatus {
    accepted,
    refused,
    timeout,
    malformed,
    context_overflow,
    stale_binding,
    unknown,
    invalid_request,
};

const char* to_string(OutcomeStatus status) noexcept {
    switch (status) {
        case OutcomeStatus::accepted: return "accepted";
        case OutcomeStatus::refused: return "refused";
        case OutcomeStatus::timeout: return "timeout";
        case OutcomeStatus::malformed: return "malformed";
        case OutcomeStatus::context_overflow: return "context_overflow";
        case OutcomeStatus::stale_binding: return "stale_binding";
        case OutcomeStatus::unknown: return "unknown";
        case OutcomeStatus::invalid_request: return "invalid_request";
    }
    return "invalid_request";
}

struct TextOutcome final {
    ConversationId conversation;
    RunId run;
    ProviderBindingRef provider;
    OutcomeStatus status{OutcomeStatus::invalid_request};
    std::string text;
};

const char* to_string(RecordedProviderStatus status) noexcept {
    switch (status) {
        case RecordedProviderStatus::accepted: return "accepted";
        case RecordedProviderStatus::refused: return "refused";
        case RecordedProviderStatus::timeout: return "timeout";
        case RecordedProviderStatus::malformed: return "malformed";
        case RecordedProviderStatus::unknown: return "unknown";
    }
    return "unknown";
}

TypedPayload payload(std::string value) {
    return TypedPayload::from_string(text_schema(), std::move(value));
}

TypedPayload state_payload(std::string value) {
    return TypedPayload::from_string(state_schema(), std::move(value));
}

std::string prepare_context(const TextRequest& request) {
    return request.text.size() > kMaxContextBytes
               ? "CONTEXT_OVERFLOW"
               : "CONTEXT:" + request.text;
}

SignalDraft signal(PortId source_port, NodeId destination,
                   PortId destination_port, std::string value) {
    SignalDraft draft;
    draft.source_port = std::move(source_port);
    draft.destination = std::move(destination);
    draft.destination_port = std::move(destination_port);
    draft.payload = payload(std::move(value));
    return draft;
}

SignalDraft ingress_signal(NodeId destination, PortId destination_port,
                           std::string value) {
    SignalDraft draft;
    draft.destination = std::move(destination);
    draft.destination_port = std::move(destination_port);
    draft.payload = payload(std::move(value));
    return draft;
}

void append_field(std::string& output, std::string_view value) {
    output += std::to_string(value.size());
    output.push_back(':');
    output.append(value);
}

constexpr std::string_view kEnvelopeRevision{"ephi-envelope-v1"};

void append_header(std::string& output) { append_field(output, kEnvelopeRevision); }

std::string take_field(const std::string& encoded, std::size_t& offset) {
    const auto separator = encoded.find(':', offset);
    if (separator == std::string::npos || separator == offset)
        throw std::runtime_error("malformed length-prefixed field");
    const auto length = std::stoull(encoded.substr(offset, separator - offset));
    offset = separator + 1U;
    if (length > encoded.size() - offset) throw std::runtime_error("truncated field");
    const auto value = encoded.substr(offset, static_cast<std::size_t>(length));
    offset += static_cast<std::size_t>(length);
    return value;
}

void require_header(const std::string& encoded, std::size_t& offset) {
    if (take_field(encoded, offset) != kEnvelopeRevision)
        throw std::runtime_error("unsupported Ephi envelope revision");
}

std::string encode_request(const TextRequest& request) {
    std::string encoded;
    append_header(encoded);
    append_field(encoded, request.conversation.value);
    append_field(encoded, request.run.value);
    append_field(encoded, request.provider.value);
    append_field(encoded, std::to_string(request.provider.generation));
    append_field(encoded, request.text);
    return encoded;
}

TextRequest decode_request(const std::string& encoded) {
    std::size_t offset = 0U;
    require_header(encoded, offset);
    const auto conversation = take_field(encoded, offset);
    const auto run = take_field(encoded, offset);
    const auto provider = take_field(encoded, offset);
    const auto generation = take_field(encoded, offset);
    const auto text = take_field(encoded, offset);
    if (offset != encoded.size() || conversation.empty() || run.empty() || provider.empty())
        throw std::runtime_error("malformed text request");
    std::size_t consumed = 0U;
    const auto parsed_generation = std::stoull(generation, &consumed);
    if (consumed != generation.size()) throw std::runtime_error("malformed provider generation");
    return {ConversationId{conversation}, RunId{run},
            ProviderBindingRef{provider, parsed_generation}, text};
}

struct EncodedContext final { TextRequest request; std::string context; };

struct RecordedIngress final {
    TextRequest request;
    RecordedObservation observation;
};

std::string encode_ingress(const TextRequest& request,
                           const RecordedObservation& observation) {
    std::string encoded;
    append_header(encoded);
    append_field(encoded, request.conversation.value);
    append_field(encoded, request.run.value);
    append_field(encoded, request.provider.value);
    append_field(encoded, std::to_string(request.provider.generation));
    append_field(encoded, request.text);
    append_field(encoded, observation.conversation.value);
    append_field(encoded, observation.run.value);
    append_field(encoded, observation.provider.value);
    append_field(encoded, std::to_string(observation.provider.generation));
    append_field(encoded, observation.context);
    append_field(encoded, to_string(observation.status));
    append_field(encoded, observation.text);
    return encoded;
}

RecordedIngress decode_ingress(const std::string& encoded) {
    std::size_t offset = 0U;
    require_header(encoded, offset);
    const auto conversation = take_field(encoded, offset);
    const auto run = take_field(encoded, offset);
    const auto provider = take_field(encoded, offset);
    const auto generation = take_field(encoded, offset);
    const auto text = take_field(encoded, offset);
    const auto observation_conversation = take_field(encoded, offset);
    const auto observation_run = take_field(encoded, offset);
    const auto observation_provider = take_field(encoded, offset);
    const auto observation_generation = take_field(encoded, offset);
    const auto observation_context = take_field(encoded, offset);
    const auto status = take_field(encoded, offset);
    const auto observation_text = take_field(encoded, offset);
    if (offset != encoded.size()) throw std::runtime_error("malformed provider ingress");
    std::size_t consumed = 0U;
    const auto parsed_generation = std::stoull(generation, &consumed);
    if (consumed != generation.size()) throw std::runtime_error("malformed ingress generation");
    consumed = 0U;
    const auto parsed_observation_generation = std::stoull(observation_generation, &consumed);
    if (consumed != observation_generation.size())
        throw std::runtime_error("malformed observation generation");
    RecordedProviderStatus parsed_status = RecordedProviderStatus::unknown;
    if (status == "accepted") parsed_status = RecordedProviderStatus::accepted;
    else if (status == "refused") parsed_status = RecordedProviderStatus::refused;
    else if (status == "timeout") parsed_status = RecordedProviderStatus::timeout;
    else if (status == "malformed") parsed_status = RecordedProviderStatus::malformed;
    return {{ConversationId{conversation}, RunId{run},
             ProviderBindingRef{provider, parsed_generation}, text},
            {ConversationId{observation_conversation}, RunId{observation_run},
             ProviderBindingRef{observation_provider, parsed_observation_generation},
             observation_context, parsed_status, observation_text}};
}

std::string encode_observation(const EncodedContext& context,
                               const RecordedObservation& observation) {
    std::string encoded;
    append_header(encoded);
    append_field(encoded, context.request.conversation.value);
    append_field(encoded, context.request.run.value);
    append_field(encoded, context.request.provider.value);
    append_field(encoded, std::to_string(context.request.provider.generation));
    append_field(encoded, context.context);
    append_field(encoded, observation.conversation.value);
    append_field(encoded, observation.run.value);
    append_field(encoded, observation.provider.value);
    append_field(encoded, std::to_string(observation.provider.generation));
    append_field(encoded, observation.context);
    append_field(encoded, to_string(observation.status));
    append_field(encoded, observation.text);
    return encoded;
}

struct EncodedObservation final {
    TextRequest request;
    std::string request_context;
    RecordedObservation observation;
};

EncodedObservation decode_observation(const std::string& encoded) {
    std::size_t offset = 0U;
    require_header(encoded, offset);
    const auto request_conversation = take_field(encoded, offset);
    const auto request_run = take_field(encoded, offset);
    const auto request_provider = take_field(encoded, offset);
    const auto request_generation = take_field(encoded, offset);
    const auto request_context = take_field(encoded, offset);
    const auto observation_conversation = take_field(encoded, offset);
    const auto observation_run = take_field(encoded, offset);
    const auto observation_provider = take_field(encoded, offset);
    const auto observation_generation = take_field(encoded, offset);
    const auto observation_context = take_field(encoded, offset);
    const auto status = take_field(encoded, offset);
    const auto text = take_field(encoded, offset);
    if (offset != encoded.size()) throw std::runtime_error("malformed observation envelope");
    std::size_t consumed = 0U;
    const auto request_gen = std::stoull(request_generation, &consumed);
    if (consumed != request_generation.size()) throw std::runtime_error("malformed request generation");
    consumed = 0U;
    const auto observation_gen = std::stoull(observation_generation, &consumed);
    if (consumed != observation_generation.size()) throw std::runtime_error("malformed observation generation");
    RecordedProviderStatus parsed_status = RecordedProviderStatus::unknown;
    if (status == "accepted") parsed_status = RecordedProviderStatus::accepted;
    else if (status == "refused") parsed_status = RecordedProviderStatus::refused;
    else if (status == "timeout") parsed_status = RecordedProviderStatus::timeout;
    else if (status == "malformed") parsed_status = RecordedProviderStatus::malformed;
    return {{ConversationId{request_conversation}, RunId{request_run},
             ProviderBindingRef{request_provider, request_gen}, {}}, request_context,
            {ConversationId{observation_conversation}, RunId{observation_run},
             ProviderBindingRef{observation_provider, observation_gen},
             observation_context, parsed_status, text}};
}

std::string encode_outcome(const EncodedObservation& value, std::string result) {
    std::string encoded;
    append_header(encoded);
    append_field(encoded, value.request.conversation.value);
    append_field(encoded, value.request.run.value);
    append_field(encoded, value.request.provider.value);
    append_field(encoded, std::to_string(value.request.provider.generation));
    append_field(encoded, std::move(result));
    return encoded;
}

TextOutcome decode_outcome(const std::string& encoded) {
    std::size_t offset = 0U;
    require_header(encoded, offset);
    const auto conversation = take_field(encoded, offset);
    const auto run = take_field(encoded, offset);
    const auto provider = take_field(encoded, offset);
    const auto generation = take_field(encoded, offset);
    const auto result = take_field(encoded, offset);
    if (offset != encoded.size()) throw std::runtime_error("malformed outcome envelope");
    std::size_t consumed = 0U;
    const auto parsed_generation = std::stoull(generation, &consumed);
    if (consumed != generation.size()) throw std::runtime_error("malformed outcome generation");
    TextOutcome outcome{{conversation}, {run}, {provider, parsed_generation}, OutcomeStatus::invalid_request, {}};
    if (result.rfind("accepted:", 0U) == 0U) { outcome.status = OutcomeStatus::accepted; outcome.text = result.substr(9U); }
    else if (result == "refused") outcome.status = OutcomeStatus::refused;
    else if (result == "timeout") outcome.status = OutcomeStatus::timeout;
    else if (result == "malformed") outcome.status = OutcomeStatus::malformed;
    else if (result == "context_overflow") outcome.status = OutcomeStatus::context_overflow;
    else if (result == "unknown") outcome.status = OutcomeStatus::unknown;
    return outcome;
}

class InputNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "input expects one message", false});
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.outgoing.push_back(signal(
            PortId{"input-output"}, NodeId{"context"}, PortId{"context-input"},
            input.delivered_messages.front().payload.as_string()));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ContextNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "context expects one message", false});
        const auto ingress = decode_ingress(input.delivered_messages.front().payload.as_string());
        const auto context = prepare_context(ingress.request);
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.outgoing.push_back(signal(
            PortId{"context-output"}, NodeId{"provider"}, PortId{"provider-input"},
            encode_observation({ingress.request, context}, ingress.observation)));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class RecordedProviderNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "provider expects one message", false});
        (void)decode_observation(input.delivered_messages.front().payload.as_string());
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.outgoing.push_back(signal(
            PortId{"provider-output"}, NodeId{"validator"},
            PortId{"validator-input"},
            input.delivered_messages.front().payload.as_string()));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ValidatorNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "validator expects one message", false});
        const auto value = decode_observation(input.delivered_messages.front().payload.as_string());
        std::string outcome;
        if (value.request.conversation.value != value.observation.conversation.value ||
            value.request.run.value != value.observation.run.value ||
            value.request.provider.value != value.observation.provider.value ||
            value.request.provider.generation != value.observation.provider.generation ||
            value.request_context != value.observation.context) {
            outcome = "invalid_request";
        } else if (value.observation.context == "CONTEXT_OVERFLOW") {
            outcome = "context_overflow";
        } else if (value.observation.status == RecordedProviderStatus::unknown) {
            outcome = "unknown";
        } else if (value.observation.status == RecordedProviderStatus::timeout) {
            outcome = "timeout";
        } else if (value.observation.status == RecordedProviderStatus::refused) {
            outcome = "refused";
        } else if (value.observation.status == RecordedProviderStatus::malformed) {
            outcome = "malformed";
        } else if (value.observation.status == RecordedProviderStatus::accepted) {
            outcome = "accepted:" + value.observation.text;
        } else {
            outcome = "invalid_request";
        }
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        output.outgoing.push_back(signal(
            PortId{"validator-output"}, NodeId{"response"},
            PortId{"response-input"}, encode_outcome(value, outcome)));
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ResponseNode final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        if (input.delivered_messages.size() != 1U)
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "response expects one message", false});
        NodeTransitionOutput output;
        output.next_state =
            state_payload(input.delivered_messages.front().payload.as_string());
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

SystemDefinition definition() {
    SystemDefinition result;
    result.schemas = {{text_schema(), 1}, {state_schema(), 1}};
    result.nodes = {{NodeId{"input"}, "ephi-input", std::nullopt, state_schema(), 1},
                    {NodeId{"context"}, "ephi-context", std::nullopt, state_schema(), 1},
                    {NodeId{"provider"}, "recorded-provider", std::nullopt, state_schema(), 1},
                    {NodeId{"validator"}, "ephi-validator", std::nullopt, state_schema(), 1},
                    {NodeId{"response"}, "ephi-response", std::nullopt, state_schema(), 1}};
    const auto add_port = [&result](std::string id, std::string node,
                                    PortDirection direction, bool required,
                                    bool external = false) {
        result.ports.push_back({PortId{std::move(id)}, NodeId{std::move(node)}, direction,
                                text_schema(), 1, required, false, false, false, external});
    };
    add_port("external-input", "input", PortDirection::input, false, true);
    add_port("input-output", "input", PortDirection::output, false);
    add_port("context-input", "context", PortDirection::input, true);
    add_port("context-output", "context", PortDirection::output, false);
    add_port("provider-input", "provider", PortDirection::input, true);
    add_port("provider-output", "provider", PortDirection::output, false);
    add_port("validator-input", "validator", PortDirection::input, true);
    add_port("validator-output", "validator", PortDirection::output, false);
    add_port("response-input", "response", PortDirection::input, true);
    result.links = {{LinkId{"input-context"}, PortId{"input-output"}, PortId{"context-input"}},
                    {LinkId{"context-provider"}, PortId{"context-output"}, PortId{"provider-input"}},
                    {LinkId{"provider-validator"}, PortId{"provider-output"}, PortId{"validator-input"}},
                    {LinkId{"validator-response"}, PortId{"validator-output"}, PortId{"response-input"}}};
    return result;
}

class TextLoop final {
public:
    explicit TextLoop(std::uint64_t binding_generation = 1)
        : m_runtime(validated_definition(), RuntimeInstanceId{"ephi-recorded-preview"},
                    std::make_shared<ManualClock>(100)),
          m_binding_generation(binding_generation) {
        const auto issues = GraphValidator{}.validate(definition());
        if (!issues.empty()) throw std::runtime_error(issues.front().message);
        if (!m_runtime.register_node({NodeId{"input"}, std::make_unique<InputNode>()}, state_payload("")))
            throw std::runtime_error("input registration failed");
        if (!m_runtime.register_node({NodeId{"context"}, std::make_unique<ContextNode>()}, state_payload("")))
            throw std::runtime_error("context registration failed");
        if (!m_runtime.register_node({NodeId{"provider"}, std::make_unique<RecordedProviderNode>()},
                                     state_payload("")))
            throw std::runtime_error("provider registration failed");
        if (!m_runtime.register_node({NodeId{"validator"}, std::make_unique<ValidatorNode>()}, state_payload("")))
            throw std::runtime_error("validator registration failed");
        if (!m_runtime.register_node({NodeId{"response"}, std::make_unique<ResponseNode>()}, state_payload("")))
            throw std::runtime_error("response registration failed");
        if (!m_runtime.seal()) throw std::runtime_error("runtime seal failed");
    }

    TextOutcome run(const TextRequest& request) {
        TextOutcome outcome{request.conversation, request.run, request.provider,
                            OutcomeStatus::invalid_request, {}};
        if (request.conversation.value.empty() || request.run.value.empty() ||
            request.provider.value.empty() || request.provider.generation != m_binding_generation) {
            outcome.status = request.provider.generation != m_binding_generation
                                  ? OutcomeStatus::stale_binding
                                  : OutcomeStatus::invalid_request;
            return outcome;
        }
        const auto encoded_request = encode_request(request);
        const auto prior = m_run_inputs.find(request.run.value);
        if (prior != m_run_inputs.end()) {
            outcome.status = OutcomeStatus::invalid_request;
            return outcome;
        }
        RecordedObservation observation;
        if (m_replay_observation.has_value()) {
            observation = m_replay_observation.value();
        } else {
            const auto found = m_observations.find(request.run.value);
            if (found == m_observations.end()) {
                outcome.status = OutcomeStatus::unknown;
                return outcome;
            }
            observation = found->second;
            ++m_observation_acquisitions;
        }
        const auto ingress = encode_ingress(request, observation);
        const auto submitted = m_runtime.submit(ingress_signal(
            NodeId{"input"}, PortId{"external-input"},
                ingress));
        if (!submitted) {
            outcome.status = OutcomeStatus::invalid_request;
            return outcome;
        }
        // Admission is already observable after submit. Retain the run identity
        // before execution so a later failure is not treated as safely retryable.
        m_run_inputs.emplace(request.run.value, encoded_request);
        if (m_fail_next_execution) {
            m_fail_next_execution = false;
            outcome.status = OutcomeStatus::unknown;
            return outcome;
        }
        if (!m_runtime.run_until_idle()) {
            outcome.status = OutcomeStatus::unknown;
            return outcome;
        }
        const auto inspection = m_runtime.inspect();
        if (!inspection) throw std::runtime_error("inspection failed");
        const auto* state = inspection.value().find_node(NodeId{"response"});
        if (!state) throw std::runtime_error("response state missing");
        const auto decoded = decode_outcome(state->state.as_string());
        if (decoded.conversation.value != request.conversation.value ||
            decoded.run.value != request.run.value ||
            decoded.provider.value != request.provider.value ||
            decoded.provider.generation != request.provider.generation) {
            return outcome;
        }
        outcome.status = decoded.status;
        outcome.text = decoded.text;
        return outcome;
    }

    void record_observation(RecordedObservation observation) {
        if (observation.run.value.empty()) throw std::runtime_error("observation run is empty");
        m_observations[observation.run.value] = std::move(observation);
    }

    void enable_replay_observation(RecordedObservation observation) {
        m_replay_observation = std::move(observation);
    }

    // This counts reads of recorded observations, not calls to an external
    // provider. The example has no live provider dispatch path.
    std::size_t observation_acquisitions() const noexcept {
        return m_observation_acquisitions;
    }

    void fail_next_execution_for_test() noexcept { m_fail_next_execution = true; }

    // RuntimeSnapshot covers sealed runtime state only. Host-owned requests,
    // observations and replay controls remain outside it; this is not complete
    // application/provider conversation recovery.
    Result<RuntimeSnapshot> snapshot() const { return m_runtime.snapshot(); }
    Result<void> restore(const RuntimeSnapshot& snapshot) { return m_runtime.restore(snapshot); }
    Result<void> resume() { return m_runtime.resume(); }
    const DeterministicRuntime& runtime() const noexcept { return m_runtime; }

private:
    static ValidatedSystemDefinition validated_definition() {
        auto result = GraphValidator{}.validate_definition(definition());
        if (!result) {
            throw std::runtime_error("definition validation failed: " +
                                     result.error().message);
        }
        return result.take_value();
    }

    DeterministicRuntime m_runtime;
    std::uint64_t m_binding_generation{1};
    std::map<std::string, RecordedObservation> m_observations;
    std::map<std::string, std::string> m_run_inputs;
    std::size_t m_observation_acquisitions{0U};
    bool m_fail_next_execution{false};
    std::optional<RecordedObservation> m_replay_observation;
};

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

}  // namespace ephi_preview

int main(int argc, char** argv) {
    using namespace ephi_preview;
    try {
        if (argc >= 3 && std::string_view(argv[1]) == "--consume-ingress") {
            std::string expected_provider;
            std::optional<std::uint64_t> expected_generation;
            std::size_t max_ingress_bytes = 1024U * 1024U;
            for (int index = 3; index < argc; ++index) {
                const std::string_view argument{argv[index]};
                if (argument == "--expected-provider-id" && index + 1 < argc) {
                    expected_provider = argv[++index];
                } else if (argument == "--expected-binding-generation" && index + 1 < argc) {
                    std::size_t consumed = 0U;
                    const auto value = std::string{argv[++index]};
                    const auto parsed = std::stoull(value, &consumed);
                    if (consumed != value.size()) throw std::runtime_error("malformed expected binding generation");
                    expected_generation = parsed;
                } else if (argument == "--max-ingress-bytes" && index + 1 < argc) {
                    max_ingress_bytes = parse_ingress_bound(argv[++index]);
                } else {
                    throw std::runtime_error("unknown or incomplete consume-ingress option");
                }
            }
            if (expected_provider.empty() || !expected_generation.has_value())
                throw std::runtime_error("trusted provider binding expectation is required");
            std::ifstream input(argv[2], std::ios::binary);
            if (!input) throw std::runtime_error("cannot open ingress envelope");
            const auto encoded = read_bounded(input, max_ingress_bytes);
            const auto ingress = decode_ingress(encoded);
            if (ingress.request.provider.value != expected_provider ||
                ingress.observation.provider.value != expected_provider ||
                ingress.request.provider.generation != *expected_generation ||
                ingress.observation.provider.generation != *expected_generation) {
                throw std::runtime_error("trusted provider binding mismatch");
            }
            TextLoop loop(*expected_generation);
            loop.record_observation(ingress.observation);
            const auto outcome = loop.run(ingress.request);
            const auto inspection = loop.runtime().inspect();
            if (!inspection) throw std::runtime_error("inspection failed");
            const auto trace = semantic_journal(inspection.value().journal_records);
            const auto trace_digest = digest_canonical_bytes(
                {"ephi.recorded-loop-trace", 1, "sha-256", 1}, trace);
            if (!trace_digest) throw std::runtime_error("trace digest failed");
            std::cout << "status=" << to_string(outcome.status)
                      << " conversation_id=" << outcome.conversation.value
                      << " run_id=" << outcome.run.value
                      << " provider_binding=" << outcome.provider.value
                      << " binding_generation=" << outcome.provider.generation
                      << " trace_digest=" << trace_digest.value().value_hex
                      << " text_bytes=" << outcome.text.size() << '\n';
            return 0;
        }
        TextLoop loop;
        const TextRequest base{{"conversation-1"}, {"run-1"}, {"recorded-v1", 1}, "hello"};
        loop.record_observation({base.conversation, base.run, base.provider,
                                 "CONTEXT:hello", RecordedProviderStatus::accepted, "hello"});
        const auto before = loop.snapshot();
        require(before.has_value(), "snapshot failed");
        const auto accepted = loop.run(base);
        require(accepted.status == OutcomeStatus::accepted && accepted.text == "hello",
                "accepted recorded response failed");
        const auto first_trace = semantic_journal(loop.runtime().inspect().value().journal_records);
        const TextRequest timeout{base.conversation, {"run-timeout"}, base.provider, "timeout"};
        loop.record_observation({timeout.conversation, timeout.run, timeout.provider,
                                 "CONTEXT:timeout", RecordedProviderStatus::timeout, {}});
        require(loop.run(timeout).status ==
                    OutcomeStatus::timeout,
                "timeout outcome failed");
        const TextRequest refusal{base.conversation, {"run-refusal"}, base.provider, "refusal"};
        loop.record_observation({refusal.conversation, refusal.run, refusal.provider,
                                 "CONTEXT:refusal", RecordedProviderStatus::refused, {}});
        require(loop.run(refusal).status ==
                    OutcomeStatus::refused,
                "refusal outcome failed");
        const TextRequest malformed{base.conversation, {"run-malformed"}, base.provider, "malformed"};
        loop.record_observation({malformed.conversation, malformed.run, malformed.provider,
                                 "CONTEXT:malformed", RecordedProviderStatus::malformed, {}});
        require(loop.run(malformed).status ==
                    OutcomeStatus::malformed,
                "malformed outcome failed");
        const TextRequest overflow{base.conversation, {"run-overflow"}, base.provider,
                                   std::string(kMaxContextBytes + 1U, 'x')};
        loop.record_observation({overflow.conversation, overflow.run, overflow.provider,
                                 "CONTEXT_OVERFLOW", RecordedProviderStatus::accepted, {}});
        require(loop.run(overflow)
                        .status == OutcomeStatus::context_overflow,
                "context overflow outcome failed");
        require(loop.run({base.conversation, {"run-stale"}, {"recorded-v1", 2}, "hello"}).status ==
                OutcomeStatus::stale_binding,
                "stale binding outcome failed");
        const TextRequest delimiter{base.conversation, {"run-delimiter"}, base.provider, "a|b:0"};
        loop.record_observation({delimiter.conversation, delimiter.run, delimiter.provider,
                                 "CONTEXT:a|b:0", RecordedProviderStatus::accepted, "a|b:0"});
        require(loop.run(delimiter).status == OutcomeStatus::accepted,
                "length-prefixed delimiter text failed");
        const TextRequest duplicate{base.conversation, base.run, base.provider, "different"};
        require(loop.run(duplicate).status == OutcomeStatus::invalid_request,
                "conflicting duplicate run accepted");
        const TextRequest unknown{base.conversation, {"run-unknown"}, base.provider, "unknown"};
        loop.record_observation({unknown.conversation, unknown.run, unknown.provider,
                                 "CONTEXT:unknown", RecordedProviderStatus::unknown, {}});
        require(loop.run(unknown).status == OutcomeStatus::unknown,
                "unknown provider outcome was collapsed");
        const TextRequest mismatched{base.conversation, {"run-mismatch"}, base.provider, "hello"};
        loop.record_observation({ConversationId{"other-conversation"}, mismatched.run, mismatched.provider,
                                 "CONTEXT:hello", RecordedProviderStatus::accepted, "hello"});
        require(loop.run(mismatched).status == OutcomeStatus::invalid_request,
                "mismatched observation identity accepted");
        TextLoop without_record;
        require(without_record.run(base).status == OutcomeStatus::unknown,
                "missing recorded observation was not reported as unknown");
        bool malformed_request_rejected = false;
        try { (void)decode_request("1:a1:b"); }
        catch (const std::exception&) { malformed_request_rejected = true; }
        require(malformed_request_rejected, "malformed request envelope accepted");

        TextLoop replay;
        replay.record_observation({base.conversation, base.run, base.provider,
                                   "CONTEXT:hello", RecordedProviderStatus::accepted, "hello"});
        replay.enable_replay_observation({base.conversation, base.run, base.provider,
                                          "CONTEXT:hello", RecordedProviderStatus::accepted, "hello"});
        require(replay.restore(before.value()).has_value(), "restore failed");
        require(replay.resume().has_value(), "resume failed");
        const auto replayed = replay.run(base);
        require(replayed.status == accepted.status && replayed.text == accepted.text,
                "replayed response differs");
        require(loop.observation_acquisitions() > 0U &&
                    replay.observation_acquisitions() == 0U,
                "replay reacquired a recorded observation");
        const auto replay_trace = semantic_journal(replay.runtime().inspect().value().journal_records);
        require(first_trace == replay_trace, "replayed trace differs");

        TextLoop interrupted;
        interrupted.record_observation({base.conversation, base.run, base.provider,
                                        "CONTEXT:hello", RecordedProviderStatus::accepted,
                                        "hello"});
        interrupted.fail_next_execution_for_test();
        require(interrupted.run(base).status == OutcomeStatus::unknown,
                "accepted ingress failure was not retained as unknown");
        require(interrupted.run(base).status == OutcomeStatus::invalid_request,
                "partially executed run was silently retryable");
        std::cout << "ephi-recorded-text-loop: PASS\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "ephi-recorded-text-loop: FAIL: " << error.what() << '\n';
        return 1;
    }
}
