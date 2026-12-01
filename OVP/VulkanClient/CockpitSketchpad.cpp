// Licensed under the MIT License
#include "CockpitSketchpad.h"
#include "CockpitFontData.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace orbiter::vulkan {
namespace {
std::vector<char32_t> DecodeUtf8(const std::string& text)
{
    std::vector<char32_t> out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char b0 = static_cast<unsigned char>(text[i]);
        if (b0 < 0x80) {
            out.push_back(b0);
            ++i;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < text.size() && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80) {
            out.push_back((char32_t(b0 & 0x1F) << 6) | char32_t(text[i + 1] & 0x3F));
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < text.size()
            && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80
            && (static_cast<unsigned char>(text[i + 2]) & 0xC0) == 0x80) {
            out.push_back((char32_t(b0 & 0x0F) << 12) | (char32_t(text[i + 1] & 0x3F) << 6) | char32_t(text[i + 2] & 0x3F));
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < text.size()
            && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80
            && (static_cast<unsigned char>(text[i + 2]) & 0xC0) == 0x80
            && (static_cast<unsigned char>(text[i + 3]) & 0xC0) == 0x80) {
            out.push_back((char32_t(b0 & 0x07) << 18) | (char32_t(text[i + 1] & 0x3F) << 12)
                | (char32_t(text[i + 2] & 0x3F) << 6) | char32_t(text[i + 3] & 0x3F));
            i += 4;
        } else {
            out.push_back(char32_t(b0));
            ++i;
        }
    }
    return out;
}

void BlitRotatedPremultiplied(SDL_Surface* src, SDL_Surface* dst, int anchorX, int anchorY,
    int originX, int originY, int ax, int ay, int deg10)
{
    if (!src || !dst) return;
    if (SDL_MUSTLOCK(src)) SDL_LockSurface(src);
    if (SDL_MUSTLOCK(dst)) SDL_LockSurface(dst);
    const auto blendPixel = [&](int sx, int sy, int dx, int dy) {
        if (dx < 0 || dy < 0 || dx >= dst->w || dy >= dst->h) return;
        const auto* sp = static_cast<const Uint8*>(src->pixels) + sy * src->pitch + sx * 4;
        const Uint8 sa = sp[3];
        if (sa == 0) return;
        auto* dp = static_cast<Uint8*>(dst->pixels) + dy * dst->pitch + dx * 4;
        if (sa == 255) {
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255;
            return;
        }
        const unsigned inv = 255u - sa;
        dp[0] = Uint8(std::min<unsigned>(255, unsigned(sp[0]) + (unsigned(dp[0]) * inv + 127u) / 255u));
        dp[1] = Uint8(std::min<unsigned>(255, unsigned(sp[1]) + (unsigned(dp[1]) * inv + 127u) / 255u));
        dp[2] = Uint8(std::min<unsigned>(255, unsigned(sp[2]) + (unsigned(dp[2]) * inv + 127u) / 255u));
        dp[3] = Uint8(std::min<unsigned>(255, unsigned(sa)    + (unsigned(dp[3]) * inv + 127u) / 255u));
    };

    if (deg10 == 900 || deg10 == 1800 || deg10 == 2700) {
        for (int sy = 0; sy < src->h; ++sy) {
            const int ly = (sy - originY) + ay;
            for (int sx = 0; sx < src->w; ++sx) {
                const int lx = (sx - originX) + ax;
                int dx = anchorX, dy = anchorY;
                if (deg10 == 900) { dx += ly; dy -= lx; }
                else if (deg10 == 1800) { dx -= lx; dy -= ly; }
                else { dx -= ly; dy += lx; }
                blendPixel(sx, sy, dx, dy);
            }
        }
    } else {
        constexpr double pi = 3.14159265358979323846;
        const double rad = -pi / 180.0 * (deg10 * 0.1);
        const double c = std::cos(rad), s = std::sin(rad);
        int minX = dst->w, minY = dst->h, maxX = -1, maxY = -1;
        for (int cx : {ax - originX, src->w - originX + ax}) {
            for (int cy : {ay - originY, src->h - originY + ay}) {
                const int rx = anchorX + int(std::lround(cx * c - cy * s));
                const int ry = anchorY + int(std::lround(cx * s + cy * c));
                minX = std::min(minX, rx - 1); minY = std::min(minY, ry - 1);
                maxX = std::max(maxX, rx + 1); maxY = std::max(maxY, ry + 1);
            }
        }
        minX = std::max(0, minX); minY = std::max(0, minY);
        maxX = std::min(dst->w - 1, maxX); maxY = std::min(dst->h - 1, maxY);
        for (int dy = minY; dy <= maxY; ++dy) {
            const double ry = dy - anchorY;
            for (int dx = minX; dx <= maxX; ++dx) {
                const double rx = dx - anchorX;
                const int sx = int(std::lround(rx * c + ry * s)) - ax + originX;
                const int sy = int(std::lround(-rx * s + ry * c)) - ay + originY;
                if (sx >= 0 && sx < src->w && sy >= 0 && sy < src->h)
                    blendPixel(sx, sy, dx, dy);
            }
        }
    }
    if (SDL_MUSTLOCK(dst)) SDL_UnlockSurface(dst);
    if (SDL_MUSTLOCK(src)) SDL_UnlockSurface(src);
}

class Pad final : public oapi::Sketchpad {
public:
    Pad(SURFHANDLE handle, TextureData& image) : Sketchpad(handle),
        surface_(SDL_CreateSurfaceFrom(image.width, image.height, SDL_PIXELFORMAT_RGBA32,
            image.pixels.data(), int(image.width)*4), SDL_DestroySurface),
        renderer_(surface_ ? SDL_CreateSoftwareRenderer(surface_.get()) : nullptr, SDL_DestroyRenderer)
    {
        Require(bool(renderer_), "Open cockpit instrument drawing surface");
    }
    ~Pad() override { SDL_FlushRenderer(renderer_.get()); }
    oapi::Pen* SetPen(oapi::Pen* pen) override { return std::exchange(pen_, static_cast<CockpitPen*>(pen)); }
    oapi::Brush* SetBrush(oapi::Brush* brush) override { return std::exchange(brush_, static_cast<CockpitBrush*>(brush)); }
    oapi::Font* SetFont(oapi::Font* font) override { return std::exchange(font_, static_cast<CockpitFont*>(font)); }
    void SetTextAlign(TAlign_horizontal h, TAlign_vertical v) override { horizontal_ = h; vertical_ = v; }
    oapi::UInt32 SetTextColor(oapi::UInt32 c) override { return std::exchange(text_,c); }
    oapi::UInt32 SetBackgroundColor(oapi::UInt32 c) override { return std::exchange(background_,c); }
    void SetBackgroundMode(BkgMode mode) override { backgroundMode_ = mode; }
    void SetOrigin(int x, int y) override { ox_=x; oy_=y; }
    void GetOrigin(int* x, int* y) const override { *x=ox_; *y=oy_; }
    oapi::UInt32 GetCharSize() override { return (charWidth()<<16) | charHeight(); }
    oapi::UInt32 GetTextWidth(const char* s, int n) override {
        if (!s || n == 0) return 0;
        const std::string text(s, n > 0 ? size_t(n) : std::strlen(s));
        const auto cps = DecodeUtf8(text);
#ifndef _WIN32
        auto& font = font_ ? *font_ : fallback_;
        if (font.proportional) {
            oapi::UInt32 total = 0;
            for (char32_t cp : cps) total += oapi::UInt32(std::max(0, font.proportional->Get(cp).advance));
            return total;
        }
#endif
        return charWidth() * oapi::UInt32(cps.size());
    }
    bool Text(int x, int y, const char* s, int n) override {
        if (!s) return false;
        if (n == 0) return true;
        const std::string text(s, n > 0 ? size_t(n) : std::strlen(s));
        const auto cps = DecodeUtf8(text);
        auto& font = font_ ? *font_ : fallback_;
#ifndef _WIN32
        const int h = font.proportional ? std::max(1, font.proportional->ascent) : charHeight();
#else
        const int h = charHeight();
#endif
        const int w = charWidth();
        const int length = int(GetTextWidth(text.data(), int(text.size())));
        const int deg10 = ((font.orientation % 3600) + 3600) % 3600;
        // Keep vector and text operations in call order when the software
        // renderer buffers lines. Each font owns its antialiased, sized atlas.
        SDL_FlushRenderer(renderer_.get());

        auto drawRun = [&](SDL_Surface* target, SDL_Renderer* targetRen, int drawX, int drawY) -> bool {
            if (backgroundMode_ == BK_OPAQUE) {
                SDL_SetRenderDrawColor(targetRen, Uint8(background_), Uint8(background_ >> 8), Uint8(background_ >> 16), 255);
                const SDL_FRect box{float(drawX), float(drawY), float(length), float(h)};
                SDL_RenderFillRect(targetRen, &box);
                SDL_FlushRenderer(targetRen);
            }
#ifndef _WIN32
            if (font.proportional) {
                for (char32_t cp : cps) {
                    const auto& glyph = font.proportional->Get(cp);
                    if (glyph.ink) {
                        SDL_SetSurfaceColorMod(glyph.ink.get(), Uint8(text_), Uint8(text_>>8), Uint8(text_>>16));
                        SDL_Rect dst{drawX + glyph.left, drawY + glyph.top, glyph.ink->w, glyph.ink->h};
                        if (!SDL_BlitSurface(glyph.ink.get(), nullptr, target, &dst)) return false;
                    }
                    drawX += glyph.advance;
                }
                return true;
            }
#endif
            if (!font.atlas) {
                static const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> master(
                    SDL_LoadPNG_IO(SDL_IOFromConstMem(cockpitFontPng,sizeof(cockpitFontPng)),true),SDL_DestroySurface);
                if (!master) return false;
                font.atlas.reset(SDL_ScaleSurface(master.get(),16*w,6*h,SDL_SCALEMODE_LINEAR));
                if (!font.atlas) return false;
                SDL_SetSurfaceBlendMode(font.atlas.get(),SDL_BLENDMODE_BLEND);
            }
            SDL_SetSurfaceColorMod(font.atlas.get(),Uint8(text_),Uint8(text_>>8),Uint8(text_>>16));
            for (char32_t cp : cps) {
                if (cp >= 32 && cp <= 126) {
                    const unsigned glyph = unsigned(cp) - 32;
                    SDL_Rect src{int(glyph%16)*w,int(glyph/16)*h,w,h}, dst{drawX,drawY,w,h};
                    if (!SDL_BlitSurface(font.atlas.get(),&src,target,&dst)) return false;
                }
#ifndef _WIN32
                else if (font.fixedFallback) {
                    const auto& glyph = font.fixedFallback->Get(cp);
                    if (glyph.ink) {
                        SDL_SetSurfaceColorMod(glyph.ink.get(), Uint8(text_), Uint8(text_>>8), Uint8(text_>>16));
                        SDL_Rect dst{drawX + glyph.left, drawY + glyph.top, glyph.ink->w, glyph.ink->h};
                        if (!SDL_BlitSurface(glyph.ink.get(), nullptr, target, &dst)) return false;
                    }
                } else
#endif
                {
                    const unsigned glyph = '?' - 32;
                    SDL_Rect src{int(glyph%16)*w,int(glyph/16)*h,w,h}, dst{drawX,drawY,w,h};
                    if (!SDL_BlitSurface(font.atlas.get(),&src,target,&dst)) return false;
                }
                drawX += w;
            }
            return true;
        };

        int ax = 0, ay = 0;
        if (horizontal_ == CENTER) ax = -length / 2;
        else if (horizontal_ == RIGHT) ax = -length;
        if (vertical_ == BOTTOM) ay = -h;
        else if (vertical_ == BASELINE) ay = -h * 7 / 8;

        x += ox_; y += oy_;
        if (deg10 == 0) return drawRun(surface_.get(), renderer_.get(), x + ax, y + ay);

        const int pad = std::max(4, h / 2);
        const int tw = std::max(1, length + 2 * pad);
        const int th = std::max(1, h + 2 * pad);
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> tmp(
            SDL_CreateSurface(tw, th, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
        if (!tmp) return false;
        SDL_ClearSurface(tmp.get(), 0, 0, 0, 0);
        std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> tmpRen(
            SDL_CreateSoftwareRenderer(tmp.get()), SDL_DestroyRenderer);
        if (!tmpRen) return false;
        if (!drawRun(tmp.get(), tmpRen.get(), pad, pad)) return false;
        SDL_FlushRenderer(tmpRen.get());
        BlitRotatedPremultiplied(tmp.get(), surface_.get(), x, y, pad, pad, ax, ay, deg10);
        return true;
    }
    void Pixel(int x,int y,oapi::UInt32 c) override { color(c); SDL_RenderPoint(renderer_.get(),float(x+ox_),float(y+oy_)); }
    void MoveTo(int x,int y) override { x_=x; y_=y; }
    void LineTo(int x,int y) override { Line(x_,y_,x,y); MoveTo(x,y); }
    void Line(int ax,int ay,int bx,int by) override {
        MoveTo(bx,by);
        if (!pen_ || !pen_->style) return;
        color(pen_->color);
        const bool steep=std::abs(by-ay)>std::abs(bx-ax);
        const auto stroke = [&](float x0, float y0, float x1, float y1) {
            for(int i=0;i<pen_->width;++i) {
                const int dx=ox_+(steep ? i-pen_->width/2 : 0), dy=oy_+(steep ? 0 : i-pen_->width/2);
                SDL_RenderLine(renderer_.get(),x0+dx,y0+dy,x1+dx,y1+dy);
            }
        };
        if (pen_->style == 2) {
            const float dx = float(bx - ax), dy = float(by - ay);
            const float len = std::hypot(dx, dy);
            if (len < 1.0f) { stroke(float(ax), float(ay), float(bx), float(by)); return; }
            constexpr float dashLen = 4.0f, stepLen = 7.0f;
            for (float d = 0.0f; d < len; d += stepLen) {
                const float end = std::min(len, d + dashLen);
                const float t0 = d / len, t1 = end / len;
                stroke(ax + dx * t0, ay + dy * t0, ax + dx * t1, ay + dy * t1);
            }
            return;
        }
        stroke(float(ax),float(ay),float(bx),float(by));
    }
    void Rectangle(int x0,int y0,int x1,int y1) override {
        if (x0 == x1 || y0 == y1) return;
        const int left = std::min(x0, x1), right = std::max(x0, x1);
        const int top = std::min(y0, y1), bottom = std::max(y0, y1);
        if (brush_) {
            color(brush_->color);
            const SDL_FRect box{float(ox_+left),float(oy_+top),float(right-left),float(bottom-top)};
            SDL_RenderFillRect(renderer_.get(),&box);
        }
        // Match Win32 GDI / D3D9Pad Rectangle: right and bottom are exclusive,
        // so the outline sits on [left, right-1] x [top, bottom-1].
        const int r = right - 1, b = bottom - 1;
        Line(left, top, r, top);
        Line(r, top, r, b);
        Line(r, b, left, b);
        Line(left, b, left, top);
    }
    void Ellipse(int x0,int y0,int x1,int y1) override {
        const double rx=(x1-x0)*0.5, ry=(y1-y0)*0.5;
        const auto n=std::clamp(int(std::max(std::abs(rx),std::abs(ry))*2),12,180);
        std::vector<oapi::IVECTOR2> points(n);
        for(int j=0;j<n;++j) {
            const double a=6.283185307179586*j/n;
            points[j]={int(std::lround(x0+rx*(1+std::cos(a)))),int(std::lround(y0+ry*(1+std::sin(a))))};
        }
        Polygon(points.data(),n);
    }
    void Polyline(const oapi::IVECTOR2* p,int n) override {
        for(int i=1;i<n;++i) Line(p[i-1].x,p[i-1].y,p[i].x,p[i].y);
    }
    void Polygon(const oapi::IVECTOR2* p,int n) override {
        if(n<2) return;
        if(brush_) {
            const auto bounds=std::minmax_element(p,p+n,[](const auto& a,const auto& b){return a.y<b.y;});
            std::vector<float> crossings;
            color(brush_->color);
            const int first = std::max(-oy_, int(bounds.first->y));
            const int last = std::min(surface_->h-oy_, int(bounds.second->y));
            for(int y=first; y<last; ++y) {
                crossings.clear();
                for(int i=0,j=n-1;i<n;j=i++) {
                    if ((p[i].y>y)==(p[j].y>y)) continue;
                    crossings.push_back(float(p[i].x)+float(y-p[i].y)*(p[j].x-p[i].x)/(p[j].y-p[i].y));
                }
                std::sort(crossings.begin(),crossings.end());
                for(size_t i=1;i<crossings.size();i+=2)
                    SDL_RenderLine(renderer_.get(),ox_+crossings[i-1],float(oy_+y),ox_+crossings[i],float(oy_+y));
            }
        }
        Polyline(p,n); Line(p[n-1].x,p[n-1].y,p[0].x,p[0].y);
    }
private:
    void color(oapi::UInt32 c) { SDL_SetRenderDrawColor(renderer_.get(),Uint8(c),Uint8(c>>8),Uint8(c>>16),255); }
    int charHeight() const { return font_ ? font_->height : 12; }
    int charWidth() const { return std::max(1,int(std::lround(charHeight()*0.60))); }
    std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface_;
    std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer_;
    CockpitFont fallback_{12,false,"Fixed",FontStyle::FONT_NORMAL,0};
    CockpitPen* pen_=nullptr;
    CockpitBrush* brush_=nullptr;
    CockpitFont* font_=nullptr;
    oapi::UInt32 text_=0xffffff, background_=0;
    BkgMode backgroundMode_=BK_TRANSPARENT;
    TAlign_horizontal horizontal_=LEFT;
    TAlign_vertical vertical_=TOP;
    int x_=0,y_=0,ox_=0,oy_=0;
};
} // namespace
oapi::Sketchpad* OpenCockpitSketchpad(OrbiterScene& scene,SURFHANDLE handle)
{
    auto* image=scene.Writable(handle);
    return image ? new Pad(handle,*image) : nullptr;
}
} // namespace orbiter::vulkan
