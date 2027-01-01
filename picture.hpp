// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <stdexcept>
#include <string>
inline constexpr const char *aspects[] = {"fit", "stretch", "crop"};
inline int aspectIndex(const std::string &value) {
  for (int i = 0; i < 3; i++)
    if (value == aspects[i])
      return i;
  throw std::invalid_argument("Expected fit, stretch or crop");
}
inline int sharpIndex(const std::string &value) {
  if (value.size() == 1 && value[0] >= '0' && value[0] <= '4')
    return value[0] - '0';
  throw std::invalid_argument("Sharpening must be 0 to 4");
}
struct PictureRect {
  int width, height;
};
// A larger viewport lets the framebuffer clip both sides equally.
inline PictureRect pictureRect(int x, int y, int w, int h, int mode) {
  if (mode == 1)
    return {x, y};
  if (mode == 2)
    return {std::max(x, (y * w + h - 1) / h), std::max(y, (x * h + w - 1) / w)};
  return {std::min(x, y * w / h), std::min(y, x * h / w)};
}
