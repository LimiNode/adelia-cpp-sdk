#pragma once

#include <array>
#include <charconv>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace adelia::detail {

// The deterministic-local runtime uses one deliberately small canonical-byte
// primitive. It is not a general serializer: profiles own field order and
// semantic validation; this writer only preserves their length-prefixed byte
// framing and decimal integer spelling.
class CanonicalByteWriter final {
public:
    template <typename Integer>
    void append_integer(Integer value) {
        std::array<char, 32> buffer{};
        const auto [end, error] =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        if (error != std::errc{}) {
            std::terminate();
        }
        m_bytes.append(buffer.data(), end);
    }

    void append_token(std::string_view value) {
        append_integer(value.size());
        m_bytes.push_back(':');
        m_bytes.append(value.data(), value.size());
    }

    template <typename Integer>
    void append_integer_token(Integer value) {
        std::string encoded;
        CanonicalByteWriter integer_writer;
        integer_writer.append_integer(value);
        encoded = std::move(integer_writer).take();
        append_token(encoded);
    }

    const std::string& bytes() const noexcept { return m_bytes; }
    std::string take() && noexcept { return std::move(m_bytes); }

private:
    std::string m_bytes;
};

}  // namespace adelia::detail
