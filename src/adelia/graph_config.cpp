#include "graph_config.hpp"

#include "core/detail/canonical_bytes.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <exception>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace adelia::graph_config {
namespace {

constexpr std::string_view kFormatId = "adelia.graph-configuration";
constexpr std::uint32_t kFormatMajor = 1;
constexpr std::uint32_t kFormatMinor = 0;
constexpr std::uint64_t kMaxCapacity = 1000000U;

int diagnostic_rank(DiagnosticCode code) noexcept {
    return static_cast<int>(code);
}

void sort_diagnostics(std::vector<ConfigurationDiagnostic>& diagnostics) {
    std::sort(diagnostics.begin(), diagnostics.end(),
              [](const ConfigurationDiagnostic& lhs,
                 const ConfigurationDiagnostic& rhs) {
                  if (diagnostic_rank(lhs.code) != diagnostic_rank(rhs.code)) {
                      return diagnostic_rank(lhs.code) < diagnostic_rank(rhs.code);
                  }
                  if (lhs.subject != rhs.subject) return lhs.subject < rhs.subject;
                  return lhs.message < rhs.message;
              });
}

Failure failure_for(const ConfigurationDiagnostic& diagnostic) {
    FailureCode code = FailureCode::validation_failed;
    switch (diagnostic.code) {
        case DiagnosticCode::duplicate_key:
        case DiagnosticCode::duplicate_identity:
            code = FailureCode::duplicate_id;
            break;
        case DiagnosticCode::missing_reference:
            code = FailureCode::not_found;
            break;
        case DiagnosticCode::schema_mismatch:
            code = FailureCode::schema_mismatch;
            break;
        case DiagnosticCode::malformed_document:
        case DiagnosticCode::missing_field:
        case DiagnosticCode::invalid_value:
        case DiagnosticCode::unsupported_format:
        case DiagnosticCode::numeric_range:
        case DiagnosticCode::size_limit:
        case DiagnosticCode::depth_limit:
            code = FailureCode::invalid_argument;
            break;
        default:
            break;
    }
    return {code, diagnostic.message, false};
}

class Reader final {
public:
    Reader(std::string_view source, const DecodeLimits& limits)
        : m_source(source), m_limits(limits) {}

    bool failed() const noexcept { return !m_error.empty(); }
    const std::string& error() const noexcept { return m_error; }

    bool fail_message(std::string message) { return fail(std::move(message)); }

    bool finish() {
        skip_space();
        if (m_position != m_source.size()) {
            return fail("trailing data after root object");
        }
        return true;
    }

    bool object_begin() {
        skip_space();
        if (!consume('{')) return fail("expected object");
        return enter_container();
    }

    bool object_next(std::string& key, bool& done) {
        if (m_frames.empty() || m_frames.back().type != '{') {
            return fail("object iteration outside object");
        }
        skip_space();
        if (consume('}')) {
            leave_container();
            done = true;
            return true;
        }
        if (m_frames.back().pending) {
            if (!consume(',')) return fail("expected ',' between object members");
            skip_space();
            if (peek('}')) return fail("trailing comma in object");
        }
        m_frames.back().pending = true;
        if (!parse_string(key)) return false;
        skip_space();
        if (!consume(':')) return fail("expected ':' after object key");
        if (!consume_element()) return false;
        done = false;
        return true;
    }

    bool array_begin() {
        skip_space();
        if (!consume('[')) return fail("expected array");
        return enter_container();
    }

    bool array_next(bool& done) {
        if (m_frames.empty() || m_frames.back().type != '[') {
            return fail("array iteration outside array");
        }
        skip_space();
        if (consume(']')) {
            leave_container();
            done = true;
            return true;
        }
        if (m_frames.back().pending) {
            if (!consume(',')) return fail("expected ',' between array elements");
            skip_space();
            if (peek(']')) return fail("trailing comma in array");
        }
        m_frames.back().pending = true;
        if (!consume_element()) return false;
        done = false;
        return true;
    }

    bool parse_string(std::string& result) {
        skip_space();
        if (!consume('"')) return fail("expected JSON string");
        result.clear();
        while (m_position < m_source.size()) {
            const unsigned char ch = static_cast<unsigned char>(m_source[m_position]);
            if (ch == '"') {
                ++m_position;
                if (result.size() > m_limits.max_string_bytes) {
                    return fail("string exceeds configured limit");
                }
                return true;
            }
            if (ch < 0x20U) return fail("control character in JSON string");
            if (ch != '\\') {
                if (ch < 0x80U) {
                    result.push_back(static_cast<char>(ch));
                    ++m_position;
                } else if (!append_raw_utf8(result)) {
                    return false;
                }
                continue;
            }
            ++m_position;
            if (m_position >= m_source.size()) return fail("unterminated escape");
            const char escaped = m_source[m_position++];
            switch (escaped) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    std::uint32_t codepoint = 0;
                    if (!parse_hex4(codepoint)) return false;
                    if (codepoint >= 0xD800U && codepoint <= 0xDBFFU) {
                        if (m_position + 6U > m_source.size() || m_source[m_position] != '\\' || m_source[m_position + 1U] != 'u') {
                            return fail("high surrogate must be followed by a low surrogate");
                        }
                        m_position += 2U;
                        std::uint32_t low = 0;
                        if (!parse_hex4(low) || low < 0xDC00U || low > 0xDFFFU) {
                            return fail("invalid low surrogate");
                        }
                        codepoint = 0x10000U + ((codepoint - 0xD800U) << 10U) + (low - 0xDC00U);
                    } else if (codepoint >= 0xDC00U && codepoint <= 0xDFFFU) {
                        return fail("unexpected low surrogate");
                    }
                    append_utf8(result, codepoint);
                    break;
                }
                default: return fail("invalid JSON escape");
            }
            if (result.size() > m_limits.max_string_bytes) {
                return fail("string exceeds configured limit");
            }
        }
        return fail("unterminated JSON string");
    }

    bool parse_uint(std::uint64_t& result) {
        skip_space();
        const std::size_t start = m_position;
        if (m_position >= m_source.size() || !is_digit(m_source[m_position])) {
            return fail("expected unsigned integer");
        }
        result = 0;
        while (m_position < m_source.size() && is_digit(m_source[m_position])) {
            const auto digit = static_cast<std::uint64_t>(m_source[m_position++] - '0');
            if (result > (std::numeric_limits<std::uint64_t>::max() - digit) / 10U) {
                return fail("unsigned integer overflows uint64");
            }
            result = result * 10U + digit;
        }
        if (m_position - start > 1U && m_source[start] == '0') {
            return fail("leading zero in unsigned integer");
        }
        return true;
    }

    bool parse_bool(bool& result) {
        skip_space();
        if (match("true")) { result = true; return true; }
        if (match("false")) { result = false; return true; }
        return fail("expected boolean");
    }

    bool parse_null() {
        skip_space();
        if (!match("null")) return fail("expected null");
        return true;
    }

    bool next_is_null() {
        skip_space();
        return m_source.substr(m_position, 4U) == "null";
    }

private:
    static bool is_digit(char value) noexcept {
        return value >= '0' && value <= '9';
    }

    static int hex_value(char value) noexcept {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        return -1;
    }

    bool parse_hex4(std::uint32_t& value) {
        value = 0;
        for (int index = 0; index < 4; ++index) {
            if (m_position >= m_source.size()) return fail("short unicode escape");
            const int digit = hex_value(m_source[m_position++]);
            if (digit < 0) return fail("invalid unicode escape");
            value = value * 16U + static_cast<std::uint32_t>(digit);
        }
        return true;
    }

    bool append_raw_utf8(std::string& output) {
        const auto start = m_position;
        const auto byte = static_cast<unsigned char>(m_source[m_position]);
        std::size_t width = 0;
        std::uint32_t codepoint = 0;
        if (byte >= 0xC2U && byte <= 0xDFU) {
            width = 2U; codepoint = byte & 0x1FU;
        } else if (byte >= 0xE0U && byte <= 0xEFU) {
            width = 3U; codepoint = byte & 0x0FU;
        } else if (byte >= 0xF0U && byte <= 0xF4U) {
            width = 4U; codepoint = byte & 0x07U;
        } else {
            return fail("invalid UTF-8 leading byte");
        }
        if (start + width > m_source.size()) return fail("truncated UTF-8 sequence");
        for (std::size_t index = 1U; index < width; ++index) {
            const auto continuation = static_cast<unsigned char>(m_source[start + index]);
            if ((continuation & 0xC0U) != 0x80U) return fail("invalid UTF-8 continuation byte");
            codepoint = (codepoint << 6U) | (continuation & 0x3FU);
        }
        if ((width == 3U && codepoint < 0x800U) ||
            (width == 4U && codepoint < 0x10000U) ||
            (codepoint >= 0xD800U && codepoint <= 0xDFFFU) ||
            codepoint > 0x10FFFFU) {
            return fail("invalid UTF-8 code point");
        }
        output.append(m_source.substr(start, width));
        m_position += width;
        return true;
    }

    static void append_utf8(std::string& output, std::uint32_t value) {
        if (value <= 0x7FU) {
            output.push_back(static_cast<char>(value));
        } else if (value <= 0x7FFU) {
            output.push_back(static_cast<char>(0xC0U | (value >> 6U)));
            output.push_back(static_cast<char>(0x80U | (value & 0x3FU)));
        } else if (value <= 0xFFFFU) {
            output.push_back(static_cast<char>(0xE0U | (value >> 12U)));
            output.push_back(static_cast<char>(0x80U | ((value >> 6U) & 0x3FU)));
            output.push_back(static_cast<char>(0x80U | (value & 0x3FU)));
        } else {
            output.push_back(static_cast<char>(0xF0U | (value >> 18U)));
            output.push_back(static_cast<char>(0x80U | ((value >> 12U) & 0x3FU)));
            output.push_back(static_cast<char>(0x80U | ((value >> 6U) & 0x3FU)));
            output.push_back(static_cast<char>(0x80U | (value & 0x3FU)));
        }
    }

    void skip_space() {
        while (m_position < m_source.size()) {
            const char value = m_source[m_position];
            if (value != ' ' && value != '\t' && value != '\n' && value != '\r') break;
            ++m_position;
        }
    }

    bool consume(char expected) {
        if (m_position < m_source.size() && m_source[m_position] == expected) {
            ++m_position;
            return true;
        }
        return false;
    }

    bool peek(char expected) const noexcept {
        return m_position < m_source.size() && m_source[m_position] == expected;
    }

    bool match(std::string_view expected) {
        if (m_source.substr(m_position, expected.size()) != expected) return false;
        m_position += expected.size();
        return true;
    }

    bool enter_container() {
        ++m_depth;
        if (m_depth > m_limits.max_depth) return fail("document nesting exceeds limit");
        m_frames.push_back({m_source[m_position - 1], false});
        return true;
    }

    void leave_container() {
        if (m_depth > 0U) --m_depth;
        if (!m_frames.empty()) m_frames.pop_back();
    }

    bool consume_element() {
        ++m_total_elements;
        if (m_total_elements > m_limits.max_total_elements) {
            return fail("document element count exceeds limit");
        }
        return true;
    }

    bool fail(std::string message) {
        if (m_error.empty()) m_error = std::move(message);
        return false;
    }

    std::string_view m_source;
    const DecodeLimits& m_limits;
    std::size_t m_position{0};
    std::size_t m_depth{0};
    std::size_t m_total_elements{0};
    struct Frame {
        char type;
        bool pending;
    };
    std::vector<Frame> m_frames;
    std::string m_error;
};

bool unique_key(std::set<std::string>& keys, const std::string& key,
                Reader& reader) {
    if (keys.insert(key).second) return true;
    return reader.fail_message("duplicate JSON object key: " + key);
}

bool parse_u32(Reader& reader, std::uint32_t& result) {
    std::uint64_t value = 0;
    if (!reader.parse_uint(value)) return false;
    if (value > std::numeric_limits<std::uint32_t>::max()) return reader.fail_message("uint32 value is out of range");
    result = static_cast<std::uint32_t>(value);
    return true;
}

bool parse_revision(Reader& reader, Revision& result) {
    return reader.parse_uint(result);
}

bool parse_direction(Reader& reader, PortDirection& result) {
    std::string value;
    if (!reader.parse_string(value)) return false;
    if (value == "input") result = PortDirection::input;
    else if (value == "output") result = PortDirection::output;
    else return reader.fail_message("invalid port direction");
    return true;
}

bool parse_delivery(Reader& reader, DeliveryMode& result) {
    std::string value;
    if (!reader.parse_string(value)) return false;
    if (value == "push") result = DeliveryMode::push;
    else if (value == "pull") result = DeliveryMode::pull;
    else if (value == "sampled") result = DeliveryMode::sampled;
    else if (value == "replayed") result = DeliveryMode::replayed;
    else return reader.fail_message("invalid binding delivery");
    return true;
}

bool parse_overflow(Reader& reader, OverflowPolicy& result) {
    std::string value;
    if (!reader.parse_string(value)) return false;
    if (value == "reject_newest") result = OverflowPolicy::reject_newest;
    else if (value == "drop_oldest") result = OverflowPolicy::drop_oldest;
    else if (value == "coalesce_latest") result = OverflowPolicy::coalesce_latest;
    else return reader.fail_message("invalid binding overflow policy");
    return true;
}

bool parse_format_object(Reader& reader, FormatVersion& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_major = false, have_minor = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { if (!reader.parse_string(value.id)) return false; have_id = true; }
        else if (key == "major") { if (!parse_u32(reader, value.major)) return false; have_major = true; }
        else if (key == "minor") { if (!parse_u32(reader, value.minor)) return false; have_minor = true; }
        else return reader.fail_message("unknown field in format: " + key);
    }
    if (!have_id || !have_major || !have_minor) return reader.fail_message("format requires id, major and minor");
    return true;
}

bool parse_definition_object(Reader& reader, DefinitionIdentity& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_revision = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { if (!reader.parse_string(value.id)) return false; have_id = true; }
        else if (key == "revision") { if (!parse_revision(reader, value.revision)) return false; have_revision = true; }
        else return reader.fail_message("unknown field in definition: " + key);
    }
    if (!have_id || !have_revision) return reader.fail_message("definition requires id and revision");
    return true;
}

bool parse_schema_object(Reader& reader, SchemaDescriptor& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_version = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { std::string id; if (!reader.parse_string(id)) return false; value.id = SchemaId{std::move(id)}; have_id = true; }
        else if (key == "version") { if (!parse_u32(reader, value.version)) return false; have_version = true; }
        else return reader.fail_message("unknown field in schema: " + key);
    }
    if (!have_id || !have_version) return reader.fail_message("schema requires id and version");
    return true;
}

bool parse_node_object(Reader& reader, NodeDescriptor& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_kind = false, have_state = false;
    bool have_state_version = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { std::string id; if (!reader.parse_string(id)) return false; value.id = NodeId{std::move(id)}; have_id = true; }
        else if (key == "kind") { if (!reader.parse_string(value.kind)) return false; have_kind = true; }
        else if (key == "ownership_parent") {
            if (reader.next_is_null()) { if (!reader.parse_null()) return false; value.ownership_parent.reset(); }
            else { std::string parent; if (!reader.parse_string(parent)) return false; value.ownership_parent = NodeId{std::move(parent)}; }
        }
        else if (key == "state_schema") { std::string schema; if (!reader.parse_string(schema)) return false; value.state_schema = SchemaId{std::move(schema)}; have_state = true; }
        else if (key == "state_schema_version") { if (!parse_u32(reader, value.state_schema_version)) return false; have_state_version = true; }
        else return reader.fail_message("unknown field in node: " + key);
    }
    if (!have_id || !have_kind || !have_state || !have_state_version) return reader.fail_message("node requires id, kind, state_schema and state_schema_version");
    return true;
}

bool parse_port_object(Reader& reader, PortDescriptor& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_node = false, have_direction = false, have_schema = false;
    bool have_schema_version = false, have_required = false, have_default = false;
    bool have_external_call = false, have_timeout = false, have_ingress = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { std::string id; if (!reader.parse_string(id)) return false; value.id = PortId{std::move(id)}; have_id = true; }
        else if (key == "node") { std::string id; if (!reader.parse_string(id)) return false; value.node = NodeId{std::move(id)}; have_node = true; }
        else if (key == "direction") { if (!parse_direction(reader, value.direction)) return reader.fail_message("invalid port direction"); have_direction = true; }
        else if (key == "schema") { std::string id; if (!reader.parse_string(id)) return false; value.schema = SchemaId{std::move(id)}; have_schema = true; }
        else if (key == "schema_version") { if (!parse_u32(reader, value.schema_version)) return false; have_schema_version = true; }
        else if (key == "required") { if (!reader.parse_bool(value.required)) return false; have_required = true; }
        else if (key == "has_default") { if (!reader.parse_bool(value.has_default)) return false; have_default = true; }
        else if (key == "external_call") { if (!reader.parse_bool(value.external_call)) return false; have_external_call = true; }
        else if (key == "has_timeout_policy") { if (!reader.parse_bool(value.has_timeout_policy)) return false; have_timeout = true; }
        else if (key == "external_ingress") { if (!reader.parse_bool(value.external_ingress)) return false; have_ingress = true; }
        else return reader.fail_message("unknown field in port: " + key);
    }
    if (!have_id || !have_node || !have_direction || !have_schema || !have_schema_version || !have_required || !have_default || !have_external_call || !have_timeout || !have_ingress) return reader.fail_message("port is missing a required field");
    return true;
}

bool parse_link_object(Reader& reader, LinkRecord& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_source = false, have_destination = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { std::string id; if (!reader.parse_string(id)) return false; value.id = LinkId{std::move(id)}; have_id = true; }
        else if (key == "source") { std::string id; if (!reader.parse_string(id)) return false; value.source = PortId{std::move(id)}; have_source = true; }
        else if (key == "destination") { std::string id; if (!reader.parse_string(id)) return false; value.destination = PortId{std::move(id)}; have_destination = true; }
        else return reader.fail_message("unknown field in link: " + key);
    }
    if (!have_id || !have_source || !have_destination) return reader.fail_message("link is missing a required field");
    return true;
}

bool parse_node_configuration_object(Reader& reader, NodeConfiguration& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_node = false, have_version = false, have_ref = false, have_revision = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "node") { std::string id; if (!reader.parse_string(id)) return false; value.node = NodeId{std::move(id)}; have_node = true; }
        else if (key == "contract_version") { if (!parse_u32(reader, value.contract_version)) return false; have_version = true; }
        else if (key == "configuration_ref") { if (!reader.parse_string(value.configuration_ref)) return false; have_ref = true; }
        else if (key == "configuration_revision") { if (!reader.parse_uint(value.configuration_revision)) return false; have_revision = true; }
        else return reader.fail_message("unknown field in node_configuration: " + key);
    }
    if (!have_node || !have_version || !have_ref || !have_revision) return reader.fail_message("node_configuration is missing a required field");
    return true;
}

bool parse_binding_object(Reader& reader, ExternalBinding& value) {
    if (!reader.object_begin()) return false;
    std::set<std::string> keys;
    bool have_id = false, have_source = false, have_destination = false, have_schema = false;
    bool have_schema_version = false, have_delivery = false, have_capacity = false;
    bool have_overflow = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return false;
        if (done) break;
        if (!unique_key(keys, key, reader)) return false;
        if (key == "id") { if (!reader.parse_string(value.id)) return false; have_id = true; }
        else if (key == "source") { if (!reader.parse_string(value.source)) return false; have_source = true; }
        else if (key == "destination") { std::string id; if (!reader.parse_string(id)) return false; value.destination = PortId{std::move(id)}; have_destination = true; }
        else if (key == "schema") { std::string id; if (!reader.parse_string(id)) return false; value.schema = SchemaId{std::move(id)}; have_schema = true; }
        else if (key == "schema_version") { if (!parse_u32(reader, value.schema_version)) return false; have_schema_version = true; }
        else if (key == "delivery") { if (!parse_delivery(reader, value.delivery)) return reader.fail_message("invalid binding delivery"); have_delivery = true; }
        else if (key == "capacity") { if (!reader.parse_uint(value.capacity)) return false; have_capacity = true; }
        else if (key == "overflow") { if (!parse_overflow(reader, value.overflow)) return reader.fail_message("invalid binding overflow policy"); have_overflow = true; }
        else return reader.fail_message("unknown field in binding: " + key);
    }
    if (!have_id || !have_source || !have_destination || !have_schema || !have_schema_version || !have_delivery || !have_capacity || !have_overflow) return reader.fail_message("binding is missing a required field");
    return true;
}

template <typename T, typename Parse>
bool parse_array(Reader& reader, std::vector<T>& values, std::size_t limit,
                 Parse parse_value, std::string_view label) {
    if (!reader.array_begin()) return false;
    bool done = false;
    while (true) {
        if (!reader.array_next(done)) return false;
        if (done) break;
        if (values.size() >= limit) return reader.fail_message(std::string(label) + " exceeds configured limit");
        T value;
        if (!parse_value(reader, value)) return false;
        values.push_back(std::move(value));
    }
    return true;
}

std::string direction_name(PortDirection value) {
    return value == PortDirection::input ? "input" : "output";
}

std::string delivery_name(DeliveryMode value) {
    switch (value) {
        case DeliveryMode::push: return "push";
        case DeliveryMode::pull: return "pull";
        case DeliveryMode::sampled: return "sampled";
        case DeliveryMode::replayed: return "replayed";
    }
    return "";
}

std::string overflow_name(OverflowPolicy value) {
    switch (value) {
        case OverflowPolicy::reject_newest: return "reject_newest";
        case OverflowPolicy::drop_oldest: return "drop_oldest";
        case OverflowPolicy::coalesce_latest: return "coalesce_latest";
    }
    return "";
}

void append_json_string(std::string& output, std::string_view value) {
    output.push_back('"');
    for (const char raw : value) {
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
            case '"': output += "\\\""; break;
            case '\\': output += "\\\\"; break;
            case '\b': output += "\\b"; break;
            case '\f': output += "\\f"; break;
            case '\n': output += "\\n"; break;
            case '\r': output += "\\r"; break;
            case '\t': output += "\\t"; break;
            default:
                if (ch < 0x20U) {
                    output += "\\u00";
                    const char* digits = "0123456789abcdef";
                    output.push_back(digits[(ch >> 4U) & 0x0FU]);
                    output.push_back(digits[ch & 0x0FU]);
                } else output.push_back(static_cast<char>(ch));
        }
    }
    output.push_back('"');
}

template <typename Integer>
void append_json_uint(std::string& output, Integer value) {
    char buffer[32]{};
    const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value);
    output.append(buffer, converted.ptr);
}

void append_key(std::string& output, std::string_view key, bool& first) {
    if (!first) output.push_back(',');
    first = false;
    append_json_string(output, key);
    output.push_back(':');
}

const NodeConfiguration* find_configuration(const GraphConfigurationDocument& document,
                                             const NodeId& node) {
    for (const auto& configuration : document.node_configurations) if (configuration.node == node) return &configuration;
    return nullptr;
}

const NodeDescriptor* find_node(const GraphConfigurationDocument& document,
                                const NodeId& node) {
    for (const auto& descriptor : document.topology.nodes) if (descriptor.id == node) return &descriptor;
    return nullptr;
}

const PortDescriptor* find_port(const GraphConfigurationDocument& document,
                                const PortId& port) {
    for (const auto& descriptor : document.topology.ports) if (descriptor.id == port) return &descriptor;
    return nullptr;
}

const SchemaDescriptor* find_schema(const GraphConfigurationDocument& document,
                                    const SchemaId& schema) {
    for (const auto& descriptor : document.topology.schemas) if (descriptor.id == schema) return &descriptor;
    return nullptr;
}

void add_graph_diagnostic(std::vector<ConfigurationDiagnostic>& output,
                         const GraphIssue& issue) {
    DiagnosticCode code = DiagnosticCode::topology_invalid;
    switch (issue.code) {
        case GraphIssueCode::duplicate_schema:
        case GraphIssueCode::duplicate_node:
        case GraphIssueCode::duplicate_port:
        case GraphIssueCode::duplicate_link:
        case GraphIssueCode::duplicate_link_endpoint:
            code = DiagnosticCode::duplicate_identity; break;
        case GraphIssueCode::unknown_schema:
        case GraphIssueCode::missing_node:
        case GraphIssueCode::missing_port:
            code = DiagnosticCode::missing_reference; break;
        case GraphIssueCode::schema_mismatch:
        case GraphIssueCode::invalid_schema_version:
        case GraphIssueCode::direction_mismatch:
            code = DiagnosticCode::schema_mismatch; break;
        default: break;
    }
    output.push_back({code, issue.subject, issue.message});
}

bool valid_utf8(std::string_view value) {
    std::size_t position = 0U;
    while (position < value.size()) {
        const auto byte = static_cast<unsigned char>(value[position]);
        if (byte < 0x80U) { ++position; continue; }
        std::size_t width = 0U;
        std::uint32_t codepoint = 0U;
        if (byte >= 0xC2U && byte <= 0xDFU) { width = 2U; codepoint = byte & 0x1FU; }
        else if (byte >= 0xE0U && byte <= 0xEFU) { width = 3U; codepoint = byte & 0x0FU; }
        else if (byte >= 0xF0U && byte <= 0xF4U) { width = 4U; codepoint = byte & 0x07U; }
        else return false;
        if (position + width > value.size()) return false;
        for (std::size_t index = 1U; index < width; ++index) {
            const auto continuation = static_cast<unsigned char>(value[position + index]);
            if ((continuation & 0xC0U) != 0x80U) return false;
            codepoint = (codepoint << 6U) | (continuation & 0x3FU);
        }
        if ((width == 3U && codepoint < 0x800U) ||
            (width == 4U && codepoint < 0x10000U) ||
            (codepoint >= 0xD800U && codepoint <= 0xDFFFU) ||
            codepoint > 0x10FFFFU) return false;
        position += width;
    }
    return true;
}

void validate_text(std::vector<ConfigurationDiagnostic>& diagnostics,
                   std::string_view subject, std::string_view value) {
    if (value.size() > DecodeLimits{}.max_string_bytes) {
        diagnostics.push_back({DiagnosticCode::size_limit, std::string(subject), "string exceeds canonical resource limit"});
    }
    if (!valid_utf8(value)) {
        diagnostics.push_back({DiagnosticCode::invalid_value, std::string(subject), "string is not valid UTF-8"});
    }
}

}  // namespace

Result<GraphConfigurationDocument> decode(
    std::string_view source, const DecodeLimits& limits) {
    if (source.size() > limits.max_document_bytes) {
        return Result<GraphConfigurationDocument>::failure(
            {FailureCode::invalid_argument, "document exceeds configured byte limit", false});
    }
    Reader reader(source, limits);
    GraphConfigurationDocument document;
    if (!reader.object_begin()) return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, reader.error(), false});
    std::set<std::string> keys;
    bool have_format = false, have_definition = false, have_schemas = false;
    bool have_nodes = false, have_ports = false, have_links = false;
    bool have_configs = false, have_bindings = false, done = false;
    while (true) {
        std::string key;
        if (!reader.object_next(key, done)) return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, reader.error(), false});
        if (done) break;
        if (!unique_key(keys, key, reader)) return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, reader.error(), false});
        bool parsed = true;
        if (key == "format") { parsed = parse_format_object(reader, document.format); have_format = parsed; }
        else if (key == "definition") { parsed = parse_definition_object(reader, document.definition); have_definition = parsed; }
        else if (key == "schemas") { parsed = parse_array(reader, document.topology.schemas, limits.max_schemas, parse_schema_object, "schemas"); have_schemas = parsed; }
        else if (key == "nodes") { parsed = parse_array(reader, document.topology.nodes, limits.max_nodes, parse_node_object, "nodes"); have_nodes = parsed; }
        else if (key == "ports") { parsed = parse_array(reader, document.topology.ports, limits.max_ports, parse_port_object, "ports"); have_ports = parsed; }
        else if (key == "links") { parsed = parse_array(reader, document.topology.links, limits.max_links, parse_link_object, "links"); have_links = parsed; }
        else if (key == "node_configurations") { parsed = parse_array(reader, document.node_configurations, limits.max_node_configurations, parse_node_configuration_object, "node_configurations"); have_configs = parsed; }
        else if (key == "bindings") { parsed = parse_array(reader, document.bindings, limits.max_bindings, parse_binding_object, "bindings"); have_bindings = parsed; }
        else parsed = reader.fail_message("unknown field in graph configuration document: " + key);
        if (!parsed) return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, reader.error(), false});
    }
    if (!reader.finish()) return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, reader.error(), false});
    if (!have_format || !have_definition || !have_schemas || !have_nodes || !have_ports || !have_links || !have_configs || !have_bindings) {
        return Result<GraphConfigurationDocument>::failure({FailureCode::invalid_argument, "graph configuration document is missing a required section", false});
    }
    if (document.format.id != kFormatId || document.format.major != kFormatMajor || document.format.minor != kFormatMinor) {
        return Result<GraphConfigurationDocument>::failure({FailureCode::validation_failed, "unsupported graph configuration format version", false});
    }
    return Result<GraphConfigurationDocument>::success(std::move(document));
}

std::vector<ConfigurationDiagnostic> validate(
    const GraphConfigurationDocument& document) {
    std::vector<ConfigurationDiagnostic> diagnostics;
    if (document.format.id != kFormatId || document.format.major != kFormatMajor || document.format.minor != kFormatMinor) diagnostics.push_back({DiagnosticCode::unsupported_format, "format", "unsupported graph configuration format version"});
    if (document.definition.id.empty() || document.definition.revision == 0U) diagnostics.push_back({DiagnosticCode::invalid_value, "definition", "definition id and revision must be non-empty"});
    validate_text(diagnostics, "format.id", document.format.id);
    validate_text(diagnostics, "definition.id", document.definition.id);
    for (const auto& schema : document.topology.schemas) {
        validate_text(diagnostics, schema.id.value(), schema.id.value());
        if (schema.version == 0U) diagnostics.push_back({DiagnosticCode::numeric_range, schema.id.value(), "schema version must be positive"});
    }
    if (document.topology.schemas.size() > DecodeLimits{}.max_schemas || document.topology.nodes.size() > DecodeLimits{}.max_nodes || document.topology.ports.size() > DecodeLimits{}.max_ports || document.topology.links.size() > DecodeLimits{}.max_links || document.node_configurations.size() > DecodeLimits{}.max_node_configurations || document.bindings.size() > DecodeLimits{}.max_bindings) diagnostics.push_back({DiagnosticCode::size_limit, "document", "collection exceeds canonical resource limit"});
    for (const auto& node : document.topology.nodes) {
        validate_text(diagnostics, node.id.value(), node.id.value());
        validate_text(diagnostics, node.kind, node.kind);
        if (node.ownership_parent) validate_text(diagnostics, node.id.value(), node.ownership_parent->value());
        if (node.state_schema_version == 0U) diagnostics.push_back({DiagnosticCode::numeric_range, node.id.value(), "node state schema version must be positive"});
    }
    for (const auto& port : document.topology.ports) {
        validate_text(diagnostics, port.id.value(), port.id.value());
        validate_text(diagnostics, port.id.value(), port.node.value());
        validate_text(diagnostics, port.id.value(), port.schema.value());
        if (port.schema_version == 0U) diagnostics.push_back({DiagnosticCode::numeric_range, port.id.value(), "port schema version must be positive"});
        if (port.direction != PortDirection::input && port.direction != PortDirection::output) diagnostics.push_back({DiagnosticCode::invalid_value, port.id.value(), "port direction is invalid"});
    }
    for (const auto& link : document.topology.links) {
        validate_text(diagnostics, link.id.value(), link.id.value());
        validate_text(diagnostics, link.id.value(), link.source.value());
        validate_text(diagnostics, link.id.value(), link.destination.value());
    }
    for (const auto& issue : GraphValidator{}.validate(document.topology)) add_graph_diagnostic(diagnostics, issue);

    std::set<NodeId> configured_nodes;
    for (const auto& configuration : document.node_configurations) {
        if (!configured_nodes.insert(configuration.node).second) diagnostics.push_back({DiagnosticCode::duplicate_identity, configuration.node.value(), "duplicate node configuration"});
        validate_text(diagnostics, configuration.node.value(), configuration.node.value());
        if (!find_node(document, configuration.node)) diagnostics.push_back({DiagnosticCode::missing_reference, configuration.node.value(), "node configuration references an unknown node"});
        validate_text(diagnostics, configuration.node.value(), configuration.configuration_ref);
        if (configuration.contract_version == 0U || configuration.configuration_ref.empty() || configuration.configuration_revision == 0U) diagnostics.push_back({DiagnosticCode::invalid_node_configuration, configuration.node.value(), "node configuration requires a positive contract version, reference and immutable revision"});
    }
    for (const auto& node : document.topology.nodes) if (configured_nodes.find(node.id) == configured_nodes.end()) diagnostics.push_back({DiagnosticCode::missing_node_configuration, node.id.value(), "topology node has no node configuration"});

    std::set<std::string> binding_ids;
    for (const auto& binding : document.bindings) {
        validate_text(diagnostics, binding.id, binding.id);
        validate_text(diagnostics, binding.id, binding.source);
        validate_text(diagnostics, binding.id, binding.destination.value());
        validate_text(diagnostics, binding.id, binding.schema.value());
        if (!binding_ids.insert(binding.id).second) diagnostics.push_back({DiagnosticCode::duplicate_identity, binding.id, "duplicate binding id"});
        const auto* port = find_port(document, binding.destination);
        const auto* schema = find_schema(document, binding.schema);
        if (binding.id.empty() || binding.source.empty() || binding.destination.empty() || binding.schema.empty()) diagnostics.push_back({DiagnosticCode::binding_invalid, binding.id, "binding identity, source, destination and schema are required"});
        if (binding.capacity == 0U || binding.capacity > kMaxCapacity) diagnostics.push_back({DiagnosticCode::numeric_range, binding.id, "binding capacity is outside the supported range"});
        if (binding.delivery != DeliveryMode::push && binding.delivery != DeliveryMode::pull && binding.delivery != DeliveryMode::sampled && binding.delivery != DeliveryMode::replayed) diagnostics.push_back({DiagnosticCode::invalid_value, binding.id, "binding delivery is invalid"});
        if (binding.overflow != OverflowPolicy::reject_newest && binding.overflow != OverflowPolicy::drop_oldest && binding.overflow != OverflowPolicy::coalesce_latest) diagnostics.push_back({DiagnosticCode::invalid_value, binding.id, "binding overflow policy is invalid"});
        if (!port) diagnostics.push_back({DiagnosticCode::missing_reference, binding.id, "binding destination port is unknown"});
        else {
            if (port->direction != PortDirection::input || !port->external_ingress) diagnostics.push_back({DiagnosticCode::binding_invalid, binding.id, "binding destination must be an external-ingress input port"});
            if (port->schema != binding.schema || port->schema_version != binding.schema_version) diagnostics.push_back({DiagnosticCode::schema_mismatch, binding.id, "binding schema does not match destination port"});
        }
        if (!schema) diagnostics.push_back({DiagnosticCode::missing_reference, binding.id, "binding schema is unknown"});
        else if (schema->version != binding.schema_version) diagnostics.push_back({DiagnosticCode::schema_mismatch, binding.id, "binding schema version is unsupported"});
    }
    sort_diagnostics(diagnostics);
    return diagnostics;
}

Result<std::string> encode(const GraphConfigurationDocument& document) {
    const auto diagnostics = validate(document);
    if (!diagnostics.empty()) return Result<std::string>::failure(failure_for(diagnostics.front()));
    auto schemas = document.topology.schemas;
    auto nodes = document.topology.nodes;
    auto ports = document.topology.ports;
    auto links = document.topology.links;
    auto configurations = document.node_configurations;
    auto bindings = document.bindings;
    std::sort(schemas.begin(), schemas.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    std::sort(nodes.begin(), nodes.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    std::sort(ports.begin(), ports.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    std::sort(links.begin(), links.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    std::sort(configurations.begin(), configurations.end(), [](const auto& lhs, const auto& rhs) { return lhs.node < rhs.node; });
    std::sort(bindings.begin(), bindings.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });

    std::string output;
    output.reserve(1024U);
    output.push_back('{');
    bool first = true;
    append_key(output, "format", first); output += "{\"id\":"; append_json_string(output, document.format.id); output += ",\"major\":"; append_json_uint(output, document.format.major); output += ",\"minor\":"; append_json_uint(output, document.format.minor); output.push_back('}');
    append_key(output, "definition", first); output += "{\"id\":"; append_json_string(output, document.definition.id); output += ",\"revision\":"; append_json_uint(output, document.definition.revision); output.push_back('}');
    append_key(output, "schemas", first); output.push_back('['); for (std::size_t i=0;i<schemas.size();++i) { if(i) output.push_back(','); output += "{\"id\":"; append_json_string(output, schemas[i].id.value()); output += ",\"version\":"; append_json_uint(output, schemas[i].version); output.push_back('}'); } output.push_back(']');
    append_key(output, "nodes", first); output.push_back('['); for (std::size_t i=0;i<nodes.size();++i) { if(i) output.push_back(','); const auto& n=nodes[i]; output += "{\"id\":"; append_json_string(output,n.id.value()); output += ",\"kind\":"; append_json_string(output,n.kind); output += ",\"ownership_parent\":"; if(n.ownership_parent) append_json_string(output,n.ownership_parent->value()); else output += "null"; output += ",\"state_schema\":"; append_json_string(output,n.state_schema.value()); output += ",\"state_schema_version\":"; append_json_uint(output,n.state_schema_version); output.push_back('}'); } output.push_back(']');
    append_key(output, "ports", first); output.push_back('['); for (std::size_t i=0;i<ports.size();++i) { if(i) output.push_back(','); const auto& p=ports[i]; output += "{\"id\":"; append_json_string(output,p.id.value()); output += ",\"node\":"; append_json_string(output,p.node.value()); output += ",\"direction\":"; append_json_string(output,direction_name(p.direction)); output += ",\"schema\":"; append_json_string(output,p.schema.value()); output += ",\"schema_version\":"; append_json_uint(output,p.schema_version); output += ",\"required\":"; output += p.required?"true":"false"; output += ",\"has_default\":"; output += p.has_default?"true":"false"; output += ",\"external_call\":"; output += p.external_call?"true":"false"; output += ",\"has_timeout_policy\":"; output += p.has_timeout_policy?"true":"false"; output += ",\"external_ingress\":"; output += p.external_ingress?"true":"false"; output.push_back('}'); } output.push_back(']');
    append_key(output, "links", first); output.push_back('['); for (std::size_t i=0;i<links.size();++i) { if(i) output.push_back(','); output += "{\"id\":"; append_json_string(output,links[i].id.value()); output += ",\"source\":"; append_json_string(output,links[i].source.value()); output += ",\"destination\":"; append_json_string(output,links[i].destination.value()); output.push_back('}'); } output.push_back(']');
    append_key(output, "node_configurations", first); output.push_back('['); for (std::size_t i=0;i<configurations.size();++i) { if(i) output.push_back(','); output += "{\"node\":"; append_json_string(output,configurations[i].node.value()); output += ",\"contract_version\":"; append_json_uint(output,configurations[i].contract_version); output += ",\"configuration_ref\":"; append_json_string(output,configurations[i].configuration_ref); output += ",\"configuration_revision\":"; append_json_uint(output,configurations[i].configuration_revision); output.push_back('}'); } output.push_back(']');
    append_key(output, "bindings", first); output.push_back('['); for (std::size_t i=0;i<bindings.size();++i) { if(i) output.push_back(','); const auto& b=bindings[i]; output += "{\"id\":"; append_json_string(output,b.id); output += ",\"source\":"; append_json_string(output,b.source); output += ",\"destination\":"; append_json_string(output,b.destination.value()); output += ",\"schema\":"; append_json_string(output,b.schema.value()); output += ",\"schema_version\":"; append_json_uint(output,b.schema_version); output += ",\"delivery\":"; append_json_string(output,delivery_name(b.delivery)); output += ",\"capacity\":"; append_json_uint(output,b.capacity); output += ",\"overflow\":"; append_json_string(output,overflow_name(b.overflow)); output.push_back('}'); } output.push_back(']');
    output.push_back('}');
    const DecodeLimits limits;
    if (output.size() > limits.max_document_bytes) {
        return Result<std::string>::failure({FailureCode::invalid_argument, "encoded document exceeds configured byte limit", false});
    }
    if (!decode(output, limits)) {
        return Result<std::string>::failure({FailureCode::invalid_argument, "encoded document exceeds decoder resource limits", false});
    }
    return Result<std::string>::success(std::move(output));
}

Result<std::string> topology_fingerprint(
    const GraphConfigurationDocument& document) {
    const auto diagnostics = validate(document);
    if (!diagnostics.empty()) return Result<std::string>::failure(failure_for(diagnostics.front()));
    const auto validated = GraphValidator{}.validate_definition(document.topology);
    if (!validated) return Result<std::string>::failure(validated.error());
    return Result<std::string>::success(validated.value().fingerprint());
}

Result<QualifiedDigest> host_configuration_fingerprint(
    const GraphConfigurationDocument& document) {
    const auto diagnostics = validate(document);
    if (!diagnostics.empty()) return Result<QualifiedDigest>::failure(failure_for(diagnostics.front()));
    const auto topology = topology_fingerprint(document);
    if (!topology) return Result<QualifiedDigest>::failure(topology.error());
    detail::CanonicalByteWriter stream;
    stream.append_token("adelia-host-configuration-v1");
    stream.append_token(document.definition.id);
    stream.append_integer_token(document.definition.revision);
    stream.append_token(topology.value());
    auto configurations = document.node_configurations;
    auto bindings = document.bindings;
    std::sort(configurations.begin(), configurations.end(), [](const auto& lhs, const auto& rhs) { return lhs.node < rhs.node; });
    std::sort(bindings.begin(), bindings.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
    for (const auto& configuration : configurations) { stream.append_token("node-config"); stream.append_token(configuration.node.value()); stream.append_integer_token(configuration.contract_version); stream.append_token(configuration.configuration_ref); stream.append_integer_token(configuration.configuration_revision); }
    for (const auto& binding : bindings) { stream.append_token("binding"); stream.append_token(binding.id); stream.append_token(binding.source); stream.append_token(binding.destination.value()); stream.append_token(binding.schema.value()); stream.append_integer_token(binding.schema_version); stream.append_token(delivery_name(binding.delivery)); stream.append_integer_token(binding.capacity); stream.append_token(overflow_name(binding.overflow)); }
    return digest_canonical_bytes({"adelia-host-configuration", 1, "sha-256", 1}, stream.bytes());
}

Result<void> NodeImplementationRegistry::register_implementation(
    NodeImplementationDescriptor descriptor) {
    if (descriptor.kind.empty() || descriptor.contract_version == 0U || descriptor.implementation_id.empty()) return Result<void>::failure({FailureCode::invalid_argument, "implementation kind, version and id are required", false});
    for (const auto& entry : m_entries) if (entry.descriptor.kind == descriptor.kind && entry.descriptor.contract_version == descriptor.contract_version) return Result<void>::failure({FailureCode::duplicate_id, "duplicate node implementation kind/version", false});
    m_entries.push_back({std::move(descriptor)});
    std::sort(m_entries.begin(), m_entries.end(), [](const auto& lhs, const auto& rhs) { if (lhs.descriptor.kind != rhs.descriptor.kind) return lhs.descriptor.kind < rhs.descriptor.kind; return lhs.descriptor.contract_version < rhs.descriptor.contract_version; });
    return Result<void>::success();
}

std::vector<ConfigurationDiagnostic> NodeImplementationRegistry::validate(
    const GraphConfigurationDocument& document) const {
    auto diagnostics = graph_config::validate(document);
    if (!diagnostics.empty()) {
        sort_diagnostics(diagnostics);
        return diagnostics;
    }
    struct Selected {
        const NodeDescriptor* node;
        const NodeConfiguration* configuration;
        const NodeImplementationDescriptor* implementation;
    };
    std::vector<Selected> selected_nodes;
    for (const auto& node : document.topology.nodes) {
        const auto* configuration = find_configuration(document, node.id);
        if (!configuration) continue;
        const NodeImplementationDescriptor* selected = nullptr;
        bool kind_seen = false;
        for (const auto& entry : m_entries) {
            if (entry.descriptor.kind == node.kind) {
                kind_seen = true;
                if (entry.descriptor.contract_version == configuration->contract_version) selected = &entry.descriptor;
            }
        }
        if (!kind_seen) { diagnostics.push_back({DiagnosticCode::unknown_node_kind, node.id.value(), "node kind is not registered"}); continue; }
        if (!selected) { diagnostics.push_back({DiagnosticCode::unsupported_node_contract, node.id.value(), "node contract version is not registered"}); continue; }
        if (selected->state_schema && *selected->state_schema != node.state_schema) diagnostics.push_back({DiagnosticCode::schema_mismatch, node.id.value(), "registered implementation state schema does not match node"});
        if (selected->state_schema_version && *selected->state_schema_version != node.state_schema_version) diagnostics.push_back({DiagnosticCode::schema_mismatch, node.id.value(), "registered implementation state schema version does not match node"});
        selected_nodes.push_back({&node, configuration, selected});
    }
    if (!diagnostics.empty()) {
        sort_diagnostics(diagnostics);
        return diagnostics;
    }
    for (const auto& selected_node : selected_nodes) {
        const auto& node = *selected_node.node;
        const auto& configuration = *selected_node.configuration;
        const auto& implementation = *selected_node.implementation;
        if (implementation.compatibility) {
            std::vector<PortDescriptor> ports;
            for (const auto& port : document.topology.ports) if (port.node == node.id) ports.push_back(port);
            std::sort(ports.begin(), ports.end(), [](const auto& lhs, const auto& rhs) { return lhs.id < rhs.id; });
            try {
                const auto result = implementation.compatibility(
                    node, ports, configuration.configuration_ref,
                    configuration.configuration_revision);
                if (!result) {
                    diagnostics.push_back({
                        DiagnosticCode::invalid_node_configuration, node.id.value(),
                        result.error().message});
                }
            } catch (const std::exception&) {
                diagnostics.push_back({
                    DiagnosticCode::invalid_node_configuration, node.id.value(),
                    "compatibility callback threw a standard exception"});
            } catch (...) {
                diagnostics.push_back({
                    DiagnosticCode::invalid_node_configuration, node.id.value(),
                    "compatibility callback threw a non-standard exception"});
            }
        }
    }
    sort_diagnostics(diagnostics);
    return diagnostics;
}

Result<std::vector<ResolvedNodeImplementation>> NodeImplementationRegistry::resolve(
    const GraphConfigurationDocument& document) const {
    const auto diagnostics = validate(document);
    if (!diagnostics.empty()) return Result<std::vector<ResolvedNodeImplementation>>::failure(failure_for(diagnostics.front()));
    std::vector<ResolvedNodeImplementation> resolved;
    for (const auto& node : document.topology.nodes) {
        const auto* configuration = find_configuration(document, node.id);
        for (const auto& entry : m_entries) if (entry.descriptor.kind == node.kind && entry.descriptor.contract_version == configuration->contract_version) { resolved.push_back({node.id, entry.descriptor.implementation_id}); break; }
    }
    std::sort(resolved.begin(), resolved.end(), [](const auto& lhs, const auto& rhs) { return lhs.node < rhs.node; });
    return Result<std::vector<ResolvedNodeImplementation>>::success(std::move(resolved));
}

}  // namespace adelia::graph_config
