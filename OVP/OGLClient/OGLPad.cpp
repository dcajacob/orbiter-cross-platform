// Sketchpad implementation, heavily inspired from SkyboltClient
/*
Copyright 2021 Matthew Reid
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#include "glad.h"
#include "RendererFiles.h"
#include "OGLPad.h"
#include "OGLClient.h"
#include "Scene.h"
#include "OGLCamera.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

#include <cwchar>
#ifdef _WIN32
#include <windows.h>
#endif
#include <vector>
#include "Renderer.h"
#include "InstrumentEvidence.h"
#include <map>

#define NANOVG_GL3_IMPLEMENTATION
#include "nanovg_gl.h"

#ifdef ORBITER_PRODUCTION_SHARED
#include "CockpitFontData.h"
#include "SOIL2.h"
#include <algorithm>

namespace {
std::map<NVGcontext*,int> hudImages;

int HudAtlas(NVGcontext* ctx)
{
    auto& image = hudImages[ctx];
    if (!image) {
        int width, height, channels;
        auto* rgba = SOIL_load_image_from_memory(cockpitFontPng,sizeof(cockpitFontPng),
                                                  &width,&height,&channels,SOIL_LOAD_RGBA);
        if (rgba) {
            image = nvgCreateImageRGBA(ctx,width,height,0,rgba);
            SOIL_free_image_data(rgba);
        }
    }
    return image;
}

bool AsciiRun(const char* str, int length)
{
    return std::all_of(str,str+length,[](unsigned char c){ return c>=32 && c<=126; });
}
}

bool OGLPad::UsesHudFont() const
{
    return vcHud && cfont && cfont->vcAtlasFace && cfont->rotationRadians == 0;
}
#endif

static NVGcolor nvgCol(oapi::UInt32 col)
{
   	unsigned char* c = reinterpret_cast<unsigned char*>(&col);

	NVGcolor color;
    color.r = c[0]/255.0;
	color.g = c[1]/255.0;
	color.b = c[2]/255.0;
	color.a = 1;
	return color;
}

static NVGalign toNvgAlign(oapi::Sketchpad::TAlign_horizontal tah)
{
	switch (tah)
	{
		case oapi::Sketchpad::LEFT:
			return NVGalign::NVG_ALIGN_LEFT;
		case oapi::Sketchpad::CENTER:
			return NVGalign::NVG_ALIGN_CENTER;
		case oapi::Sketchpad::RIGHT:
			return NVGalign::NVG_ALIGN_RIGHT;
	}
    return NVGalign::NVG_ALIGN_LEFT;
}

static NVGalign toNvgAlign(oapi::Sketchpad::TAlign_vertical tav)
{
	switch (tav)
	{
		case oapi::Sketchpad::TOP:
			return NVGalign::NVG_ALIGN_TOP;
		case oapi::Sketchpad::BASELINE:
			return NVGalign::NVG_ALIGN_BASELINE;
		case oapi::Sketchpad::BOTTOM:
			return NVGalign::NVG_ALIGN_BOTTOM;
	}
    return NVGalign::NVG_ALIGN_BASELINE;
}

NVGcontext *OGLPad::s_nvg_normal;
NVGcontext *OGLPad::s_nvg_flipped;
NVGcontext *OGLPad::s_nvg_normal_aa;
NVGcontext *OGLPad::s_nvg_flipped_aa;
/////////////////// SKETCHPAD STUFF ////////////////////////////
void OGLPad::GlobalInit() {
    s_nvg_normal  = nvgCreateGL3(NVG_STENCIL_STROKES );
    s_nvg_flipped = nvgCreateGL3(NVG_STENCIL_STROKES | NVG_YFLIP );
    s_nvg_normal_aa  = nvgCreateGL3(NVG_STENCIL_STROKES | NVG_ANTIALIAS);
    s_nvg_flipped_aa = nvgCreateGL3(NVG_STENCIL_STROKES | NVG_YFLIP | NVG_ANTIALIAS);
}

void OGLPad::GlobalExit() {
#ifdef ORBITER_PRODUCTION_SHARED
    hudImages.clear(); // NanoVG destroys the corresponding textures with their contexts.
#endif
    nvgDeleteGL3(s_nvg_normal);
    nvgDeleteGL3(s_nvg_flipped);
    nvgDeleteGL3(s_nvg_normal_aa);
    nvgDeleteGL3(s_nvg_flipped_aa);
}

OGLPad::OGLPad (SURFHANDLE s, bool antialiased):oapi::Sketchpad(s)
{
	cfont = nullptr;
	cpen = nullptr;
	cbrush = nullptr;
	m_xOrigin = 0;
	m_yOrigin = 0;
    bgColorNative = 0;
    bgColor = nvgCol(0);
	textColorNative = 0;
    textColor = nvgCol(0);
	m_TextBackgroundMode = BK_TRANSPARENT;
	m_curX = 0;
	m_curY = 0;
	m_TextAlign = NVGalign::NVG_ALIGN_TOP|NVGalign::NVG_ALIGN_LEFT;
//	m_TextAlign = NVGalign::NVG_ALIGN_BOTTOM|NVGalign::NVG_ALIGN_LEFT;
//	m_TextAlign = NVGalign::NVG_ALIGN_BASELINE|NVGalign::NVG_ALIGN_LEFT;
	m_tex = (OGLTexture *)s;
#ifdef ORBITER_PRODUCTION_SHARED
    const VCHUDSPEC* spec = nullptr;
    vcHud = s && s == orbiter::production::RenderCockpitVcHud(&spec);
#endif

	if(s)
	{
		Renderer::PushRenderTarget(m_tex);
		s_nvg = antialiased ? s_nvg_flipped_aa : s_nvg_flipped;
		height = m_tex->m_Height;
		width = m_tex->m_Width;
	}
	else
	{
		s_nvg = antialiased ? s_nvg_normal_aa : s_nvg_normal;
		height = g_client->GetScene()->GetCamera()->GetHeight();
		width = g_client->GetScene()->GetCamera()->GetWidth();
		Renderer::PushBool(Renderer::CULL_FACE, false);
	}
	glClear(GL_STENCIL_BUFFER_BIT);
    nvgBeginFrame(s_nvg, width, height, /* pxRatio */ 1.0);
}
OGLPad::~OGLPad ()
{
    nvgEndFrame(s_nvg);
	if(m_tex) {
		Renderer::PopRenderTarget();
	} else {
		Renderer::PopBool();
	}
	// Restore states destroyed by nanovg
	Renderer::Sync();
}

oapi::Font *OGLPad::SetFont (oapi::Font *font)
{
	oapi::Font *ret = cfont;
	cfont = (OGLFont *)font;
	return ret;
}

oapi::Pen *OGLPad::SetPen (oapi::Pen *pen)
{
	oapi::Pen *ret = cpen;
	cpen = (OGLPen *)pen;
	return ret;
}

void OGLPad::nvgStrokeFromPen()
{
	if(cpen) {
		nvgStrokeWidth(s_nvg, std::max(1, cpen->m_Width));
		nvgStrokeColor(s_nvg, nvgCol(cpen->m_Color));
		nvgStrokeDash(s_nvg, cpen->m_Style == 2?1:0);
		nvgStroke(s_nvg);
	}
}

void OGLPad::nvgStrokeFromBrush()
{
	if(cbrush) {
		nvgFillColor(s_nvg, nvgCol(cbrush->m_Color));
		nvgFill(s_nvg);
	}
}

oapi::Brush *OGLPad::SetBrush (oapi::Brush *brush)
{
	oapi::Brush *ret = cbrush;
	cbrush = (OGLBrush *)brush;
	return ret;
}

void OGLPad::SetTextAlign (TAlign_horizontal tah, TAlign_vertical tav)
{
	m_TextAlign = (NVGalign)(toNvgAlign(tah) | toNvgAlign(tav));
}

oapi::UInt32 OGLPad::SetTextColor (oapi::UInt32 col)
{
	uint32_t oldColor = textColorNative;
    textColorNative = col;
	textColor = nvgCol(col);
	return oldColor;
}

oapi::UInt32 OGLPad::SetBackgroundColor (oapi::UInt32 col)
{
	uint32_t oldColor = bgColorNative;
    bgColorNative = col;
	bgColor = nvgCol(col);
	return oldColor;
}

void OGLPad::SetBackgroundMode (BkgMode mode)
{
	m_TextBackgroundMode = mode;
}

oapi::UInt32 OGLPad::GetCharSize ()
{
#ifdef ORBITER_PRODUCTION_SHARED
    if (UsesHudFont()) return (((3*cfont->m_Height+2)/5)<<16) | cfont->m_Height;
#endif
	if (cfont) {
		if(nvgFindFont(s_nvg, cfont->m_fontkey.c_str()) == -1) nvgCreateFont(s_nvg, cfont->m_fontkey.c_str(), cfont->m_fontfile.c_str(), cfont->antialiased);
		nvgFontSize(s_nvg, cfont->m_Height);
		nvgFontFace(s_nvg, cfont->m_fontkey.c_str());

		float ascender, descender, lineh, acw;
		nvgTextMetrics(s_nvg, &ascender, &descender, &lineh, &acw);
//		uint32_t height = ascender - descender;
		uint32_t height = lineh - (lineh - ascender + descender)/2.0;


		nvgTextAlign(s_nvg, NVGalign::NVG_ALIGN_TOP|NVGalign::NVG_ALIGN_LEFT);
		float bounds[4];
		nvgTextBounds(s_nvg, 0, 0, "x", nullptr, bounds);
		//height = bounds[3];
		return ((uint32_t)(height) + ((uint32_t)(std::ceil(acw))<<16));
//		return ((uint32_t)(bounds[3]-bounds[1]) + ((uint32_t)(bounds[2]-bounds[0])<<16));
	} else {
		return (10<<16) + 7;
	}
}

oapi::UInt32 OGLPad::GetTextWidth (const char *str, int len)
{
	if (!str || len < 0) return 0;
	if (len == 0) {
		len = strlen(str);
	}
	if (len == 0) return 0;
#ifdef ORBITER_PRODUCTION_SHARED
    if (UsesHudFont() && AsciiRun(str,len)) return ((3*cfont->m_Height+2)/5)*len;
#endif

	if (cfont) {
		if(nvgFindFont(s_nvg, cfont->m_fontkey.c_str()) == -1) nvgCreateFont(s_nvg, cfont->m_fontkey.c_str(), cfont->m_fontfile.c_str(), cfont->antialiased);
		nvgFontSize(s_nvg, cfont->m_Height);
		nvgFontFace(s_nvg, cfont->m_fontkey.c_str());
		nvgTextAlign(s_nvg, NVGalign::NVG_ALIGN_TOP|NVGalign::NVG_ALIGN_LEFT);
		float bounds[4];
		nvgTextBounds(s_nvg, 0, 0, str, str+len, bounds);
		return bounds[2]-bounds[0];
	}
	return 7 * len;
}

void OGLPad::SetOrigin (int x, int y)
{
	m_xOrigin = x;
	m_yOrigin = y;
}

void OGLPad::GetOrigin (int *x, int *y) const
{
	*x=m_xOrigin;
	*y=m_yOrigin;
}

bool OGLPad::Text (int x, int y, const char *str, int len)
{
	if (!str || len < 0) return false;
	const int count = len ? len : int(std::strlen(str));
	if (count == 0) return true;
	InstrumentEvidence::Text(m_tex,width,height,x+m_xOrigin,y+m_yOrigin,cfont ? cfont->m_Height : 16,textColorNative,str,count);
#ifdef ORBITER_PRODUCTION_SHARED
    if (UsesHudFont()) {
        const int atlas = AsciiRun(str,count) ? HudAtlas(s_nvg) : 0;
        if (atlas) {
            const int h = cfont->m_Height, w = (3*h+2)/5;
            x += m_xOrigin;
            y += m_yOrigin;
            if (m_TextAlign & NVG_ALIGN_CENTER) x -= w*count/2;
            if (m_TextAlign & NVG_ALIGN_RIGHT) x -= w*count;
            if (m_TextAlign & NVG_ALIGN_BASELINE) y -= h*7/8;
            if (m_TextAlign & NVG_ALIGN_BOTTOM) y -= h;
            nvgResetTransform(s_nvg);
            if (m_TextBackgroundMode == BK_OPAQUE) {
                nvgBeginPath(s_nvg);
                nvgRect(s_nvg,x,y,w*count,h);
                nvgFillColor(s_nvg,bgColor);
                nvgFill(s_nvg);
            }
            // The same 16 by 6 printable-ASCII atlas is projected by all
            // three clients. Alpha supplies glyph coverage over the glass.
            for (int i=0; i<count; ++i,x+=w) {
                const int glyph = str[i]-32;
                auto paint = nvgImagePattern(s_nvg,x-(glyph%16)*w,y-(glyph/16)*h,
                                             16*w,6*h,0,atlas,1);
                paint.innerColor = paint.outerColor = textColor;
                nvgBeginPath(s_nvg);
                nvgRect(s_nvg,x,y,w,h);
                nvgFillPaint(s_nvg,paint);
                nvgFill(s_nvg);
            }
            return true;
        }
    }
#endif
	if (!cfont) return false;
	if(nvgFindFont(s_nvg, cfont->m_fontkey.c_str()) == -1) {
		nvgCreateFont(s_nvg, cfont->m_fontkey.c_str(), cfont->m_fontfile.c_str(), cfont->antialiased);
	}
    nvgFontSize(s_nvg, cfont->m_Height);
    nvgFontFace(s_nvg, cfont->m_fontkey.c_str());
    nvgTextAlign(s_nvg, m_TextAlign);

    nvgResetTransform(s_nvg);
    nvgTranslate(s_nvg, x + m_xOrigin, y + m_yOrigin);
    nvgRotate(s_nvg, cfont->rotationRadians);

    if (m_TextBackgroundMode == BkgMode::BK_OPAQUE)
    {
        float bounds[4];
        nvgTextBounds(s_nvg, 0, 0, str, str+count, bounds);
        nvgBeginPath(s_nvg);
        nvgRect(s_nvg, bounds[0],bounds[1], bounds[2]-bounds[0], bounds[3]-bounds[1]);
        nvgFillColor(s_nvg, bgColor);
        nvgFill(s_nvg);
    }

    nvgFillColor(s_nvg, textColor);
    nvgText(s_nvg, 0, 0, str, str+count);

    nvgResetTransform(s_nvg); // undo rotation
    return true;
}

bool OGLPad::TextW (int x, int y, wchar_t *str, int len)
{
    if (!str || len < 0) return false;
    if (!len) return true;
#ifdef _WIN32
    int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,str,len,nullptr,0,nullptr,nullptr);
    if (!bytes) return false;
    std::string utf8(bytes,'\0');
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,str,len,utf8.data(),bytes,nullptr,nullptr)!=bytes) return false;
    return Text(x,y,utf8.data(),bytes);
#else
    // Linux wchar_t is UTF-32. Encode explicitly, independent of the process locale.
    std::string utf8;
    for(int i=0;i<len;++i) {
        const uint32_t cp=static_cast<uint32_t>(str[i]);
        if(cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) return false;
        if(cp<0x80) utf8.push_back(char(cp));
        else if(cp<0x800) {utf8.push_back(char(0xc0|(cp>>6)));utf8.push_back(char(0x80|(cp&0x3f)));}
        else if(cp<0x10000) {utf8.push_back(char(0xe0|(cp>>12)));utf8.push_back(char(0x80|((cp>>6)&0x3f)));utf8.push_back(char(0x80|(cp&0x3f)));}
        else {utf8.push_back(char(0xf0|(cp>>18)));utf8.push_back(char(0x80|((cp>>12)&0x3f)));utf8.push_back(char(0x80|((cp>>6)&0x3f)));utf8.push_back(char(0x80|(cp&0x3f)));}
    }
    return Text(x,y,utf8.data(),int(utf8.size()));
#endif
}



/**
 * \brief Draws a single pixel in a specified colour.
 * \param x x-coordinate of point [pixel]
 * \param y y-coordinate of point [pixel]
 * \param col pixel colour (format: 0xBBGGRR)
 */
void OGLPad::Pixel (int x, int y, oapi::UInt32 col)
{
    nvgBeginPath(s_nvg);
    nvgRect(s_nvg, x + m_xOrigin, y + m_yOrigin, 0.1, 0.1);
	nvgStrokeWidth(s_nvg, 1.0);
	nvgStrokeColor(s_nvg, nvgCol(col));
	nvgStrokeDash(s_nvg, 0);
	nvgStroke(s_nvg);
}

void OGLPad::MoveTo (int x, int y)
{
	m_curX = x;
	m_curY = y;
}

void OGLPad::Line (int x0, int y0, int x1, int y1)
{
	m_curX = x0;
	m_curY = y0;
	LineTo(x1, y1);
}

void OGLPad::LineTo (int x, int y)
{
	if(cpen && cpen->m_Style != 0) {
	    nvgBeginPath(s_nvg);
	    nvgMoveTo(s_nvg, m_curX + m_xOrigin, m_curY + m_yOrigin);
	    nvgLineTo(s_nvg, x + m_xOrigin, y + m_yOrigin);
	    nvgStrokeFromPen();
	}

	m_curX = x;
	m_curY = y;
}

void OGLPad::Rectangle (int x0, int y0, int x1, int y1)
{
    if (x0 == x1 || y0 == y1) return;
    const float x = float(std::min(x0, x1) + m_xOrigin);
    const float y = float(std::min(y0, y1) + m_yOrigin);
    const float w = float(std::abs(x1 - x0));
    const float h = float(std::abs(y1 - y0));
    if (cbrush) {
        nvgBeginPath(s_nvg);
        nvgRect(s_nvg, x, y, w, h);
        nvgStrokeFromBrush();
    }
    if (cpen && cpen->m_Style != 0) {
        nvgBeginPath(s_nvg);
        if (w > 1.0f && h > 1.0f) {
            nvgRect(s_nvg, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f);
        } else {
            nvgRect(s_nvg, x, y, w, h);
        }
        nvgStrokeFromPen();
    }
}

void OGLPad::Ellipse (int x0, int y0, int x1, int y1)
{
    nvgBeginPath(s_nvg);
    float xcenter = (x0+x1)/2;
    float ycenter = (y0+y1)/2;
    nvgEllipse(s_nvg, xcenter + m_xOrigin, ycenter + m_yOrigin, std::abs(x1-x0)/2, std::abs(y1-y0)/2);
	nvgStrokeFromBrush();
	nvgStrokeFromPen();
}

void OGLPad::Polygon (const oapi::IVECTOR2 *pt, int npt)
{
    if (!pt || npt <= 0) return;
    nvgBeginPath(s_nvg);
    nvgMoveTo(s_nvg, pt->x + m_xOrigin, pt->y + m_yOrigin);

    for (int i = 1; i < npt; ++i)
    {
        auto point = pt[i];
        nvgLineTo(s_nvg, point.x + m_xOrigin, point.y + m_yOrigin);
    }

    nvgClosePath(s_nvg);
	nvgStrokeFromBrush();
	nvgStrokeFromPen();
}

void OGLPad::Polyline (const oapi::IVECTOR2 *pt, int npt)
{
    if (!pt || npt <= 0) return;
    nvgBeginPath(s_nvg);
    nvgMoveTo(s_nvg, pt->x + m_xOrigin, pt->y + m_yOrigin);

    for (int i = 1; i < npt; ++i)
    {
        auto point = pt[i];
        nvgLineTo(s_nvg, point.x + m_xOrigin, point.y + m_yOrigin);
    }

    nvgStrokeFromPen();
}

void OGLPad::PolyPolygon (const oapi::IVECTOR2 *pt, const int *npt, const int nline)
{
	if (!pt || !npt || nline <= 0) return;
	int offset = 0;
	for(int i=0;i<nline;i++) {
		Polygon (&pt[offset], npt[i]);
		offset+=npt[i];
	}
}

void OGLPad::PolyPolyline (const oapi::IVECTOR2 *pt, const int *npt, const int nline)
{
	if (!pt || !npt || nline <= 0) return;
	int offset = 0;
	for(int i=0;i<nline;i++) {
		Polyline (&pt[offset], npt[i]);
		offset+=npt[i];
	}
}

OGLFont::OGLFont (int height, bool prop, const char *face, FontStyle style, int orientation, bool aa): oapi::Font (height, prop, face, style, orientation)
{
	rotationRadians = -3.1415926535898/180.0 * (orientation * 0.1f);
    m_facename = face ? face : "";
#ifdef ORBITER_PRODUCTION_SHARED
    vcAtlasFace = !prop && style == FONT_NORMAL && (m_facename == "Fixed" || m_facename == "Arial");
#endif
    if(height==0 || height==std::numeric_limits<int>::min())throw std::invalid_argument("Invalid OpenGL font height");
    // Orbiter uses negative heights for character height; NanoVG requires a
    // positive size. Preserve the existing positive cell-height mapping.
    m_Height = height<0 ? -height : height;
	antialiased = aa;

    // Bundled, pinned fonts keep host font discovery out of rendering.
    // Font names/styles remain recorded by the surface contract tests.
    const std::string fontRel = (style & FONT_BOLD) ? "Fonts/Lekton-Bold.ttf"
        : (prop ? "Fonts/Roboto-Medium.ttf" : "Fonts/Cousine-Regular.ttf");
    m_fontfile = RendererFilePath(fontRel);
    m_fontkey = fontRel + (antialiased ? "|aa" : "|no");

}

OGLFont::~OGLFont ()
{

}
