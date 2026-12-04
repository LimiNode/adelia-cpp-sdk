#include "test.hpp"

#include <adelia/core.hpp>

#include <algorithm>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <type_traits>

using namespace adelia;

static_assert(!std::is_aggregate_v<ValidatedSystemDefinition>);
static_assert(!std::is_default_constructible_v<ValidatedSystemDefinition>);
static_assert(!std::is_copy_assignable_v<ManualClock>);
static_assert(!std::is_move_assignable_v<ManualClock>);
static_assert(std::is_nothrow_copy_constructible_v<ManualClock>);
static_assert(std::is_nothrow_move_constructible_v<ManualClock>);

namespace {

class GroupedDigits final : public std::numpunct<char> {
protected:
    char do_thousands_sep() const override { return ','; }
    std::string do_grouping() const override { return "\3"; }
};

class GlobalLocaleReset final {
public:
    explicit GlobalLocaleReset(std::locale value) : m_value(std::move(value)) {}
    ~GlobalLocaleReset() { std::locale::global(m_value); }

private:
    std::locale m_value;
};

}  // namespace

TEST_CASE("manual clock construction preserves values without assignment") {
    const ManualClock original{17};
    ManualClock copied{original};
    ManualClock moved{std::move(copied)};
    REQUIRE(original.now() == 17);
    REQUIRE(copied.now() == 17);
    REQUIRE(moved.now() == 17);
    REQUIRE(ManualClock{}.now() == 0);
}

TEST_CASE("result value accessors enforce variant preconditions") {
    auto success = Result<int>::success(7);
    REQUIRE(success.value() == 7);
    REQUIRE(success.take_value() == 7);

    auto failure = Result<int>::failure(
        {FailureCode::internal_error, "failure", false});
    REQUIRE(failure.error().code == FailureCode::internal_error);

    bool value_threw = false;
    try {
        (void)failure.value();
    } catch (const std::logic_error&) {
        value_threw = true;
    }
    REQUIRE(value_threw);

    bool take_value_threw = false;
    try {
        (void)failure.take_value();
    } catch (const std::logic_error&) {
        take_value_threw = true;
    }
    REQUIRE(take_value_threw);

    bool error_threw = false;
    try {
        (void)success.error();
    } catch (const std::logic_error&) {
        error_threw = true;
    }
    REQUIRE(error_threw);
}

TEST_CASE("void result error accessor enforces failure precondition") {
    auto success = Result<void>::success();
    bool success_error_threw = false;
    try {
        (void)success.error();
    } catch (const std::logic_error&) {
        success_error_threw = true;
    }
    REQUIRE(success_error_threw);

    auto failure = Result<void>::failure(
        {FailureCode::internal_error, "failure", false});
    REQUIRE(failure.error().code == FailureCode::internal_error);
}

TEST_CASE("runtime event identity requires canonical positive event ids") {
    REQUIRE(parse_canonical_runtime_event_id(EventId{"event-1"}) == 1);
    REQUIRE(parse_canonical_runtime_event_id(EventId{"event-42"}) == 42);
    REQUIRE(is_canonical_runtime_event_id(EventId{"event-1"}));
    REQUIRE(is_canonical_runtime_event_id(EventId{"event-42"}));
    REQUIRE(!is_canonical_runtime_event_id(EventId{"event-0"}));
    REQUIRE(!is_canonical_runtime_event_id(EventId{"event-01"}));
    REQUIRE(!is_canonical_runtime_event_id(EventId{"event-"}));
    REQUIRE(!is_canonical_runtime_event_id(EventId{"banana"}));

    const auto overflow = std::string{"event-"} +
                          std::to_string(std::numeric_limits<Sequence>::max()) +
                          "0";
    REQUIRE(!is_canonical_runtime_event_id(EventId{overflow}));
    REQUIRE(!parse_canonical_runtime_event_id(EventId{overflow}));

    const RuntimeEventIdentity valid_identity{
        RuntimeInstanceId{"runtime-a"}, EventId{"event-1"}};
    const RuntimeEventIdentity invalid_identity{
        RuntimeInstanceId{"runtime-a"}, EventId{"banana"}};
    REQUIRE(valid_identity.valid());
    REQUIRE(!invalid_identity.valid());
    REQUIRE(is_canonical_runtime_event(EventId{"event-42"}, 42));
    REQUIRE(!is_canonical_runtime_event(EventId{"event-42"}, 43));
}

TEST_CASE("strong ids do not compare across domains") {
    REQUIRE(NodeId{"node"} == NodeId{"node"});
    REQUIRE(NodeId{"node"} != NodeId{"other"});
}

TEST_CASE("typed payload roundtrips text") {
    const auto payload =
        TypedPayload::from_string(SchemaId{"text"}, "hello", 3);
    REQUIRE(payload.schema == SchemaId{"text"});
    REQUIRE(payload.version == 3);
    REQUIRE(payload.as_string() == "hello");
}

TEST_CASE("graph validator accepts a valid typed link") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"out"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false});
    definition.links.push_back({LinkId{"link"}, PortId{"out"}, PortId{"in"}});

    REQUIRE(GraphValidator{}.validate(definition).empty());
}

TEST_CASE("graph validator rejects duplicate link endpoint pairs") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"out"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false});
    definition.links.push_back({LinkId{"first"}, PortId{"out"}, PortId{"in"}});
    definition.links.push_back({LinkId{"second"}, PortId{"out"}, PortId{"in"}});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(std::any_of(issues.begin(), issues.end(), [](const GraphIssue& issue) {
        return issue.code == GraphIssueCode::duplicate_link_endpoint;
    }));
}

TEST_CASE("graph validator reports cycles and incomplete external ports") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"a"}, "node", std::optional<NodeId>{NodeId{"b"}},
         SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"b"}, "node", std::optional<NodeId>{NodeId{"a"}},
         SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"external"}, NodeId{"a"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, true, false});

    const auto issues = GraphValidator{}.validate(definition);
    bool cycle = false;
    bool timeout = false;
    bool unbound = false;
    for (const auto& issue : issues) {
        cycle = cycle || issue.code == GraphIssueCode::ownership_cycle;
        timeout = timeout ||
                  issue.code == GraphIssueCode::external_call_without_timeout;
        unbound = unbound ||
                  issue.code == GraphIssueCode::required_input_unbound;
    }
    REQUIRE(cycle);
    REQUIRE(timeout);
    REQUIRE(unbound);
}

TEST_CASE("graph validator handles deep ownership chains iteratively") {
    constexpr std::size_t depth = 100000;
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.reserve(depth);
    for (std::size_t index = 0; index < depth; ++index) {
        std::optional<NodeId> parent;
        if (index != 0) {
            parent = NodeId{"node-" + std::to_string(index - 1)};
        }
        definition.nodes.push_back(
            {NodeId{"node-" + std::to_string(index)}, "chain",
             std::move(parent), SchemaId{"state"}, 1});
    }

    // Start with the deepest descendant so the iterative walk, rather than
    // declaration order, must traverse the full acyclic chain.
    std::reverse(definition.nodes.begin(), definition.nodes.end());
    REQUIRE(GraphValidator{}.validate(definition).empty());

    definition.nodes.back().ownership_parent =
        NodeId{"node-" + std::to_string(depth - 1)};
    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(issues.size() == 1U);
    REQUIRE(issues.front().code == GraphIssueCode::ownership_cycle);
    REQUIRE(issues.front().subject == "node-" + std::to_string(depth - 1));
}

TEST_CASE("graph validator preserves diagnostic order before ownership cycle") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"missing-parent"}, "chain", NodeId{"absent"},
         SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"cycle-a"}, "chain", NodeId{"cycle-b"},
         SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"cycle-b"}, "chain", NodeId{"cycle-a"},
         SchemaId{"state"}, 1});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(issues.size() == 2U);
    REQUIRE(issues[0].code == GraphIssueCode::missing_node);
    REQUIRE(issues[1].code == GraphIssueCode::ownership_cycle);
    REQUIRE(issues[1].subject == "cycle-a");
}

TEST_CASE("graph validator rejects an undeclared schema version") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"text"}, 2, false, false, false, false});

    const auto issues = GraphValidator{}.validate(definition);
    bool mismatch = false;
    for (const auto& issue : issues) {
        mismatch = mismatch || issue.code == GraphIssueCode::schema_mismatch;
    }
    REQUIRE(mismatch);
}

TEST_CASE("graph validator rejects undeclared node state schemas") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"state"}, 1});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(!issues.empty());
    REQUIRE(issues.front().code == GraphIssueCode::unknown_schema);
}

TEST_CASE("graph validator rejects undeclared node state schema versions") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"state"}, 2});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(!issues.empty());
    REQUIRE(issues.front().code == GraphIssueCode::schema_mismatch);
}

TEST_CASE("graph validator rejects a zero schema revision") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 0});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(issues.size() == 1U);
    REQUIRE(issues.front().code == GraphIssueCode::invalid_schema_version);
    REQUIRE(!GraphValidator{}.validate_definition(definition));
}

TEST_CASE("graph validator rejects a zero node state schema revision") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"state"}, 0});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(issues.size() == 1U);
    REQUIRE(issues.front().code == GraphIssueCode::invalid_schema_version);
}

TEST_CASE("graph validator rejects a zero port schema revision") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"state"}, 1});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"state"}, 0, false, false, false, false});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(issues.size() == 1U);
    REQUIRE(issues.front().code == GraphIssueCode::invalid_schema_version);
}

TEST_CASE("graph validator reports unknown schema and zero revision together") {
    SystemDefinition definition;
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"missing"}, 0});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"missing-port"}, 0, false, false, false, false});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(std::count_if(issues.begin(), issues.end(), [](const GraphIssue& issue) {
                return issue.code == GraphIssueCode::unknown_schema;
            }) == 2U);
    REQUIRE(std::count_if(issues.begin(), issues.end(), [](const GraphIssue& issue) {
                return issue.code == GraphIssueCode::invalid_schema_version;
            }) == 2U);
}

TEST_CASE("graph validator preserves valid non-zero schema revisions") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"state"}, 7});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"state"}, 7});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"state"}, 7, false, false, false, false});

    REQUIRE(GraphValidator{}.validate(definition).empty());
}

TEST_CASE("graph validator rejects invalid port directions and flags") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"invalid-direction"}, NodeId{"node"},
         static_cast<PortDirection>(2), SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"invalid-flags"}, NodeId{"node"}, PortDirection::output,
         SchemaId{"text"}, 1, true, true, true, true, true});

    const auto issues = GraphValidator{}.validate(definition);
    bool invalid_direction = false;
    bool invalid_flags = false;
    for (const auto& issue : issues) {
        invalid_direction =
            invalid_direction || issue.code == GraphIssueCode::invalid_port_direction;
        invalid_flags =
            invalid_flags || issue.code == GraphIssueCode::invalid_port_flags;
    }
    REQUIRE(invalid_direction);
    REQUIRE(invalid_flags);
}

TEST_CASE("graph validator rejects required external ingress") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"external"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false, true});

    const auto issues = GraphValidator{}.validate(definition);
    REQUIRE(std::any_of(issues.begin(), issues.end(), [](const GraphIssue& issue) {
        return issue.code == GraphIssueCode::invalid_port_flags;
    }));
}

TEST_CASE("graph validator rejects empty node kinds") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "", std::nullopt, SchemaId{"text"}, 1});

    const auto issues = GraphValidator{}.validate(definition);
    bool empty_kind = false;
    for (const auto& issue : issues) {
        empty_kind =
            empty_kind || issue.code == GraphIssueCode::empty_node_kind;
    }
    REQUIRE(empty_kind);
}

TEST_CASE("invalid links do not satisfy required inputs") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"out"}, NodeId{"source"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false});
    definition.links.push_back({LinkId{"bad"}, PortId{"out"}, PortId{"in"}});

    const auto issues = GraphValidator{}.validate(definition);
    bool direction_mismatch = false;
    bool unbound = false;
    for (const auto& issue : issues) {
        direction_mismatch =
            direction_mismatch ||
            issue.code == GraphIssueCode::direction_mismatch;
        unbound = unbound ||
                  issue.code == GraphIssueCode::required_input_unbound;
    }
    REQUIRE(direction_mismatch);
    REQUIRE(unbound);
}

TEST_CASE("reserved default marker does not satisfy required input") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, true, false, false});

    const auto issues = GraphValidator{}.validate(definition);
    bool unbound = false;
    for (const auto& issue : issues) {
        unbound = unbound ||
                  issue.code == GraphIssueCode::required_input_unbound;
    }
    REQUIRE(unbound);
}

TEST_CASE("graph validator produces a fingerprint for valid definitions") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"text"}, 1});
    definition.ports.push_back(
        {PortId{"in"}, NodeId{"node"}, PortDirection::input,
         SchemaId{"text"}, 1, false, false, false, false, true});

    auto validated = GraphValidator{}.validate_definition(definition);
    REQUIRE(validated);
    REQUIRE(!validated.value().fingerprint().empty());
}

TEST_CASE("definition fingerprint is stable across declaration order") {
    SystemDefinition first;
    first.schemas.push_back({SchemaId{"text"}, 1});
    first.nodes.push_back(
        {NodeId{"source"}, "source", std::nullopt, SchemaId{"text"}, 1});
    first.nodes.push_back(
        {NodeId{"sink"}, "sink", std::nullopt, SchemaId{"text"}, 1});
    first.ports.push_back(
        {PortId{"source-out"}, NodeId{"source"}, PortDirection::output,
         SchemaId{"text"}, 1, false, false, false, false});
    first.ports.push_back(
        {PortId{"sink-in"}, NodeId{"sink"}, PortDirection::input,
         SchemaId{"text"}, 1, true, false, false, false});
    first.links.push_back(
        {LinkId{"link"}, PortId{"source-out"}, PortId{"sink-in"}});

    auto second = first;
    std::reverse(second.nodes.begin(), second.nodes.end());
    std::reverse(second.ports.begin(), second.ports.end());

    auto first_validated = GraphValidator{}.validate_definition(first);
    auto second_validated = GraphValidator{}.validate_definition(second);
    REQUIRE(first_validated);
    REQUIRE(second_validated);
    REQUIRE(first_validated.value().fingerprint() ==
            second_validated.value().fingerprint());
}

TEST_CASE("definition fingerprint is not delimiter ambiguous") {
    SystemDefinition first;
    first.schemas.push_back({SchemaId{"text"}, 1});
    first.nodes.push_back(
        {NodeId{"a|b"}, "c", std::nullopt, SchemaId{"text"}, 1});

    SystemDefinition second;
    second.schemas.push_back({SchemaId{"text"}, 1});
    second.nodes.push_back(
        {NodeId{"a"}, "b|c", std::nullopt, SchemaId{"text"}, 1});

    auto first_validated = GraphValidator{}.validate_definition(first);
    auto second_validated = GraphValidator{}.validate_definition(second);
    REQUIRE(first_validated);
    REQUIRE(second_validated);
    REQUIRE(first_validated.value().fingerprint() !=
            second_validated.value().fingerprint());
}

TEST_CASE("definition fingerprint is independent of the global locale") {
    SystemDefinition definition;
    definition.schemas.push_back({SchemaId{"text"}, 1});
    definition.nodes.push_back(
        {NodeId{"node"}, "node", std::nullopt, SchemaId{"text"}, 1});

    GlobalLocaleReset reset{std::locale{}};
    std::locale::global(std::locale::classic());
    const auto classic = GraphValidator{}.validate_definition(definition);
    REQUIRE(classic);

    std::locale::global(std::locale(std::locale::classic(), new GroupedDigits));
    const auto grouped = GraphValidator{}.validate_definition(definition);
    REQUIRE(grouped);
    REQUIRE(classic.value().fingerprint() == grouped.value().fingerprint());
}

int main() { return adelia::test::run_all(); }
