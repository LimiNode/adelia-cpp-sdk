#include "checkpoint_codec.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

namespace adelia {
namespace {

struct InvalidCheckpoint { const char* message; };

class Writer {
public:
    explicit Writer(RuntimeCheckpointLimits limits) : m_limits(limits), m_remaining(limits.max_collection_items) {}

    void token(std::string_view value, std::size_t bound) {
        if (value.size() > bound) throw InvalidCheckpoint{"checkpoint field exceeds byte limit"};
        std::array<char, 32> prefix{};
        const auto converted = std::to_chars(prefix.data(), prefix.data() + prefix.size(), value.size());
        const auto size = static_cast<std::size_t>(converted.ptr - prefix.data());
        if (m_bytes.size() > m_limits.max_bytes || size + 1 > m_limits.max_bytes - m_bytes.size() ||
            value.size() > m_limits.max_bytes - m_bytes.size() - size - 1) {
            throw InvalidCheckpoint{"checkpoint exceeds total byte limit"};
        }
        m_bytes.append(prefix.data(), size);
        m_bytes.push_back(':');
        if (!value.empty()) m_bytes.append(value.data(), value.size());
    }
    void text(const std::string& value) { token(value, m_limits.max_string_bytes); }
    void blob(const std::vector<std::uint8_t>& value) {
        token({reinterpret_cast<const char*>(value.data()), value.size()}, m_limits.max_payload_bytes);
    }
    template <typename Integer>
    void integer(Integer value) {
        std::array<char, 32> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        token({buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())}, buffer.size());
    }
    template <typename Tag> void id(const StrongId<Tag>& value) { text(value.value()); }
    template <typename Enum> void enumeration(Enum value, unsigned maximum) {
        const auto encoded = static_cast<unsigned>(value);
        if (encoded > maximum) throw InvalidCheckpoint{"unknown checkpoint enum"};
        integer(encoded);
    }
    template <typename T, typename Function>
    void items(const std::vector<T>& values, std::size_t bound, Function function) {
        if (values.size() > bound || values.size() > m_remaining) {
            throw InvalidCheckpoint{"checkpoint collection exceeds count limit"};
        }
        m_remaining -= values.size();
        integer(values.size());
        for (const auto& item : values) function(item);
    }
    template <typename T, typename Function>
    void optional(const std::optional<T>& value, Function function) {
        integer(value ? 1U : 0U);
        if (value) function(*value);
    }
    std::string take() && { return std::move(m_bytes); }
    RuntimeCheckpointLimits limits() const { return m_limits; }

private:
    RuntimeCheckpointLimits m_limits;
    std::size_t m_remaining;
    std::string m_bytes;
};

class Reader {
public:
    Reader(std::string_view bytes, RuntimeCheckpointLimits limits)
        : m_bytes(bytes), m_limits(limits), m_remaining(limits.max_collection_items) {
        if (bytes.size() > limits.max_bytes) throw InvalidCheckpoint{"checkpoint exceeds total byte limit"};
    }
    std::string_view token(std::size_t bound) {
        const auto colon = m_bytes.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon > 20) {
            throw InvalidCheckpoint{"invalid checkpoint token framing"};
        }
        std::size_t length{};
        parse(m_bytes.substr(0, colon), length);
        m_bytes.remove_prefix(colon + 1);
        if (length > bound || length > m_bytes.size()) {
            throw InvalidCheckpoint{"truncated or oversized checkpoint field"};
        }
        const auto value = m_bytes.substr(0, length);
        m_bytes.remove_prefix(length);
        return value;
    }
    void text(std::string& value) { value = std::string{token(m_limits.max_string_bytes)}; }
    void blob(std::vector<std::uint8_t>& value) {
        const auto bytes = token(m_limits.max_payload_bytes);
        value.assign(bytes.begin(), bytes.end());
    }
    template <typename Integer> void integer(Integer& value) { parse(token(32), value); }
    template <typename Tag> void id(StrongId<Tag>& value) {
        value = StrongId<Tag>{std::string{token(m_limits.max_string_bytes)}};
    }
    template <typename Enum> void enumeration(Enum& value, unsigned maximum) {
        unsigned encoded{};
        integer(encoded);
        if (encoded > maximum) throw InvalidCheckpoint{"unknown checkpoint enum"};
        value = static_cast<Enum>(encoded);
    }
    template <typename T, typename Function>
    void items(std::vector<T>& values, std::size_t bound, Function function) {
        std::size_t count{};
        integer(count);
        // Every item has at least one framed token. Refuse impossible counts
        // before allocating a vector from attacker-controlled length metadata.
        if (count > bound || count > m_remaining || count > m_bytes.size() / 2) {
            throw InvalidCheckpoint{"checkpoint collection exceeds count limit"};
        }
        m_remaining -= count;
        values.resize(count);
        for (auto& item : values) function(item);
    }
    template <typename T, typename Function>
    void optional(std::optional<T>& value, Function function) {
        unsigned present{};
        integer(present);
        if (present > 1) throw InvalidCheckpoint{"invalid checkpoint optional tag"};
        if (present) { value.emplace(); function(*value); }
        else value.reset();
    }
    void finish() const {
        if (!m_bytes.empty()) throw InvalidCheckpoint{"trailing checkpoint bytes"};
    }
    RuntimeCheckpointLimits limits() const { return m_limits; }

private:
    template <typename Integer> static void parse(std::string_view bytes, Integer& value) {
        const auto result = std::from_chars(bytes.data(), bytes.data() + bytes.size(), value);
        std::array<char, 32> canonical{};
        if (result.ec != std::errc{} || result.ptr != bytes.data() + bytes.size()) {
            throw InvalidCheckpoint{"invalid checkpoint integer"};
        }
        const auto encoded = std::to_chars(canonical.data(), canonical.data() + canonical.size(), value);
        if (bytes != std::string_view{canonical.data(), static_cast<std::size_t>(encoded.ptr - canonical.data())}) {
            throw InvalidCheckpoint{"noncanonical checkpoint integer"};
        }
    }
    std::string_view m_bytes;
    RuntimeCheckpointLimits m_limits;
    std::size_t m_remaining;
};

template <typename IO, typename Payload> void payload_fields(IO& io, Payload& value) {
    io.id(value.schema);
    io.integer(value.version);
    io.blob(value.bytes);
}

template <typename IO, typename Perspective> void perspective_fields(IO& io, Perspective& value) {
    io.id(value.id);
    io.id(value.owner);
    io.items(value.accessible_nodes, io.limits().max_nodes, [&](auto& node) { io.id(node); });
    io.items(value.facts, io.limits().max_collection_items, [&](auto& fact) { payload_fields(io, fact); });
    io.integer(value.valid_at);
}

template <typename IO, typename Signal> void signal_fields(IO& io, Signal& value) {
    io.integer(value.event_sequence);
    io.id(value.event_id);
    io.id(value.trace_id);
    io.optional(value.cause, [&](auto& cause) { io.id(cause); });
    io.id(value.origin);
    io.id(value.source_port);
    io.id(value.destination);
    io.id(value.destination_port);
    payload_fields(io, value.payload);
    io.integer(value.accepted_at);
    io.integer(value.deliver_at);
    io.integer(value.enqueue_sequence);
}

template <typename IO, typename Record> void journal_fields(IO& io, Record& value) {
    io.integer(value.journal_sequence);
    io.enumeration(value.kind, static_cast<unsigned>(JournalKind::perspective_updated));
    io.integer(value.time);
    io.integer(value.accepted_at);
    io.integer(value.deliver_at);
    io.integer(value.event_sequence);
    io.integer(value.enqueue_sequence);
    io.id(value.event_id);
    io.id(value.trace_id);
    io.optional(value.cause, [&](auto& cause) { io.id(cause); });
    io.id(value.origin);
    io.id(value.source_port);
    io.id(value.destination);
    io.id(value.destination_port);
    io.id(value.node);
    io.integer(value.state_revision);
    io.text(value.detail);
    io.optional(value.perspective, [&](auto& perspective) { perspective_fields(io, perspective); });
    io.id(value.runtime_instance);
}

template <typename IO, typename Snapshot> void snapshot_fields(IO& io, Snapshot& value) {
    io.id(value.runtime_instance);
    io.text(value.definition_fingerprint);
    io.integer(value.logical_time);
    io.integer(value.next_enqueue_sequence);
    io.integer(value.next_event_number);
    io.integer(value.next_journal_sequence);
    io.items(value.node_states, io.limits().max_nodes, [&](auto& state) {
        io.id(state.node);
        payload_fields(io, state.state);
        io.integer(state.revision);
        perspective_fields(io, state.perspective);
    });
    io.items(value.pending_signals, io.limits().max_pending_signals,
             [&](auto& signal) { signal_fields(io, signal); });
    io.items(value.journal_records, io.limits().max_journal_records,
             [&](auto& record) { journal_fields(io, record); });
}

}  // namespace

Result<std::string> encode_runtime_checkpoint(const RuntimeSnapshot& snapshot, RuntimeCheckpointLimits limits) {
    try {
        Writer writer{limits};
        writer.token("adelia.runtime-checkpoint", 64);
        writer.integer(1U);
        snapshot_fields(writer, snapshot);
        return Result<std::string>::success(std::move(writer).take());
    } catch (const InvalidCheckpoint& error) {
        return Result<std::string>::failure({FailureCode::invalid_argument, error.message, false});
    }
}

Result<RuntimeSnapshot> decode_runtime_checkpoint(std::string_view bytes, RuntimeCheckpointLimits limits) {
    try {
        Reader reader{bytes, limits};
        if (reader.token(64) != "adelia.runtime-checkpoint") throw InvalidCheckpoint{"unknown checkpoint profile"};
        unsigned version{};
        reader.integer(version);
        if (version != 1) throw InvalidCheckpoint{"unsupported checkpoint revision"};
        RuntimeSnapshot value;
        snapshot_fields(reader, value);
        reader.finish();
        return Result<RuntimeSnapshot>::success(std::move(value));
    } catch (const InvalidCheckpoint& error) {
        return Result<RuntimeSnapshot>::failure({FailureCode::invalid_argument, error.message, false});
    }
}

}  // namespace adelia
