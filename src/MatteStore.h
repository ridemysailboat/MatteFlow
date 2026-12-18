// MatteFlow: finds mattes in the library and keeps decoded frames in memory.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mf {

// One decoded matte frame: 16-bit grey, top-down rows.
struct MatteFrame {
    std::string key;            // unique per file + modification time (also the GPU cache key)
    int w = 0, h = 0;
    std::vector<uint16_t> px;
};

struct MatteInfo {
    bool found = false;
    bool isSeq = false;
    std::string id;             // what the user picked (folder or file name in the library)
    std::string name;           // display name
    std::vector<std::string> files;  // UTF-8 paths; 1 for a still, N frames for an animated matte
};

// Library folder, same rules as the browser:
//   MATTEFLOW_LIBRARY env var > first line of <config>/MatteFlow/library.txt > Documents/MatteFlow/Mattes
std::string libraryPath();

// Resolve an id (library folder/file name, or an absolute path). Cached for a couple of seconds.
MatteInfo resolveMatte(const std::string& id);

// Decode a frame (cached, LRU, ~1 GB). Returns nullptr if the file can't be read.
std::shared_ptr<const MatteFrame> loadFrame(const std::string& path);

// Animated mattes normally go black -> white. Returns true for one that goes white -> black,
// so the plugin can flip it and the transition still starts on clip A.
bool sequenceStartsWhite(const MatteInfo& info);

// The part of an animated matte that actually moves: many matte clips hold a still frame for a while
// at the start and/or end. Returns [first, last] frame indexes, keeping one held frame at each end
// (so the transition still starts and ends on the held look). Identical frames are found by
// comparing the frame files, so this is cheap and changes nothing on disk. Cached.
struct FrameRange { size_t first = 0, last = 0; };
FrameRange activeFrames(const MatteInfo& info);

// How an animated matte is played across a transition.
//   first..last : the frames to stretch over the transition (play from first to last)
//   startsWhite : the used part runs white -> black, so it's flipped to still start on clip A
//   roundTrip   : the matte goes to full and comes back (a cover-and-reveal overlay); with stopAtPeak
//                 the plan ends at the first frame of the peak, so the transition ends on clip B
// trimHolds skips held still frames at both ends (see activeFrames). Cached.
struct SeqPlan {
    size_t first = 0, last = 0;
    size_t fullLast = 0;      // last frame before stopping at the peak (for reporting)
    bool startsWhite = false;
    bool roundTrip = false;
};
SeqPlan sequencePlan(const MatteInfo& info, bool trimHolds, bool stopAtPeak);

// Average value (0..1) of one matte frame. Cached.
double frameMean(const std::string& path);

// A plain left-to-right gradient used when the chosen matte can't be found.
std::shared_ptr<const MatteFrame> fallbackFrame();

// Folder the plugin binary lives in (to find the browser app).
std::string pluginDirectory();

// Diagnostics: on when <config>/MatteFlow/debug.txt exists (%APPDATA%\MatteFlow on Windows).
// debugLog appends a line to debug.log in the same folder (capped at about 2 MB).
bool debugEnabled();
void debugLog(const std::string& line);

} // namespace mf
