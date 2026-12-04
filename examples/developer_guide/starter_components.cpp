#include "graph_support.hpp"

#include <adelia/starter_nodes.hpp>

#include <functional>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
template <typename T>
T checked(adelia::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return result.take_value();
}
void checked(adelia::Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}
}  // namespace

void run_graph_consumer() {
    using namespace adelia;
    using namespace adelia::starter_nodes;
    using namespace adelia::standard_nodes;
    GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({SchemaId{"starter.text"}, 1}));
    const auto route_node = checked(graph.add_node(NodeId{"route"}, {"typed-route", text_schema}));
    const auto sink_node = checked(graph.add_node(NodeId{"sink"}, {"sink", text_schema}));
    const auto route_in = checked(graph.add_external_input(route_node, "input", text_schema));
    const auto route_out = checked(graph.add_output(route_node, "output", text_schema));
    const auto sink_in = checked(graph.add_required_input(sink_node, "input", text_schema));
    checked(graph.connect(LinkId{"route-sink"}, route_out, sink_in));

    DeterministicRuntime runtime(checked(graph.build()), RuntimeInstanceId{"starter-graph"},
                                 std::make_shared<ManualClock>(0));
    using Predicate = std::function<bool(const std::string&)>;
    const auto predicate = checked(PredicateRouter<std::string, Predicate>::create(
        Predicate{[](const std::string& value) { return value == "go"; }}));
    auto behavior = checked(make_typed_transform<std::string, std::string>(
        graph, route_in, route_out,
        [predicate = std::move(predicate)](const std::string& value) {
            const auto decision = predicate.evaluate(value);
            return decision && decision.value()
                ? std::string{"accepted"}
                : std::string{"rejected"};
        }));
    const auto initial_state = [&]() {
        return TypedPayload::from_string(text_schema.id, "", text_schema.version);
    };
    checked(runtime.register_node({route_node.id(), std::move(behavior),
        {{route_out.local_key(), route_out.id(), false}}}, initial_state()));
    checked(runtime.register_node({sink_node.id(), std::make_unique<guide::TextSink>()}, initial_state()));
    checked(runtime.seal());
    checked(runtime.submit(SignalDraft::for_ingress(route_node.id(), route_in.id(),
        TypedPayload::from_string(text_schema.id, "go", text_schema.version))));
    const auto accepted_report = runtime.run();
    if (accepted_report.committed != 2U || accepted_report.rejected != 0U)
        throw std::runtime_error("starter graph did not commit accepted branch");
    auto state = checked(runtime.inspect_node(sink_node.id()));
    if (state.state.state.as_string() != "accepted")
        throw std::runtime_error("starter graph accepted branch mismatch");

    checked(runtime.submit(SignalDraft::for_ingress(route_node.id(), route_in.id(),
        TypedPayload::from_string(text_schema.id, "stop", text_schema.version))));
    const auto rejected_report = runtime.run();
    if (rejected_report.committed != 2U || rejected_report.rejected != 0U)
        throw std::runtime_error("starter graph did not commit rejected branch");
    state = checked(runtime.inspect_node(sink_node.id()));
    if (state.state.state.as_string() != "rejected")
        throw std::runtime_error("starter graph rejected branch mismatch");
}

int main() try {
    using namespace adelia::starter_nodes;
    // The host owns dispatch, approval authority, provider calls and effects.
    const auto router = checked(RuleRouter::create({{"build", "compile"}, {"test", "verify"}}, 2U));
    if (checked(router.evaluate("test")).route != "verify") return 1;
    const auto reducer = checked(OrderedReducer::create({"left", "right"}, 2U,
        [](const std::vector<std::string>& values) {
            return adelia::Result<std::string>::success(values[0] + ":" + values[1]);
        }));
    const auto combined = checked(reducer.reduce({{"right", 1U, "B"}, {"left", 0U, "A"}}));
    if (combined.disposition != ReducerDisposition::complete || combined.value != "A:B") return 2;
    const auto gate = checked(HoldGate::create());
    const HoldRequest held{"review-1", 1U, combined.value};
    if (checked(gate.evaluate(held, std::nullopt)).disposition != HoldDisposition::pending) return 3;
    std::optional<ApprovalDecision> approval{ApprovalDecision{"review-1", 1U, true}};
    if (checked(gate.evaluate(held, approval)).value != "A:B") return 4;
    approval.reset(); // The host's existing state owner consumes the one-use decision.
    if (checked(gate.evaluate(held, approval)).disposition != HoldDisposition::pending) return 5;
    const auto retry = checked(RetryPolicy::create(3U, 2U, 2U, 8U));
    if (checked(retry.decide(1U, RetryCause::transient_failure)).delay_ticks != 2U) return 6;
    if (checked(retry.decide(1U, RetryCause::unknown_outcome)).disposition != RetryDisposition::stopped) return 7;
    const RetrievalRequest request{"lookup-1", "fixture-v1", 3U, 1U};
    const auto retrieved = checked(validate_retrieval(request,
        {"lookup-1", "fixture-v1", 3U, RetrievalDisposition::complete, {{"item-1", 0U, "evidence"}}}));
    if (retrieved.disposition != RetrievalDisposition::complete) return 8;
    const auto effects = checked(validate_effect_batch({{"effect-1", "fixture.write", 1U, "value"}}, 1U, 1U));
    if (effects.disposition != EffectDisposition::shape_valid) return 9;
    run_graph_consumer();
    std::cout << "route=verify reduced=A:B approval=released retry=2 retrieval=complete effect=shape-valid graph=accepted\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 9;
}
