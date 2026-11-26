#pragma once
#include <SDL3/SDL.h>

#include <string>
#include <string_view>
#include <vector>

namespace smbg {

struct Color {
    uint8_t r, g, b, a = 255;
};

// 8x8 pixel font (Press Start 2P, SIL OFL), rasterized once into an atlas.
class Font {
public:
    static constexpr int kCell = 8;

    bool init(SDL_Renderer* renderer);
    void shutdown();

    void draw(SDL_Renderer* r, float x, float y, std::string_view text, Color c, int scale = 1) const;
    void draw_shadowed(SDL_Renderer* r, float x, float y, std::string_view text, Color c,
                       int scale = 1) const;
    void draw_centered(SDL_Renderer* r, float center_x, float y, std::string_view text, Color c,
                       int scale = 1, bool shadow = false) const;
    static int width(std::string_view text, int scale = 1) { return int(text.size()) * kCell * scale; }

    // Greedy word wrap to at most `max_chars` per line.
    static std::vector<std::string> wrap(std::string_view text, size_t max_chars);

private:
    SDL_Texture* atlas_ = nullptr;
};

}  // namespace smbg
