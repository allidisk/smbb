#pragma once
// Independent music and sound effects for Super Mario World (M6; testable in Classic SMW with
// F7). The NES games' version is classic/sound_split.hpp.
//
// On the real hardware SMW's sound effects take over voices of the music (its sound driver
// gives an effect one of the eight DSP voices the song is using). Here two more Super NES
// sound chips (blargg's SPC700 + DSP, from game-music-emu) run beside bsnes's:
//  - whenever the game uploads to the sound chip (its driver, samples, a music bank: any port
//    write that isn't one of its per-frame commands), both voices take a full copy of the real
//    sound chip when that frame is done (registers, I/O, RAM, DSP), so they always run the same
//    driver with the same data. (Replaying the upload itself isn't reliable: the driver only
//    checks its ports on its timer ticks, and a voice's ticks needn't line up with the real
//    chip's, so it could miss the start of an upload.)
//  - the game's per-frame commands (games/smw/sound.cfg) are delivered at the same moments in
//    the frame: the music voice only gets the music command and the effects voice only the
//    sound-effect commands. The other commands read as "nothing".
// So the music voice never starts an effect, and its songs never give up a DSP voice. The real
// sound chip keeps running for the game (which reads its replies), it just isn't heard.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "runtime/snes/runner.hpp"

struct Snes_Spc;

namespace smbg {

struct SnesSoundSplitSpec {
    std::vector<uint32_t> music_commands, effect_commands;  // CPU PCs of the command writes
};
bool parse_snes_sound_split(const std::string& text, SnesSoundSplitSpec& out, std::string* error);
const SnesSoundSplitSpec* snes_sound_split_smw();

class SnesSoundSplit {
public:
    SnesSoundSplit();
    ~SnesSoundSplit();
    // `ipl`: the sound chip's 64-byte boot ROM.
    bool init(const SnesSoundSplitSpec& spec, const uint8_t* ipl);
    void reset();  // power-on, with the game

    // Whether a frame's port writes include an upload (then the voices need the real chip's
    // state after it: run_frame's `image`).
    bool uploads(const std::vector<rt816::ApuWrite>& writes) const;
    // One frame (bsnes's run from vertical blank to vertical blank) of port writes; appends the
    // two voices' sound, mixed, as 48 kHz stereo floats. `image`: the real sound chip after the
    // frame (rt816::spc_image), for frames with uploads.
    void run_frame(const std::vector<rt816::ApuWrite>& writes, const std::vector<uint8_t>* image, std::vector<float>& out);

    // Save states: the voices' bytes. Only ever loaded back into this same object (the sound
    // chips hold pointers into themselves).
    struct State {
        std::vector<uint8_t> voice[2];
        double debt = 0, phase = 0;
        std::vector<float> hist;
    };
    std::unique_ptr<State> save() const;
    // Debugging: a voice's sound RAM (64 KiB).
    const uint8_t* voice_ram(int i) const;
    static SnesSoundSplit* debug_instance;
    void load(const State& s);

private:
    bool is_music(uint32_t pc) const;
    void resample(const std::vector<float>& in, std::vector<float>& out);
    bool is_effect(uint32_t pc) const;

    SnesSoundSplitSpec spec_;
    std::unique_ptr<Snes_Spc> voice_[2];  // 0 music, 1 effects (fixed addresses, see State)
    std::vector<int16_t> buf_[2];
    double debt_ = 0;   // sound-chip clocks of frames not run yet
    int silent_clocks_ = 0;  // clocks of silence not made into samples yet (upload frames)
    double phase_ = 0;  // resampler position between input samples
    std::vector<float> hist_;  // the last input samples (stereo pairs) for the resampler
};

}  // namespace smbg
