#pragma once
#include <SDL3/SDL.h>

namespace smbg::view {

// Internal resolution. Height matches NES output (240 lines). Width follows the
// display's aspect ratio within the range decided in PLAN.md:
//   16:10 -> 384 px, 16:9 -> 427 px, anything wider (ultrawide) -> locked to 16:10,
//   anything narrower than 16:10 -> 384 px letterboxed.
constexpr int kHeight = 240;
constexpr int kMinWidth = 384;  // 16:10
constexpr int kMaxWidth = 427;  // 16:9

int width_for_window(int window_w, int window_h);

// Widescreen games (M7): extra pixels on each side of a 256-wide picture `lines` tall, with
// square pixels, for this window's shape: 16:9 and 16:10 windows get exactly that shape
// (224 lines: 398 or 358 px), anything wider is locked to 16:10, narrower letterboxes at 16:10.
int game_extension(int window_w, int window_h, int lines);

// Largest rect with the view's aspect ratio that fits the window, centered (black bars elsewhere).
SDL_FRect fit_rect(int window_w, int window_h, int view_w, int view_h);

}  // namespace smbg::view
