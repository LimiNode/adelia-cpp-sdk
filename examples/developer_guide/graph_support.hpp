#pragma once

#include <adelia/GraphBuilder.hpp>
#include <adelia/runtime.hpp>
#include <adelia/typed_nodes.hpp>

#include <memory>
#include <stdexcept>
#include <string>

namespace guide {

template <typename T>
T checked(adelia::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return result.take_value();
}
inline void checked(adelia::Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}
inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
inline adelia::TypedPayload text(std::string value) {
    return checked(adelia::standard_nodes::encode_payload(
        value, {adelia::SchemaId{"guide.text"}, 1}));
}

class TextSink final : public adelia::INodeBehavior {
public:
    explicit TextSink(bool reject_marker = false, std::size_t* calls = nullptr)
        : m_reject_marker(reject_marker), m_calls(calls) {}
    adelia::Result<adelia::NodeTransitionOutput> transition(
        const adelia::NodeTransitionInput& input) const override {
        if (m_calls) ++*m_calls; // Example instrumentation, never a provider dispatch.
        if (input.delivered_messages.size() != 1U) {
            return adelia::Result<adelia::NodeTransitionOutput>::failure(
                {adelia::FailureCode::invalid_argument, "sink expects one input", false});
        }
        if (m_reject_marker && input.delivered_messages.front().payload.as_string() == "reject") {
            return adelia::Result<adelia::NodeTransitionOutput>::failure(
                {adelia::FailureCode::transition_rejected, "deliberate example refusal", false});
        }
        adelia::NodeTransitionOutput output;
        output.next_state = input.delivered_messages.front().payload;
        return adelia::Result<adelia::NodeTransitionOutput>::success(std::move(output));
    }
private:
    bool m_reject_marker;
    std::size_t* m_calls; // Optional instrumentation outlives the example runtime.
};

struct TextRuntime {
    std::unique_ptr<adelia::DeterministicRuntime> runtime;
    adelia::NodeId sink_node_id;
    adelia::PortId sink_in_id;
};

inline TextRuntime make_text_runtime(const std::string& identity, bool reject_marker = false,
                                     std::size_t* calls = nullptr) {
    adelia::GraphBuilder graph;
    const auto text_schema = checked(graph.add_schema({adelia::SchemaId{"guide.text"}, 1}));
    const auto sink_node = checked(graph.add_node(adelia::NodeId{"sink"}, {"sink", text_schema}));
    const auto sink_in = checked(graph.add_external_input(sink_node, "in", text_schema));
    auto runtime = std::make_unique<adelia::DeterministicRuntime>(checked(graph.build()),
        adelia::RuntimeInstanceId{identity}, std::make_shared<adelia::ManualClock>(0));
    checked(runtime->register_node({sink_node.id(), std::make_unique<TextSink>(reject_marker, calls)}, text("")));
    checked(runtime->seal());
    return {std::move(runtime), sink_node.id(), sink_in.id()};
}

inline void submit(TextRuntime& graph, std::string value, adelia::LogicalTime due = 0) {
    checked(graph.runtime->submit(adelia::SignalDraft::for_ingress(
        graph.sink_node_id, graph.sink_in_id, text(std::move(value)), due)));
}

inline std::string state(const TextRuntime& graph) {
    return checked(graph.runtime->inspect_node(graph.sink_node_id)).state.state.as_string();
}

}  // namespace guide
