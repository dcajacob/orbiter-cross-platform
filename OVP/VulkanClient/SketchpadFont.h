// Licensed under the MIT License
#pragma once

#include <SDL3/SDL.h>
#include <array>
#include <memory>

namespace orbiter::vulkan {

// Proportional ASCII glyphs for the native Sketchpad. Offsets are relative to
// the top of the requested character cell, as in a top-aligned Windows font.
struct SketchpadFont {
    struct Glyph {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> ink{nullptr, SDL_DestroySurface};
        int left = 0, top = 0, advance = 0;
    };
    std::array<Glyph, 95> glyphs;
    int ascent = 0;
    const Glyph& Get(unsigned char c) const { return glyphs[(c >= 32 && c <= 126 ? c : '?') - 32]; }
    static std::unique_ptr<SketchpadFont> Load(const char* family, int height, bool bold, bool italic);
};

} // namespace orbiter::vulkan
