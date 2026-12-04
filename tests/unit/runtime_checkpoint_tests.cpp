#include "test.hpp"

#include <adelia/runtime.hpp>

#include <limits>
#include <memory>
#include <string>

using namespace adelia;

namespace {

class Recorder final : public INodeBehavior {
public:
    Result<NodeTransitionOutput> transition(const NodeTransitionInput& input) const override {
        NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return Result<NodeTransitionOutput>::success(std::move(output));
    }
};

DeterministicRuntime runtime(std::string identity = "checkpoint-test") {
    SystemDefinition definition;
    definition.schemas = {{SchemaId{"text"}, 1}};
    definition.nodes = {{NodeId{"recorder"}, "record", std::nullopt, SchemaId{"text"}, 1}};
    definition.ports = {{PortId{"in"}, NodeId{"recorder"}, PortDirection::input,
                         SchemaId{"text"}, 1, false, false, false, false, true}};
    auto validated = GraphValidator{}.validate_definition(std::move(definition));
    REQUIRE(validated);
    DeterministicRuntime value{validated.take_value(), RuntimeInstanceId{std::move(identity)},
                               std::make_shared<ManualClock>(-100)};
    REQUIRE(value.register_node({NodeId{"recorder"}, std::make_unique<Recorder>()},
                                TypedPayload::from_string(SchemaId{"text"}, "")));
    REQUIRE(value.seal());
    return value;
}

void submit(DeterministicRuntime& value, std::string text, LogicalTime time) {
    REQUIRE(value.submit({{}, {}, NodeId{"recorder"}, PortId{"in"},
                           TypedPayload::from_string(SchemaId{"text"}, std::move(text)),
                           time, std::nullopt, std::nullopt}));
}

std::string save(const DeterministicRuntime& runtime) {
    auto snapshot = runtime.snapshot();
    REQUIRE(snapshot);
    auto encoded = encode_runtime_checkpoint(snapshot.value());
    REQUIRE(encoded);
    return encoded.take_value();
}

}  // namespace

TEST_CASE("checkpoint v1 has a portable golden transport vector distinct from semantic validation") {
    const auto encoded = encode_runtime_checkpoint(RuntimeSnapshot{});
    REQUIRE(encoded);
    REQUIRE(encoded.value() == "25:adelia.runtime-checkpoint1:10:0:1:01:11:11:11:01:01:0");
    const auto decoded = decode_runtime_checkpoint(encoded.value());
    REQUIRE(decoded);
    auto target = runtime();
    REQUIRE(!target.restore(decoded.value()));
}

TEST_CASE("checkpoint roundtrip preserves binary state perspectives future mailbox and full journal") {
    auto source = runtime();
    PermittedPerspective perspective{PerspectiveId{"local"}, NodeId{"recorder"},
                                      {NodeId{"recorder"}},
                                      {TypedPayload::from_string(SchemaId{"text"}, std::string{"fact\0bytes", 10})}, -100};
    REQUIRE(source.set_perspective(NodeId{"recorder"}, perspective));
    submit(source, std::string{"binary\0payload", 14}, -100);
    REQUIRE(source.step().value().committed);
    submit(source, "future", 5000);
    const auto bytes = save(source);
    const auto decoded = decode_runtime_checkpoint(bytes);
    REQUIRE(decoded);
    const auto reencoded = encode_runtime_checkpoint(decoded.value());
    REQUIRE(reencoded);
    REQUIRE(reencoded.value() == bytes);
    auto target = runtime();
    REQUIRE(target.restore(decoded.value()));
    REQUIRE(target.run_until_idle().value() == 0);
    REQUIRE(target.resume());
    REQUIRE(target.advance_time_to(5000));
    REQUIRE(target.run_until_idle().value() == 1);
    REQUIRE(source.advance_time_to(5000));
    REQUIRE(source.run_until_idle().value() == 1);
    REQUIRE(save(source) == save(target));
}

TEST_CASE("checkpoint parser rejects every truncated prefix and all trailing bytes") {
    auto source = runtime();
    submit(source, "value", -100);
    REQUIRE(source.step().value().committed);
    const auto bytes = save(source);
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
        REQUIRE(!decode_runtime_checkpoint(std::string_view{bytes}.substr(0, cut)));
    }
    REQUIRE(!decode_runtime_checkpoint(bytes + "0:"));
    auto changed = bytes;
    changed.replace(0, 3, "025:");
    REQUIRE(!decode_runtime_checkpoint(changed));
    changed = bytes;
    changed.replace(28, 3, "1:2");
    REQUIRE(!decode_runtime_checkpoint(changed));
}

TEST_CASE("checkpoint count payload text and total bounds apply to encode and decode") {
    auto source = runtime();
    submit(source, "payload", 5000);
    const auto snapshot = source.snapshot();
    REQUIRE(snapshot);
    const auto bytes = save(source);
    for (unsigned dimension = 0; dimension < 6; ++dimension) {
        RuntimeCheckpointLimits limits;
        switch (dimension) {
            case 0: limits.max_bytes = bytes.size() - 1; break;
            case 1: limits.max_string_bytes = 1; break;
            case 2: limits.max_payload_bytes = 1; break;
            case 3: limits.max_nodes = 0; break;
            case 4: limits.max_pending_signals = 0; break;
            case 5: limits.max_collection_items = 0; break;
        }
        REQUIRE(!encode_runtime_checkpoint(snapshot.value(), limits));
        REQUIRE(!decode_runtime_checkpoint(bytes, limits));
    }
    RuntimeCheckpointLimits exact;
    exact.max_bytes = bytes.size();
    REQUIRE(encode_runtime_checkpoint(snapshot.value(), exact));
    REQUIRE(decode_runtime_checkpoint(bytes, exact));
}

TEST_CASE("decode does not authorize wrong identities forged counters or invalid journal enums") {
    auto source = runtime();
    auto saved = source.snapshot();
    REQUIRE(saved);
    auto forged = saved.value();
    forged.next_event_number = std::numeric_limits<Sequence>::max();
    auto encoded = encode_runtime_checkpoint(forged);
    REQUIRE(encoded);
    auto decoded = decode_runtime_checkpoint(encoded.value());
    REQUIRE(decoded);
    auto target = runtime();
    REQUIRE(!target.restore(decoded.value()));
    auto wrong_identity = runtime("wrong");
    REQUIRE(!wrong_identity.restore(saved.value()));
    forged = saved.value();
    forged.journal_records.front().kind = static_cast<JournalKind>(100);
    REQUIRE(!encode_runtime_checkpoint(forged));
}

int main() { return adelia::test::run_all(); }
