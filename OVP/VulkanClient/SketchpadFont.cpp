// Licensed under the MIT License
#include "SketchpadFont.h"
#include "Production/NativeGraphics.h"
#include "Production/ResourceResolver.h"
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string>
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

namespace {
bool LoadGlyph(FT_Face face, int ascent, char32_t cp, SketchpadFont::Glyph& glyph)
{
    if (FT_Load_Char(face, FT_ULong(cp), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP)) return false;
    const auto slot = face->glyph;
    glyph.advance = int(slot->advance.x / 64);
    // D3D9Text draws each quad with a one-texel margin before the
    // glyph and above the ascent (D3D9Text::Init / PrintSkp).
    glyph.left = slot->bitmap_left + 1;
    glyph.top = ascent - slot->bitmap_top + 1;
    const auto& bitmap = slot->bitmap;
    if (!bitmap.width || !bitmap.rows) return true;
    if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY) return false;
    glyph.ink.reset(SDL_CreateSurface(bitmap.width, bitmap.rows, SDL_PIXELFORMAT_RGBA32));
    if (!glyph.ink) return false;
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
    return true;
}
} // namespace

std::unique_ptr<SketchpadFont> SketchpadFont::Load(const char* family, int height, bool bold, bool italic, bool prop)
{
    if (!family || !height) return {};
    FT_Library library = SharedFreeType();
    if (!library) return {};

    std::string fontFile;
    int fontIndex = 0;
    if (!italic) {
        if (const auto* files = production::GetNativeRenderContext().programFiles) {
            const std::string rel = bold ? "Fonts/Lekton-Bold.ttf"
                : (prop ? "Fonts/Roboto-Medium.ttf" : "Fonts/Cousine-Regular.ttf");
            if (files->Contains(rel)) fontFile = files->Resolve(rel).string();
        }
    }

    // Bundled TTFs use cell-height REAL_DIM scaling matching NanoVG's nvgFontSize.
    const bool bundled = !fontFile.empty();
    if (fontFile.empty()) {
        if (!SDL_strcasecmp(family, "Sans")) family = "Arial";
        else if (!SDL_strcasecmp(family, "Serif")) family = "Times New Roman";
        else if (!SDL_strcasecmp(family, "Fixed")) family = "Liberation Mono";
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
        FcChar8* file = nullptr;
        if (!match || FcPatternGetString(match.get(), FC_FILE, 0, &file) != FcResultMatch) return {};
        FcPatternGetInteger(match.get(), FC_INDEX, 0, &fontIndex);
        fontFile = reinterpret_cast<const char*>(file);
    }

    FT_Face face;
    if (FT_New_Face(library, fontFile.c_str(), fontIndex, &face)) return {};
    std::unique_ptr<std::remove_pointer_t<FT_Face>, decltype(&FT_Done_Face)> owner(face, FT_Done_Face);
    // Positive GDI heights (and bundled TTFs matching NanoVG) specify the entire cell.
    FT_Size_RequestRec size{(bundled || height > 0) ? FT_SIZE_REQUEST_TYPE_REAL_DIM : FT_SIZE_REQUEST_TYPE_NOMINAL,
                            0, std::abs(long(height)) * 64, 0, 0};
    if (FT_Request_Size(face, &size)) return {};
    auto font = std::make_unique<SketchpadFont>();
    font->ascent = int(face->size->metrics.ascender / 64);
    for (unsigned c = 32; c <= 126; ++c) {
        if (!LoadGlyph(face, font->ascent, c, font->glyphs[c - 32])) return {};
    }
    for (char32_t cp = 0x00A0; cp <= 0x00FF; ++cp) {
        Glyph glyph;
        if (LoadGlyph(face, font->ascent, cp, glyph)) font->extra.emplace(cp, std::move(glyph));
    }
    for (char32_t cp : {U'\u0394', U'\u2022'}) {
        Glyph glyph;
        if (LoadGlyph(face, font->ascent, cp, glyph)) font->extra.emplace(cp, std::move(glyph));
    }
    return font;
}

} // namespace orbiter::vulkan
