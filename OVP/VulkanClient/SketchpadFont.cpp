// Licensed under the MIT License
#include "SketchpadFont.h"
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <type_traits>

namespace orbiter::vulkan {

namespace {
FT_Library SharedFreeType()
{
    static std::once_flag once;
    static FT_Library library = nullptr;
    std::call_once(once, [] {
        FcInit();
        if (FT_Init_FreeType(&library)) {
            library = nullptr;
            return;
        }
        std::atexit([] {
            if (library) {
                FT_Done_FreeType(library);
                library = nullptr;
            }
        });
    });
    return library;
}
} // namespace

std::unique_ptr<SketchpadFont> SketchpadFont::Load(const char* family, int height, bool bold, bool italic)
{
    if (!family || !height) return {};
    FT_Library library = SharedFreeType();
    if (!library) return {};
    if (!SDL_strcasecmp(family, "Sans")) family = "Arial";
    else if (!SDL_strcasecmp(family, "Serif")) family = "Times New Roman";
    else if (*family == '*') ++family;
    using Pattern = std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)>;
    Pattern request(FcPatternCreate(), FcPatternDestroy);
    if (!request) return {};
    FcPatternAddString(request.get(), FC_FAMILY, reinterpret_cast<const FcChar8*>(family));
    FcPatternAddInteger(request.get(), FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(request.get(), FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcConfigSubstitute(nullptr, request.get(), FcMatchPattern);
    FcDefaultSubstitute(request.get());
    FcResult result;
    Pattern match(FcFontMatch(nullptr, request.get(), &result), FcPatternDestroy);
    FcChar8* file;
    if (!match || FcPatternGetString(match.get(), FC_FILE, 0, &file) != FcResultMatch) return {};
    int index = 0;
    FcPatternGetInteger(match.get(), FC_INDEX, 0, &index);

    FT_Face face;
    if (FT_New_Face(library, reinterpret_cast<const char*>(file), index, &face)) return {};
    std::unique_ptr<std::remove_pointer_t<FT_Face>, decltype(&FT_Done_Face)> owner(face, FT_Done_Face);
    // Positive GDI heights specify the entire cell. Negative heights specify the em.
    FT_Size_RequestRec size{height > 0 ? FT_SIZE_REQUEST_TYPE_REAL_DIM : FT_SIZE_REQUEST_TYPE_NOMINAL,
                            0, std::abs(long(height)) * 64, 0, 0};
    if (FT_Request_Size(face, &size)) return {};
    auto font = std::make_unique<SketchpadFont>();
    font->ascent = int(face->size->metrics.ascender / 64);
    for (unsigned c = 32; c <= 126; ++c) {
        if (FT_Load_Char(face, c, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP)) return {};
        const auto slot = face->glyph;
        auto& glyph = font->glyphs[c - 32];
        glyph.advance = int(slot->advance.x / 64);
        // D3D9Text draws each quad with a one-texel margin before the
        // glyph and above the ascent (D3D9Text::Init / PrintSkp).
        glyph.left = slot->bitmap_left + 1;
        glyph.top = font->ascent - slot->bitmap_top + 1;
        const auto& bitmap = slot->bitmap;
        if (!bitmap.width || !bitmap.rows) continue;
        if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) return {};
        glyph.ink.reset(SDL_CreateSurface(bitmap.width, bitmap.rows, SDL_PIXELFORMAT_RGBA32));
        if (!glyph.ink) return {};
        for (unsigned y = 0; y < bitmap.rows; ++y) {
            auto* dst = static_cast<Uint8*>(glyph.ink->pixels) + y * glyph.ink->pitch;
            const int srcRow = bitmap.pitch >= 0 ? int(y) : int(bitmap.rows - 1 - y);
            const auto* src = bitmap.buffer + srcRow * std::abs(bitmap.pitch);
            for (unsigned x = 0; x < bitmap.width; ++x, dst += 4) {
                dst[0] = dst[1] = dst[2] = 255;
                dst[3] = src[x];
            }
        }
        SDL_SetSurfaceBlendMode(glyph.ink.get(), SDL_BLENDMODE_BLEND);
    }
    return font;
}

} // namespace orbiter::vulkan
