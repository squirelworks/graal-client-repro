#pragma once

#include <cstdint>
#include <cstdlib>

namespace Quattro::Draw::detail {

// X11 timestamps are 32-bit milliseconds, including across wraparound.
class X11Clicks {
public:
  int press(std::uint32_t time, int x, int y) {
    const bool double_click = seen_ && time - time_ < 300 &&
                              std::abs(std::int64_t{x} - x_) <= 4 &&
                              std::abs(std::int64_t{y} - y_) <= 4;
    seen_ = true;
    time_ = time;
    x_ = x;
    y_ = y;
    return double_click ? 2 : 1;
  }

private:
  bool seen_ = false;
  std::uint32_t time_ = 0;
  int x_ = 0;
  int y_ = 0;
};

} // namespace Quattro::Draw::detail
