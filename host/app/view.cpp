#include "app/view.hpp"

#include <algorithm>
#include <cmath>

namespace smbg::view {

int width_for_window(int window_w, int window_h) {
    if (window_w <= 0 || window_h <= 0) return kMinWidth;
    const double aspect = double(window_w) / double(window_h);
    constexpr double k169 = 16.0 / 9.0;
    constexpr double k1610 = 16.0 / 10.0;
    constexpr double kTolerance = 0.01;

    if (aspect > k169 + kTolerance) return kMinWidth;   // ultrawide: lock to 16:10
    if (aspect < k1610) return kMinWidth;                // 4:3 etc.: letterbox
    int w = int(std::lround(kHeight * aspect));
    return std::clamp(w, kMinWidth, kMaxWidth);
}

int game_extension(int window_w, int window_h, int lines) {
    if (window_w <= 0 || window_h <= 0 || lines <= 0) return 0;
    double aspect = double(window_w) / double(window_h);
    constexpr double k169 = 16.0 / 9.0, k1610 = 16.0 / 10.0, kTolerance = 0.01;
    if (aspect > k169 + kTolerance || aspect < k1610) aspect = k1610;
    aspect = std::min(aspect, k169);
    const int w = int(std::lround(lines * aspect));
    return std::max(0, (w - 256) / 2);
}

SDL_FRect fit_rect(int window_w, int window_h, int view_w, int view_h) {
    const float sx = float(window_w) / float(view_w);
    const float sy = float(window_h) / float(view_h);
    const float s = std::min(sx, sy);
    const float w = view_w * s, h = view_h * s;
    return SDL_FRect{(window_w - w) * 0.5f, (window_h - h) * 0.5f, w, h};
}

}  // namespace smbg::view
