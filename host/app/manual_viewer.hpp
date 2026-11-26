#pragma once
// In-app viewer for the game manuals (PDF scans from Vimm's Lair, vimm.net).
// Pages are rendered by PDFium (pdfium.dll, loaded at run time) at the window's own
// resolution, so the scans stay sharp, and cached so page turns are instant.
#include <SDL3/SDL.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace smbg {

class ManualViewer {
public:
    ~ManualViewer() { close(); }

    bool open(SDL_Renderer* renderer, const std::filesystem::path& pdf, std::string* error);
    void close();
    bool is_open() const { return doc_ != nullptr; }

    int page() const { return page_; }
    int page_count() const { return pages_; }
    bool zoomed() const { return zoom_; }
    const std::filesystem::path& path() const { return path_; }

    void next_page();
    void prev_page();
    void toggle_zoom();          // fit the whole page <-> fill the width (scroll with up/down)
    void scroll(float amount);   // in screen heights (zoomed only)

    // Draws the current page into `area` (window pixels); renders/caches as needed.
    void draw(SDL_Renderer* r, const SDL_FRect& area);

private:
    SDL_Texture* page_texture(int page, int width_px);
    void trim_cache(int keep_page);

    SDL_Renderer* renderer_ = nullptr;
    std::filesystem::path path_;
    std::vector<uint8_t> file_;  // PDFium reads the document from this buffer
    void* doc_ = nullptr;        // FPDF_DOCUMENT
    int pages_ = 0, page_ = 0;
    bool zoom_ = false;
    float scroll_ = 0;  // 0..1 within the zoomed page
    struct Cached {
        SDL_Texture* tex;
        int width_px;
        int w, h;
    };
    std::map<int, Cached> cache_;
};

}  // namespace smbg
