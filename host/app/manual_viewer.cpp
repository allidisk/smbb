#include "app/manual_viewer.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace smbg {
namespace {

// PDFium's C API, resolved from pdfium.dll at run time (only the calls we use).
struct Pdfium {
    using Doc = void*;
    using Page = void*;
    using Bitmap = void*;
    void (*InitLibrary)() = nullptr;
    Doc (*LoadMemDocument64)(const void*, size_t, const char*) = nullptr;
    void (*CloseDocument)(Doc) = nullptr;
    int (*GetPageCount)(Doc) = nullptr;
    Page (*LoadPage)(Doc, int) = nullptr;
    void (*ClosePage)(Page) = nullptr;
    float (*GetPageWidthF)(Page) = nullptr;
    float (*GetPageHeightF)(Page) = nullptr;
    Bitmap (*BitmapCreate)(int, int, int) = nullptr;
    int (*BitmapFillRect)(Bitmap, int, int, int, int, unsigned long) = nullptr;
    void* (*BitmapGetBuffer)(Bitmap) = nullptr;
    int (*BitmapGetStride)(Bitmap) = nullptr;
    void (*BitmapDestroy)(Bitmap) = nullptr;
    void (*RenderPageBitmap)(Bitmap, Page, int, int, int, int, int, int) = nullptr;
    bool ok = false;
    std::string error;

    static Pdfium& get() {
        static Pdfium p = [] {
            Pdfium q;
            SDL_SharedObject* lib = SDL_LoadObject("pdfium.dll");
            if (!lib) {
                q.error = "pdfium.dll is missing (it belongs next to the exe)";
                return q;
            }
            auto fn = [&](auto& f, const char* name) {
                f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(SDL_LoadFunction(lib, name));
                return f != nullptr;
            };
            const bool all = fn(q.InitLibrary, "FPDF_InitLibrary") && fn(q.LoadMemDocument64, "FPDF_LoadMemDocument64") &&
                             fn(q.CloseDocument, "FPDF_CloseDocument") && fn(q.GetPageCount, "FPDF_GetPageCount") &&
                             fn(q.LoadPage, "FPDF_LoadPage") && fn(q.ClosePage, "FPDF_ClosePage") &&
                             fn(q.GetPageWidthF, "FPDF_GetPageWidthF") && fn(q.GetPageHeightF, "FPDF_GetPageHeightF") &&
                             fn(q.BitmapCreate, "FPDFBitmap_Create") && fn(q.BitmapFillRect, "FPDFBitmap_FillRect") &&
                             fn(q.BitmapGetBuffer, "FPDFBitmap_GetBuffer") && fn(q.BitmapGetStride, "FPDFBitmap_GetStride") &&
                             fn(q.BitmapDestroy, "FPDFBitmap_Destroy") && fn(q.RenderPageBitmap, "FPDF_RenderPageBitmap");
            if (!all) {
                q.error = "pdfium.dll is an unexpected version";
                return q;
            }
            q.InitLibrary();
            q.ok = true;
            return q;
        }();
        return p;
    }
};

constexpr int kRenderAnnotations = 0x01;  // FPDF_ANNOT
constexpr int kRenderLcdText = 0x02;      // FPDF_LCD_TEXT (sharper text on LCDs)

}  // namespace

bool ManualViewer::open(SDL_Renderer* renderer, const std::filesystem::path& pdf, std::string* error) {
    close();
    Pdfium& p = Pdfium::get();
    if (!p.ok) {
        if (error) *error = p.error;
        return false;
    }
    std::ifstream f(pdf, std::ios::binary);
    if (!f) {
        if (error) *error = "can't read the file";
        return false;
    }
    file_.assign(std::istreambuf_iterator<char>(f), {});
    doc_ = p.LoadMemDocument64(file_.data(), file_.size(), nullptr);
    if (!doc_) {
        file_.clear();
        if (error) *error = "not a readable PDF";
        return false;
    }
    renderer_ = renderer;
    path_ = pdf;
    pages_ = p.GetPageCount(doc_);
    page_ = 0;
    zoom_ = false;
    scroll_ = 0;
    return true;
}

void ManualViewer::close() {
    for (auto& [n, c] : cache_) SDL_DestroyTexture(c.tex);
    cache_.clear();
    if (doc_) Pdfium::get().CloseDocument(doc_);
    doc_ = nullptr;
    file_.clear();
    file_.shrink_to_fit();
    pages_ = page_ = 0;
}

void ManualViewer::next_page() {
    if (page_ + 1 < pages_) {
        ++page_;
        scroll_ = 0;
    }
}
void ManualViewer::prev_page() {
    if (page_ > 0) {
        --page_;
        scroll_ = 0;
    }
}
void ManualViewer::toggle_zoom() {
    zoom_ = !zoom_;
    scroll_ = 0;
}
void ManualViewer::scroll(float amount) { scroll_ = std::clamp(scroll_ + amount, 0.0f, 1.0f); }

SDL_Texture* ManualViewer::page_texture(int page, int width_px) {
    auto it = cache_.find(page);
    if (it != cache_.end() && it->second.width_px == width_px) return it->second.tex;
    if (it != cache_.end()) {
        SDL_DestroyTexture(it->second.tex);
        cache_.erase(it);
    }
    Pdfium& p = Pdfium::get();
    void* pg = p.LoadPage(doc_, page);
    if (!pg) return nullptr;
    const float pw = p.GetPageWidthF(pg), ph = p.GetPageHeightF(pg);
    const int w = std::max(1, width_px);
    const int h = std::max(1, int(std::lround(w * ph / std::max(pw, 1.0f))));
    void* bmp = p.BitmapCreate(w, h, 0);  // BGRx
    SDL_Texture* tex = nullptr;
    if (bmp) {
        p.BitmapFillRect(bmp, 0, 0, w, h, 0xFFFFFFFFul);
        p.RenderPageBitmap(bmp, pg, 0, 0, w, h, 0, kRenderAnnotations | kRenderLcdText);
        tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex) {
            SDL_UpdateTexture(tex, nullptr, p.BitmapGetBuffer(bmp), p.BitmapGetStride(bmp));
            SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        }
        p.BitmapDestroy(bmp);
    }
    p.ClosePage(pg);
    if (tex) cache_[page] = Cached{tex, width_px, w, h};
    return tex;
}

void ManualViewer::trim_cache(int keep) {
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (std::abs(it->first - keep) > 2) {
            SDL_DestroyTexture(it->second.tex);
            it = cache_.erase(it);
        } else {
            ++it;
        }
    }
}

void ManualViewer::draw(SDL_Renderer* r, const SDL_FRect& area) {
    if (!doc_ || pages_ <= 0) return;
    // Render width: fit the page's height to the area, or (zoomed) fill the area's width.
    Pdfium& p = Pdfium::get();
    float aspect = 0.75f;  // width / height; refined once the page is loaded
    if (auto it = cache_.find(page_); it != cache_.end()) aspect = float(it->second.w) / float(it->second.h);
    else if (void* pg = p.LoadPage(doc_, page_)) {
        aspect = p.GetPageWidthF(pg) / std::max(p.GetPageHeightF(pg), 1.0f);
        p.ClosePage(pg);
    }
    const int fit_w = int(std::min(area.w, area.h * aspect));
    const int width_px = zoom_ ? int(area.w) : fit_w;
    SDL_Texture* tex = page_texture(page_, width_px);
    if (!tex) return;
    const Cached& c = cache_[page_];

    SDL_FRect dst{area.x + (area.w - float(c.w)) * 0.5f, area.y, float(c.w), float(c.h)};
    if (float(c.h) <= area.h) {
        dst.y = area.y + (area.h - float(c.h)) * 0.5f;
    } else {
        dst.y = area.y - (float(c.h) - area.h) * scroll_;
    }
    SDL_Rect clip{int(area.x), int(area.y), int(area.w), int(area.h)};
    SDL_SetRenderClipRect(r, &clip);
    SDL_RenderTexture(r, tex, nullptr, &dst);
    SDL_SetRenderClipRect(r, nullptr);

    // Pre-render the neighbours so page turns are instant, and drop far pages.
    if (page_ + 1 < pages_) page_texture(page_ + 1, width_px);
    if (page_ > 0) page_texture(page_ - 1, width_px);
    trim_cache(page_);
}

}  // namespace smbg
