#pragma once

#include <adelia/typed_nodes.hpp>

namespace guide {

struct Temperature {
    std::int64_t milli_celsius;
};

}  // namespace guide

namespace adelia::standard_nodes {

template <>
struct PayloadCodec<guide::Temperature> {
    static Result<std::vector<std::uint8_t>> encode(const guide::Temperature& sample, std::size_t bound) {
        if (sample.milli_celsius < -273150 || sample.milli_celsius > 1000000) {
            return Result<std::vector<std::uint8_t>>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return PayloadCodec<std::int64_t>::encode(sample.milli_celsius, bound);
    }
    static Result<guide::Temperature> decode(const std::vector<std::uint8_t>& bytes, std::size_t bound) {
        auto decoded = PayloadCodec<std::int64_t>::decode(bytes, bound);
        if (!decoded) return Result<guide::Temperature>::failure(decoded.error());
        if (decoded.value() < -273150 || decoded.value() > 1000000) {
            return Result<guide::Temperature>::failure(
                {FailureCode::invalid_argument, "temperature outside example schema range", false});
        }
        return Result<guide::Temperature>::success({decoded.value()});
    }
};

}  // namespace adelia::standard_nodes
