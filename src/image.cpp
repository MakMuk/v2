#include "lineart.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC // the game may link its own copy; keep ours private
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "vendor/stb_image.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#include <climits>
#include <cstring>

namespace lineart {
namespace {

/// Counts GIF frames without decoding, so a huge GIF can't exhaust memory.
size_t countGifFrames(uint8_t const* d, size_t n) {
    size_t i = 13, frames = 0;
    auto table = [](uint8_t packed) -> size_t { return packed & 0x80 ? 3u * (2u << (packed & 7)) : 0; };
    auto skipBlocks = [&] {
        while (i < n && d[i]) i += d[i] + 1;
        i++;
    };
    if (n < 13) return 0;
    i += table(d[10]);
    while (i < n) {
        uint8_t tag = d[i++];
        if (tag == 0x21) { // extension
            i++;
            skipBlocks();
        } else if (tag == 0x2C && i + 9 < n) { // image
            i += 9 + table(d[i + 8]) + 1;
            skipBlocks();
            frames++;
        } else break;
    }
    return frames;
}

} // namespace

std::string loadImage(uint8_t const* data, size_t size, Image& out) {
    if (size < 8 || size > INT_MAX) return "Not a supported image file.";
    int len = static_cast<int>(size), w = 0, h = 0, comp = 0, frames = 1;
    if (!stbi_info_from_memory(data, len, &w, &h, &comp))
        return "Unsupported image. Use PNG, JPG, BMP or GIF.";
    bool gif = std::memcmp(data, "GIF8", 4) == 0;
    size_t count = gif ? countGifFrames(data, size) : 1;
    // 384 MB of decoded pixels is about the most a phone can be trusted with
    if (w <= 0 || h <= 0 || !count || static_cast<double>(w) * h * 4 * count > 384e6)
        return "Image is too large. Shrink it or cut some GIF frames first.";

    int* delays = nullptr;
    uint8_t* px = gif ? stbi_load_gif_from_memory(data, len, &delays, &w, &h, &frames, &comp, 4)
                      : stbi_load_from_memory(data, len, &w, &h, &comp, 4);
    if (!px) return "Could not decode the image.";
    out.width = w, out.height = h;
    out.pixels = std::shared_ptr<uint8_t>(px, [](uint8_t* p) { stbi_image_free(p); });
    if (delays) out.delaysMs.assign(delays, delays + frames);
    else out.delaysMs.assign(1, 0);
    stbi_image_free(delays);
    return "";
}

} // namespace lineart
