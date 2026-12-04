#pragma once

#include "ids.hpp"

#include <charconv>
#include <optional>
#include <string_view>

namespace adelia {

/// \brief Parse event-N with a positive canonical decimal N; invalid IDs return empty.
inline std::optional<Sequence> parse_canonical_runtime_event_id(
    const EventId& event) noexcept {
    constexpr std::string_view prefix{"event-"};
    const auto& value = event.value();
    if (value.size() <= prefix.size() ||
        value.compare(0, prefix.size(), prefix) != 0 ||
        value[prefix.size()] == '0') {
        return std::nullopt;
    }

    Sequence parsed = 0;
    const auto* begin = value.data() + prefix.size();
    const auto* end = value.data() + value.size();
    const auto [parsed_end, error] = std::from_chars(begin, end, parsed);
    if (error != std::errc{} || parsed_end != end || parsed == 0) {
        return std::nullopt;
    }
    return parsed;
}

/// \brief Whether an ID has the runtime event-N spelling without leading zeroes.
inline bool is_canonical_runtime_event_id(const EventId& event) noexcept {
    return parse_canonical_runtime_event_id(event).has_value();
}

/// \brief Whether the canonical event ID agrees with its supplied sequence.
inline bool is_canonical_runtime_event(
    const EventId& event,
    Sequence sequence) noexcept {
    const auto parsed = parse_canonical_runtime_event_id(event);
    return parsed && *parsed == sequence;
}

/// \brief Durable event identity within one runtime-instance namespace.
struct RuntimeEventIdentity {
    RuntimeInstanceId runtime_instance;
    EventId event;

    bool valid() const noexcept {
        return !runtime_instance.empty() &&
               is_canonical_runtime_event_id(event);
    }

    friend bool operator==(const RuntimeEventIdentity& lhs,
                           const RuntimeEventIdentity& rhs) noexcept {
        return lhs.runtime_instance == rhs.runtime_instance &&
               lhs.event == rhs.event;
    }
};

/// \brief Event identity plus optional replica and trace evidence.
/// \details Metadata comparison is distinct from identity comparison.
struct RuntimeEventRef {
    // Runtime instance owns one event-sequence namespace. Replica is optional
    // metadata because each replica must have its own RuntimeInstanceId.
    RuntimeInstanceId runtime_instance;
    std::optional<ReplicaId> replica;
    EventId event;
    Sequence event_sequence{0};
    std::optional<TraceId> trace;

    bool valid() const noexcept {
        return !runtime_instance.empty() && !event.empty() &&
               is_canonical_runtime_event(event, event_sequence) &&
               (!replica || !replica->empty()) && (!trace || !trace->empty());
    }

    /// \brief Copy the runtime/event identity, excluding optional evidence metadata.
    RuntimeEventIdentity identity() const {
        return {runtime_instance, event};
    }

    // Full evidence comparison is intentionally distinct from durable event
    // identity. Optional replica/trace metadata can disagree without naming a
    // different event; callers must surface that disagreement explicitly.
    bool same_evidence(const RuntimeEventRef& other) const noexcept {
        return runtime_instance == other.runtime_instance &&
               replica == other.replica && event == other.event &&
               event_sequence == other.event_sequence && trace == other.trace;
    }
};

}  // namespace adelia
