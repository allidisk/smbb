#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace smbg::nes {

class Mapper;

// Widescreen (M7): what a game's patch layer says about the frame beyond the PPU's 256 px.
// The patch fills it while the game builds its sprite buffer; it travels with the OAM (set
// before the game's sprite DMA, taken with the OAM at the start of the frame drawn from it).
struct WideInfo {
    bool valid = false;
    std::array<int16_t, 64> x{};  // each sprite's x in the wide picture (0 = the original left edge)
    // Each sprite's y there: the OAM's, except sprites the game hid only because they were
    // past the original screen's edge (shown again in the extension).
    std::array<uint8_t, 64> y{};
    // Where the area begins, in original-screen x (0 = its left edge; kNone: further left than
    // any extension). Left of it there's no level: the extension repeats the area's first 16 px
    // (ground and sky continue) instead.
    static constexpr int16_t kNone = -32768;
    int16_t area_start = kNone;
    // ... which 16-line rows of that first column are terrain (bit k: lines 16k-16k+15). Only
    // those repeat; scenery like hills would repeat as a row of teeth, so it's left out.
    uint16_t start_terrain = 0;
    // A hard left boundary, in original-screen x (SMB1 never scrolls back: Mario can't go left
    // of the original screen). Left of it the picture is dimmed, so it's clear he can't go there.
    int16_t wall_left = kNone;
    int16_t wall_right = kNone;  // the same on the right (SMB3's auto-scrollers)
    uint64_t hud = 0;  // a bit per sprite that is part of a status display: it stays put when the view shifts
    uint8_t hud_top = 0;  // lines from the top that are a status bar: their extensions are backdrop
    std::array<uint8_t, 64> fade{};  // how see-through each sprite is (0: solid; 255: not there): something fading in
    // A steady drawing order, for games that hand objects different sprites every frame (SMB2: so
    // overlapping objects swap which is in front each frame). If ranked: lower ranks are in front,
    // then lower sprite numbers.
    bool ranked = false;
    std::array<uint8_t, 64> rank{};
};

// Widescreen, for games that keep the whole level in memory (SMB3): the background around the
// screen, from the level itself. Filled in after the frame (classic/widescreen.hpp).
struct WideBg {
    bool valid = false;
    bool pillars = false;  // this game has no wide picture right now (map, vertical levels): the sides are filled
    // ... with this 16x16 pattern (upper left, lower left, upper right, lower right tiles, and
    // its palette), on lines up to side_end, if side_end isn't 0 (else a blurred copy).
    int side_end = 0, side_top = 0;
    // Or (one-screen rooms), on lines up to rows_end: each 16-line row of the level on each side
    // (left, right): its last 8, 16 or 32 px repeat, or (0) what touches the edge is mirrored, up
    // to the first empty tile.
    int rows_end = 0;
    std::array<std::array<uint8_t, 27>, 2> row_repeat{};
    // ... or, instead of that mirroring: which 8-px columns from the edge (a bit each) are mirrored,
    // for each 8-px row of the level: scenery is, whole.
    bool mirror_on = false;
    std::array<std::array<uint32_t, 54>, 2> mirror{};
    std::array<uint8_t, 4> side_tile{};
    uint8_t side_pal = 0;
    int chr = -1;          // which of the frame's pattern tables the level around the screen uses (-1: each line's)
    int side_line = 100;  // the line whose palette and tiles it uses
    int level_x = 0;       // level x at the screen's left edge
    int level_w = 0;       // the level's width: the view stays inside it
    int line_end = 0;      // lines 0 to line_end - 1 are the playfield
    int hud_line = 240;    // the status bar's first line; lines in between scroll on their own (water
                           // and the like), 256 px wide in memory: they repeat to the sides
    int col0 = 0, cols = 0;  // 8-px level columns covered (col0 may be negative: none there)
    static constexpr int kRows = 54;
    std::vector<uint8_t> tile, pal;  // cols x kRows
    // Level x of the picture's left edge for `ext` more pixels on each side: centred on the
    // screen, but never past the level's ends.
    int view_left(int ext) const {
        const int w = 256 + 2 * ext, left = level_x - ext;
        if (level_w < w) return left;
        return left < 0 ? 0 : left > level_w - w ? level_w - w : left;
    }
    int shift(int ext) const { return valid ? view_left(ext) - (level_x - ext) : 0; }
};

// A pose of the player's that isn't in the game (ability backports; app/poses.hpp): the renderer
// draws it over the player's sprites. Travels with the OAM, like WideInfo.
struct PoseInfo {
    uint8_t id = 0;    // 0: none
    uint8_t slot = 0;  // the first of his 8 sprites (2 across, 4 down)
    bool big = false, mirror = false;
    uint8_t frame = 0;    // (carrying) which of the game's own frames he's in: 0 standing, 1-3 walking, 4 another (a jump, ...)
    bool moving = false;  // (carrying) his legs are moving: only a pose that leaves them out fits
};

// What the PPU used to draw one frame, for re-rendering it outside the PPU (the enhanced
// renderer: interpolation at high refresh rates, and later widescreen). Per scanline: the
// scroll it started from and the registers and CHR banks in effect; per frame: OAM, palette
// and nametables. Mid-line changes (rare) aren't captured.
struct FrameCapture {
    struct Line {
        uint16_t v = 0;      // loopy v when the line's first tile was fetched
        uint8_t fine_x = 0;  // at the line's first pixel
        uint8_t ctrl = 0, mask = 0;
        uint8_t chr = 0;     // index into chr
        uint8_t off_color = 0;  // rendering off: the color shown (backdrop, or palette entry at v)
        // Raw: the line can't be rebuilt from this description (rendering off, or a PPU
        // register written while it was being drawn, e.g. a status-bar split). Its pixels
        // are then copied from the PPU (`raw_pixels`), and it's never interpolated.
        bool raw = false;
        uint16_t raw_index = 0;  // into raw_pixels
        std::array<uint8_t, 32> palette{};  // at the line's first pixel (games change it mid-frame)
    };
    std::array<Line, 240> lines{};
    std::array<uint8_t, 256> oam{};
    std::array<uint8_t, 32> palette{};
    std::array<uint8_t, 0x1000> nt{};  // the 4 logical nametables, mirroring resolved
    std::vector<std::array<uint8_t, 0x2000>> chr;  // pattern tables as seen by each line
    std::vector<std::array<uint16_t, 256>> raw_pixels;  // the PPU's own pixels of raw lines
    uint64_t frame = 0;
    PoseInfo pose;
    WideInfo wide;  // (widescreen) from the game's patch layer; invalid without one
    // Sprites the patch layer adds to the picture (checkpoint flags, scenery left of a place's start): 8x8 tiles at a place on the
    // original screen (x may be outside it), drawn behind the game's own.
    struct Extra {
        int16_t x = 0, y = 0;
        uint8_t tile = 0, palette = 0;
        bool bg = false, dim = false;  // a background tile and palette; drawn darker
        uint8_t cloud = 0;  // not a tile: an 8x8 part (0-3) of a cloud's frame (0-3), 1 + frame * 4 + part
        uint8_t flag = 0;   // not a tile: an 8x8 part (0-14, 3 a row) of a checkpoint flag, 1 + part; `tile`: its frame, `palette`: which flag
    };
    static constexpr int kExtras = 96;
    std::array<Extra, kExtras> extra{};
    int extra_count = 0;
    // A smooth circle instead of the game's own effect as a level is entered (SMB3's closing box): it
    // closes over the last picture before it (`closing`), or the picture is black, or it opens.
    struct Iris {
        uint8_t phase = 0;   // 0 none, 1 closing, 2 black, 3 opening
        float t = 0;         // 0 (all of the picture) to 1 (none)
        int16_t x = 128, y = 112;  // its centre, on the original screen
    };
    Iris iris;
    WideBg bg;      // (widescreen) the level around the screen; invalid for games drawn from their nametables

    // A sprite's position, in the wide picture when the frame has a patch layer's WideInfo
    // and `wide` is asked for (otherwise OAM's).
    int sprite_x(int i, bool use_wide) const { return use_wide && wide.valid ? wide.x[size_t(i)] : oam[size_t(i * 4 + 3)]; }
    int sprite_y(int i, bool use_wide) const { return use_wide && wide.valid ? wide.y[size_t(i)] : oam[size_t(i * 4)]; }
};

// Ricoh 2C02 PPU, stepped one dot at a time. Background and sprite fetches happen
// on the real dots through the mapper, so mapper IRQ counters (MMC3) see the same
// address-line activity as hardware.
class Ppu {
public:
    static constexpr int kWidth = 256, kHeight = 240;

    void attach(Mapper* m) { mapper_ = m; }
    void power();
    void reset();
    void step();  // one dot

    uint8_t read_reg(uint16_t addr);
    void write_reg(uint16_t addr, uint8_t v);

    bool nmi_line() const { return (ctrl_ & 0x80) && (status_ & 0x80); }

    // Output: 6-bit palette index | emphasis bits << 6, one per pixel.
    const uint16_t* frame() const { return frame_.data(); }
    // States without the picture (rewind, the sound voices): most of a state's size, and the
    // next frame draws it again. Loading one keeps the picture that is there.
    void drop_frame() { std::vector<uint16_t>().swap(frame_); }
    void load_from(const Ppu& s) {
        if (!s.frame_.empty()) {
            *this = s;
            return;
        }
        std::vector<uint16_t> keep = std::move(frame_);
        *this = s;
        frame_ = std::move(keep);
        if (frame_.size() != size_t(kWidth) * kHeight) frame_.assign(size_t(kWidth) * kHeight, 0x0F);
    }
    bool take_frame_ready() {
        const bool r = frame_ready_;
        frame_ready_ = false;
        return r;
    }

    int scanline() const { return scanline_; }
    int dot() const { return dot_; }
    uint64_t frame_count() const { return frame_count_; }
    uint64_t total_dots() const { return total_dots_; }
    const uint64_t* total_dots_ptr() const { return &total_dots_; }
    bool rendering() const { return mask_ & 0x18; }

    // Frame capture (enhanced renderer): when set, the PPU fills `capturing` during each
    // frame and copies it to `*capture` when the frame is done. Costs nothing when null.
    FrameCapture* capture = nullptr;

    // Options (enhanced modes only; Classic leaves these off)
    bool no_sprite_limit = false;
    // Widescreen: the patch layer's description of the sprites about to be copied into OAM
    // (see WideInfo); taken into the capture with the OAM.
    WideInfo wide;
    PoseInfo pose;  // likewise
    // The patch layer's working state while the game builds its next sprite buffer (here so
    // save states, rewind and run-ahead carry it; classic/widescreen.cpp).
    struct WideScratch {
        std::array<int16_t, 64> x{};       // each buffer sprite's wide x, as last written
        std::array<uint8_t, 64> drawn_y{};  // its last y on screen this frame (before any hiding)
        uint64_t drawn = 0;                 // sprites with a drawn_y this frame
        std::array<int16_t, 8> rel16{};     // the game's object-to-screen positions this frame, in full
        std::array<uint8_t, 8> rel8{};      // ... and as the game has them (8 bits)
        uint8_t rel_set = 0, rel_last = 0;  // which are set; the latest
        uint16_t last_addr = 0;             // the previous buffer write (memory clears write runs of one value)
        uint8_t last_v = 0;
        // (SMB3) spawning: this call tests a column at the view's edge (not the game's own); the
        // columns tested so far on each side; removal: what's left to add to a bound's high byte.
        uint8_t view_pass = 0, swept_valid = 0;
        int16_t swept_right = 0, swept_left = 0;
        int8_t bound_hi = 0;
        // (SMB3) projectiles: each slot's level x (the game keeps 8 bits), the slot being handled
        // (-1: none), and where a cannon outside the original screen just fired from.
        std::array<int16_t, 8> proj_x{};
        std::array<uint8_t, 8> proj_id{};
        int8_t proj_slot = -1;              // (-2: one of Mario's, bursting at an edge)
        std::array<int32_t, 2> ball_x{};    // (SMB3) Mario's two projectiles: level x (the game keeps 8 bits), and which are known
        uint8_t ball_on = 0;
        int16_t fire_x = -1;
        uint8_t vis_kept = 0, vis_slot = 0xFF;  // an object's SprHVis put aside while it decides to fire
        uint64_t hud = 0;                   // (SMB2) the life meter's sprites; the next x written is one (Lost Levels: is a leaf's)
        uint8_t hud_next = 0;
        // (SMB2) fading in what the level brings in where it can be seen: each buffer sprite's
        // object (0xFF: none), each object's frames of fade left, and frames since the area began.
        std::array<uint8_t, 64> owner{};
        std::array<uint8_t, 9> fade_in{};
        uint8_t area_frames = 0;
        uint8_t spawn_moved = 0;            // (SMB1) how far the spawn test's edge is moved out right now
        // (SMB1) the simulation over the whole wide picture:
        uint8_t view_ext = 71;              // the picture's extension: how far past the original screen the player may go
        int32_t area_left = -1;             // level x where the area was entered (nothing is loaded left of it; -1: not known)
        uint8_t shifted = 0;                // the area's first screen was moved right (see smb1::hook): 1 loading, 2 done
        uint8_t edges = 0;                  // the game's screen edges are swapped for wider ones: 1 for an object, 2 for the player
        std::array<uint8_t, 4> edge_save{};
        std::array<int32_t, 24> box_l{}, box_r{};  // objects' hit boxes, in level x
        uint32_t box_ok = 0;
        uint8_t core_on = 0, core_x = 0, core_y = 0;  // a collision test is running with boxes moved side by side
        std::array<uint8_t, 4> core_save{};
        uint8_t frozen = 0;                 // a bit per enemy slot: waits for the level under it to be loaded
        std::array<int16_t, 8> float_x{};   // each score popping up: its place on the screen, in full
        int32_t climb_x = 0;                // the player's level x as he took hold of a vine
        uint8_t skip_on = 0;                // the test for passed-by enemies has the first screen's edge
        std::array<uint8_t, 2> skip_save{};
        uint8_t group = 0;                  // the size of the enemy group being made
        // Enemies of a group that found no free slot yet: they come as soon as one is free, if
        // where they stand is still out of sight (x 0: none).
        struct Waiting {
            int32_t x = 0;
            uint8_t id = 0, y = 0;
        };
        std::array<Waiting, 4> waiting{};
    };
    WideScratch wide_scratch;
    // The circle's progress (classic/widescreen.cpp, nes_iris_fill): its phase, frames in it, centre.
    struct IrisState {
        uint8_t phase = 0, count = 0, lit = 0;
        int16_t x = 128, y = 112;
    };
    IrisState iris_state;
    // The ability backports' state (here for the same reason; classic/abilities.hpp).
    struct AbilityState {
        uint8_t mask = 0, spin_held = 0;  // this frame's input: the abilities that are on, the spin button
        uint8_t prev = 0, spin_prev = 0;  // the last frame's buttons
        uint8_t spin = 0;                 // spin jumping
        uint8_t pound = 0, timer = 0;     // ground pound: 1 hanging, 2 falling, 3 landed
        uint8_t slide = 0, wall = 0, coyote = 0;  // sliding down a wall (1 right, 2 left); the last one, and how long a jump still counts
        uint8_t lock = 0, lock_dir = 0;   // after a wall jump: frames the direction is held
        uint8_t broke = 0;                // landing just broke a brick
        uint8_t bounced = 0, injury = 0;  // bounced off something spiky (2: the game's injury check is being skipped)
        uint8_t sfx = 0;                  // sounds from outside the game to start this frame (bit 0: spin jump, 1: spin kill, 2: checkpoint)
        uint8_t sfx_done = 0;             // ... (testing) the last frame's
        uint8_t own_sfx = 0;              // which of them there are (else the game's own stand in)
        struct Cloud {                    // where an enemy just vanished
            int32_t x = 0;                // level x
            int16_t y = 0;                // (SMB3: level y; SMB1: on the screen)
            uint8_t age = 0;              // (0: none)
        };
        std::array<Cloud, 4> clouds{};
        uint8_t spin_new = 0;             // the spin jump starts this frame
        uint8_t kill = 0;                 // the object being spun onto, + 1 (SMB3)
        uint8_t lit = 0;                  // the checkpoint: 0 not known, 1 ahead, 2 passed
        uint8_t bump = 0, bump_row = 0, bump_col = 0;  // pounding a block that holds something: 1 wanted, 2 happening now
        uint8_t below = 0;                // ... the power-up from it is falling
        uint8_t mirror = 0;               // a bit per bouncing block: it bounces down
        uint8_t step = 0;                 // a hit is taking one power-up step
        uint8_t gfx = 0, face = 0, crouch = 0;  // put aside while the player is drawn in a pose
        uint8_t area = 0;                 // the area that was loaded (SMB1: its pointer | $80)
        uint8_t carry = 0;                // the carried shell's slot + 1
        std::array<uint8_t, 9> grace{};   // frames a slot doesn't collide with the player
        uint8_t rise = 0;                 // the checkpoint's flag goes up: frames so far
        // (SMB3) the checkpoint each player reached (its number, 0: none); the one the level being
        // loaded starts from; the area that was loaded (its layout's address).
        std::array<uint8_t, 2> reached{};
        uint8_t start_at = 0;
        uint16_t layout = 0;
    };
    AbilityState ability;

private:
    uint8_t bus_read(uint16_t addr);
    void bus_write(uint16_t addr, uint8_t v);
    uint8_t palette_read(uint16_t addr) const;
    void palette_write(uint16_t addr, uint8_t v);

    void increment_x();
    void increment_y();
    void copy_x() { v_ = uint16_t((v_ & ~0x041F) | (t_ & 0x041F)); }
    void copy_y() { v_ = uint16_t((v_ & ~0x7BE0) | (t_ & 0x7BE0)); }
    void load_bg_shifters();
    void fetch_bg(int dot);
    void evaluate_sprites();
    void fetch_sprite_slot(int slot, int phase);
    void render_pixel();

    Mapper* mapper_ = nullptr;

    // Registers
    uint8_t ctrl_ = 0, mask_ = 0, status_ = 0, oam_addr_ = 0;
    uint16_t v_ = 0, t_ = 0;
    uint8_t fine_x_ = 0;
    bool w_ = false;
    uint8_t read_buffer_ = 0;
    uint8_t io_latch_ = 0;

    // Memory
    std::array<uint8_t, 256> oam_{};
    std::array<uint8_t, 32> palette_{};

    // Background pipeline
    uint16_t fetch_addr_ = 0;
    uint8_t nt_ = 0, at_ = 0, bg_lo_ = 0, bg_hi_ = 0;
    uint16_t sh_lo_ = 0, sh_hi_ = 0, sh_at_lo_ = 0, sh_at_hi_ = 0;

    // Sprites: secondary OAM (evaluated at dot 257) and the fetched set.
    std::array<uint8_t, 64 * 4> sec_oam_{};  // room for 64 when the sprite limit is off
    int sec_count_ = 0;
    bool sec_has_zero_ = false;
    struct Sprite {
        uint8_t lo, hi, attr, x;
    };
    std::array<Sprite, 64> cur_{};  // sprites for the line being drawn (refilled at dots 257-320)
    int cur_count_ = 0;
    bool cur_zero_ = false;

    // Timing
    int scanline_ = 261, dot_ = 0;
    bool odd_frame_ = false;
    bool frame_ready_ = false;
    bool suppress_vbl_ = false;
    bool rendering_prev_ = false;
    uint64_t frame_count_ = 0, total_dots_ = 0;

    std::vector<uint16_t> frame_ = std::vector<uint16_t>(size_t(kWidth) * kHeight, 0x0F);
    // Frame capture (see FrameCapture)
    void capture_line_setup(int next_line);
    FrameCapture capturing_;
    uint64_t capture_key_ = ~0ull;
    bool capture_prefetched_ = true;  // rendering was on for the last tile prefetch (dots 321-336)
};

}  // namespace smbg::nes
