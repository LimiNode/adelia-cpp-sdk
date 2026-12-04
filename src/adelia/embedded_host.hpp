#pragma once

#include "graph_config.hpp"
#include "runtime/DeterministicRuntime.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace adelia::embedded_host {

/// \brief Selects who consumes an accepted external sample.
enum class ExecutionProfile {
    managed_transition, ///< Submit the sample as validated ingress to DeterministicRuntime.
    host_managed_stream ///< Queue the sample for a host-owned component without a runtime event.
};

/// \brief Selects bounded recording performed by the reference host.
enum class RecordingPolicy {
    none, ///< Do not retain samples after component delivery.
    bounded_samples ///< Retain at most the binding capacity in host-owned memory.
};

/// \brief Host-only declaration; it is intentionally outside graph_config v1.0.
///
/// The host owns this declaration, its provider/session lifecycle and its
/// generation fence. It is not a capability grant, authority decision,
/// durable identity or guarantee of exactly-once delivery.
struct StreamBindingDeclaration {
    std::string binding_id; ///< Host binding matched to a declared external graph binding.
    NodeId component_node; ///< Node receiving samples through the selected profile.
    ExecutionProfile profile{ExecutionProfile::host_managed_stream}; ///< Selected host execution path.
    RecordingPolicy recording{RecordingPolicy::none}; ///< Bounded host recording choice.
    LogicalTime max_age{0}; ///< Maximum admissible sample age in logical time units.
};

/// \brief One bounded sample submitted by a host-side synthetic adapter.
struct SyntheticSample {
    std::string binding_id; ///< Host binding targeted by this sample.
    TypedPayload payload; ///< Owned sample bytes and their declared schema.
    LogicalTime observed_at{0}; ///< Observation timestamp used for freshness admission.
    std::uint64_t generation{0}; ///< Active host generation required for admission.
    std::optional<LogicalTime> deliver_at{}; ///< Optional managed-runtime delivery time, not observation time.
};

/// \brief Admission of this sample, separate from callback success or workflow completion.
enum class DeliveryAdmission { Rejected, RuntimeEnqueued, StreamEnqueued };

/// \brief Bounded evidence for one sample and any shared managed-runtime drain.
/// \details A run may include previously queued unrelated messages. Admission and
/// an idle drain do not prove causal completion of this sample. Stream admission
/// only queues the sample; drain() invokes components later.
struct DeliveryReport {
    DeliveryAdmission admission{DeliveryAdmission::Rejected}; ///< Admission of this submitted sample only.
    std::uint64_t generation{0}; ///< Generation observed before cleanup, including stale input.
    std::optional<EventId> event; ///< Present after confirmed managed ingress admission.
    std::optional<RunReport> run; ///< Shared runtime drain, which may include unrelated pending messages.
    std::size_t dropped_oldest{0}; ///< Samples removed by the stream overflow policy.
    std::optional<FailureObservation> failure; ///< Admission or operational failure, not an ordinary rejection.
    bool host_stopped{false}; ///< This delivery performed fail-closed cleanup and released host resources.
    bool admission_uncertain{false}; ///< Ingress failed without proving absence of effects.
};

/// \brief Host-owned component interface for the host-managed stream profile.
class IStreamComponent {
public:
    virtual ~IStreamComponent() = default;
    /// \brief Consume one sample synchronously without owning host/runtime state.
    virtual Result<void> accept(const SyntheticSample& sample) = 0;
};

/// \brief Host-owned factories resolved from opaque registry implementation tokens.
struct HostFactory {
    /// \brief Create one behavior from a resolved host implementation token.
    using BehaviorFactory = std::function<Result<NodeBehaviorPtr>(
        const NodeDescriptor&, std::string_view implementation_token,
        const graph_config::NodeConfiguration&)>;
    /// \brief Create one host-owned component for a validated stream binding.
    using StreamFactory = std::function<Result<std::unique_ptr<IStreamComponent>>(
        const NodeDescriptor&, std::string_view implementation_token,
        const graph_config::NodeConfiguration&, const StreamBindingDeclaration&)>;
    /// \brief Bind behavior-local output keys to this host instance's graph ports.
    using OutputBindingsFactory = std::function<Result<std::vector<OutputPortBinding>>(
        const NodeDescriptor&, std::string_view implementation_token,
        const graph_config::NodeConfiguration&)>;

    BehaviorFactory create_behavior;
    StreamFactory create_stream_component;
    /// \brief Optional; absence preserves explicitly addressed behaviors with no local bindings.
    OutputBindingsFactory create_output_bindings;
};

/// \brief Bounded, deterministic reference host for an already decoded graph.
///
/// Construction does not activate delivery; call prepare(), then start(). The
/// host owns all created behaviors/components and is not thread-safe: callers
/// serialize lifecycle, delivery, pending execution and clock operations on one instance.
class EmbeddedGraphHost final {
public:
    /// \brief Construct a stopped host from a decoded document and host-owned registry.
    EmbeddedGraphHost(
        graph_config::GraphConfigurationDocument document,
        graph_config::NodeImplementationRegistry registry,
        HostFactory factory,
        RuntimeInstanceId runtime_instance,
        std::shared_ptr<IClock> clock);
    ~EmbeddedGraphHost();

    /// \brief Validate, resolve and prepare all resources from the stopped phase.
    /// \param declarations Stream bindings to validate and install in this host.
    /// \return Success or a typed preparation failure; delivery stays inactive.
    Result<void> prepare(std::vector<StreamBindingDeclaration> declarations);
    /// \brief Publish a new generation and open delivery after successful preparation.
    Result<std::uint64_t> start();
    /// \brief Stop delivery and synchronously drain pending host-managed samples.
    Result<void> stop();
    /// \brief Stop if needed and release all host-owned runtime/component resources.
    Result<void> shutdown();

    /// \brief Deliver one sample under active-generation/freshness/schema checks.
    /// \details Legacy adapter: operational failure or an exhausted step budget stops
    /// and cleans up the host. Ordinary rejected node transitions remain visible only
    /// through deliver_report(); success does not prove a committed transition.
    Result<void> deliver(SyntheticSample sample);
    /// \brief Admit a sample and report managed progress or stream queue disposition.
    /// \details Ordinary transition rejection keeps the host active. Operational runtime
    /// failure stops/cleans up the host while retaining prior progress in the report.
    /// Exceptions inside delivery are caught; fallback diagnostics contain an empty
    /// message. Constructing/copying the by-value argument may throw before entry.
    DeliveryReport deliver_report(SyntheticSample sample) noexcept;
    /// \brief Run eligible managed-runtime work without another ingress or clock advance.
    /// \details Requires an active host with a managed runtime and serialized access.
    /// StepLimit preserves pending work for explicit continuation. Operational runtime
    /// failure cleans up the host but retains observed progress in the report. Reentrant
    /// or inactive calls return a validation failure without executing or cleaning up.
    /// \param max_steps Maximum fully observed steps; zero only observes scheduling.
    /// \return Shared runtime progress, not causal completion of a particular sample.
    /// \see docs/EMBEDDED_GRAPH_CONFIGURATION.md
    RunReport run_pending(std::size_t max_steps = 100000) noexcept;
    /// \brief Advance the active managed runtime's exclusively owned ManualClock.
    /// \details Delegates monotonicity/overflow checks to the runtime; other IClock
    /// implementations reject this operation. No pending work runs implicitly.
    /// \param value Requested absolute logical time in the clock's units.
    /// \return Success or a typed validation failure; refusal preserves the host phase.
    /// \see docs/EMBEDDED_GRAPH_CONFIGURATION.md
    Result<void> advance_time_to(LogicalTime value);
    /// \brief Drain host-managed stream samples in deterministic binding order.
    /// \details Does not execute pending managed-runtime work; use run_pending().
    Result<std::size_t> drain();
    /// \brief Replay current-generation retained samples through the host component.
    Result<std::size_t> replay_recorded(const std::string& binding_id);

    /// \brief Whether preparation completed and resources remain host-owned.
    bool prepared() const noexcept;
    /// \brief Whether a generation currently accepts delivery.
    bool active() const noexcept;
    /// \brief Current generation fence, or zero when no generation accepts delivery.
    std::uint64_t active_generation() const noexcept;
    /// \brief Read-only runtime view for the managed-transition profile.
    /// The returned pointer is borrowed. Cleanup invalidates it; runtime() then
    /// returns nullptr until another runtime is prepared. Do not retain pointers
    /// across lifecycle calls or host destruction.
    const DeterministicRuntime* runtime() const noexcept;
    /// \brief Number of retained bounded samples for one binding.
    std::size_t recorded_samples(const std::string& binding_id) const noexcept;

private:
    enum class Phase { stopped, preparing, prepared, active, stopping };
    struct PreparationGuard {
        EmbeddedGraphHost& host;
        bool committed{false};
        ~PreparationGuard() noexcept;
        void commit() noexcept { committed = true; }
    };
    struct CallbackGuard {
        EmbeddedGraphHost& host;
        explicit CallbackGuard(EmbeddedGraphHost& value) noexcept;
        ~CallbackGuard() noexcept;
    };
    static constexpr std::size_t kMaxPayloadBytes = 1024U * 1024U;
    static constexpr std::size_t kMaxBufferedBytes = 16U * 1024U * 1024U;
    struct StreamState {
        StreamBindingDeclaration declaration;
        graph_config::ExternalBinding binding;
        std::unique_ptr<IStreamComponent> component;
        std::deque<SyntheticSample> queue;
        std::deque<SyntheticSample> recorded;
        std::size_t queued_bytes{0};
        std::size_t recorded_bytes{0};
    };

    Result<void> validate_declarations(
        const std::vector<StreamBindingDeclaration>& declarations) const;
    Result<void> validate_sample(
        const SyntheticSample& sample,
        const StreamState& stream) const;
    const graph_config::ExternalBinding* find_binding(
        const std::string& id) const noexcept;
    const NodeDescriptor* find_node(const NodeId& id) const noexcept;
    const graph_config::NodeConfiguration* find_configuration(
        const NodeId& id) const noexcept;
    const std::string* find_token(const NodeId& id) const noexcept;
    Result<void> cleanup() noexcept;

    graph_config::GraphConfigurationDocument m_document;
    graph_config::NodeImplementationRegistry m_registry;
    HostFactory m_factory;
    RuntimeInstanceId m_runtime_instance;
    std::shared_ptr<IClock> m_clock;
    std::unique_ptr<DeterministicRuntime> m_runtime;
    std::map<std::string, StreamState> m_streams;
    std::unordered_map<std::string, std::string> m_tokens;
    Phase m_phase{Phase::stopped};
    std::uint64_t m_next_generation{1};
    std::uint64_t m_generation{0};
    bool m_in_component_callback{false};
};

}  // namespace adelia::embedded_host
