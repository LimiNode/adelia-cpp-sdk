#include "time.hpp"

namespace adelia {

LogicalTime SystemClock::now() const noexcept {
    const auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
}

}  // namespace adelia

