#pragma once
#include <cstddef>
#include <deque>
#include <memory>

#include "classic/core.hpp"

namespace smbg {

// Rewind (M6): snapshots of the machine every few frames, kept within a memory budget (the
// oldest go first). Each one is tagged with how many frames the input recording had when it
// was taken, so stepping back can cut the recording to match: the recording stays one
// continuous run from power-on, as with quick saves.
class Rewinder {
public:
    // Takes a snapshot every `every` frames, keeping at most `budget` bytes of them.
    void configure(int every, size_t budget) {
        every_ = every < 1 ? 1 : every;
        budget_ = budget;
    }
    void clear() {
        ring_.clear();
        bytes_ = 0;
        count_ = 0;
    }
    // Call before running each frame, with the recording's length then. False if the core
    // can't take snapshots.
    bool before_frame(ClassicCore& core, size_t movie_frames) {
        if (count_++ % every_ != 0) return true;
        std::unique_ptr<ClassicCore::Snapshot> s = core.snapshot();
        if (!s) return false;
        bytes_ += s->bytes();
        ring_.push_back(Entry{movie_frames, std::move(s)});
        while (bytes_ > budget_ && ring_.size() > 1) {
            bytes_ -= ring_.front().snap->bytes();
            ring_.pop_front();
        }
        return true;
    }
    // Goes back to the newest snapshot and drops it. Returns false when there is none left;
    // otherwise *movie_frames is the recording's length at that moment.
    bool step_back(ClassicCore& core, size_t* movie_frames) {
        while (!ring_.empty()) {
            Entry e = std::move(ring_.back());
            ring_.pop_back();
            bytes_ -= e.snap->bytes();
            count_ = 1;  // the next snapshot comes `every` frames after this point
            if (core.restore(*e.snap)) {
                *movie_frames = e.movie_frames;
                return true;
            }
        }
        return false;
    }
    bool empty() const { return ring_.empty(); }
    size_t bytes() const { return bytes_; }
    size_t count() const { return ring_.size(); }

private:
    struct Entry {
        size_t movie_frames = 0;
        std::unique_ptr<ClassicCore::Snapshot> snap;
    };
    std::deque<Entry> ring_;
    size_t bytes_ = 0, budget_ = size_t(256) << 20;
    int every_ = 2, count_ = 0;
};

}  // namespace smbg
