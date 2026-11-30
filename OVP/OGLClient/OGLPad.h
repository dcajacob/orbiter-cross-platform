// Sketchpad implementation, heavily inspired from SkyboltClient
/*
Copyright 2021 Matthew Reid
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#include "RendererSdk.h"
//#include "stb_truetype.h"
#include <string>
#include "Texture.h"
#include "Shader.h"
#include "nanovg.h"

using namespace oapi;

#ifdef OGLCLIENT_EXPORTS
#define OGLCLIENTEXPORT DLLEXPORT
#else
#define OGLCLIENTEXPORT
#endif

// ======================================================================
// class OGLPad
// ======================================================================
/**
 * \brief The OGLPad class defines the context for 2-D drawing using
 *   OpenGL calls.
 */
class OGLFont;
class OGLPen;
class OGLBrush;
class OGLCLIENTEXPORT OGLPad: public oapi::Sketchpad {
public:
	OGLPad (SURFHANDLE s, bool antialiased = true);
	~OGLPad ();
	oapi::Font *SetFont (oapi::Font *font);
	oapi::Pen *SetPen (oapi::Pen *pen);
	oapi::Brush *SetBrush (oapi::Brush *brush);
	void SetTextAlign (TAlign_horizontal tah=LEFT, TAlign_vertical tav=TOP);
	oapi::UInt32 SetTextColor (oapi::UInt32 col);
	oapi::UInt32 SetBackgroundColor (oapi::UInt32 col);
	void SetBackgroundMode (BkgMode mode);
	oapi::UInt32 GetCharSize ();
	oapi::UInt32 GetTextWidth (const char *str, int len = 0);
	void SetOrigin (int x, int y);
	void GetOrigin (int *x, int *y) const;
	bool Text (int x, int y, const char *str, int len);
	bool TextW (int x, int y, wchar_t *str, int len);

	//bool TextBox (int x1, int y1, int x2, int y2, const char *str, int len);

	void Pixel (int x, int y, oapi::UInt32 col);
	void MoveTo (int x, int y);
	void LineTo (int x, int y);
	void Line (int x0, int y0, int x1, int y1);
	void Rectangle (int x0, int y0, int x1, int y1);
	void Ellipse (int x0, int y0, int x1, int y1);
	void Polygon (const oapi::IVECTOR2 *pt, int npt);
	void Polyline (const oapi::IVECTOR2 *pt, int npt);
	void PolyPolygon (const oapi::IVECTOR2 *pt, const int *npt, const int nline);
	void PolyPolyline (const oapi::IVECTOR2 *pt, const int *npt, const int nline);

    static void GlobalInit();
    static void GlobalExit();

private:
    void nvgStrokeFromPen();
    void nvgStrokeFromBrush();
	mutable OGLFont *cfont; // currently selected font (NULL if none)
	mutable OGLPen *cpen;   // currently selected pen (NULL if none)
	mutable OGLBrush *cbrush; // currently selected brush (NULL if none)
    static NVGcontext *s_nvg_normal;
    static NVGcontext *s_nvg_flipped;
    static NVGcontext *s_nvg_normal_aa;
    static NVGcontext *s_nvg_flipped_aa;
	NVGcontext *s_nvg;
#ifdef ORBITER_PRODUCTION_SHARED
    bool vcHud = false;
    bool UsesHudFont() const;
#endif

	uint32_t height;
	uint32_t width;
	NVGcolor textColor;
    uint32_t textColorNative;
	NVGcolor bgColor;
    uint32_t bgColorNative;
	int32_t m_curX;
	int32_t m_curY;
	OGLTexture *m_tex;

	int m_TextAlign;
    BkgMode m_TextBackgroundMode;

	int m_xOrigin;
	int m_yOrigin;
};


// ======================================================================
// class OGLFont
// ======================================================================
class OGLCLIENTEXPORT OGLFont: public oapi::Font {
public:
	OGLFont (int height, bool prop, const char *face, FontStyle style=FONT_NORMAL, int orientation=0, bool antialiased = true);
	~OGLFont ();

	int m_Height;
#ifdef ORBITER_PRODUCTION_SHARED
    bool vcAtlasFace = false;
#endif
    float rotationRadians = 0;
    std::string m_facename;
    std::string m_fontkey;
    std::string m_fontfile;
	bool antialiased = true;
};


// ======================================================================
// class OGLPen
// ======================================================================
class OGLCLIENTEXPORT OGLPen: public oapi::Pen {
public:
	OGLPen (int style, int width, oapi::UInt32 col):oapi::Pen(style, width, col) { m_Style = style; m_Width = width; m_Color = col;}
	~OGLPen () {}

	int m_Style;
	int m_Width;
	uint32_t m_Color;
};

// ======================================================================
// class OGLBrush
// ======================================================================
class OGLCLIENTEXPORT OGLBrush: public oapi::Brush {
public:
	OGLBrush (oapi::UInt32 col):oapi::Brush(col) { m_Color = col; }
	~OGLBrush () {}

	uint32_t m_Color;
};
