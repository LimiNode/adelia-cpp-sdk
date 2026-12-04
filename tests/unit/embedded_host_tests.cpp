#include "test.hpp"

#include <adelia/embedded_host.hpp>

#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

using namespace adelia;
using namespace adelia::embedded_host;

namespace {
std::size_t allocation_countdown = std::numeric_limits<std::size_t>::max();
std::size_t allocation_failures = 0;
}

// Keep replacement allocation/deallocation boundaries visible to GCC's
// mismatched-new-delete analysis under optimization, as in other fault tests.
#if defined(__GNUC__)
#define ADELIA_TEST_NOINLINE __attribute__((noinline))
#else
#define ADELIA_TEST_NOINLINE
#endif
ADELIA_TEST_NOINLINE void* operator new(std::size_t size) {
    if (allocation_countdown != std::numeric_limits<std::size_t>::max()) {
        if (allocation_countdown == 0U) {
            allocation_countdown = std::numeric_limits<std::size_t>::max();
            ++allocation_failures;
            throw std::bad_alloc{};
        }
        --allocation_countdown;
    }
    if (auto* memory = std::malloc(size == 0U ? 1U : size)) return memory;
    throw std::bad_alloc{};
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size) { return ::operator new(size); }
ADELIA_TEST_NOINLINE void operator delete(void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new(size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new[](size); } catch (...) { return nullptr; }
}
ADELIA_TEST_NOINLINE void operator delete(void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
ADELIA_TEST_NOINLINE void operator delete[](void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
#undef ADELIA_TEST_NOINLINE

namespace {

SyntheticSample sample(std::string binding, std::uint64_t generation, char value);

TEST_CASE("host fault allocator keeps scalar and array nothrow forms paired") {
    auto* scalar = ::operator new(32U, std::nothrow);
    auto* array = ::operator new[](32U, std::nothrow);
    REQUIRE(scalar != nullptr);
    REQUIRE(array != nullptr);
    ::operator delete(scalar, std::nothrow);
    ::operator delete[](array, std::nothrow);

    const auto failures_before = allocation_failures;
    allocation_countdown = 0U;
    scalar = ::operator new(32U, std::nothrow);
    REQUIRE(scalar == nullptr);
    allocation_countdown = 0U;
    array = ::operator new[](32U, std::nothrow);
    REQUIRE(array == nullptr);
    REQUIRE(allocation_failures == failures_before + 2U);
    REQUIRE(allocation_countdown == std::numeric_limits<std::size_t>::max());
}

class PassBehavior final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

class ReentrantBehavior final : public INodeBehavior {
public:
    ReentrantBehavior(EmbeddedGraphHost*& host, bool& guarded)
        : m_host(host), m_guarded(guarded) {}
    Result<NodeTransitionOutput> transition(
        const NodeTransitionInput& input) const override {
        if (m_host) {
            m_guarded = !m_host->shutdown() && !m_host->stop() &&
                        !m_host->advance_time_to(1000) &&
                        m_host->run_pending().operational_failure.has_value() &&
                        !m_host->deliver(sample("managed", m_host->active_generation(), 'r'));
        }
        NodeTransitionOutput output;
        output.next_state = input.local_state;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
private:
    EmbeddedGraphHost*& m_host;
    bool& m_guarded;
};

class Recorder final : public IStreamComponent {
public:
    Recorder(std::size_t& count, std::size_t& destroyed, bool reject, bool throw_on_accept)
        : m_count(count), m_destroyed(destroyed), m_reject(reject),
          m_throw_on_accept(throw_on_accept) {}
    ~Recorder() override { ++m_destroyed; }
    Result<void> accept(const SyntheticSample&) override {
        if (m_throw_on_accept) throw std::runtime_error("test component threw");
        if (m_reject) {
            return Result<void>::failure(
                {FailureCode::backend_unavailable, "test component rejected sample", false});
        }
        ++m_count;
        return Result<void>::success();
    }

private:
    std::size_t& m_count;
    std::size_t& m_destroyed;
    bool m_reject;
    bool m_throw_on_accept;
};

class ReentrantRecorder final : public IStreamComponent {
public:
    explicit ReentrantRecorder(EmbeddedGraphHost*& host) : m_host(host) {}
    Result<void> accept(const SyntheticSample&) override {
        if (m_host) {
            const auto result = m_host->drain();
            if (result || result.error().code != FailureCode::validation_failed) {
                return Result<void>::failure(
                    {FailureCode::internal_error, "reentrancy guard failed", false});
            }
            const auto pending = m_host->run_pending();
            if (!pending.operational_failure || pending.processed != 0U ||
                m_host->advance_time_to(1000)) {
                return Result<void>::failure(
                    {FailureCode::internal_error, "pending/time reentrancy guard failed", false});
            }
        }
        return Result<void>::success();
    }
private:
    EmbeddedGraphHost*& m_host;
};

class NonStdThrowingComponent final : public IStreamComponent {
public:
    Result<void> accept(const SyntheticSample&) override { throw 7; }
};

class AllocationFaultAfterComponentThrow final : public IStreamComponent {
public:
    Result<void> accept(const SyntheticSample&) override {
        // Force a deterministic allocation failure while the callback is being
        // unwound. The host must still close its lifecycle before returning a
        // fallback diagnostic.
        allocation_countdown = 0U;
        const std::string force_allocation(4096U, 'x');
        (void)force_allocation;
        throw 7;
    }
};

class DiagnosticAllocationComponent final : public IStreamComponent {
public:
    explicit DiagnosticAllocationComponent(std::size_t failure_after)
        : m_failure_after(failure_after) {}
    Result<void> accept(const SyntheticSample&) override {
        allocation_countdown = m_failure_after;
        auto result = Result<void>::failure(
            {FailureCode::backend_unavailable, std::string(4096U, 'x'), false});
        return result;
    }

private:
    std::size_t m_failure_after;
};

class MutableClock final : public IClock {
public:
    explicit MutableClock(LogicalTime value = 0) : m_value(value) {}
    LogicalTime now() const noexcept override { return m_value; }
    void set(LogicalTime value) noexcept { m_value = value; }

private:
    LogicalTime m_value;
};

struct Fixture {
    std::size_t accepted{0};
    std::size_t destroyed{0};

    graph_config::GraphConfigurationDocument document() const {
        const std::string source =
            R"json({"format":{"id":"adelia.graph-configuration","major":1,"minor":0},"definition":{"id":"host","revision":1},"schemas":[{"id":"state","version":1},{"id":"sample","version":1}],"nodes":[{"id":"node","kind":"embedded.node","ownership_parent":null,"state_schema":"state","state_schema_version":1},{"id":"other-node","kind":"embedded.node","ownership_parent":null,"state_schema":"state","state_schema_version":1}],"ports":[{"id":"managed-input","node":"node","direction":"input","schema":"sample","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":true},{"id":"stream-input","node":"node","direction":"input","schema":"sample","schema_version":1,"required":false,"has_default":false,"external_call":false,"has_timeout_policy":false,"external_ingress":true}],"links":[],"node_configurations":[{"node":"node","contract_version":1,"configuration_ref":"embedded://node","configuration_revision":1},{"node":"other-node","contract_version":1,"configuration_ref":"embedded://other-node","configuration_revision":1}],"bindings":[{"id":"managed","source":"synthetic.managed","destination":"managed-input","schema":"sample","schema_version":1,"delivery":"push","capacity":4,"overflow":"drop_oldest"},{"id":"stream","source":"synthetic.stream","destination":"stream-input","schema":"sample","schema_version":1,"delivery":"push","capacity":2,"overflow":"drop_oldest"}]})json";
        auto decoded = graph_config::decode(source);
        if (!decoded) throw std::runtime_error("fixture decode failed");
        auto value = decoded.take_value();
        PortDescriptor second_stream_port;
        second_stream_port.id = PortId{"stream-input-2"};
        second_stream_port.node = NodeId{"node"};
        second_stream_port.schema = SchemaId{"sample"};
        second_stream_port.schema_version = 1;
        second_stream_port.external_ingress = true;
        value.topology.ports.push_back(std::move(second_stream_port));
        graph_config::ExternalBinding second_stream;
        second_stream.id = "stream-2";
        second_stream.source = "synthetic.stream-2";
        second_stream.destination = PortId{"stream-input-2"};
        second_stream.schema = SchemaId{"sample"};
        second_stream.schema_version = 1;
        second_stream.delivery = graph_config::DeliveryMode::push;
        second_stream.capacity = 2;
        second_stream.overflow = graph_config::OverflowPolicy::drop_oldest;
        value.bindings.push_back(std::move(second_stream));
        return value;
    }

    graph_config::NodeImplementationRegistry registry() const {
        graph_config::NodeImplementationRegistry value;
        if (!value.register_implementation(
                {"embedded.node", 1, "embedded.node.v1", std::nullopt,
                 std::nullopt, {}})) {
            throw std::runtime_error("fixture registry failed");
        }
        return value;
    }

    HostFactory factory(
        bool fail_stream = false, bool fail_accept = false, bool throw_on_accept = false) {
        HostFactory value;
        value.create_behavior = [](const NodeDescriptor&, std::string_view token,
                                   const graph_config::NodeConfiguration&) {
            if (token != "embedded.node.v1") {
                return Result<NodeBehaviorPtr>::failure(
                    {FailureCode::backend_unavailable, "unknown token", false});
            }
            return Result<NodeBehaviorPtr>::success(
                NodeBehaviorPtr{std::make_unique<PassBehavior>()});
        };
        value.create_stream_component = [this, fail_stream, fail_accept, throw_on_accept](
            const NodeDescriptor&, std::string_view,
            const graph_config::NodeConfiguration&,
            const StreamBindingDeclaration&) {
            if (fail_stream) {
                return Result<std::unique_ptr<IStreamComponent>>::failure(
                    {FailureCode::backend_unavailable, "factory failure", false});
            }
            return Result<std::unique_ptr<IStreamComponent>>::success(
                std::unique_ptr<IStreamComponent>{
                    new Recorder(accepted, destroyed, fail_accept, throw_on_accept)});
        };
        return value;
    }
};

std::vector<StreamBindingDeclaration> declarations() {
    return {{"managed", {}, ExecutionProfile::managed_transition,
             RecordingPolicy::none, 10},
            {"stream", NodeId{"node"}, ExecutionProfile::host_managed_stream,
             RecordingPolicy::bounded_samples, 10},
            {"stream-2", NodeId{"node"}, ExecutionProfile::host_managed_stream,
             RecordingPolicy::none, 10}};
}

SyntheticSample sample(std::string binding, std::uint64_t generation, char value) {
    return {std::move(binding), TypedPayload::from_string(
                                  SchemaId{"sample"}, std::string(1, value), 1),
            0, generation};
}

}  // namespace

TEST_CASE("embedded host runs managed and host-managed profiles") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("managed", generation.value(), 'a')));
    auto before = host.runtime()->inspect();
    REQUIRE(before);
    const auto journal_before = before.value().journal_records.size();
    REQUIRE(host.deliver(sample("stream", generation.value(), 'b')));
    REQUIRE(host.deliver(sample("stream", generation.value(), 'c')));
    REQUIRE(host.deliver(sample("stream", generation.value(), 'd')));
    REQUIRE(!host.replay_recorded("stream"));
    auto drained = host.drain();
    REQUIRE(drained);
    REQUIRE(drained.value() == 2U);
    REQUIRE(fixture.accepted == 2U);
    REQUIRE(host.recorded_samples("stream") == 2U);
    auto replayed = host.replay_recorded("stream");
    REQUIRE(replayed);
    REQUIRE(replayed.value() == 2U);
    REQUIRE(fixture.accepted == 4U);
    auto after = host.runtime()->inspect();
    REQUIRE(after);
    REQUIRE(after.value().journal_records.size() == journal_before);
    REQUIRE(host.stop());
    REQUIRE(!host.active());
    REQUIRE(!host.deliver(sample("stream", generation.value(), 'e')));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host runs managed-only profile") {
    Fixture fixture;
    auto managed_only = declarations();
    for (auto& declaration : managed_only) {
        declaration.profile = ExecutionProfile::managed_transition;
        declaration.component_node = {};
        declaration.recording = RecordingPolicy::none;
    }
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"managed-only"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(std::move(managed_only)));
    REQUIRE(host.runtime() != nullptr);
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("managed", generation.value(), 'm')));
    REQUIRE(host.drain());
    REQUIRE(host.stop());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host fences duplicate and stale generations") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto first = host.start();
    REQUIRE(first);
    REQUIRE(!host.start());
    REQUIRE(host.stop());
    REQUIRE(host.active_generation() == 0U);
    const auto second = host.start();
    REQUIRE(second);
    REQUIRE(second.value() != first.value());
    REQUIRE(host.recorded_samples("stream") == 0U);
    REQUIRE(host.replay_recorded("stream"));
    REQUIRE(!host.deliver(sample("stream", first.value(), 'x')));
    REQUIRE(host.deliver(sample("stream", second.value(), 'y')));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host releases partial preparation") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(true),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(!host.prepare(declarations()));
    REQUIRE(!host.prepared());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rechecks freshness while draining") {
    Fixture fixture;
    auto clock = std::make_shared<MutableClock>(0);
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"}, clock};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 's')));
    clock->set(11);
    const auto drained = host.drain();
    REQUIRE(drained);
    REQUIRE(drained.value() == 0U);
    REQUIRE(fixture.accepted == 0U);
    REQUIRE(host.recorded_samples("stream") == 0U);
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host cleans up after component delivery failure") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(),
                           fixture.factory(false, true), RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
    REQUIRE(!host.stop());
    REQUIRE(!host.prepared());
    REQUIRE(!host.active());
    REQUIRE(host.active_generation() == 0U);
    REQUIRE(fixture.destroyed == 2U);
    REQUIRE(host.shutdown());
    REQUIRE(host.prepare(declarations()));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host cleans up after direct drain failure") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(),
                           fixture.factory(false, true), RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
    REQUIRE(!host.drain());
    REQUIRE(!host.prepared());
    REQUIRE(!host.active());
    REQUIRE(host.active_generation() == 0U);
    REQUIRE(fixture.destroyed == 2U);
    REQUIRE(host.shutdown());
    REQUIRE(host.prepare(declarations()));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host cleans up after component exception") {
    Fixture fixture;
    EmbeddedGraphHost host{
        fixture.document(), fixture.registry(), fixture.factory(false, false, true),
        RuntimeInstanceId{"runtime"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
    REQUIRE(!host.drain());
    REQUIRE(!host.prepared());
    REQUIRE(!host.active());
    REQUIRE(host.active_generation() == 0U);
    REQUIRE(fixture.destroyed == 2U);
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host cleans up before diagnostic allocation failure") {
    struct Scenario final {
        bool use_stop;
        std::size_t failure_after;
    };
    for (const auto scenario : {
             Scenario{false, 0U},
             Scenario{true, 0U},
             Scenario{true, 1U}}) {
        Fixture fixture;
        auto factory = fixture.factory();
        factory.create_stream_component = [scenario](const NodeDescriptor&, std::string_view,
                                             const graph_config::NodeConfiguration&,
                                             const StreamBindingDeclaration&) {
            return Result<std::unique_ptr<IStreamComponent>>::success(
                std::make_unique<DiagnosticAllocationComponent>(scenario.failure_after));
        };
        EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                               RuntimeInstanceId{"diagnostic-allocation"},
                               std::make_shared<ManualClock>(0)};
        REQUIRE(host.prepare(declarations()));
        const auto generation = host.start();
        REQUIRE(generation);
        REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
        allocation_failures = 0;
        try {
            if (scenario.use_stop) (void)host.stop();
            else (void)host.drain();
        } catch (const std::bad_alloc&) {
            // Some standard-library implementations propagate the injected
            // diagnostic allocation failure; others return the fail-closed
            // Result after cleanup. The lifecycle assertions below cover both.
        }
        allocation_countdown = std::numeric_limits<std::size_t>::max();
        REQUIRE(!host.prepared());
        REQUIRE(!host.active());
        REQUIRE(host.runtime() == nullptr);
        REQUIRE(host.active_generation() == 0U);
        REQUIRE(host.shutdown());
        REQUIRE(host.prepare(declarations()));
        REQUIRE(host.shutdown());
    }
}

TEST_CASE("embedded host cleans up when exception fallback construction fails") {
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_stream_component = [](const NodeDescriptor&, std::string_view,
                                        const graph_config::NodeConfiguration&,
                                        const StreamBindingDeclaration&) {
        return Result<std::unique_ptr<IStreamComponent>>::success(
            std::make_unique<AllocationFaultAfterComponentThrow>());
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"fallback-allocation"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
    allocation_countdown = std::numeric_limits<std::size_t>::max();
    allocation_failures = 0;
    try {
        (void)host.drain();
    } catch (const std::bad_alloc&) {
        // The lifecycle contract is checked below regardless of whether the
        // implementation propagates or converts the allocation failure.
    }
    allocation_countdown = std::numeric_limits<std::size_t>::max();
    REQUIRE(!host.prepared());
    REQUIRE(!host.active());
    REQUIRE(host.runtime() == nullptr);
    REQUIRE(host.active_generation() == 0U);
    REQUIRE(host.shutdown());
    REQUIRE(host.prepare(declarations()));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host isolates replay from every live queue") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'a')));
    REQUIRE(host.drain());
    REQUIRE(host.deliver(sample("stream-2", generation.value(), 'b')));
    REQUIRE(!host.replay_recorded("stream"));
    const auto drained = host.drain();
    REQUIRE(drained);
    REQUIRE(drained.value() == 1U);
    REQUIRE(fixture.accepted == 2U);
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects a component node remap") {
    Fixture fixture;
    auto mismatched = declarations();
    mismatched[1].component_node = NodeId{"other-node"};
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"}, std::make_shared<ManualClock>(0)};
    REQUIRE(!host.prepare(std::move(mismatched)));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host handles logical time extremes without overflow") {
    Fixture fixture;
    auto clock = std::make_shared<MutableClock>(std::numeric_limits<LogicalTime>::max());
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"}, clock};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto extreme = sample("stream", generation.value(), 'm');
    extreme.observed_at = std::numeric_limits<LogicalTime>::min();
    REQUIRE(!host.deliver(std::move(extreme)));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects duplicate preparation") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    REQUIRE(!host.prepare(declarations()));
    REQUIRE(host.prepared());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects incompatible samples") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto bad = sample("stream", generation.value(), 'z');
    bad.payload.schema = SchemaId{"wrong"};
    REQUIRE(!host.deliver(std::move(bad)));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects future samples") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto future = sample("stream", generation.value(), 'f');
    future.observed_at = 1;
    REQUIRE(!host.deliver(std::move(future)));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects duplicate declarations and stale samples") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"runtime"},
                           std::make_shared<ManualClock>(20)};
    auto duplicate = declarations();
    duplicate.push_back(duplicate.front());
    REQUIRE(!host.prepare(std::move(duplicate)));
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto stale = sample("stream", generation.value(), 's');
    stale.observed_at = 0;
    // The stream declaration has a ten-tick freshness bound in this fixture.
    REQUIRE(!host.deliver(std::move(stale)));
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host supports host-only preparation without runtime") {
    Fixture fixture;
    auto host_only = declarations();
    for (auto& declaration : host_only) {
        declaration.profile = ExecutionProfile::host_managed_stream;
        declaration.component_node = NodeId{"node"};
    }
    auto factory = fixture.factory();
    factory.create_behavior = {};
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"host-only"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(std::move(host_only)));
    REQUIRE(host.runtime() == nullptr);
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'h')));
    REQUIRE(host.drain());
    REQUIRE(host.stop());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host fences lifecycle reentrancy during factories") {
    Fixture fixture;
    EmbeddedGraphHost* host_pointer = nullptr;
    bool behavior_guarded = false;
    bool stream_guarded = false;
    HostFactory factory;
    factory.create_behavior = [&host_pointer, &behavior_guarded](
        const NodeDescriptor&, std::string_view,
        const graph_config::NodeConfiguration&) {
        if (host_pointer) {
            behavior_guarded = !host_pointer->shutdown() &&
                               !host_pointer->stop() &&
                               !host_pointer->prepare(declarations());
        }
        return Result<NodeBehaviorPtr>::success(
            NodeBehaviorPtr{std::make_unique<PassBehavior>()});
    };
    factory.create_stream_component = [&host_pointer, &stream_guarded, &fixture](
        const NodeDescriptor&, std::string_view,
        const graph_config::NodeConfiguration&, const StreamBindingDeclaration&) {
        if (host_pointer) {
            stream_guarded = !host_pointer->shutdown() &&
                             !host_pointer->stop() &&
                             !host_pointer->prepare(declarations());
        }
        return Result<std::unique_ptr<IStreamComponent>>::success(
            std::make_unique<Recorder>(fixture.accepted, fixture.destroyed, false, false));
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"factory-reentrancy"},
                           std::make_shared<ManualClock>(0)};
    host_pointer = &host;
    REQUIRE(host.prepare(declarations()));
    REQUIRE(behavior_guarded);
    REQUIRE(stream_guarded);
    REQUIRE(host.prepared());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects unknown enum values") {
    Fixture fixture;
    auto bad_profile = declarations();
    bad_profile.front().profile = static_cast<ExecutionProfile>(999);
    EmbeddedGraphHost profile_host{fixture.document(), fixture.registry(), fixture.factory(),
                                   RuntimeInstanceId{"enum-profile"},
                                   std::make_shared<ManualClock>(0)};
    REQUIRE(!profile_host.prepare(std::move(bad_profile)));
    auto bad_recording = declarations();
    bad_recording[1].recording = static_cast<RecordingPolicy>(999);
    EmbeddedGraphHost recording_host{fixture.document(), fixture.registry(), fixture.factory(),
                                     RuntimeInstanceId{"enum-recording"},
                                     std::make_shared<ManualClock>(0)};
    REQUIRE(!recording_host.prepare(std::move(bad_recording)));
}

TEST_CASE("embedded host converts non-standard factory exceptions") {
    Fixture fixture;
    auto behavior_throwing = fixture.factory();
    behavior_throwing.create_behavior = [](const NodeDescriptor&, std::string_view,
                                           const graph_config::NodeConfiguration&)
        -> Result<NodeBehaviorPtr> { throw 7; };
    EmbeddedGraphHost behavior_host{fixture.document(), fixture.registry(),
                                    std::move(behavior_throwing),
                                    RuntimeInstanceId{"factory-behavior"},
                                    std::make_shared<ManualClock>(0)};
    REQUIRE(!behavior_host.prepare(declarations()));
    auto stream_throwing = fixture.factory();
    stream_throwing.create_stream_component = [](const NodeDescriptor&, std::string_view,
                                                   const graph_config::NodeConfiguration&,
                                                   const StreamBindingDeclaration&)
        -> Result<std::unique_ptr<IStreamComponent>> { throw 7; };
    EmbeddedGraphHost stream_host{fixture.document(), fixture.registry(),
                                  std::move(stream_throwing), RuntimeInstanceId{"factory-stream"},
                                  std::make_shared<ManualClock>(0)};
    REQUIRE(!stream_host.prepare(declarations()));
}

TEST_CASE("embedded host rejects lifecycle reentrancy from component") {
    Fixture fixture;
    EmbeddedGraphHost* host_pointer = nullptr;
    HostFactory factory;
    factory.create_behavior = fixture.factory().create_behavior;
    factory.create_stream_component = [&host_pointer](
        const NodeDescriptor&, std::string_view,
        const graph_config::NodeConfiguration&, const StreamBindingDeclaration&) {
        return Result<std::unique_ptr<IStreamComponent>>::success(
            std::make_unique<ReentrantRecorder>(host_pointer));
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"reentrant"},
                           std::make_shared<ManualClock>(0)};
    host_pointer = &host;
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'r')));
    REQUIRE(host.drain());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host rejects lifecycle reentrancy from managed behavior") {
    Fixture fixture;
    EmbeddedGraphHost* host_pointer = nullptr;
    bool guarded = false;
    auto factory = fixture.factory();
    factory.create_behavior = [&host_pointer, &guarded](
        const NodeDescriptor&, std::string_view,
        const graph_config::NodeConfiguration&) {
        return Result<NodeBehaviorPtr>::success(NodeBehaviorPtr{
            std::make_unique<ReentrantBehavior>(host_pointer, guarded)});
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"managed-reentrant"},
                           std::make_shared<ManualClock>(0)};
    host_pointer = &host;
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("managed", generation.value(), 'r')));
    REQUIRE(guarded);
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host clears retryable after fail-closed managed submit") {
    Fixture fixture;
    auto clock = std::make_shared<MutableClock>(0);
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"managed-retryability"}, clock};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);

    auto* runtime = const_cast<DeterministicRuntime*>(host.runtime());
    REQUIRE(runtime != nullptr);
    for (std::size_t index = 0; index < 64U; ++index) {
        SignalDraft queued;
        queued.destination = NodeId{"node"};
        queued.destination_port = PortId{"managed-input"};
        queued.payload = TypedPayload::from_string(SchemaId{"sample"}, "queued");
        queued.deliver_at = 1;
        REQUIRE(runtime->submit(std::move(queued)));
    }

    const auto delivered = host.deliver(sample("managed", generation.value(), 'x'));
    REQUIRE(!delivered);
    REQUIRE(delivered.error().code == FailureCode::mailbox_full);
    REQUIRE(!delivered.error().retryable);
    REQUIRE(!host.prepared());
    REQUIRE(!host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host converts non-standard delivery exceptions") {
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_stream_component = [](const NodeDescriptor&, std::string_view,
                                         const graph_config::NodeConfiguration&,
                                         const StreamBindingDeclaration&) {
        return Result<std::unique_ptr<IStreamComponent>>::success(
            std::make_unique<NonStdThrowingComponent>());
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"nonstd-delivery"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    REQUIRE(host.deliver(sample("stream", generation.value(), 'x')));
    REQUIRE(!host.drain());
    REQUIRE(!host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host enforces bounded payload memory") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"payload-limit"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto oversized = sample("stream", generation.value(), 'x');
    oversized.payload.bytes.resize(1024U * 1024U + 1U);
    REQUIRE(!host.deliver(std::move(oversized)));
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("embedded host evicts recorded samples to its per-binding byte budget") {
    Fixture fixture;
    auto document = fixture.document();
    for (auto& binding : document.bindings) {
        if (binding.id == "stream") binding.capacity = 32;
    }
    EmbeddedGraphHost host{std::move(document), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"recording-byte-limit"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    for (std::size_t index = 0; index < 17U; ++index) {
        auto bounded = sample("stream", generation.value(), 'x');
        bounded.payload.bytes.resize(1024U * 1024U);
        REQUIRE(host.deliver(std::move(bounded)));
        const auto drained = host.drain();
        REQUIRE(drained);
        REQUIRE(drained.value() == 1U);
    }
    REQUIRE(host.recorded_samples("stream") == 16U);
    REQUIRE(host.shutdown());
}

TEST_CASE("delivery report separates rejection from admission and keeps host active") {
    class RejectBehavior final : public INodeBehavior {
    public:
        Result<NodeTransitionOutput> transition(const NodeTransitionInput&) const override {
            return Result<NodeTransitionOutput>::failure(
                {FailureCode::transition_rejected, "expected reject", false});
        }
    };
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_behavior = [](const NodeDescriptor&, std::string_view,
                                 const graph_config::NodeConfiguration&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<RejectBehavior>());
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"rejection-report"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    const auto report = host.deliver_report(sample("managed", generation.value(), 'a'));
    REQUIRE(report.admission == DeliveryAdmission::RuntimeEnqueued);
    REQUIRE(report.event);
    REQUIRE(report.run);
    REQUIRE(report.run->processed == 1U);
    REQUIRE(report.run->committed == 0U);
    REQUIRE(report.run->rejected == 1U);
    REQUIRE(report.run->last_rejection);
    REQUIRE(!report.failure);
    REQUIRE(!report.host_stopped);
    REQUIRE(host.active());
    REQUIRE(host.deliver(sample("managed", generation.value(), 'r')));
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("delivery report distinguishes future admission from execution and stream overflow") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"future-report"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto future = sample("managed", generation.value(), 'a');
    future.deliver_at = 1000;
    const auto scheduled = host.deliver_report(std::move(future));
    REQUIRE(scheduled.admission == DeliveryAdmission::RuntimeEnqueued);
    REQUIRE(scheduled.run);
    REQUIRE(scheduled.run->processed == 0U);
    REQUIRE(scheduled.run->stop_reason == RunStopReason::FuturePending);
    REQUIRE(!scheduled.failure);
    const auto one = host.deliver_report(sample("stream", generation.value(), 'b'));
    const auto two = host.deliver_report(sample("stream", generation.value(), 'c'));
    const auto three = host.deliver_report(sample("stream", generation.value(), 'd'));
    REQUIRE(one.admission == DeliveryAdmission::StreamEnqueued);
    REQUIRE(!one.run);
    REQUIRE(one.dropped_oldest == 0U);
    REQUIRE(two.dropped_oldest == 0U);
    REQUIRE(three.dropped_oldest == 1U);
    REQUIRE(fixture.accepted == 0U);
    const auto drained = host.drain();
    REQUIRE(drained && drained.value() == 2U);
    REQUIRE(fixture.accepted == 2U);
    REQUIRE(host.shutdown());
}

TEST_CASE("delivery report retains generation on invalid admission without stopping") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"invalid-report"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    const auto stale = host.deliver_report(sample("managed", generation.value() + 1U, 'a'));
    REQUIRE(stale.admission == DeliveryAdmission::Rejected);
    REQUIRE(stale.generation == generation.value());
    REQUIRE(stale.failure);
    REQUIRE(!stale.host_stopped);
    const auto unknown = host.deliver_report(sample("unknown", generation.value(), 'a'));
    REQUIRE(unknown.failure);
    REQUIRE(unknown.failure->code == FailureCode::not_found);
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("prepared delivery rejection retains resources and reports no cleanup") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"prepared-report"},
                           std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    REQUIRE(host.prepared());
    REQUIRE(host.runtime() != nullptr);
    const auto* runtime_before = host.runtime();

    const auto report = host.deliver_report(sample("managed", 0U, 'a'));
    REQUIRE(report.admission == DeliveryAdmission::Rejected);
    REQUIRE(report.failure);
    REQUIRE(!report.host_stopped);
    REQUIRE(host.prepared());
    REQUIRE(host.runtime() == runtime_before);
    REQUIRE(host.start());
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
}

TEST_CASE("delivery report retains earlier queued commit before operational cleanup") {
    class AllocationBehavior final : public INodeBehavior {
    public:
        Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
            if (input.delivered_messages.front().payload.bytes.front() ==
                static_cast<std::uint8_t>('x')) throw std::bad_alloc{};
            NodeTransitionOutput output;
            output.next_state = input.local_state;
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
    };
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_behavior = [](const NodeDescriptor&, std::string_view,
                                 const graph_config::NodeConfiguration&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<AllocationBehavior>());
    };
    auto clock = std::make_shared<MutableClock>(0);
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"partial-report"}, clock};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto first = sample("managed", generation.value(), 'a');
    first.deliver_at = 1000;
    const auto queued = host.deliver_report(std::move(first));
    REQUIRE(queued.run && queued.run->processed == 0U);
    clock->set(1000);
    auto failing = sample("managed", generation.value(), 'x');
    failing.observed_at = 1000;
    const auto report = host.deliver_report(std::move(failing));
    REQUIRE(report.admission == DeliveryAdmission::RuntimeEnqueued);
    REQUIRE(report.run);
    REQUIRE(report.run->committed == 1U);
    REQUIRE(report.run->processed == 1U);
    REQUIRE(report.run->stop_reason == RunStopReason::OperationalFailure);
    REQUIRE(report.run->current_step_uncertain);
    REQUIRE(report.failure);
    REQUIRE(report.host_stopped);
    REQUIRE(!host.active());
    REQUIRE(host.runtime() == nullptr);
    REQUIRE(host.shutdown());
}

TEST_CASE("host output binding factory failure and exception leave preparation stopped") {
    Fixture fixture;
    for (const bool throws : {false, true}) {
        auto factory = fixture.factory();
        factory.create_output_bindings = [throws](const NodeDescriptor&, std::string_view,
                                                 const graph_config::NodeConfiguration&)
            -> Result<std::vector<OutputPortBinding>> {
            if (throws) throw std::runtime_error("binding factory exception");
            return Result<std::vector<OutputPortBinding>>::failure(
                {FailureCode::validation_failed, "binding factory rejection", false});
        };
        EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                               RuntimeInstanceId{"binding-failure"}, std::make_shared<ManualClock>(0)};
        REQUIRE(!host.prepare(declarations()));
        REQUIRE(!host.prepared());
        REQUIRE(!host.active());
        REQUIRE(host.runtime() == nullptr);
        REQUIRE(host.shutdown());
    }
}

TEST_CASE("host output bindings are validated by the runtime before preparation publishes") {
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_output_bindings = [](const NodeDescriptor&, std::string_view,
                                       const graph_config::NodeConfiguration&) {
        return Result<std::vector<OutputPortBinding>>::success(
            {{"result", PortId{"managed-input"}, false}});
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"invalid-bindings"}, std::make_shared<ManualClock>(0)};
    REQUIRE(!host.prepare(declarations()));
    REQUIRE(!host.prepared());
    REQUIRE(host.runtime() == nullptr);
    REQUIRE(host.shutdown());
}

TEST_CASE("host supplies local output bindings to an identity-free behavior") {
    class EmittingBehavior final : public INodeBehavior {
    public:
        Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
            NodeTransitionOutput output;
            output.next_state = input.local_state;
            output.emissions.push_back({"result", input.delivered_messages.front().payload, {}});
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
    };
    Fixture fixture;
    auto document = fixture.document();
    PortDescriptor output;
    output.id = PortId{"local-output"};
    output.node = NodeId{"node"};
    output.direction = PortDirection::output;
    output.schema = SchemaId{"sample"};
    output.schema_version = 1;
    document.topology.ports.push_back(output);
    auto factory = fixture.factory();
    factory.create_behavior = [](const NodeDescriptor&, std::string_view,
                                 const graph_config::NodeConfiguration&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<EmittingBehavior>());
    };
    factory.create_output_bindings = [](const NodeDescriptor& node, std::string_view,
                                       const graph_config::NodeConfiguration&) {
        std::vector<OutputPortBinding> bindings;
        if (node.id == NodeId{"node"}) bindings.push_back({"result", PortId{"local-output"}, true});
        return Result<std::vector<OutputPortBinding>>::success(std::move(bindings));
    };
    EmbeddedGraphHost host{std::move(document), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"local-bindings"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    const auto report = host.deliver_report(sample("managed", generation.value(), 'a'));
    REQUIRE(report.run);
    REQUIRE(report.run->committed == 1U);
    REQUIRE(report.run->rejected == 0U);
    REQUIRE(host.shutdown());
}

TEST_CASE("legacy delivery fails closed at step limit while rich delivery can continue") {
    class Feedback final : public INodeBehavior {
    public:
        explicit Feedback(std::size_t& observed) : m_observed(observed) {}
        Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
            ++m_observed;
            NodeTransitionOutput output;
            output.next_state = input.local_state;
            if (input.state_revision < 100001U) {
                SignalDraft draft;
                draft.source_port = PortId{"feedback"};
                draft.destination = NodeId{"node"};
                draft.destination_port = PortId{"managed-input"};
                draft.payload = input.delivered_messages.front().payload;
                output.outgoing.push_back(std::move(draft));
            }
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
    private:
        std::size_t& m_observed;
    };
    Fixture fixture;
    for (const bool legacy : {false, true}) {
        auto document = fixture.document();
        document.topology.ports.push_back({PortId{"feedback"}, NodeId{"node"},
                                          PortDirection::output, SchemaId{"sample"}, 1});
        document.topology.links.push_back(
            {LinkId{"feedback-link"}, PortId{"feedback"}, PortId{"managed-input"}});
        std::size_t observed = 0;
        auto factory = fixture.factory();
        factory.create_behavior = [&observed](const NodeDescriptor&, std::string_view,
                                             const graph_config::NodeConfiguration&) {
            return Result<NodeBehaviorPtr>::success(std::make_unique<Feedback>(observed));
        };
        auto clock = std::make_shared<ManualClock>(0);
        EmbeddedGraphHost host{std::move(document), fixture.registry(), std::move(factory),
                               RuntimeInstanceId{"step-limit"}, clock};
        REQUIRE(host.prepare(declarations()));
        const auto generation = host.start();
        REQUIRE(generation);
        if (legacy) {
            const auto delivered = host.deliver(sample("managed", generation.value(), 'a'));
            REQUIRE(!delivered);
            REQUIRE(delivered.error().code == FailureCode::budget_exceeded);
            REQUIRE(!delivered.error().retryable);
            REQUIRE(observed == 100000U);
            REQUIRE(!host.active());
            REQUIRE(!host.prepared());
            REQUIRE(host.active_generation() == 0U);
            REQUIRE(host.runtime() == nullptr);
            // Cleanup releases the exclusive clock binding and permits fresh preparation.
            REQUIRE(host.prepare(declarations()));
        } else {
            const auto report = host.deliver_report(sample("managed", generation.value(), 'a'));
            REQUIRE(report.run);
            REQUIRE(report.run->stop_reason == RunStopReason::StepLimit);
            REQUIRE(report.run->committed == 100000U);
            REQUIRE(!report.failure);
            REQUIRE(!report.host_stopped);
            REQUIRE(host.active());
            const auto inspected = host.runtime()->inspect_node(NodeId{"node"});
            REQUIRE(inspected);
            REQUIRE(inspected.value().state.revision == 100000U);
            REQUIRE(inspected.value().pending_signals.size() == 1U);
            const auto zero = host.run_pending(0);
            REQUIRE(zero.processed == 0U);
            REQUIRE(zero.stop_reason == RunStopReason::StepLimit);
            const auto continued = host.run_pending(1);
            REQUIRE(continued.committed == 1U);
            REQUIRE(continued.stop_reason == RunStopReason::StepLimit);
            const auto completed = host.run_pending(1);
            REQUIRE(completed.committed == 1U);
            REQUIRE(completed.stop_reason == RunStopReason::Idle);
            REQUIRE(host.run_pending().processed == 0U);
            REQUIRE(observed == 100002U);
        }
        REQUIRE(host.shutdown());
    }
}

TEST_CASE("host advances manual time and executes future work without another ingress") {
    Fixture fixture;
    auto clock = std::make_shared<ManualClock>(0);
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"manual-pending"}, clock};
    REQUIRE(host.prepare(declarations()));
    // Another live runtime cannot bind the clock retained by this host.
    EmbeddedGraphHost competing{fixture.document(), fixture.registry(), fixture.factory(),
                                RuntimeInstanceId{"competing-clock"}, clock};
    REQUIRE(!competing.prepare(declarations()));
    REQUIRE(!competing.prepared());
    const auto generation = host.start();
    REQUIRE(generation);
    auto future = sample("managed", generation.value(), 'a');
    future.deliver_at = 1000;
    const auto scheduled = host.deliver_report(std::move(future));
    REQUIRE(scheduled.run && scheduled.run->stop_reason == RunStopReason::FuturePending);
    REQUIRE(host.advance_time_to(999));
    REQUIRE(clock->now() == 999);
    REQUIRE(host.run_pending().processed == 0U);
    auto inspected = host.runtime()->inspect_node(NodeId{"node"});
    REQUIRE(inspected && inspected.value().state.revision == 0U);
    REQUIRE(inspected.value().pending_signals.size() == 1U);
    REQUIRE(!host.advance_time_to(998));
    REQUIRE(clock->now() == 999);
    REQUIRE(host.advance_time_to(1000));
    const auto stream_only = host.drain();
    REQUIRE(stream_only && stream_only.value() == 0U);
    const auto due = host.run_pending();
    REQUIRE(due.processed == 1U);
    REQUIRE(due.committed == 1U);
    REQUIRE(due.stop_reason == RunStopReason::Idle);
    inspected = host.runtime()->inspect_node(NodeId{"node"});
    REQUIRE(inspected && inspected.value().state.revision == 1U);
    REQUIRE(inspected.value().pending_signals.empty());
    REQUIRE(host.run_pending().processed == 0U);
    REQUIRE(host.stop());
    const auto restarted = host.start();
    REQUIRE(restarted && restarted.value() != generation.value());
    auto stale = sample("managed", generation.value(), 's');
    stale.observed_at = 1000;
    REQUIRE(!host.deliver(std::move(stale)));
    REQUIRE(host.active());
    REQUIRE(host.shutdown());
    REQUIRE(competing.prepare(declarations()));
}

TEST_CASE("host pending execution supports external clocks and rejects manual advancement") {
    Fixture fixture;
    auto clock = std::make_shared<MutableClock>(0);
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"external-clock-pending"}, clock};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    auto future = sample("managed", generation.value(), 'a');
    future.deliver_at = 1000;
    REQUIRE(!host.deliver_report(std::move(future)).failure);
    const auto advance = host.advance_time_to(1000);
    REQUIRE(!advance && advance.error().code == FailureCode::validation_failed);
    REQUIRE(host.active());
    clock->set(999);
    REQUIRE(host.run_pending().stop_reason == RunStopReason::FuturePending);
    clock->set(1000);
    REQUIRE(host.run_pending().committed == 1U);
    REQUIRE(host.run_pending().processed == 0U);
    REQUIRE(host.shutdown());

    auto system_clock = std::make_shared<SystemClock>();
    EmbeddedGraphHost system{fixture.document(), fixture.registry(), fixture.factory(),
                             RuntimeInstanceId{"system-clock-pending"}, system_clock};
    auto system_declarations = declarations();
    system_declarations.front().max_age = 0;
    REQUIRE(system.prepare(std::move(system_declarations)));
    const auto system_generation = system.start();
    REQUIRE(system_generation);
    auto immediate = sample("managed", system_generation.value(), 'b');
    immediate.observed_at = system_clock->now();
    immediate.deliver_at = immediate.observed_at + 1000000000;
    REQUIRE(!system.deliver_report(std::move(immediate)).failure);
    REQUIRE(!system.advance_time_to(system_clock->now()));
    REQUIRE(system.run_pending().stop_reason == RunStopReason::FuturePending);
    REQUIRE(system.active());
}

TEST_CASE("host pending and time operations reject inactive and stream-only phases") {
    Fixture fixture;
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), fixture.factory(),
                           RuntimeInstanceId{"pending-phases"}, std::make_shared<ManualClock>(0)};
    const auto refused = [&host] {
        const auto report = host.run_pending();
        REQUIRE(report.stop_reason == RunStopReason::OperationalFailure);
        REQUIRE(report.operational_failure);
        REQUIRE(report.operational_failure->code == FailureCode::validation_failed);
        REQUIRE(!report.current_step_uncertain);
        REQUIRE(report.processed == 0U);
        REQUIRE(!host.advance_time_to(1000));
    };
    refused();
    REQUIRE(host.prepare(declarations()));
    refused();
    REQUIRE(host.prepared());
    REQUIRE(host.start());
    REQUIRE(host.stop());
    refused();
    REQUIRE(host.prepared());
    REQUIRE(host.shutdown());
    refused();

    auto streams = declarations();
    streams.front().profile = ExecutionProfile::host_managed_stream;
    streams.front().component_node = NodeId{"node"};
    REQUIRE(host.prepare(std::move(streams)));
    REQUIRE(host.start());
    refused();
    REQUIRE(host.active());
    REQUIRE(host.prepared());
    REQUIRE(host.shutdown());
}

TEST_CASE("host pending run retains observed commits before operational cleanup") {
    class Failing final : public INodeBehavior {
    public:
        Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
            if (input.delivered_messages.front().payload.bytes.front() ==
                static_cast<std::uint8_t>('x')) throw std::bad_alloc{};
            NodeTransitionOutput output;
            output.next_state = input.local_state;
            return Result<NodeTransitionOutput>::success(std::move(output));
        }
    };
    Fixture fixture;
    auto factory = fixture.factory();
    factory.create_behavior = [](const NodeDescriptor&, std::string_view,
                                 const graph_config::NodeConfiguration&) {
        return Result<NodeBehaviorPtr>::success(std::make_unique<Failing>());
    };
    EmbeddedGraphHost host{fixture.document(), fixture.registry(), std::move(factory),
                           RuntimeInstanceId{"pending-failure"}, std::make_shared<ManualClock>(0)};
    REQUIRE(host.prepare(declarations()));
    const auto generation = host.start();
    REQUIRE(generation);
    for (const auto value : {'a', 'x'}) {
        auto future = sample("managed", generation.value(), value);
        future.deliver_at = 1000;
        const auto queued = host.deliver_report(std::move(future));
        REQUIRE(!queued.failure);
        REQUIRE(queued.run && queued.run->processed == 0U);
    }
    REQUIRE(host.advance_time_to(1000));
    const auto report = host.run_pending();
    REQUIRE(report.processed == 1U);
    REQUIRE(report.committed == 1U);
    REQUIRE(report.stop_reason == RunStopReason::OperationalFailure);
    REQUIRE(report.current_step_uncertain);
    REQUIRE(report.operational_failure);
    REQUIRE(!host.active());
    REQUIRE(!host.prepared());
    REQUIRE(host.runtime() == nullptr);
    REQUIRE(host.active_generation() == 0U);
    REQUIRE(fixture.destroyed == 2U);
}

int main() { return adelia::test::run_all(); }
