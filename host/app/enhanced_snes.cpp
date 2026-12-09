#include "app/enhanced_snes.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/sprite_pairing.hpp"
#include "snes/compositor.hpp"

namespace smbg {
namespace {

constexpr int kScale = 4;  // the scene is drawn at 4x, then scaled to the window
constexpr int kListW = 64; // sprites per line the shader looks at
constexpr int kMaxExt = 72, kMaxW = 256 + 2 * kMaxExt;  // widescreen
constexpr int kSprites = 320;  // 128, and room for a boss room's wall repeated to the sides

// One line's registers for the shader (all 4-byte fields, same layout as GpuLine in kShader).
struct GpuLine {
    uint32_t flags;     // 0 raw, 1 blank, 2 direct color, 3 add sub screen, 4 subtract, 5 halve,
                        // 6 OBJ main, 7 OBJ sub, 8-13 math (BG1-4, OBJ, back), 15/16 m7 h/v flip,
                        // 17 m7 blended (use m7f)
    uint32_t mode;      // bg mode | brightness << 8 | mosaic size << 16 | mosaic voffset << 24
    uint32_t win_pos;   // w1 left | w1 right << 8 | w2 left << 16 | w2 right << 24
    uint32_t win_bits;  // layer i at bit 6i: one en, one inv, two en, two inv, main, sub
    uint32_t win_masks; // layer i mask at 2i; color window: bits 10-13 en/inv, 14 mask, 16 main mask, 18 sub mask
    uint32_t fixed_color;
    uint32_t obj_cfg;   // base size | nameselect << 4 | first << 8 | tiledata << 16
    uint32_t obj_prio;  // 4 bytes
    uint32_t bg_addr[4];  // tiledata | screen << 16
    uint32_t bg_cfg[4];   // screen size | tile size << 2 | mode << 4 | main << 8 | sub << 9 | mosaic << 10 | prio0 << 16 | prio1 << 24
    float bg_x[4], bg_y[4];  // blended scroll
    int32_t m7[8];        // a b c d x y hofs vofs
    uint32_t m7_repeat;
    uint32_t pad[3];
    float m7f[8];         // blended mode 7 between frames (flag 17): a b c d, x y hofs vofs sign-extended
};
static_assert(sizeof(GpuLine) == 176, "GpuLine layout");

struct GpuSprite {
    float x, y;     // blended top-left, screen pixels (may be negative)
    uint32_t attr;  // character | nameselect << 8 | vflip << 9 | hflip << 10 | priority << 11 | palette << 13
    uint32_t size;  // width | height << 8
};

const char* kShader = R"HLSL(
struct GpuLine {
    uint flags; uint mode; uint win_pos; uint win_bits; uint win_masks; uint fixed_color; uint obj_cfg; uint obj_prio;
    uint bg_addr[4]; uint bg_cfg[4]; float bg_x[4]; float bg_y[4]; int m7[8]; uint m7_repeat; uint pad0; uint pad1; uint pad2; float m7f[8];
};
struct GpuSprite { float x; float y; uint attr; uint size; };

Texture2D<uint> VramT : register(t0);
Texture2D<uint> CgramT : register(t1);
Texture2D<uint> RawT : register(t2);
StructuredBuffer<GpuLine> Lines : register(t3);
StructuredBuffer<GpuSprite> Sprites : register(t4);
Texture2D<uint> ListT : register(t5);
Texture2D<float4> LutT : register(t6);
// Widescreen: ext more columns on each side; the picture's column c shows screen column
// c - ext (the HUD's rows) or c - ext + shift (the rest). Columns before lo or from hi on are
// black (past the level's ends, or no wide picture).
cbuffer Params : register(b0) { float inv_scale; float y0; float ext; float shift; float lo; float hi; float hud; float edge; };

uint vram(uint a) { a &= 0x7fff; return VramT.Load(int3(a & 255, a >> 8, 0)); }
uint cg(uint v, uint i) { return CgramT.Load(int3(i & 255, v, 0)); }
int sext13(int v) { v &= 0x1fff; return (v ^ 0x1000) - 0x1000; }
int clip10(int n) { return (n & 0x2000) ? (n | ~1023) : (n & 1023); }

struct LP { uint prio; uint pal; uint grp; };

LP bg_pixel(GpuLine L, uint bg, float sx, float sy) {
    LP r; r.prio = 0; r.pal = 0; r.grp = 0;
    uint cfg = L.bg_cfg[bg];
    uint mode = (cfg >> 4) & 7;
    if (mode > 2) return r;
    uint ssize = cfg & 3, tsize = (cfg >> 2) & 1;
    bool mosaic = ((cfg >> 10) & 1) != 0;
    uint msize = (L.mode >> 16) & 0xff, mvoff = L.mode >> 24;
    float qx = sx;
    if (mosaic && msize > 1) { int ix = (int)floor(sx); qx = (float)(ix - (ix % (int)msize)); }
    int planex = (int)floor(qx + L.bg_x[bg]);
    int planey = (int)floor(sy + 1.0 + L.bg_y[bg]) - (mosaic ? (int)mvoff : 0);
    uint hsize = 256u << tsize << (ssize & 1);
    uint vsize = 256u << tsize << ((ssize >> 1) & 1);
    uint p = (uint)planex & (hsize - 1);
    uint vo = (uint)planey & (vsize - 1);
    uint tiles = 3 + tsize;
    uint htile = p >> tiles, vtile = vo >> tiles;
    uint offset = (htile & 31) | ((vtile & 31) << 5);
    if (htile & 32) offset += (ssize & 1) ? 1024u : 0u;
    if (vtile & 32) offset += (ssize & 2) ? (32u << (5 + (ssize & 1))) : 0u;
    uint screen = L.bg_addr[bg] >> 16, tiledata = L.bg_addr[bg] & 0xffff;
    uint attr = vram((screen + offset) & 0xffff);
    uint character = attr & 0x3ff, grp = (attr >> 10) & 7, hm = (attr >> 14) & 1, vm = (attr >> 15) & 1;
    if (tiles == 4 && ((p >> 3) & 1) != hm) character = (character + 1) & 0x3ff;
    if (tiles == 4 && ((vo >> 3) & 1) != vm) character = (character + 16) & 0x3ff;
    uint cmask = 0x7fffu >> (3 + mode), cindex = tiledata >> (3 + mode);
    uint origin = (character + cindex) & cmask;
    uint row = vo & 7;
    if (vm) row ^= 7;
    uint addr = ((origin << (3 + mode)) + row) & 0xffff;
    uint pxx = p & 7, bit = hm ? pxx : 7 - pxx;
    uint color = 0;
    for (uint k = 0; k < (1u << mode); ++k) {
        uint w = vram(addr + (k << 3));
        color |= ((w >> bit) & 1) << (2 * k) | ((w >> (8 + bit)) & 1) << (2 * k + 1);
    }
    if (color == 0) return r;
    uint pal_offset = (L.mode & 0xff) == 0 ? bg << 5 : 0;
    uint pal = ((((pal_offset + (grp << (2u << mode))) & 0xff) + color) & 0xff);
    if (pal == 0) return r;
    r.prio = ((attr >> 13) & 1) ? (cfg >> 24) & 0xff : (cfg >> 16) & 0xff;
    r.pal = pal;
    r.grp = grp;
    return r;
}

LP mode7_pixel(GpuLine L, uint bg, int col, uint v) {
    LP r; r.prio = 0; r.pal = 0; r.grp = 0;
    int a = L.m7[0], b = L.m7[1], c = L.m7[2], d = L.m7[3];
    int hcenter = sext13(L.m7[4]), vcenter = sext13(L.m7[5]), hoff = sext13(L.m7[6]), voff = sext13(L.m7[7]);
    uint msize = (L.mode >> 16) & 0xff, mvoff = L.mode >> 24;
    bool mosaic = ((L.bg_cfg[bg] >> 10) & 1) != 0;
    uint x = mosaic ? ((uint)col / msize) * msize : (uint)col;
    uint y = v;
    if ((L.bg_cfg[0] >> 10) & 1) y -= mvoff;
    if ((L.flags >> 15) & 1) x = 255 - x;
    if ((L.flags >> 16) & 1) y = 255 - y;
    int pixelX, pixelY;
    if ((L.flags >> 17) & 1) {
        // Between two game frames: the blended parameters (m7f: a b c d, then the center and
        // scroll already sign-extended), in float, so rotation and zoom move smoothly.
        float fa = L.m7f[0], fb = L.m7f[1], fc = L.m7f[2], fd = L.m7f[3];
        float hc = L.m7f[4], vc = L.m7f[5], ho = L.m7f[6], vo = L.m7f[7];
        float sy = (float)(int)y;
        float ox = fa * (ho - hc) + fb * (vo - vc) + fb * sy + hc * 256.0;
        float oy = fc * (ho - hc) + fd * (vo - vc) + fd * sy + vc * 256.0;
        pixelX = (int)floor((ox + fa * (float)(int)x) / 256.0);
        pixelY = (int)floor((oy + fc * (float)(int)x) / 256.0);
    } else {
        // The hardware's own arithmetic (exact).
        int originX = (int)((uint)(a * clip10(hoff - hcenter) & ~63) + (uint)(b * clip10(voff - vcenter) & ~63) + (((uint)b * y) & ~63u) + (uint)(hcenter << 8));
        int originY = (int)((uint)(c * clip10(hoff - hcenter) & ~63) + (uint)(d * clip10(voff - vcenter) & ~63) + (((uint)d * y) & ~63u) + (uint)(vcenter << 8));
        pixelX = (int)(((uint)originX + (uint)a * x) >> 8);
        pixelY = (int)(((uint)originY + (uint)c * x) >> 8);
    }
    uint pal_addr = (((uint)pixelY & 7) << 3) | ((uint)pixelX & 7);
    uint tileX = ((uint)(pixelX >> 3)) & 127, tileY = ((uint)(pixelY >> 3)) & 127;
    bool oob = ((pixelX | pixelY) & ~1023) != 0;
    uint rep = L.m7_repeat;
    uint tile = (rep == 3 && oob) ? 0 : (vram((tileY << 7) | tileX) & 0xff);
    uint pal = (rep == 2 && oob) ? 0 : (vram((tile << 6) | pal_addr) >> 8);
    uint prio;
    uint cfg = L.bg_cfg[bg];
    if (bg == 0) prio = (cfg >> 16) & 0xff;
    else { prio = (pal >> 7) ? (cfg >> 24) & 0xff : (cfg >> 16) & 0xff; pal &= 0x7f; }
    if (pal == 0) return r;
    r.prio = prio; r.pal = pal;
    return r;
}

LP obj_pixel(GpuLine L, GpuLine P, uint v, float sx, float sy) {
    LP r; r.prio = 0; r.pal = 0; r.grp = 0;
    if (P.flags & 2) return r;  // sprites for this line are fetched during the line before
    for (int i = 0; i < 64; ++i) {
        uint idx = ListT.Load(int3(i, v, 0));
        if (idx == 0xffff) break;
        GpuSprite s = Sprites[idx];
        int w = (int)(s.size & 0xff), h = (int)(s.size >> 8);
        int px = (int)floor(sx - s.x);
        int py = (int)floor(sy - s.y);
        if (px < 0 || px >= w || py < 0 || py >= h) continue;
        uint attr = s.attr;
        uint character = attr & 0xff;
        bool vflip = ((attr >> 9) & 1) != 0, hflip = ((attr >> 10) & 1) != 0;
        int y = py;
        if (vflip) {
            if (w == h) y = h - 1 - y;
            else if (y < w) y = w - 1 - y;
            else y = w + (w - 1) - (y - w);
        }
        y &= 255;
        uint tiledata = P.obj_cfg >> 16;
        if ((attr >> 8) & 1) tiledata = (tiledata + ((1 + ((P.obj_cfg >> 4) & 3)) << 12)) & 0xffff;
        uint chrx = character & 15;
        uint chry = ((((character >> 4) + ((uint)y >> 3)) & 15) << 4);
        uint tw = (uint)w >> 3, tx = (uint)px >> 3;
        uint mx = hflip ? tw - 1 - tx : tx;
        uint pos = (tiledata + ((chry + ((chrx + mx) & 15)) << 4)) & 0xffff;
        uint address = ((pos & 0xfff0) + ((uint)y & 7)) & 0xffff;
        uint lo = vram(address), hi = vram(address + 8);
        uint pxx = (uint)px & 7, shift = hflip ? pxx : 7 - pxx;
        uint color = ((lo >> shift) & 1) | (((lo >> (shift + 8)) & 1) << 1) | (((hi >> shift) & 1) << 2) | (((hi >> (shift + 8)) & 1) << 3);
        if (color == 0) continue;
        r.prio = (L.obj_prio >> (8 * ((attr >> 11) & 3))) & 0xff;
        r.pal = 128 + ((attr >> 13) & 7) * 16 + color;
        return r;
    }
    return r;
}

bool wtest(bool one_en, bool one, bool two_en, bool two, uint mask) {
    if (!one_en) return two && two_en;
    if (!two_en) return one;
    if (mask == 0) return one || two;
    if (mask == 1) return one && two;
    return (one != two) == (mask == 2);
}

uint direct_color(uint pal, uint grp) {
    return ((pal << 7) & 0x6000) + ((grp << 10) & 0x1000) + ((pal << 4) & 0x0380) + ((grp << 5) & 0x0040) + ((pal << 2) & 0x001c) + ((grp << 1) & 0x0002);
}

uint blend(uint x, uint y, bool sub, bool halve) {
    if (!sub) {
        if (!halve) { uint sum = x + y; uint carry = (sum - ((x ^ y) & 0x0421)) & 0x8420; return ((sum - carry) | (carry - (carry >> 5))) & 0x7fff; }
        return ((x + y - ((x ^ y) & 0x0421)) >> 1) & 0x7fff;
    }
    uint diff = x - y + 0x8420;
    uint borrow = (diff - ((x ^ y) & 0x8420)) & 0x8420;
    if (!halve) return ((diff - borrow) & (borrow - (borrow >> 5))) & 0x7fff;
    return ((((diff - borrow) & (borrow - (borrow >> 5))) & 0x7bde) >> 1) & 0x7fff;
}

uint brightness(uint c, uint b) {
    uint hi = (c >> 10) & 31, mid = (c >> 5) & 31, lo = c & 31;
    hi = (2 * b * hi + 15) / 30; mid = (2 * b * mid + 15) / 30; lo = (2 * b * lo + 15) / 30;
    return (lo << 10) | (mid << 5) | hi;
}

float4 lut(uint c) { c &= 0x7fff; return LutT.Load(int3(c & 255, c >> 8, 0)); }

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_main(float4 pos : SV_Position) : SV_Target {
    float sx = pos.x * inv_scale - ext, sy = pos.y * inv_scale + y0;
    int row = (int)floor(sy);
    // Framed screens: past the edges, the frame's outermost 16 px repeat (edge 1: each side its
    // own; 2: the left's on both).
    if (edge > 0 && (sx < 0 || sx >= 256)) {
        int k = (int)floor(sx);
        sx = (float)((k >= 256 && edge < 1.5 ? 240 : 0) + (k & 15)) + (sx - (float)k);
    }
    if (row < 0 || row > 223 || sx + shift < lo || sx + shift >= hi) return float4(0, 0, 0, 1);
    // (x: the screen column, for windows, raw lines and mode 7.)
    int x = (int)floor(sx + (row < (int)hud ? 0.0 : shift));
    uint v = (uint)row + 1;
    GpuLine L = Lines[v];
    if (L.flags & 1) {
        if (x >= 0 && x <= 255) return lut(RawT.Load(int3(x, v, 0)));
        // Widescreen: beside a raw line (where the game switches off its status bar), as the next
        // line that can be drawn is set up.
        for (uint k0 = 1; k0 <= 4 && (L.flags & 1) && v + k0 <= 224; ++k0) L = Lines[v + k0];
        if (L.flags & 1) return float4(0, 0, 0, 1);
    }
    if (L.flags & 2) return lut(0);
    GpuLine P = Lines[v - 1];
    uint bg_mode = L.mode & 0xff;

    LP lay[5];
    for (uint i = 0; i < 4; ++i) {
        uint m = (L.bg_cfg[i] >> 4) & 7;
        if (m == 3) lay[i] = mode7_pixel(L, i, x, v);
        else lay[i] = bg_pixel(L, i, sx, sy);
        // The status bar (layer 3) keeps its width.
        if (i == 2 && row < (int)hud && (sx < 0 || sx >= 256)) lay[i].prio = 0;
    }
    lay[4] = obj_pixel(L, P, v, sx, sy);
    // Windows end at the screen's edges: past them, what's at the edge goes on.
    x = clamp(x, 0, 255);

    bool one = x >= (int)(L.win_pos & 0xff) && x <= (int)((L.win_pos >> 8) & 0xff);
    bool two = x >= (int)((L.win_pos >> 16) & 0xff) && x <= (int)(L.win_pos >> 24);
    LP mainp[5], subp[5];
    for (uint j = 0; j < 5; ++j) {
        // (HLSL evaluates both sides of ?:, so no array index past 3 there.)
        bool en_main = ((L.flags >> 6) & 1) != 0, en_sub = ((L.flags >> 7) & 1) != 0;
        if (j < 4) { en_main = ((L.bg_cfg[j] >> 8) & 1) != 0; en_sub = ((L.bg_cfg[j] >> 9) & 1) != 0; }
        LP zero; zero.prio = 0; zero.pal = 0; zero.grp = 0;
        mainp[j] = zero;
        subp[j] = zero;
        if (en_main) mainp[j] = lay[j];
        if (en_sub) subp[j] = lay[j];
        uint wb = L.win_bits >> (6 * j);
        bool masked = wtest((wb & 1) != 0, one != ((wb >> 1) & 1), ((wb >> 2) & 1) != 0, two != ((wb >> 3) & 1), (L.win_masks >> (2 * j)) & 3);
        if (masked) {
            if ((wb >> 4) & 1) mainp[j].prio = 0;
            if ((wb >> 5) & 1) subp[j].prio = 0;
        }
    }
    uint cw_bits = L.win_masks >> 10;
    bool cw = wtest((cw_bits & 1) != 0, one != ((cw_bits >> 1) & 1), ((cw_bits >> 2) & 1) != 0, two != ((cw_bits >> 3) & 1), (L.win_masks >> 14) & 3);
    uint main_mask = (L.win_masks >> 16) & 3, sub_mask = (L.win_masks >> 18) & 3;
    bool win_main = main_mask == 0 ? true : main_mask == 1 ? cw : main_mask == 2 ? !cw : false;
    bool win_sub = sub_mask == 0 ? true : sub_mask == 1 ? cw : sub_mask == 2 ? !cw : false;
    bool direct = ((L.flags >> 2) & 1) != 0 && (bg_mode == 3 || bg_mode == 4 || bg_mode == 7);

    uint prio = 0, sub_color = 0;
    for (uint k = 0; k < 5; ++k) {
        if (subp[k].prio > prio) {
            prio = subp[k].prio;
            sub_color = (k == 0 && direct) ? direct_color(subp[0].pal, subp[0].grp) : cg(v, subp[k].pal);
        }
    }
    bool transparent = prio == 0;
    if (transparent) sub_color = cg(v, 0);

    prio = 0;
    uint main_color = 0;
    bool math = false;
    for (uint n = 0; n < 5; ++n) {
        if (mainp[n].prio > prio) {
            prio = mainp[n].prio;
            main_color = (n == 0 && direct) ? direct_color(mainp[0].pal, mainp[0].grp) : cg(v, mainp[n].pal);
            math = n < 4 ? ((L.flags >> (8 + n)) & 1) != 0 : (((L.flags >> 12) & 1) != 0 && mainp[4].pal >= 192);
        }
    }
    if (prio == 0) { main_color = cg(v, 0); math = ((L.flags >> 13) & 1) != 0; }
    if (!win_sub) math = false;
    uint color;
    if (!math) {
        color = win_main ? main_color : 0;
    } else {
        bool add_sub = ((L.flags >> 3) & 1) != 0, halve = ((L.flags >> 5) & 1) != 0;
        if (add_sub && transparent) { add_sub = false; halve = false; }
        else halve = halve && win_main;
        color = blend(win_main ? main_color : 0, add_sub ? sub_color : L.fixed_color, ((L.flags >> 4) & 1) != 0, halve);
    }
    return lut(brightness(color, (L.mode >> 8) & 15));
}
)HLSL";

template <class T>
void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// Shortest signed difference a - b on a ring of `size`.
int ring_diff(int a, int b, int size) {
    int d = (a - b) % size;
    if (d > size / 2) d -= size;
    if (d < -size / 2) d += size;
    return d;
}

}  // namespace

struct EnhancedSnesView::Gpu {
    SDL_Renderer* renderer = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11Device1* dev1 = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11DeviceContext1* ctx1 = nullptr;
    ID3DDeviceContextState* state = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* params = nullptr;
    ID3D11RasterizerState* raster = nullptr;

    struct Tex {
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
    } vram, cgram, raw, list, lut;
    ID3D11Buffer* lines = nullptr;
    ID3D11ShaderResourceView* lines_srv = nullptr;
    ID3D11Buffer* sprites = nullptr;
    ID3D11ShaderResourceView* sprites_srv = nullptr;

    SDL_Texture* scene = nullptr;  // SDL target texture the pass draws into
    ID3D11RenderTargetView* rtv = nullptr;

    ~Gpu() {
        release(rtv);
        if (scene) SDL_DestroyTexture(scene);
        for (Tex* t : {&vram, &cgram, &raw, &list, &lut}) release(t->srv), release(t->tex);
        release(lines_srv), release(lines), release(sprites_srv), release(sprites);
        release(raster), release(params), release(ps), release(vs), release(state);
        release(ctx1), release(ctx), release(dev1);
        // dev belongs to SDL
    }

    bool make_tex(Tex& t, int w, int h, DXGI_FORMAT f) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(w);
        d.Height = UINT(h);
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = f;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.tex))) return false;
        return SUCCEEDED(dev->CreateShaderResourceView(t.tex, nullptr, &t.srv));
    }

    bool make_structured(ID3D11Buffer*& b, ID3D11ShaderResourceView*& srv, UINT stride, UINT count) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = stride * count;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = stride;
        if (FAILED(dev->CreateBuffer(&d, nullptr, &b))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = DXGI_FORMAT_UNKNOWN;
        v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        v.Buffer.FirstElement = 0;
        v.Buffer.NumElements = count;
        return SUCCEEDED(dev->CreateShaderResourceView(b, &v, &srv));
    }

    static bool fail(const char* what, HRESULT hr = S_OK) {
        SDL_Log("Enhanced SMW renderer: %s failed (0x%08lX)", what, (unsigned long)hr);
        return false;
    }

    bool init(SDL_Renderer* r) {
        renderer = r;
        dev = static_cast<ID3D11Device*>(
            SDL_GetPointerProperty(SDL_GetRendererProperties(r), SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr));
        if (!dev) {
            SDL_Log("Enhanced SMW renderer: needs the Direct3D 11 renderer (this one is %s)", SDL_GetRendererName(r));
            return false;
        }
        // Keep d3d11.dll loaded for as long as our objects may exist (SDL unloads it with the renderer).
        static const HMODULE pin = LoadLibraryW(L"d3d11.dll");
        (void)pin;
        HRESULT hr = dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&dev1));
        if (FAILED(hr)) return fail("ID3D11Device1", hr);
        dev->GetImmediateContext(&ctx);
        hr = ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1));
        if (FAILED(hr)) return fail("ID3D11DeviceContext1", hr);
        // Our own pipeline state, swapped in around our pass so SDL's is left exactly as it was.
        const D3D_FEATURE_LEVEL level = dev->GetFeatureLevel();
        if (level < D3D_FEATURE_LEVEL_11_0) {
            SDL_Log("Enhanced SMW renderer: needs Direct3D feature level 11");
            return false;
        }
        // (SDL makes a single-threaded device; the state has to match.)
        const UINT state_flags = (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        hr = dev1->CreateDeviceContextState(state_flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &state);
        if (FAILED(hr)) return fail("CreateDeviceContextState", hr);

        // The shaders, compiled by Windows' own compiler.
        HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = dll ? reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(dll, "D3DCompile"))) : nullptr;
        if (!compile) {
            SDL_Log("Enhanced SMW renderer: d3dcompiler_47.dll not found");
            return false;
        }
        auto build = [&](const char* entry, const char* target, ID3DBlob** out) {
            ID3DBlob* errors = nullptr;
            const HRESULT hr = compile(kShader, std::strlen(kShader), "enhanced_snes.hlsl", nullptr, nullptr, entry, target,
                                       D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
            if (FAILED(hr)) {
                SDL_Log("Enhanced SMW renderer: shader %s: %s", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
                if (errors) errors->Release();
                return false;
            }
            if (errors) errors->Release();
            return true;
        };
        ID3DBlob *vsb = nullptr, *psb = nullptr;
        if (!build("vs_main", "vs_5_0", &vsb) || !build("ps_main", "ps_5_0", &psb)) {
            if (vsb) vsb->Release();
            return false;
        }
        const bool ok = SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs)) &&
                        SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps));
        vsb->Release();
        psb->Release();
        if (!ok) return fail("creating the shaders");

        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 32;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(hr = dev->CreateBuffer(&cb, nullptr, &params))) return fail("constant buffer", hr);
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (FAILED(hr = dev->CreateRasterizerState(&rd, &raster))) return fail("rasterizer state", hr);

        if (!make_tex(vram, 256, 128, DXGI_FORMAT_R16_UINT) || !make_tex(cgram, 256, snes::kLines, DXGI_FORMAT_R16_UINT) ||
            !make_tex(raw, 256, snes::kLines, DXGI_FORMAT_R16_UINT) || !make_tex(list, kListW, snes::kLines, DXGI_FORMAT_R16_UINT) ||
            !make_tex(lut, 256, 128, DXGI_FORMAT_R8G8B8A8_UNORM))
            return fail("textures");
        if (!make_structured(lines, lines_srv, sizeof(GpuLine), snes::kLines) ||
            !make_structured(sprites, sprites_srv, sizeof(GpuSprite), kSprites))
            return fail("buffers");

        // The palette Classic Mode shows (bsnes's, through libretro).
        std::vector<uint32_t> pal(32768), rgba(32768);
        snes::libretro_palette(pal.data());
        for (size_t i = 0; i < pal.size(); ++i) {
            const uint32_t c = pal[i];
            rgba[i] = 0xFF000000u | (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);  // R G B A bytes
        }
        ctx->UpdateSubresource(lut.tex, 0, nullptr, rgba.data(), 256 * 4, 0);

        scene = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, kMaxW * kScale, 224 * kScale);
        if (!scene) return fail("scene texture");
        SDL_SetTextureScaleMode(scene, SDL_SCALEMODE_PIXELART);
        auto* tex = static_cast<ID3D11Texture2D*>(
            SDL_GetPointerProperty(SDL_GetTextureProperties(scene), SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER, nullptr));
        if (!tex) return fail("scene texture pointer");
        if (FAILED(hr = dev->CreateRenderTargetView(tex, nullptr, &rtv))) return fail("render target view", hr);
        return true;
    }
};

EnhancedSnesView::EnhancedSnesView() = default;
EnhancedSnesView::~EnhancedSnesView() = default;

void EnhancedSnesView::release_gpu() {
    gpu_.reset();
    fill_.release();
    tried_ = false;
    frame_dirty_ = true;
}

bool EnhancedSnesView::available(SDL_Renderer* r) {
    if (gpu_ && gpu_->renderer == r) return true;
    if (tried_ && !gpu_) return false;
    tried_ = true;
    auto g = std::make_unique<Gpu>();
    if (!g->init(r)) {
        SDL_Log("Enhanced SMW renderer: not available here");
        return false;
    }
    gpu_ = std::move(g);
    return true;
}

namespace {

// Sprite sizes and on-screen positions (x and y signed, so sprites partly off the left or top
// edge are near 0 instead of near 512 / 256).
PairSprite pair_entry(const snes::Sprite& s, uint8_t base_size, bool interlace, bool wide) {
    PairSprite p;
    p.w = snes::sprite_width(base_size, s.large);
    p.h = snes::sprite_height(base_size, s.large, interlace);
    // (9 bits of x: widescreen's furthest is 256 + 142 on the right and -142 on the left, so
    // half way between the two tells them apart.)
    const int wrap_at = wide ? 400 : 256;
    p.x = s.x >= wrap_at ? int(s.x) - 512 : int(s.x);
    p.y = s.y >= 224 ? int(s.y) - 256 : int(s.y);
    p.tile = s.character | (s.nameselect ? 256 : 0);
    p.shown = (wide ? p.x + p.w > -112 && p.x < 400 : p.x + p.w > 0 && p.x < 256) && p.y + p.h > 0 && p.y < 224;
    return p;
}

std::vector<PairSprite> pair_list(const snes::FrameCapture& c) {
    std::vector<PairSprite> v(128);
    const auto& L = c.lines[0];
    for (int i = 0; i < 128; ++i) v[size_t(i)] = pair_entry(c.oam[size_t(i)], L.obj_base_size, L.obj_interlace, c.wide.valid || c.wide.sides);
    return v;
}

}  // namespace

void EnhancedSnesView::push(const snes::FrameCapture& c) {
    prev_ = std::move(cur_);
    cur_ = c;
    have_ = std::min(have_ + 1, 2);
    frame_dirty_ = true;
    if (have_ >= 2) pair_sprites(pair_list(prev_), pair_list(cur_), pair_);
}

void EnhancedSnesView::draw(SDL_Renderer* r, const SDL_FRect& dst, double alpha, int crop_y, int crop_h) {
    if (!have_ || !available(r)) return;
    Gpu& g = *gpu_;
    alpha = std::clamp(alpha, 0.0, 1.0);
    const bool blend = options.interpolate && have_ >= 2;
    const snes::FrameCapture& C = cur_;
    const snes::FrameCapture& P = prev_;

    // Widescreen (see the shader's Params). The view stops at the level's ends, so near them
    // it's shifted from the screen-centred one (blended between frames like the scroll).
    const int ext = std::clamp(options.wide, 0, kMaxExt), W = 256 + 2 * ext;
    const bool wide = ext > 0 && C.wide.valid;
    double shift = wide ? C.wide.shift(ext) : 0, level_x = C.wide.level_x;
    if (wide && blend && P.wide.valid && std::abs(C.wide.level_x - P.wide.level_x) <= 16) {
        shift = P.wide.shift(ext) + (shift - P.wide.shift(ext)) * alpha;
        level_x = P.wide.level_x + (level_x - P.wide.level_x) * alpha;
    }
    const bool sides = ext > 0 && C.wide.sides != 0;  // the room's scenery goes on at the sides
    const float lo = sides ? -1000.0f : wide ? float(-level_x) : 0.0f, hi = sides ? 1000.0f : wide ? float(C.wide.level_w - level_x) : 256.0f;
    const float hud = wide || sides ? float(C.wide.hud_lines) : 0.0f;

    // Per game frame: video RAM, every line's palette, raw lines.
    if (frame_dirty_) {
        frame_dirty_ = false;
        g.ctx->UpdateSubresource(g.vram.tex, 0, nullptr, C.vram.data(), 256 * 2, 0);
        static std::vector<uint16_t> cg(size_t(256) * snes::kLines), raw(size_t(256) * snes::kLines);
        for (int v = 0; v < snes::kLines; ++v) {
            const auto& L = C.lines[size_t(v)];
            if (L.cgram < C.cgram.size()) std::memcpy(&cg[size_t(v) * 256], C.cgram[L.cgram].data(), 512);
            if (L.raw && size_t(L.raw_index + 1) * 256 <= C.raw_pixels.size())
                std::memcpy(&raw[size_t(v) * 256], &C.raw_pixels[size_t(L.raw_index) * 256], 512);
        }
        g.ctx->UpdateSubresource(g.cgram.tex, 0, nullptr, cg.data(), 256 * 2, 0);
        g.ctx->UpdateSubresource(g.raw.tex, 0, nullptr, raw.data(), 256 * 2, 0);
    }

    // Per refresh: lines (blended scroll) and sprites (blended positions).
    static GpuLine lines[snes::kLines];
    for (int v = 0; v < snes::kLines; ++v) {
        const auto& L = C.lines[size_t(v)];
        GpuLine& o = lines[v];
        std::memset(&o, 0, sizeof o);
        o.flags = uint32_t(L.raw) | uint32_t(L.force_blank) << 1 | uint32_t(L.direct_color) << 2 | uint32_t(L.add_subscreen) << 3 |
                  uint32_t(L.subtract) << 4 | uint32_t(L.halve) << 5 | uint32_t(L.obj_main) << 6 | uint32_t(L.obj_sub) << 7 |
                  uint32_t(L.m7_hflip) << 15 | uint32_t(L.m7_vflip) << 16;
        for (int i = 0; i < 6; ++i) o.flags |= uint32_t(L.math[i]) << (8 + i);
        o.mode = uint32_t(L.bg_mode) | uint32_t(L.brightness) << 8 | uint32_t(L.mosaic_size) << 16 | uint32_t(L.mosaic_voffset) << 24;
        o.win_pos = uint32_t(L.w1_left) | uint32_t(L.w1_right) << 8 | uint32_t(L.w2_left) << 16 | uint32_t(L.w2_right) << 24;
        for (int i = 0; i < 5; ++i) {
            const auto& w = L.win[i];
            o.win_bits |= (uint32_t(w.one_enable) | uint32_t(w.one_invert) << 1 | uint32_t(w.two_enable) << 2 |
                           uint32_t(w.two_invert) << 3 | uint32_t(w.main) << 4 | uint32_t(w.sub) << 5)
                          << (6 * i);
            o.win_masks |= uint32_t(w.mask & 3) << (2 * i);
        }
        o.win_masks |= (uint32_t(L.col.one_enable) | uint32_t(L.col.one_invert) << 1 | uint32_t(L.col.two_enable) << 2 |
                        uint32_t(L.col.two_invert) << 3)
                       << 10;
        o.win_masks |= uint32_t(L.col.mask & 3) << 14 | uint32_t(L.col.main_mask & 3) << 16 | uint32_t(L.col.sub_mask & 3) << 18;
        o.fixed_color = L.fixed_color;
        o.obj_cfg = uint32_t(L.obj_base_size & 7) | uint32_t(L.obj_nameselect & 3) << 4 | uint32_t(L.obj_first) << 8 |
                    uint32_t(L.obj_tiledata) << 16;
        o.obj_prio = uint32_t(L.obj_priority[0]) | uint32_t(L.obj_priority[1]) << 8 | uint32_t(L.obj_priority[2]) << 16 |
                     uint32_t(L.obj_priority[3]) << 24;
        const auto& PL = P.lines[size_t(v)];
        for (int i = 0; i < 4; ++i) {
            const auto& b = L.bg[i];
            o.bg_addr[i] = uint32_t(b.tiledata) | uint32_t(b.screen) << 16;
            o.bg_cfg[i] = uint32_t(b.screen_size & 3) | uint32_t(b.tile_size & 1) << 2 | uint32_t(b.mode & 7) << 4 |
                          uint32_t(b.main) << 8 | uint32_t(b.sub) << 9 | uint32_t(b.mosaic) << 10 | uint32_t(b.priority[0]) << 16 |
                          uint32_t(b.priority[1]) << 24;
            float x = float(b.hofs), y = float(b.vofs);
            // Blend from the previous frame's scroll on this line, unless the layer was set up
            // differently or the scroll jumped (a new room, a screen change): then snap.
            const auto& pb = PL.bg[i];
            if (blend && !L.raw && !PL.raw && b.mode <= snes::BgRegs::Bpp8 && pb.mode == b.mode && pb.screen == b.screen &&
                pb.screen_size == b.screen_size && pb.tile_size == b.tile_size && pb.tiledata == b.tiledata) {
                const int hsize = 256 << b.tile_size << (b.screen_size & 1);
                const int vsize = 256 << b.tile_size << (b.screen_size >> 1 & 1);
                const int dx = ring_diff(b.hofs, pb.hofs, hsize), dy = ring_diff(b.vofs, pb.vofs, vsize);
                if (std::abs(dx) <= 16 && std::abs(dy) <= 16) {
                    x = float(double(b.hofs) - dx * (1.0 - alpha));
                    y = float(double(b.vofs) - dy * (1.0 - alpha));
                }
            }
            // The shifted view: layer 1 (and layer 4's place) all of it, layer 2 at its own speed.
            if (wide && (i == 0 || i == 3)) x += float(shift);
            if (wide && i == 1) x += float(shift) * C.wide.rate2;
            o.bg_x[i] = x;
            o.bg_y[i] = y;
        }
        const int16_t m7[8] = {L.m7a, L.m7b, L.m7c, L.m7d, L.m7x, L.m7y, L.m7hofs, L.m7vofs};
        for (int i = 0; i < 8; ++i) o.m7[i] = m7[i];
        o.m7_repeat = L.m7_repeat;
        // Mode 7 (SMW's rotating and zooming bosses): blend the matrix, center and scroll from the
        // previous frame's same line, unless it wasn't mode 7 there or something jumped (a new
        // scene): then the exact hardware arithmetic, as on the game's own frames.
        if (blend && alpha < 1.0 && L.bg_mode == 7 && PL.bg_mode == 7 && !L.raw && !PL.raw) {
            auto sext13 = [](int v) { return (v & 0x1FFF) - ((v & 0x1000) << 1); };
            const double cur[8] = {double(L.m7a), double(L.m7b), double(L.m7c), double(L.m7d),
                                   double(sext13(L.m7x)), double(sext13(L.m7y)), double(sext13(L.m7hofs)), double(sext13(L.m7vofs))};
            const double old[8] = {double(PL.m7a), double(PL.m7b), double(PL.m7c), double(PL.m7d),
                                   double(sext13(PL.m7x)), double(sext13(PL.m7y)), double(sext13(PL.m7hofs)), double(sext13(PL.m7vofs))};
            bool jump = false, moved = false;
            for (int i = 0; i < 8; ++i) {
                const double d = std::abs(cur[i] - old[i]);
                jump |= d > (i < 4 ? 128.0 : 64.0);  // half a scale step / 64 pixels in one frame
                moved |= d != 0.0;
            }
            if (moved && !jump) {
                for (int i = 0; i < 8; ++i) o.m7f[i] = float(old[i] + (cur[i] - old[i]) * alpha);
                o.flags |= 1u << 17;
            }
        }
    }
    g.ctx->UpdateSubresource(g.lines, 0, nullptr, lines, 0, 0);

    static GpuSprite sprites[kSprites];
    struct Span {
        int top, bottom;  // screen rows the sprite may touch
        bool shown;
    } spans[kSprites];
    int extra = 128;  // (boss rooms' wall and lava, repeated to the sides, go after the 128)
    const auto cur_list = pair_list(C);
    const auto prev_list = have_ >= 2 ? pair_list(P) : cur_list;
    for (int i = 0; i < 128; ++i) {
        const snes::Sprite& s = C.oam[size_t(i)];
        const PairSprite& c = cur_list[size_t(i)];
        double x = c.x, y = c.y;
        const int pi = blend && i < int(pair_.size()) ? pair_[size_t(i)] : -1;
        if (pi >= 0) {
            const PairSprite& p = prev_list[size_t(pi)];
            x = p.x + (c.x - p.x) * alpha;
            y = p.y + (c.y - p.y) * alpha;
        }
        // (The item box's sprite is part of the status bar.)
        if (wide && !(s.x == 0x78 && s.y <= 0x10)) x -= shift;
        const bool on_l2 = wide && i >= C.wide.l2_sprites_first && i <= C.wide.l2_sprites_last;
        if (on_l2) x += shift - shift * C.wide.rate2;  // (they move with layer 2)
        sprites[i].x = float(x);
        sprites[i].y = float(y);
        sprites[i].attr = uint32_t(s.character) | uint32_t(s.nameselect) << 8 | uint32_t(s.vflip) << 9 | uint32_t(s.hflip) << 10 |
                          uint32_t(s.priority & 3) << 11 | uint32_t(s.palette & 7) << 13;
        sprites[i].size = uint32_t(c.w) | uint32_t(c.h) << 8;
        spans[i] = Span{int(std::floor(y)), int(std::floor(y)) + c.h, c.shown};
        // Boss rooms: the wall (the back priority: bricks, windows, torches, 64 px apart) and the
        // lava at the bottom ($68-$6E) go on at the sides, a screen further on.
        if (sides && C.wide.sides == 5 && c.shown && s.nameselect && s.palette == 6 && c.y >= 168 &&
            (s.character == 0x03 || s.character == 0x08))  // Bowser's roof: it repeats every 96 px
            for (int off : {-96, 96}) {
                const double at = c.x + off;
                if (extra >= kSprites || at + c.w <= -ext || at >= 256 + ext || (at > -16 && at < 256)) continue;
                sprites[extra] = sprites[i];
                sprites[extra].x = float(x + off);
                spans[extra] = spans[i];
                ++extra;
            }
        // Sprites placed by layer 2 a screen at a time: a screen further on, to the view's edges.
        if (on_l2 && c.shown && c.x > -16 && c.x < 256)
            for (int off : {-256, 256}) {
                const double at = x + off;  // (in the picture, less ext)
                if (extra >= kSprites || at + c.w <= -ext || at >= 256 + ext) continue;
                sprites[extra] = sprites[i];
                sprites[extra].x = float(at);
                spans[extra] = spans[i];
                ++extra;
            }
        if (sides && C.wide.sides == 2 && c.shown && c.x > -16 && c.x < 256 && s.nameselect &&
            ((s.priority == 0 && (s.palette == 6 || s.character == 0xE8 || s.character == 0xEA)) || (s.character >= 0x68 && s.character <= 0x6E && s.y >= 180)))
            for (int off : {-256, 256}) {
                const double at = c.x + off;
                if (extra >= kSprites || at + c.w <= -ext || at >= 256 + ext) continue;
                sprites[extra] = sprites[i];
                sprites[extra].x = float(x + off);
                spans[extra] = spans[i];
                ++extra;
            }
    }
    g.ctx->UpdateSubresource(g.sprites, 0, nullptr, sprites, 0, 0);

    // Each line's sprites, in the PPU's order (the first sprite on top). Line v shows screen row
    // v - 1; the sprites for it are picked with line v - 1's first-sprite setting.
    static uint16_t list[snes::kLines][kListW];
    for (int v = 0; v < snes::kLines; ++v) {
        int n = 0;
        if (v >= 1) {
            const int first = C.lines[size_t(v - 1)].obj_first;
            const int row = v - 1;
            for (int k = 0; k < 128 && n < kListW; ++k) {
                const int i = (first + k) & 127;
                if (spans[i].shown && row >= spans[i].top && row <= spans[i].bottom) list[v][n++] = uint16_t(i);
            }
            for (int i = 128; i < extra && n < kListW; ++i)
                if (row >= spans[i].top && row <= spans[i].bottom) list[v][n++] = uint16_t(i);
        }
        if (n < kListW) list[v][n] = 0xffff;
    }
    g.ctx->UpdateSubresource(g.list.tex, 0, nullptr, list, kListW * 2, 0);

    const float edge = !sides ? 0.0f : C.wide.sides == 3 ? 1.0f : C.wide.sides == 4 ? 2.0f : 0.0f;
    const float params[8] = {1.0f / kScale, 0.0f, float(ext), float(shift), lo, hi, hud, edge};
    g.ctx->UpdateSubresource(g.params, 0, nullptr, params, 0, 0);

    // The pass: SDL's queued drawing first, then ours in our own pipeline state.
    SDL_FlushRenderer(r);
    ID3DDeviceContextState* sdl_state = nullptr;
    g.ctx1->SwapDeviceContextState(g.state, &sdl_state);
    g.ctx->OMSetRenderTargets(1, &g.rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, float(W * kScale), float(224 * kScale), 0, 1};
    g.ctx->RSSetViewports(1, &vp);
    g.ctx->RSSetState(g.raster);
    g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.ctx->IASetInputLayout(nullptr);
    g.ctx->VSSetShader(g.vs, nullptr, 0);
    g.ctx->PSSetShader(g.ps, nullptr, 0);
    ID3D11ShaderResourceView* srvs[7] = {g.vram.srv, g.cgram.srv, g.raw.srv, g.lines_srv, g.sprites_srv, g.list.srv, g.lut.srv};
    g.ctx->PSSetShaderResources(0, 7, srvs);
    g.ctx->PSSetConstantBuffers(0, 1, &g.params);
    g.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[7] = {};
    g.ctx->PSSetShaderResources(0, 7, none);
    ID3D11RenderTargetView* no_rtv = nullptr;
    g.ctx->OMSetRenderTargets(1, &no_rtv, nullptr);
    g.ctx1->SwapDeviceContextState(sdl_state, nullptr);
    if (sdl_state) sdl_state->Release();

    const float scale = dst.w / float(W);  // window pixels per picture pixel
    if (ext > 0 && C.wide.pillars && !sides) {
        // No design for this one: the picture on a blurred copy of itself.
        const SDL_FRect mid{float(ext * kScale), float(crop_y * kScale), float(256 * kScale), float(crop_h * kScale)};
        const SDL_FRect at{dst.x + ext * scale, dst.y, 256 * scale, dst.h};
        SDL_Rect clip{int(std::floor(dst.x)), int(std::floor(dst.y)), int(std::ceil(dst.w)), int(std::ceil(dst.h))};
        SDL_SetRenderClipRect(r, &clip);
        fill_.blurred(r, g.scene, mid, dst);
        SDL_SetRenderClipRect(r, nullptr);
        SDL_RenderTexture(r, g.scene, &mid, &at);
        draw_iris(r, dst, alpha, 0, ext, crop_y, crop_h);
        return;
    }
    const SDL_FRect src{0, float(crop_y * kScale), float(W * kScale), float(crop_h * kScale)};
    SDL_RenderTexture(r, g.scene, &src, &dst);
    // Out of reach: the sides of one-screen places, and past an auto-scroller's walls.
    const float bottom = dst.y + dst.h;
    if (sides) {
        SideFill::fade(r, dst.x, dst.x + ext * scale, dst.y, bottom, 0.7f);
        SideFill::fade(r, dst.x + dst.w, dst.x + (ext + 256) * scale, dst.y, bottom, 0.7f);
    } else if (wide && C.wide.walls) {
        const float l = float(ext + 8 - shift), rr = float(ext + 248 - shift);
        if (l > 0) SideFill::fade(r, dst.x, dst.x + l * scale, dst.y, bottom, 0.6f);
        if (rr < W) SideFill::fade(r, dst.x + dst.w, dst.x + rr * scale, dst.y, bottom, 0.6f);
    }
    draw_iris(r, dst, alpha, wide ? shift : 0, ext, crop_y, crop_h);
}

void EnhancedSnesView::draw_iris(SDL_Renderer* r, const SDL_FRect& out, double alpha, double shift, int ext, int crop_y, int crop_h) {
    const auto& I = cur_.iris;
    if (I.phase == 0 || crop_h <= 0) return;
    const bool same = have_ >= 2 && prev_.iris.phase == I.phase;
    const double from = same ? prev_.iris.t : I.phase == 1 ? 0.0 : 1.0;
    const double t = I.phase == 2 ? 1.0 : from + (I.t - from) * std::clamp(alpha, 0.0, 1.0);
    SDL_Rect whole{int(std::floor(out.x)), int(std::floor(out.y)), int(std::ceil(out.x + out.w)) - int(std::floor(out.x)), int(std::ceil(out.y + out.h)) - int(std::floor(out.y))};
    SDL_SetRenderClipRect(r, &whole);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    const double s = out.h / crop_h;
    const double cx = out.x + (I.x + ext - shift) * s, cy = out.y + (I.y - crop_y) * s;
    // To the farthest corner, and a little more; it slows down as it closes on him, and starts slowly as it opens.
    const double far_x = std::max(cx - out.x, out.x + out.w - cx), far_y = std::max(cy - out.y, out.y + out.h - cy);
    const double full = std::hypot(far_x, far_y) + 4;
    const double k = 1.0 - t, radius = t >= 1.0 ? 0.0 : full * k * k * (1.0 + 0.35 * t);
    if (radius < 0.75) {
        SDL_RenderFillRect(r, &out);
    } else if (radius < full) {
        // Two rings: a soft edge of about a pixel and a half, then black far past the corners.
        constexpr int kN = 180;
        std::vector<SDL_Vertex> v;
        std::vector<int> idx;
        const double rings[3] = {radius - 0.75, radius + 0.75, full * 2.5};
        for (int i = 0; i <= kN; ++i) {
            const double a = i * 2 * 3.14159265358979 / kN, c = std::cos(a), sn = std::sin(a);
            for (int q = 0; q < 3; ++q)
                v.push_back(SDL_Vertex{{float(cx + c * rings[q]), float(cy + sn * rings[q])}, {0, 0, 0, q ? 1.0f : 0.0f}, {0, 0}});
            if (i == kN) break;
            for (int q = 0; q < 2; ++q) {
                const int a0 = i * 3 + q, b0 = a0 + 3;
                idx.insert(idx.end(), {a0, a0 + 1, b0, b0, a0 + 1, b0 + 1});
            }
        }
        SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
    }
    SDL_SetRenderClipRect(r, nullptr);
}

}  // namespace smbg
