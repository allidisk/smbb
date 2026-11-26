#pragma once
#include <SDL3/SDL.h>

#include <map>
#include <string>
#include <string_view>

#include "app/text.hpp"

namespace smbg {

enum class LogoStyle {
    Multicolor,  // red / gold / green / blue letters, like the classic logo
    Gold,
    White,
    PlainRed,  // flat Nintendo red, no outline/shadow/shading (for the splash card)
};

// Large display text from any TTF (Super Mario 256 for logos/titles, Pretendo for the
// splash), rasterized at internal resolution with a hard threshold so it matches the
// pixel look. Rendered strings are cached.
class LogoFont {
public:
    bool init(SDL_Renderer* renderer, const unsigned char* ttf);
    void shutdown();

    // Draws `text` centered on `center_x` with its top edge at `y`. `px` = cap height-ish size.
    // Returns the rendered height (for layout).
    int draw_centered(float center_x, float y, std::string_view text, int px, LogoStyle style);

    // Draws with the image's top-left corner at (x, y).
    void draw(float x, float y, std::string_view text, int px, LogoStyle style);

    // Size of the rendered image, and the bounding box of the letters' filled pixels
    // inside it (excludes padding, outline and shadow). For framing text precisely.
    struct Extent {
        int w = 0, h = 0;
        SDL_Rect ink{0, 0, 0, 0};
    };
    Extent measure(std::string_view text, int px, LogoStyle style);

private:
    struct Img {
        SDL_Texture* tex = nullptr;
        int w = 0, h = 0;
        SDL_Rect ink{0, 0, 0, 0};
    };
    const Img& get(std::string_view text, int px, LogoStyle style);
    Img rasterize(std::string_view text, int px, LogoStyle style);

    SDL_Renderer* renderer_ = nullptr;
    void* info_ = nullptr;  // stbtt_fontinfo
    std::map<std::string, Img> cache_;
};

}  // namespace smbg
