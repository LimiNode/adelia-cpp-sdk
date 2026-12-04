#pragma once

#include <cstdint>

namespace adelia {

/// \brief Scalar in the authority-validity time domain. It is deliberately distinct
/// from cognitive runtime LogicalTime; a trusted adapter must perform any
/// conversion explicitly under an authority clock profile.
class AuthorityTime final {
public:
    using representation_type = std::int64_t;

    constexpr AuthorityTime() noexcept = default;
    explicit constexpr AuthorityTime(representation_type value) noexcept
        : m_value(value) {}

    constexpr representation_type value() const noexcept { return m_value; }

    friend constexpr bool operator==(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return lhs.m_value == rhs.m_value;
    }
    friend constexpr bool operator!=(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return !(lhs == rhs);
    }
    friend constexpr bool operator<(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return lhs.m_value < rhs.m_value;
    }
    friend constexpr bool operator<=(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return !(rhs < lhs);
    }
    friend constexpr bool operator>(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return rhs < lhs;
    }
    friend constexpr bool operator>=(
        AuthorityTime lhs,
        AuthorityTime rhs) noexcept {
        return !(lhs < rhs);
    }

private:
    representation_type m_value{0};
};

}  // namespace adelia
