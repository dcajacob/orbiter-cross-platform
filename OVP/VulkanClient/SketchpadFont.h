// Licensed under the MIT License
#pragma once

#include <SDL3/SDL.h>
#include <array>
#include <memory>
#include <unordered_map>

namespace orbiter::vulkan {

// FreeType glyph cache for the native Sketchpad. Offsets are relative to
// the top of the requested character cell, as in a top-aligned Windows font.
struct SketchpadFont {
    struct Glyph {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> ink{nullptr, SDL_DestroySurface};
        int left = 0, top = 0, advance = 0;
    };
    std::array<Glyph, 95> glyphs;
    std::unordered_map<char32_t, Glyph> extra;
    int ascent = 0;
    const Glyph& Get(char32_t cp) const {
        if (cp >= 32 && cp <= 126) return glyphs[cp - 32];
        if (const auto it = extra.find(cp); it != extra.end()) return it->second;
        return glyphs['?' - 32];
    }
    static std::unique_ptr<SketchpadFont> Load(const char* family, int height, bool bold, bool italic, bool prop = true);
};

} // namespace orbiter::vulkan
