#pragma once
// Platform-independent engine: pixels -> line art shapes -> GD level string.
// Deliberately has no Geode includes so it can be tested on any computer.
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lineart {

/// One GD object: a rotated solid rectangle or ellipse, in working-image pixels (y points down).
struct Shape {
    float cx, cy;   // centre
    float w, h;     // size before rotation
    float angle;    // degrees, clockwise (same convention as GD)
    bool round = false;
    int color = -1; // index into Result::palette; -1 means a black line
    int order = 0;  // stacking order among colour fills
};

/// Decoded image. Frames are tightly packed RGBA, one after another.
struct Image {
    int width = 0, height = 0;
    std::shared_ptr<uint8_t> pixels;
    std::vector<int> delaysMs; // one entry per frame
    int frameCount() const { return static_cast<int>(delaysMs.size()); }
    uint8_t const* frame(int i) const {
        return pixels.get() + static_cast<size_t>(i) * width * height * 4;
    }
};

enum class Mode { Auto, Outlines, Ink };

struct Settings {
    int resolution = 160;       // longest side of the working image
    Mode mode = Mode::Auto;
    float sensitivity = 0.5f;   // 0..1, more = more edges (outline mode)
    float fill = 0.5f;          // 0..1, how much dark area gets filled solid (outline mode)
    float tolerance = 0.8f;     // how far (px) a segment may stray from the true line
    float lineWidth = 1.0f;     // thickness multiplier
    int maxObjects = 8000;      // resolution is lowered until the result fits
    int fps = 8;                // GIF playback rate
    int maxFrames = 32;         // GIF sampled frames
    bool background = true;     // white card behind the art
    bool circles = true;        // draw round blobs with one ball object
    bool colorFill = true;      // fill flat areas with their own colour
    int maxColors = 8;
};

struct Step {
    int frame;  // index into Result::frames
    int ticks;  // how many ticks it stays on screen
};

struct Result {
    int width = 0, height = 0;
    bool inkMode = false;
    bool background = true;
    std::vector<std::array<uint8_t, 3>> palette; // colours used by the fills
    int card = -1;                               // palette index of the backing card
    float tickSeconds = 0;
    std::vector<Shape> statics;              // never move
    std::vector<std::vector<Shape>> frames;  // moving layer of each unique frame
    std::vector<Step> steps;                 // empty for still images

    bool animated() const { return steps.size() > 1; }
    size_t objectCount() const;   // art + triggers + background
    int groupsNeeded() const;     // free group IDs required
};

struct Placement {
    float left = 0, top = 0;   // world position of the art's top-left corner
    float unit = 2.0f;         // world units per working pixel (30 = one block)
    int lineColor = 1010;      // 1010 = black
    int backColor = 1011;      // 1011 = white
    float parkOffset = 6000.f; // hidden frames wait at least this far above the art
    bool spread = false;       // true: each waiting frame gets its own grid slot
    std::vector<int> groups;   // at least Result::groupsNeeded() free IDs
    std::vector<int> channels; // one colour channel per Result::palette entry
};

/// Returns an empty string on success, otherwise an error message.
std::string loadImage(uint8_t const* data, size_t size, Image& out);

Result convert(Image const& image, Settings const& settings);

std::string makeLevelString(Result const& result, Placement const& place);

} // namespace lineart
