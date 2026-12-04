#include "embedded_host.hpp"

#include <algorithm>
#include <exception>
#include <limits>
#include <new>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace adelia::embedded_host {
namespace {

Failure invalid(std::string message) {
    return {FailureCode::invalid_argument, std::move(message), false};
}

Failure stopped(std::string message) {
    return {FailureCode::validation_failed, std::move(message), false};
}

bool exceeds_freshness(
    LogicalTime now, LogicalTime observed_at, LogicalTime max_age) noexcept {
    if (max_age <= 0) return false;
    // Map the signed domain to an order-preserving unsigned domain before
    // subtracting.  This avoids signed overflow for INT64_MIN/INT64_MAX.
    constexpr auto sign_bit =
        std::uint64_t{1} << (sizeof(LogicalTime) * 8U - 1U);
    const auto ordered_now = static_cast<std::uint64_t>(now) ^ sign_bit;
    const auto ordered_observed =
        static_cast<std::uint64_t>(observed_at) ^ sign_bit;
    return ordered_now - ordered_observed > static_cast<std::uint64_t>(max_age);
}

}  // namespace

EmbeddedGraphHost::EmbeddedGraphHost(
    graph_config::GraphConfigurationDocument document,
    graph_config::NodeImplementationRegistry registry,
    HostFactory factory,
    RuntimeInstanceId runtime_instance,
    std::shared_ptr<IClock> clock)
    : m_document(std::move(document)),
      m_registry(std::move(registry)),
      m_factory(std::move(factory)),
      m_runtime_instance(std::move(runtime_instance)),
      m_clock(std::move(clock)) {}

EmbeddedGraphHost::~EmbeddedGraphHost() {
    (void)shutdown();
}

EmbeddedGraphHost::PreparationGuard::~PreparationGuard() noexcept {
    if (!committed && host.m_phase == Phase::preparing) {
        (void)host.cleanup();
    }
}

EmbeddedGraphHost::CallbackGuard::CallbackGuard(
    EmbeddedGraphHost& value) noexcept
    : host(value) {
    host.m_in_component_callback = true;
}

EmbeddedGraphHost::CallbackGuard::~CallbackGuard() noexcept {
    host.m_in_component_callback = false;
}

const graph_config::ExternalBinding* EmbeddedGraphHost::find_binding(
    const std::string& id) const noexcept {
    const auto it = std::find_if(
        m_document.bindings.begin(), m_document.bindings.end(),
        [&id](const auto& binding) { return binding.id == id; });
    return it == m_document.bindings.end() ? nullptr : &*it;
}

const NodeDescriptor* EmbeddedGraphHost::find_node(const NodeId& id) const noexcept {
    const auto it = std::find_if(
        m_document.topology.nodes.begin(), m_document.topology.nodes.end(),
        [&id](const auto& node) { return node.id == id; });
    return it == m_document.topology.nodes.end() ? nullptr : &*it;
}

const graph_config::NodeConfiguration* EmbeddedGraphHost::find_configuration(
    const NodeId& id) const noexcept {
    const auto it = std::find_if(
        m_document.node_configurations.begin(), m_document.node_configurations.end(),
        [&id](const auto& configuration) { return configuration.node == id; });
    return it == m_document.node_configurations.end() ? nullptr : &*it;
}

const std::string* EmbeddedGraphHost::find_token(const NodeId& id) const noexcept {
    const auto it = m_tokens.find(id.value());
    return it == m_tokens.end() ? nullptr : &it->second;
}

Result<void> EmbeddedGraphHost::validate_declarations(
    const std::vector<StreamBindingDeclaration>& declarations) const {
    std::unordered_set<std::string> seen;
    for (const auto& declaration : declarations) {
        switch (declaration.profile) {
        case ExecutionProfile::managed_transition:
        case ExecutionProfile::host_managed_stream:
            break;
        default:
            return Result<void>::failure(invalid("unknown execution profile"));
        }
        switch (declaration.recording) {
        case RecordingPolicy::none:
        case RecordingPolicy::bounded_samples:
            break;
        default:
            return Result<void>::failure(invalid("unknown recording policy"));
        }
        if (declaration.binding_id.empty() ||
            !seen.insert(declaration.binding_id).second) {
            return Result<void>::failure(invalid(
                "stream binding declarations must have unique non-empty ids"));
        }
        const auto* binding = find_binding(declaration.binding_id);
        if (!binding) {
            return Result<void>::failure({FailureCode::not_found,
                                          "unknown graph binding: " +
                                              declaration.binding_id,
                                          false});
        }
        if (binding->delivery != graph_config::DeliveryMode::push ||
            binding->overflow != graph_config::OverflowPolicy::drop_oldest ||
            binding->capacity == 0 || binding->capacity >
                static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
            return Result<void>::failure(invalid(
                "reference host supports only push/drop_oldest bounded bindings"));
        }
        if (declaration.max_age < 0) {
            return Result<void>::failure(invalid("stream max_age must not be negative"));
        }
        if (declaration.profile == ExecutionProfile::host_managed_stream &&
            declaration.component_node.empty()) {
            return Result<void>::failure(invalid(
                "host-managed stream declaration requires a component node"));
        }
        if (!declaration.component_node.empty() &&
            !find_node(declaration.component_node)) {
            return Result<void>::failure({FailureCode::not_found,
                                          "unknown stream component node: " +
                                              declaration.component_node.value(),
                                          false});
        }
        const auto destination_port = std::find_if(
            m_document.topology.ports.begin(), m_document.topology.ports.end(),
            [&binding](const auto& port) { return port.id == binding->destination; });
        if (destination_port == m_document.topology.ports.end()) {
            return Result<void>::failure({FailureCode::not_found,
                                          "stream binding destination port is missing",
                                          false});
        }
        if (declaration.profile == ExecutionProfile::host_managed_stream &&
            declaration.component_node != destination_port->node) {
            return Result<void>::failure(invalid(
                "host stream component node must match binding destination node"));
        }
        if (declaration.profile == ExecutionProfile::managed_transition &&
            !declaration.component_node.empty() &&
            declaration.component_node != destination_port->node) {
            return Result<void>::failure(invalid(
                "managed binding component node must match binding destination node"));
        }
    }
    if (seen.size() != m_document.bindings.size()) {
        return Result<void>::failure(invalid(
            "every graph external binding needs exactly one host declaration"));
    }
    return Result<void>::success();
}

Result<void> EmbeddedGraphHost::prepare(
    std::vector<StreamBindingDeclaration> declarations) {
    if (m_in_component_callback) {
        return Result<void>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase != Phase::stopped) {
        return Result<void>::failure(stopped(
            "host must be fully shut down before preparation"));
    }
    m_phase = Phase::preparing;
    PreparationGuard preparation_guard{*this};
    try {
    const auto declaration_check = validate_declarations(declarations);
    if (!declaration_check) return declaration_check;
    const auto diagnostics = graph_config::validate(m_document);
    if (!diagnostics.empty()) {
        return Result<void>::failure({FailureCode::validation_failed,
                                      "graph configuration validation failed: " +
                                          diagnostics.front().message,
                                      false});
    }
    Result<std::vector<graph_config::ResolvedNodeImplementation>> resolved =
        Result<std::vector<graph_config::ResolvedNodeImplementation>>::failure(
            {FailureCode::internal_error, "registry resolution was not attempted", false});
    try {
        resolved = m_registry.resolve(m_document);
    } catch (const std::exception&) {
        return Result<void>::failure({FailureCode::internal_error,
                                      "registry resolution threw a standard exception", false});
    } catch (...) {
        return Result<void>::failure({FailureCode::internal_error,
                                      "registry resolution threw a non-standard exception",
                                      false});
    }
    if (!resolved) return Result<void>::failure(resolved.error());
    auto validated = GraphValidator{}.validate_definition(m_document.topology);
    if (!validated) return Result<void>::failure(validated.error());
    if (!m_clock) {
        return Result<void>::failure(invalid("host clock must not be null"));
    }
    const bool requires_runtime = std::any_of(
        declarations.begin(), declarations.end(), [](const auto& declaration) {
            return declaration.profile == ExecutionProfile::managed_transition;
        });
    if (requires_runtime && !m_factory.create_behavior) {
        return Result<void>::failure(invalid("host behavior factory must not be empty"));
    }

        (void)cleanup();
        m_phase = Phase::preparing;
        for (const auto& item : resolved.value()) {
            m_tokens[item.node.value()] = item.implementation_id;
        }
        if (requires_runtime) {
            m_runtime = std::make_unique<DeterministicRuntime>(
                validated.take_value(), m_runtime_instance, m_clock);
        }
        for (const auto& node : m_document.topology.nodes) {
            if (!requires_runtime) break;
            const auto* configuration = find_configuration(node.id);
            const auto* token = find_token(node.id);
            if (!configuration || !token) {
                return cleanup(), Result<void>::failure({
                    FailureCode::not_found, "resolved node configuration is missing", false});
            }
            auto behavior = m_factory.create_behavior(node, *token, *configuration);
            if (!behavior) return cleanup(), Result<void>::failure(behavior.error());
            std::vector<OutputPortBinding> output_bindings;
            if (m_factory.create_output_bindings) {
                auto bindings = m_factory.create_output_bindings(node, *token, *configuration);
                if (!bindings) return cleanup(), Result<void>::failure(bindings.error());
                output_bindings = bindings.take_value();
            }
            TypedPayload state;
            state.schema = node.state_schema;
            state.version = node.state_schema_version;
            auto registered = m_runtime->register_node(
                NodeRegistration{node.id, behavior.take_value(), std::move(output_bindings)},
                std::move(state));
            if (!registered) return cleanup(), Result<void>::failure(registered.error());
        }
        for (auto& declaration : declarations) {
            const auto* binding = find_binding(declaration.binding_id);
            const auto destination_port = std::find_if(
                m_document.topology.ports.begin(), m_document.topology.ports.end(),
                [&binding](const auto& port) { return port.id == binding->destination; });
            const NodeId target = destination_port == m_document.topology.ports.end()
                                      ? NodeId{}
                                      : destination_port->node;
            StreamState stream;
            stream.declaration = declaration;
            stream.binding = *binding;
            if (declaration.profile == ExecutionProfile::host_managed_stream) {
                if (!m_factory.create_stream_component) {
                    return cleanup(), Result<void>::failure(invalid(
                        "host stream component factory must not be empty"));
                }
                const NodeId component_node = declaration.component_node.empty()
                                                  ? target
                                                  : declaration.component_node;
                const auto* node = find_node(component_node);
                const auto* token = find_token(component_node);
                const auto* configuration = find_configuration(component_node);
                if (!node || !token || !configuration) {
                    return cleanup(), Result<void>::failure({
                        FailureCode::not_found, "stream component configuration is missing", false});
                }
                auto component = m_factory.create_stream_component(
                    *node, *token, *configuration, declaration);
                if (!component) return cleanup(), Result<void>::failure(component.error());
                stream.component = component.take_value();
                if (!stream.component) {
                    return cleanup(), Result<void>::failure(invalid(
                        "stream component factory returned a null component"));
                }
            }
            m_streams.emplace(stream.binding.id, std::move(stream));
        }
        if (m_runtime) {
            auto sealed = m_runtime->seal();
            if (!sealed) return cleanup(), sealed;
        }
        m_phase = Phase::prepared;
        preparation_guard.commit();
        return Result<void>::success();
    } catch (const std::exception&) {
        (void)cleanup();
        return Result<void>::failure({FailureCode::internal_error,
                                      "host preparation threw a standard exception", false});
    } catch (...) {
        (void)cleanup();
        return Result<void>::failure({FailureCode::internal_error,
                                      "host preparation threw a non-standard exception",
                                      false});
    }
}

Result<std::uint64_t> EmbeddedGraphHost::start() {
    if (m_in_component_callback) {
        return Result<std::uint64_t>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase != Phase::prepared) {
        return Result<std::uint64_t>::failure(stopped(
            m_phase == Phase::active ? "host is already active" :
                                        "host must be prepared before start"));
    }
    if (m_next_generation == 0) {
        (void)cleanup();
        return Result<std::uint64_t>::failure({FailureCode::sequence_exhausted,
                                               "host generation exhausted", false});
    }
    m_generation = m_next_generation++;
    for (auto& entry : m_streams) {
        entry.second.queue.clear();
        entry.second.recorded.clear();
        entry.second.queued_bytes = 0;
        entry.second.recorded_bytes = 0;
    }
    m_phase = Phase::active;
    return Result<std::uint64_t>::success(m_generation);
}

Result<void> EmbeddedGraphHost::validate_sample(
    const SyntheticSample& sample, const StreamState& stream) const {
    if (sample.generation != m_generation) {
        return Result<void>::failure({FailureCode::validation_failed,
                                      "sample generation is stale or unknown", false});
    }
    if (sample.payload.schema != stream.binding.schema ||
        sample.payload.version != stream.binding.schema_version) {
        return Result<void>::failure({FailureCode::schema_mismatch,
                                      "sample schema does not match binding", false});
    }
    if (sample.payload.bytes.size() > kMaxPayloadBytes) {
        return Result<void>::failure({FailureCode::budget_exceeded,
                                      "sample payload exceeds host byte limit", false});
    }
    const LogicalTime now = m_clock->now();
    if (sample.observed_at > now) {
        return Result<void>::failure(invalid("sample timestamp is in the future"));
    }
    if (sample.deliver_at &&
        (stream.declaration.profile != ExecutionProfile::managed_transition ||
         *sample.deliver_at < sample.observed_at)) {
        return Result<void>::failure(invalid("invalid scheduled managed delivery time"));
    }
    if (exceeds_freshness(now, sample.observed_at, stream.declaration.max_age)) {
        return Result<void>::failure({FailureCode::validation_failed,
                                      "sample is older than the binding freshness bound", false});
    }
    return Result<void>::success();
}

DeliveryReport EmbeddedGraphHost::deliver_report(SyntheticSample sample) noexcept {
    static_assert(std::is_nothrow_move_constructible_v<DeliveryReport>);
    DeliveryReport report;
    report.generation = m_generation;
    bool managed_admission_started = false;
    try {
        if (m_in_component_callback) {
            report.failure = stopped("host lifecycle cannot be re-entered from a component callback");
            return report;
        }
        if (m_phase != Phase::active) {
            report.failure = stopped("delivery is closed");
            return report;
        }
        const auto it = m_streams.find(sample.binding_id);
        if (it == m_streams.end()) {
            report.failure = Failure{FailureCode::not_found,
                                     "unknown host binding: " + sample.binding_id, false};
            return report;
        }
        auto valid = validate_sample(sample, it->second);
        if (!valid) {
            report.failure = valid.error();
            return report;
        }
        auto& stream = it->second;
        if (stream.declaration.profile == ExecutionProfile::managed_transition) {
            const auto port = std::find_if(
                m_document.topology.ports.begin(), m_document.topology.ports.end(),
                [&stream](const auto& candidate) {
                    return candidate.id == stream.binding.destination;
                });
            if (port == m_document.topology.ports.end()) {
                report.failure = Failure{FailureCode::not_found,
                                         "managed binding destination is missing", false};
                return report;
            }
            SignalDraft draft;
            draft.destination = port->node;
            draft.destination_port = port->id;
            draft.payload = std::move(sample.payload);
            draft.deliver_at = sample.deliver_at.value_or(sample.observed_at);
            managed_admission_started = true;
            auto submitted = m_runtime->submit(std::move(draft));
            if (!submitted) {
                report.admission_uncertain = true;
                report.failure = submitted.error();
                report.failure->retryable = false;
                (void)cleanup();
                report.host_stopped = true;
                return report;
            }
            report.event.emplace(submitted.take_value());
            report.admission = DeliveryAdmission::RuntimeEnqueued;
            managed_admission_started = false;
            report.run.emplace(run_pending());
            if (report.run->stop_reason == RunStopReason::OperationalFailure) {
                // Keep the original run failure owned by the run report; avoid a
                // potentially throwing diagnostic copy after observed commits.
                const auto code = report.run->operational_failure
                    ? report.run->operational_failure->code : FailureCode::internal_error;
                report.failure.emplace(code, std::string_view{}, false);
                report.host_stopped = true;
            }
            return report;
        }
        const auto sample_bytes = sample.payload.bytes.size();
        const auto capacity = static_cast<std::size_t>(stream.binding.capacity);
        // Allocate the new queue slot before discarding old samples. Trimming
        // an already admitted bounded sample requires no allocation.
        stream.queue.push_back(std::move(sample));
        stream.queued_bytes += sample_bytes;
        while (stream.queue.size() > capacity || stream.queued_bytes > kMaxBufferedBytes) {
            stream.queued_bytes -= stream.queue.front().payload.bytes.size();
            stream.queue.pop_front();
            ++report.dropped_oldest;
        }
        report.admission = DeliveryAdmission::StreamEnqueued;
        return report;
    } catch (...) {
        report.admission_uncertain = managed_admission_started;
        report.failure.emplace(FailureCode::internal_error, std::string_view{}, false);
        (void)cleanup();
        report.host_stopped = true;
        return report;
    }
}

Result<void> EmbeddedGraphHost::deliver(SyntheticSample sample) {
    auto report = deliver_report(std::move(sample));
    if (report.run && report.run->stop_reason == RunStopReason::StepLimit) {
        // The legacy adapter cannot expose continuation; retain its fail-closed policy.
        (void)cleanup();
        return Result<void>::failure(
            {FailureCode::budget_exceeded, "managed delivery reached its step budget; host stopped", false});
    }
    if (report.failure) {
        const auto& failure = *report.failure;
        return Result<void>::failure(
            {failure.code, std::string{failure.message()}, failure.retryable});
    }
    return Result<void>::success();
}

RunReport EmbeddedGraphHost::run_pending(std::size_t max_steps) noexcept {
    RunReport report;
    if (m_in_component_callback || m_phase != Phase::active || !m_runtime) {
        report.stop_reason = RunStopReason::OperationalFailure;
        report.operational_failure.emplace(
            FailureCode::validation_failed,
            "pending execution requires an active managed host outside callbacks", false);
        return report;
    }
    {
        CallbackGuard callback_guard{*this};
        report = m_runtime->run(max_steps);
    }
    if (report.stop_reason == RunStopReason::OperationalFailure) {
        (void)cleanup();
    }
    return report;
}

Result<void> EmbeddedGraphHost::advance_time_to(LogicalTime value) {
    if (m_in_component_callback || m_phase != Phase::active || !m_runtime) {
        return Result<void>::failure(stopped(
            "clock advancement requires an active managed host outside callbacks"));
    }
    return m_runtime->advance_time_to(value);
}

Result<std::size_t> EmbeddedGraphHost::drain() {
    if (m_in_component_callback) {
        return Result<std::size_t>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase != Phase::active && m_phase != Phase::stopping) {
        return Result<std::size_t>::failure(stopped("stream delivery is not active"));
    }
    const auto fail_closed = [this](const Failure& source) {
        // Release host-owned state before copying or normalizing diagnostics.
        // Failure messages are caller-owned data and their copy may allocate.
        (void)cleanup();
        Failure failure;
        failure.code = source.code;
        failure.message.assign(source.message.data(), source.message.size());
        failure.retryable = false;
        return Result<std::size_t>::failure(std::move(failure));
    };
    std::size_t processed = 0;
    try {
    for (auto& entry : m_streams) {
        auto& stream = entry.second;
        while (!stream.queue.empty()) {
            SyntheticSample sample = std::move(stream.queue.front());
            stream.queued_bytes -= sample.payload.bytes.size();
            stream.queue.pop_front();
            const auto valid = validate_sample(sample, stream);
            if (!valid) {
                // Queue admission is intentionally not a freshness guarantee:
                // a sample can expire while waiting.  Drop invalid queued
                // observations rather than invoking a component with stale
                // or cross-generation data.
                continue;
            }
            if (!stream.component) {
                return fail_closed({FailureCode::internal_error,
                                    "managed transition has an unexpected stream queue", false});
            }
            auto accepted = Result<void>::failure(
                {FailureCode::internal_error, "delivery was not attempted", false});
            try {
                CallbackGuard callback_guard{*this};
                accepted = stream.component->accept(sample);
            } catch (const std::exception&) {
                return fail_closed(
                    {FailureCode::internal_error,
                     "stream component threw a standard exception",
                     false});
            } catch (...) {
                return fail_closed(
                    {FailureCode::internal_error,
                     "stream component threw during delivery", false});
            }
            if (!accepted) {
                return fail_closed(accepted.error());
            }
            if (stream.declaration.recording == RecordingPolicy::bounded_samples) {
                const auto capacity = static_cast<std::size_t>(stream.binding.capacity);
                if (stream.recorded.size() >= capacity) {
                    stream.recorded_bytes -= stream.recorded.front().payload.bytes.size();
                    stream.recorded.pop_front();
                }
                while (stream.recorded_bytes + sample.payload.bytes.size() >
                           kMaxBufferedBytes &&
                       !stream.recorded.empty()) {
                    stream.recorded_bytes -= stream.recorded.front().payload.bytes.size();
                    stream.recorded.pop_front();
                }
                if (stream.recorded_bytes + sample.payload.bytes.size() > kMaxBufferedBytes) {
                    // The component has already observed this sample; there
                    // is no rollback claim.  Fail closed and abandon the
                    // host-owned recording/runtime state instead.
                    return fail_closed({FailureCode::budget_exceeded,
                                        "recording exceeds host byte limit", false});
                }
                stream.recorded_bytes += sample.payload.bytes.size();
                try {
                    stream.recorded.push_back(std::move(sample));
                } catch (const std::bad_alloc&) {
                    // Delivery succeeded before recording allocation failed;
                    // cleanup is the only truthful host-level outcome.
                    return fail_closed({FailureCode::internal_error,
                                        "recording allocation failed", false});
                }
            }
            ++processed;
        }
    }
    } catch (...) {
        // The exception may be raised while constructing a fallback Failure
        // before fail_closed() is entered. Direct drain() callers receive the
        // original exception, but the host lifecycle still fails closed.
        (void)cleanup();
        throw;
    }
    return Result<std::size_t>::success(processed);
}

Result<std::size_t> EmbeddedGraphHost::replay_recorded(
    const std::string& binding_id) {
    if (m_in_component_callback) {
        return Result<std::size_t>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase != Phase::active) {
        return Result<std::size_t>::failure(stopped("replay requires active delivery"));
    }
    const auto it = m_streams.find(binding_id);
    if (it == m_streams.end()) {
        return Result<std::size_t>::failure({FailureCode::not_found,
                                             "unknown host binding: " + binding_id, false});
    }
    auto& stream = it->second;
    if (stream.declaration.recording != RecordingPolicy::bounded_samples ||
        !stream.component) {
        return Result<std::size_t>::failure(invalid(
            "recording replay is unavailable for this binding"));
    }
    const auto live_queue = std::find_if(
        m_streams.begin(), m_streams.end(),
        [](const auto& entry) { return !entry.second.queue.empty(); });
    if (live_queue != m_streams.end()) {
        return Result<std::size_t>::failure(invalid(
            "recording replay requires all live queues to be empty"));
    }
    try {
        for (const auto& recorded : stream.recorded) {
            auto replayed = recorded;
            replayed.generation = m_generation;
            const auto capacity = static_cast<std::size_t>(stream.binding.capacity);
            const auto bytes = replayed.payload.bytes.size();
            if (stream.queue.size() >= capacity) {
                stream.queued_bytes -= stream.queue.front().payload.bytes.size();
                stream.queue.pop_front();
            }
            if (stream.queued_bytes + bytes > kMaxBufferedBytes) {
                (void)cleanup();
                return Result<std::size_t>::failure({FailureCode::budget_exceeded,
                                                      "replay exceeds host byte limit; host stopped", false});
            }
            stream.queue.push_back(std::move(replayed));
            stream.queued_bytes += bytes;
        }
    } catch (const std::bad_alloc&) {
        (void)cleanup();
        return Result<std::size_t>::failure({FailureCode::internal_error,
                                             "replay allocation failed; host stopped", false});
    }
    return drain();
}

Result<void> EmbeddedGraphHost::stop() {
    if (m_in_component_callback) {
        return Result<void>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase == Phase::prepared || m_phase == Phase::stopped) {
        return Result<void>::success();
    }
    if (m_phase != Phase::active) {
        return Result<void>::failure(stopped("host is not stoppable"));
    }
    m_phase = Phase::stopping;
    try {
        const auto drained = drain();
        if (!drained) {
            Failure failure = drained.error();
            failure.code = FailureCode::internal_error;
            failure.retryable = false;
            failure.message = "stream shutdown could not finish pending delivery: " +
                              failure.message;
            // A component failure must not pin runtime/component resources for the
            // remainder of the host lifetime.  Pending samples are abandoned at
            // this fail-closed boundary and the host becomes reusable only after
            // a new prepare().
            (void)cleanup();
            return Result<void>::failure(std::move(failure));
        }
        m_phase = Phase::prepared;
        return Result<void>::success();
    } catch (...) {
        // drain() may fail while preparing a diagnostic (including bad_alloc).
        // The lifecycle guarantee is stronger than diagnostic delivery: always
        // leave the host stopped before propagating that exception.
        (void)cleanup();
        throw;
    }
}

Result<void> EmbeddedGraphHost::cleanup() noexcept {
    m_streams.clear();
    m_tokens.clear();
    m_runtime.reset();
    m_generation = 0;
    m_phase = Phase::stopped;
    return Result<void>::success();
}

Result<void> EmbeddedGraphHost::shutdown() {
    if (m_in_component_callback) {
        return Result<void>::failure(stopped(
            "host lifecycle cannot be re-entered from a component callback"));
    }
    if (m_phase == Phase::preparing) {
        return Result<void>::failure(stopped(
            "host lifecycle cannot be re-entered during preparation"));
    }
    if (m_phase == Phase::active) {
        const auto stopped_result = stop();
        if (!stopped_result) return stopped_result;
    }
    if (m_phase == Phase::stopping) {
        return Result<void>::failure({FailureCode::internal_error,
                                      "host cleanup is incomplete", false});
    }
    return cleanup();
}

bool EmbeddedGraphHost::prepared() const noexcept {
    return m_phase == Phase::prepared || m_phase == Phase::active ||
           m_phase == Phase::stopping;
}

bool EmbeddedGraphHost::active() const noexcept { return m_phase == Phase::active; }

std::uint64_t EmbeddedGraphHost::active_generation() const noexcept {
    return active() ? m_generation : 0U;
}

const DeterministicRuntime* EmbeddedGraphHost::runtime() const noexcept {
    return m_runtime.get();
}

std::size_t EmbeddedGraphHost::recorded_samples(const std::string& binding_id) const noexcept {
    const auto it = m_streams.find(binding_id);
    return it == m_streams.end() ? 0U : it->second.recorded.size();
}

}  // namespace adelia::embedded_host
