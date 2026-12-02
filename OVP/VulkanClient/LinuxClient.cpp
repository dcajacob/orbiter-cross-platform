// Licensed under the MIT License
#include "CockpitSketchpad.h"
#include "NativeInstrumentTarget.h"
#include "OrbiterNativeBuild.h"
#include "CelSphereAPI.h"
#include "Production/SdlFlightJoystick.h"
#include "Production/ModuleBootstrap.h"
#include "Production/FlightKeys.h"
#include "Production/NativeAbi.h"
#include "Production/FlightEffects.h"
#include "Config.h"
#include "../OGLClient/SceneSamples.h"
#ifdef ORBITER_SHARED_IMGUI
#include "Production/NativeCockpitUi.h"
#include "imgui_impl_sdl3.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>

namespace orbiter::vulkan {
namespace {

using namespace production;

constexpr struct {
    SDL_Scancode scan;
    unsigned key;
} flightKeys[] = {
    {SDL_SCANCODE_A, OAPI_KEY_A}, {SDL_SCANCODE_B, OAPI_KEY_B},
    {SDL_SCANCODE_C, OAPI_KEY_C}, {SDL_SCANCODE_D, OAPI_KEY_D},
    {SDL_SCANCODE_E, OAPI_KEY_E}, {SDL_SCANCODE_F, OAPI_KEY_F},
    {SDL_SCANCODE_G, OAPI_KEY_G}, {SDL_SCANCODE_H, OAPI_KEY_H},
    {SDL_SCANCODE_I, OAPI_KEY_I}, {SDL_SCANCODE_J, OAPI_KEY_J},
    {SDL_SCANCODE_K, OAPI_KEY_K}, {SDL_SCANCODE_L, OAPI_KEY_L},
    {SDL_SCANCODE_M, OAPI_KEY_M}, {SDL_SCANCODE_N, OAPI_KEY_N},
    {SDL_SCANCODE_O, OAPI_KEY_O}, {SDL_SCANCODE_P, OAPI_KEY_P},
    {SDL_SCANCODE_Q, OAPI_KEY_Q}, {SDL_SCANCODE_R, OAPI_KEY_R},
    {SDL_SCANCODE_S, OAPI_KEY_S}, {SDL_SCANCODE_T, OAPI_KEY_T},
    {SDL_SCANCODE_U, OAPI_KEY_U}, {SDL_SCANCODE_V, OAPI_KEY_V},
    {SDL_SCANCODE_W, OAPI_KEY_W}, {SDL_SCANCODE_X, OAPI_KEY_X},
    {SDL_SCANCODE_Y, OAPI_KEY_Y}, {SDL_SCANCODE_Z, OAPI_KEY_Z},
    {SDL_SCANCODE_1, OAPI_KEY_1}, {SDL_SCANCODE_2, OAPI_KEY_2},
    {SDL_SCANCODE_3, OAPI_KEY_3}, {SDL_SCANCODE_4, OAPI_KEY_4},
    {SDL_SCANCODE_5, OAPI_KEY_5}, {SDL_SCANCODE_6, OAPI_KEY_6},
    {SDL_SCANCODE_7, OAPI_KEY_7}, {SDL_SCANCODE_8, OAPI_KEY_8},
    {SDL_SCANCODE_9, OAPI_KEY_9}, {SDL_SCANCODE_0, OAPI_KEY_0},
    {SDL_SCANCODE_F1, OAPI_KEY_F1}, {SDL_SCANCODE_F2, OAPI_KEY_F2},
    {SDL_SCANCODE_F3, OAPI_KEY_F3}, {SDL_SCANCODE_F4, OAPI_KEY_F4},
    {SDL_SCANCODE_F5, OAPI_KEY_F5}, {SDL_SCANCODE_F6, OAPI_KEY_F6},
    {SDL_SCANCODE_F7, OAPI_KEY_F7}, {SDL_SCANCODE_F8, OAPI_KEY_F8},
    {SDL_SCANCODE_F9, OAPI_KEY_F9}, {SDL_SCANCODE_F10, OAPI_KEY_F10},
    {SDL_SCANCODE_F11, OAPI_KEY_F11}, {SDL_SCANCODE_F12, OAPI_KEY_F12},
    {SDL_SCANCODE_ESCAPE, OAPI_KEY_ESCAPE}, {SDL_SCANCODE_GRAVE, OAPI_KEY_GRAVE},
    {SDL_SCANCODE_MINUS, OAPI_KEY_MINUS}, {SDL_SCANCODE_EQUALS, OAPI_KEY_EQUALS},
    {SDL_SCANCODE_BACKSPACE, OAPI_KEY_BACK}, {SDL_SCANCODE_TAB, OAPI_KEY_TAB},
    {SDL_SCANCODE_LEFTBRACKET, OAPI_KEY_LBRACKET}, {SDL_SCANCODE_RIGHTBRACKET, OAPI_KEY_RBRACKET},
    {SDL_SCANCODE_BACKSLASH, OAPI_KEY_BACKSLASH}, {SDL_SCANCODE_NONUSBACKSLASH, OAPI_KEY_OEM_102},
    {SDL_SCANCODE_CAPSLOCK, OAPI_KEY_CAPITAL}, {SDL_SCANCODE_SEMICOLON, OAPI_KEY_SEMICOLON},
    {SDL_SCANCODE_APOSTROPHE, OAPI_KEY_APOSTROPHE}, {SDL_SCANCODE_RETURN, OAPI_KEY_RETURN},
    {SDL_SCANCODE_COMMA, OAPI_KEY_COMMA}, {SDL_SCANCODE_PERIOD, OAPI_KEY_PERIOD},
    {SDL_SCANCODE_SLASH, OAPI_KEY_SLASH}, {SDL_SCANCODE_SPACE, OAPI_KEY_SPACE},
    {SDL_SCANCODE_LSHIFT, OAPI_KEY_LSHIFT}, {SDL_SCANCODE_RSHIFT, OAPI_KEY_RSHIFT},
    {SDL_SCANCODE_LCTRL, OAPI_KEY_LCONTROL}, {SDL_SCANCODE_RCTRL, OAPI_KEY_RCONTROL},
    {SDL_SCANCODE_LALT, OAPI_KEY_LALT}, {SDL_SCANCODE_RALT, OAPI_KEY_RALT},
    {SDL_SCANCODE_PRINTSCREEN, OAPI_KEY_SYSRQ}, {SDL_SCANCODE_SCROLLLOCK, OAPI_KEY_SCROLL},
    {SDL_SCANCODE_PAUSE, OAPI_KEY_PAUSE}, {SDL_SCANCODE_INSERT, OAPI_KEY_INSERT},
    {SDL_SCANCODE_DELETE, OAPI_KEY_DELETE}, {SDL_SCANCODE_HOME, OAPI_KEY_HOME},
    {SDL_SCANCODE_END, OAPI_KEY_END}, {SDL_SCANCODE_PAGEUP, OAPI_KEY_PRIOR},
    {SDL_SCANCODE_PAGEDOWN, OAPI_KEY_NEXT}, {SDL_SCANCODE_LEFT, OAPI_KEY_LEFT},
    {SDL_SCANCODE_RIGHT, OAPI_KEY_RIGHT}, {SDL_SCANCODE_UP, OAPI_KEY_UP},
    {SDL_SCANCODE_DOWN, OAPI_KEY_DOWN}, {SDL_SCANCODE_NUMLOCKCLEAR, OAPI_KEY_NUMLOCK},
    {SDL_SCANCODE_KP_DIVIDE, OAPI_KEY_DIVIDE}, {SDL_SCANCODE_KP_MULTIPLY, OAPI_KEY_MULTIPLY},
    {SDL_SCANCODE_KP_MINUS, OAPI_KEY_SUBTRACT}, {SDL_SCANCODE_KP_PLUS, OAPI_KEY_ADD},
    {SDL_SCANCODE_KP_1, OAPI_KEY_NUMPAD1}, {SDL_SCANCODE_KP_2, OAPI_KEY_NUMPAD2},
    {SDL_SCANCODE_KP_3, OAPI_KEY_NUMPAD3}, {SDL_SCANCODE_KP_4, OAPI_KEY_NUMPAD4},
    {SDL_SCANCODE_KP_5, OAPI_KEY_NUMPAD5}, {SDL_SCANCODE_KP_6, OAPI_KEY_NUMPAD6},
    {SDL_SCANCODE_KP_7, OAPI_KEY_NUMPAD7}, {SDL_SCANCODE_KP_8, OAPI_KEY_NUMPAD8},
    {SDL_SCANCODE_KP_9, OAPI_KEY_NUMPAD9}, {SDL_SCANCODE_KP_0, OAPI_KEY_NUMPAD0},
    {SDL_SCANCODE_KP_PERIOD, OAPI_KEY_DECIMAL}, {SDL_SCANCODE_KP_ENTER, OAPI_KEY_NUMPADENTER}
};

oapi::SdkPoint FramebufferPoint(float x, float y, float density)
{
    return {int(x * density), int(y * density)};
}

bool ClipViewportLine(double& x0, double& y0, double& x1, double& y1, double maxX, double maxY)
{
    double t0 = 0.0, t1 = 1.0;
    const double dx = x1 - x0, dy = y1 - y0;
    const auto clip = [&](double p, double q) {
        if (std::abs(p) < 1e-12) return q >= 0.0;
        const double r = q / p;
        if (p < 0.0) {
            if (r > t1) return false;
            if (r > t0) t0 = r;
        } else {
            if (r < t0) return false;
            if (r < t1) t1 = r;
        }
        return true;
    };
    if (!clip(-dx, x0) || !clip(dx, maxX - x0) || !clip(-dy, y0) || !clip(dy, maxY - y0)) return false;
    const double nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
    const double nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
    x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
    return true;
}

struct PlanetariumSphere final : oapi::CelestialSphere {
    PlanetariumSphere(oapi::SphereClient* client, const int& w, const int& h)
        : oapi::CelestialSphere(client), w_(w), h_(h),
          lines_(LoadConstellationLines()),
          bounds_(LoadConstellationBoundaries()) {}

    std::vector<oapi::CelestialSphere::StarRenderRec> ReadStars() const { return LoadStars(); }
    const std::vector<VECTOR3>& Lines() const { return lines_; }
    const std::vector<VECTOR3>& Bounds() const { return bounds_; }
    MATRIX3 CelestialRotation() const { return Ecliptic_CelestialAtEpoch(); }

    bool EclDir2WindowPos(const VECTOR3& dir, int& x, int& y) const override
    {
        if (w_ <= 0 || h_ <= 0) return false;
        MATRIX3 camRot;
        oapiCameraRotationMatrix(&camRot);
        const VECTOR3 c = tmul(camRot, dir);
        if (c.z <= 0.01) return false;
        const double f = 0.5 * h_ / std::tan(oapiCameraAperture());
        x = int(std::lround(0.5 * w_ + c.x * f / c.z));
        y = int(std::lround(0.5 * h_ - c.y * f / c.z));
        return x >= 0 && x < w_ && y >= 0 && y < h_;
    }

private:
    const int& w_;
    const int& h_;
    std::vector<VECTOR3> lines_;
    std::vector<VECTOR3> bounds_;
};

class Client final : public NativeGraphics {
public:
    ~Client() override { Close(); }

    void Open() override
    {
#ifdef ORBITER_DXVK_NATIVE
        const char* wsi = SDL_getenv_unsafe("DXVK_WSI_DRIVER");
        if (!wsi || std::strcmp(wsi, "SDL3") != 0)
            Require(SDL_setenv_unsafe("DXVK_WSI_DRIVER", "SDL3", 1) == 0, "Select DXVK SDL3 window system");
        const char* configFile = SDL_getenv_unsafe("DXVK_CONFIG_FILE");
        bool hasDepthOption = false;
        {
            std::ifstream optionsFile(configFile && *configFile ? configFile : "dxvk.conf");
            for (std::string line; std::getline(optionsFile, line); ) {
                const auto key = line.find_first_not_of(" \t");
                constexpr char option[] = "d3d9.useD32forD24";
                if (key != std::string::npos && line.compare(key, sizeof(option) - 1, option) == 0) {
                    hasDepthOption = true;
                    break;
                }
            }
        }
        if (!hasDepthOption) {
            const char* previous = SDL_getenv_unsafe("DXVK_CONFIG");
            if (!previous || !std::strstr(previous, "d3d9.useD32forD24")) {
                const std::string options = std::string("d3d9.useD32forD24 = True;") + (previous ? previous : "");
                SDL_setenv_unsafe("DXVK_CONFIG", options.c_str(), 1);
            }
        }
#endif
        Require(SDL_InitSubSystem(SDL_INIT_VIDEO), "Initialize SDL video");
        initialized_ = true;
        joystick_.Open();
        scene_.SetVisualRegistration([](OBJHANDLE h,VISHANDLE v) {
            if (v) RenderRegisterVisual(h,v); else RenderUnregisterVisual(h);
        });
        const auto& config = GetNativeRenderContext().configuration->CfgDevPrm;
        SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        if (config.bFullscreen) flags |= SDL_WINDOW_FULLSCREEN;
        int winW = config.WinW, winH = config.WinH;
        if (!config.bFullscreen) {
            const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
            const float scale = primary ? SDL_GetDisplayContentScale(primary) : 1.0f;
            if (std::isfinite(scale) && scale > 1.0f) {
                winW = std::max(320, int(std::lround(config.WinW / scale)));
                winH = std::max(200, int(std::lround(config.WinH / scale)));
            }
        }
        window_ = SDL_CreateWindow(windowTitle, winW, winH, flags);
        Require(window_ != nullptr, "Open SDL window");
        SDL_GetWindowSizeInPixels(window_, &width_, &height_);
        scene_.SetOverlaySize(unsigned(std::max(0, width_)), unsigned(std::max(0, height_)));
        scene_.Open(window_, [](OBJHANDLE base) {
            OrbiterScene::BaseGeometry geometry;
            oapi::UInt32 surfaceCount = 0, buildingCount = 0;
            geometry.tileCount = RenderBaseTiles(base, &geometry.tiles);
            RenderBaseStructures(base, &geometry.surfaces, &surfaceCount, &geometry.buildings, &buildingCount);
            geometry.surfaceCount = surfaceCount;
            geometry.buildingCount = buildingCount;
            return geometry;
        }, GetNativeRenderContext().configuration->CfgVisualPrm.bShadows,
            orbiter::graphics::SceneSamples(*GetNativeRenderContext().configuration));
        capturePending_ = !GetNativeRenderContext().evidence.empty();
    }

    RenderInput Poll() override
    {
        RenderInput input;
        // SDL pointer positions use window coordinates. Orbiter picks in framebuffer pixels.
        const float density = SDL_GetWindowPixelDensity(window_);
        const auto mouse = [&](RenderMouseAction action, float x, float y, double wheel = 0) {
            const auto point = FramebufferPoint(x, y, density);
            input.mouse.push_back({action, point.x, point.y, wheel});
        };
        bool captureKeys = false;
#ifdef ORBITER_SHARED_IMGUI
        captureKeys = guiReady_ && CockpitGuiCapturesKeyboard();
#endif
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
#ifdef ORBITER_SHARED_IMGUI
            if (guiReady_) ImGui_ImplSDL3_ProcessEvent(&event);
#endif
            switch (event.type) {
            case SDL_EVENT_JOYSTICK_ADDED:
            case SDL_EVENT_JOYSTICK_REMOVED:
                joystick_.Refresh();
                break;
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                input.close = true;
                break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP: {
                const bool down = event.type == SDL_EVENT_KEY_DOWN;
                if (captureKeys && down) break;
                if (down && event.key.scancode == SDL_SCANCODE_ESCAPE) input.close = true;
                if (!event.key.repeat) {
                    for (const auto& key : flightKeys) {
                        if (key.scan == event.key.scancode) {
                            input.flight.events.push_back({key.key, down});
                            break;
                        }
                    }
                }
                break;
            }
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                input.mouse.push_back({RenderMouseAction::LeftUp, 0, 0, 0});
                input.mouse.push_back({RenderMouseAction::RightUp, 0, 0, 0});
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (SDL_GetWindowRelativeMouseMode(window_)) {
                    cameraCursor_.x += event.motion.xrel;
                    cameraCursor_.y += event.motion.yrel;
                    mouse(RenderMouseAction::Move, cameraCursor_.x, cameraCursor_.y);
                } else {
                    mouse(RenderMouseAction::Move, event.motion.x, event.motion.y);
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                if (event.button.button != SDL_BUTTON_LEFT && event.button.button != SDL_BUTTON_RIGHT) break;
                const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                const bool left = event.button.button == SDL_BUTTON_LEFT;
                const auto action = left ? (down ? RenderMouseAction::LeftDown : RenderMouseAction::LeftUp)
                    : (down ? RenderMouseAction::RightDown : RenderMouseAction::RightUp);
                mouse(action, event.button.x, event.button.y);
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL:
                mouse(RenderMouseAction::Wheel, event.wheel.mouse_x, event.wheel.mouse_y, event.wheel.y);
                break;
            default:
                break;
            }
        }
        if (!captureKeys && SDL_GetKeyboardFocus() == window_) {
            const auto* pressed = SDL_GetKeyboardState(nullptr);
            for (const auto& key : flightKeys) input.flight.keys[key.key] = pressed[key.scan] ? char(0x80) : 0;
        }
        joystick_.Poll(!captureKeys && SDL_GetKeyboardFocus() == window_, input);
        SDL_GetWindowSizeInPixels(window_, &input.width, &input.height);
        return input;
    }

    void Resize(int width, int height) override {
        width_ = width; height_ = height;
        scene_.SetOverlaySize(unsigned(std::max(0, width_)), unsigned(std::max(0, height_)));
    }
    void PostCreation() override
    {
        scene_.OpenWorld(
            [&](const char* name) {
                char path[4096] = {};
                return RenderTexturePath(name, path, true, sizeof(path)) ? std::filesystem::path(path) / "Archive" / "Surf.tree" : std::filesystem::path{};
            },
            [&](const char* filename) {
                char path[4096] = {};
                if (RenderTexturePath(filename, path, true, sizeof(path)) && std::filesystem::is_regular_file(path))
                    return std::filesystem::path(path);
                if (RenderTexturePath(filename, path, false, sizeof(path)) && std::filesystem::is_regular_file(path))
                    return std::filesystem::path(path);
                return std::filesystem::path{};
            });
        try {
            planetarium_ = std::make_unique<PlanetariumSphere>(this, width_, height_);
            const auto stars = planetarium_->ReadStars();
            std::vector<Vertex> vertices;
            vertices.reserve(stars.size());
            for (const auto& star : stars) {
                vertices.push_back({
                    {float(star.pos.x), float(star.pos.y), float(star.pos.z)},
                    {float(star.col.x), float(star.col.y), float(star.col.z)},
                    {float(star.brightness), 0.0f}
                });
            }
            scene_.SetStars(vertices);
        } catch (const std::exception& err) {
            planetarium_.reset();
            std::clog << clientName << " stars: " << err.what() << '\n';
        }
        exhaustTexture_ = LoadSurface("Exhaust.dds");
        trailTexture_ = LoadSurface("Contrail1.dds");
        const auto& evidence = GetNativeRenderContext().evidence;
        if (!evidence.empty()) {
            effectTrace_.open(evidence/"flight-effects.csv");
            effectTrace_ << "seconds,flames,diffuse,emissive,reentry,vertices,capture\n";
        }
        loaded_ = true;
    }
    void UpdatePhysicsVisuals() override { scene_.UpdateAttachmentPoses(); if (loaded_) effects_.Advance(); }
    void Render() override {
        scene_.SetOverlaySize(unsigned(std::max(0, width_)), unsigned(std::max(0, height_)));
        scene_.BeginPanelFrame();
        RenderPlanetarium();
    }

    bool Present() override
    {
        const auto& context = GetNativeRenderContext();
        // Fixed steps accumulate roundoff at capture boundaries (e.g. 160 x 0.05 s).
        const bool capture = capturePending_ && oapiGetSimTime() + 1e-9 >= context.captureTime;
        const auto& visual = context.configuration->CfgVisualPrm;
        scene_.GatherLocalLights(loaded_ && visual.bLocalLight, visual.MaxLight);
        if (loaded_) {
            auto& frame = effects_.Build(exhaustTexture_,trailTexture_);
            scene_.SetEffects(&frame);
            if (effectTrace_.is_open()) effectTrace_ << oapiGetSimTime() << ',' << frame.flames << ','
                << frame.smoke << ',' << frame.glow << ',' << frame.reentry << ',' << frame.vertices.size() << ',' << capture << '\n';
        }
        if (capture) {
            scene_.CaptureFrame(context.evidence / frameFile);
            capturePending_ = false;
        }
        return scene_.Present(unsigned(width_), unsigned(height_), context.configuration->CfgVisualPrm.bVesselShadows,
            PilotDisplays(loaded_, RenderCockpitVcHud, RenderCockpitVcMfd));
    }
    void CloseSession() override
    {
        SetCameraRotation(false);
        planetarium_.reset();
        scene_.SetEffects(nullptr);
        effects_.Clear();
        if (exhaustTexture_) scene_.Release(exhaustTexture_);
        if (trailTexture_) scene_.Release(trailTexture_);
        exhaustTexture_ = trailTexture_ = nullptr;
        if (effectTrace_.is_open()) effectTrace_.close();
        scene_.CloseWorld();
        loaded_ = false;
    }
    void Close() override
    {
        ShutdownGui();
        scene_.Close();
        if (window_) SDL_DestroyWindow(window_);
        window_ = nullptr;
        joystick_.Close();
        if (initialized_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        initialized_ = false;
    }

    SURFHANDLE LoadTextureResource(const char* name, oapi::UInt32) override { return LoadSurface(name); }
    SURFHANDLE clbkLoadSurface(const char* name, oapi::UInt32, bool path) override { return LoadSurface(name, path); }
    bool ReleaseTextureResource(SURFHANDLE handle) override { return scene_.Release(handle); }
    const void* GetConfigParam(oapi::UInt32 type) const override { return RenderConfig(type); }
    const std::vector<LABELLIST>& GetCelestialMarkers() const override { return RenderCelestialMarkers(); }
    void clbkGetViewportSize(oapi::UInt32* width, oapi::UInt32* height) const override
    { *width = oapi::UInt32(width_); *height = oapi::UInt32(height_); }

    SURFHANDLE clbkCreateSurfaceEx(oapi::UInt32 width, oapi::UInt32 height, oapi::UInt32) override
    { return scene_.Create(width, height); }
    SURFHANDLE clbkCreateTexture(oapi::UInt32 width, oapi::UInt32 height) override
    { return scene_.Create(width, height); }
    SURFHANDLE CreateSurfaceResource(int width, int height) override
    { return width > 0 && height > 0 ? scene_.Create(unsigned(width), unsigned(height)) : nullptr; }

    bool clbkGetSurfaceSize(SURFHANDLE handle, oapi::UInt32* width, oapi::UInt32* height) override
    { return scene_.Size(handle, *width, *height); }
    void clbkIncrSurfaceRef(SURFHANDLE handle) override { scene_.Retain(handle); }
    bool clbkReleaseSurface(SURFHANDLE handle) override { return scene_.Release(handle); }

    bool clbkBlt(SURFHANDLE target, oapi::UInt32 x, oapi::UInt32 y, SURFHANDLE source, oapi::UInt32 flag) const override
    {
        unsigned width, height;
        return scene_.Size(source, width, height) && scene_.Blit(target, x, y, source, 0, 0, width, height, flag);
    }

    bool clbkBlt(SURFHANDLE target, oapi::UInt32 x, oapi::UInt32 y, SURFHANDLE source,
        oapi::UInt32 sx, oapi::UInt32 sy, oapi::UInt32 width, oapi::UInt32 height, oapi::UInt32 flag) const override
    { return scene_.Blit(target, x, y, source, sx, sy, width, height, flag); }

    bool clbkFillSurface(SURFHANDLE handle, oapi::UInt32 color) const override
    {
        unsigned width, height;
        return scene_.Size(handle, width, height) && scene_.Fill(handle, 0, 0, width, height, color);
    }
    bool clbkFillSurface(SURFHANDLE handle, oapi::UInt32 x, oapi::UInt32 y, oapi::UInt32 width,
        oapi::UInt32 height, oapi::UInt32 color) const override
    { return scene_.Fill(handle, x, y, width, height, color); }

    oapi::UInt32 clbkGetDeviceColour(std::uint8_t r, std::uint8_t g, std::uint8_t b) override
    { return std::uint32_t(r) | (std::uint32_t(g) << 8) | (std::uint32_t(b) << 16); }

    int DesktopHeight() const override
    {
        const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
        return mode ? mode->h : height_;
    }
    oapi::SdkPoint CursorPosition() const override
    {
        SDL_FPoint cursor = cameraCursor_;
        if (!SDL_GetWindowRelativeMouseMode(window_)) SDL_GetMouseState(&cursor.x, &cursor.y);
        return FramebufferPoint(cursor.x, cursor.y, SDL_GetWindowPixelDensity(window_));
    }
    void SetCursorPosition(oapi::SdkPoint point) override
    {
        const float density = SDL_GetWindowPixelDensity(window_);
        if (density <= 0) return;
        const SDL_FPoint cursor{point.x / density, point.y / density};
        if (SDL_GetWindowRelativeMouseMode(window_)) {
            // Orbiter recentres after every drag step. Keep its anchor virtual while grabbed.
            cameraCursor_ = cursor;
        } else {
            SDL_WarpMouseInWindow(window_, cursor.x, cursor.y);
        }
    }
    void SetCameraRotation(bool active) override
    {
        auto& context = GetNativeRenderContext();
        if (active == context.cameraRotating) return;
        if (active) {
            SDL_GetMouseState(&cameraCursor_.x, &cameraCursor_.y);
            if (!SDL_SetWindowRelativeMouseMode(window_, true)) SDL_SetWindowMouseGrab(window_, true);
        } else if (SDL_GetWindowRelativeMouseMode(window_)) {
            SDL_WarpMouseInWindow(window_, cameraCursor_.x, cameraCursor_.y);
            SDL_SetWindowRelativeMouseMode(window_, false);
        } else {
            SDL_SetWindowMouseGrab(window_, false);
        }
        context.cameraRotating = active;
    }

    oapi::Font* CreateFontResource(int height, bool prop, const char* face, FontStyle style, int orientation) override
    { return new CockpitFont(height, prop, face, style, orientation); }
    void ReleaseFontResource(oapi::Font* font) override { delete font; }
    oapi::Pen* CreatePenResource(int style, int width, oapi::UInt32 color) override
    { return new CockpitPen(style, width, color); }
    void ReleasePenResource(oapi::Pen* pen) override { delete pen; }
    oapi::Brush* CreateBrushResource(oapi::UInt32 color) override { return new CockpitBrush(color); }
    void ReleaseBrushResource(oapi::Brush* brush) override { delete brush; }

#ifdef ORBITER_SHARED_IMGUI
    void InitGui() override
    {
#ifdef ORBITER_DXVK_IMGUI
        Require(ImGui_ImplSDL3_InitForOther(window_), "Initialize SDL dialog input");
#else
        Require(ImGui_ImplSDL3_InitForSDLGPU(window_), "Initialize SDL dialog input");
#endif
        try {
            scene_.InitGui();
            guiReady_ = true;
        } catch (...) {
            ImGui_ImplSDL3_Shutdown();
            throw;
        }
    }
    void NewGuiFrame() override
    {
        scene_.NewGuiFrame();
        ImGui_ImplSDL3_NewFrame();
    }
    void RenderGui() override { scene_.FinishGui(); }
    void ShutdownGui() override
    {
        if (!guiReady_) return;
        scene_.ShutdownGui();
        ImGui_ImplSDL3_Shutdown();
        guiReady_ = false;
    }
    void ReplayGuiInput(const std::string& event, int x, int y, const std::string& value) override
    {
        auto& io = ImGui::GetIO();
        if (event == "move" || event == "left_down" || event == "popup_down" || event == "left_up") {
            SDL_WarpMouseInWindow(window_, float(x), float(y));
            io.AddMousePosEvent(float(x), float(y));
            if (event != "move") io.AddMouseButtonEvent(0, event != "left_up");
        } else if ((event == "key_down" || event == "key_up") && x == 13) {
            io.AddKeyEvent(ImGuiKey_Enter, event == "key_down");
        } else if (event == "text") {
            io.AddInputCharactersUTF8(value.c_str());
        } else {
            throw std::invalid_argument("Unsupported dialog replay input: " + event);
        }
    }
#else
    void InitGui() override {}
    void NewGuiFrame() override {}
    void RenderGui() override {}
    void ShutdownGui() override {}
    void ReplayGuiInput(const std::string&, int, int, const std::string&) override {}
#endif
    void Status(const std::string&) override
    {
        if (SDL_GetTicks() < nextTitle_) return;
        nextTitle_ = SDL_GetTicks() + 250;
        SDL_SetWindowTitle(window_, scene_.FlightTitle().c_str());
    }
    void NewVessel(OBJHANDLE) override {}
    void DeleteVessel(OBJHANDLE handle) override { scene_.RemoveVessel(handle); }
    void StoreMesh(MESHHANDLE, const char*) override {}
    void VisualEvent(OBJHANDLE obj, VISHANDLE vis, oapi::UInt32 msg, std::uintptr_t context) override
    { scene_.VisualEvent(obj, vis, msg, context); }
    std::vector<NativeJoystickDevice> Joysticks() const override { return joystick_.Devices(); }
    bool clbkSetSurfaceColourKey(SURFHANDLE surface, oapi::UInt32 color) override
    { return scene_.SetColorKey(surface, color); }
    std::unique_ptr<NativeGraphicsContext> SaveGraphicsContext() override { return SaveInstrumentGraphicsContext(); }
    std::unique_ptr<NativeGraphicsContext> ActivateMainGraphicsContext() override { return ActivateInstrumentMainContext(); }
    std::unique_ptr<NativeInstrumentTarget> CreateInstrumentTarget(int w, int h) override { return CreateInstrumentRenderTarget(w, h); }
    bool UploadSurfacePixels(SURFHANDLE surface, int width, int height, const std::vector<std::uint8_t>& pixels) override
    {
        if (!surface || width <= 0 || height <= 0 || pixels.size() != std::size_t(width) * std::size_t(height) * 4)
            return false;
        auto* tex = scene_.Writable(surface);
        if (!tex || tex->width != unsigned(width) || tex->height != unsigned(height)) return false;
        std::memcpy(tex->pixels.data(), pixels.data(), pixels.size());
        return true;
    }
    bool clbkGetRenderParam(oapi::UInt32 param, oapi::UInt32* value) const override
    {
        if (!value) return false;
        switch (param) {
        case RP_COLOURDEPTH:     *value = 32; return true;
        case RP_ZBUFFERDEPTH:    *value = 24; return true;
        case RP_STENCILDEPTH:    *value = 8;  return true;
        case RP_MAXLIGHTS:       *value = 8;  return true;
        case RP_ISTLDEVICE:      *value = 1;  return true;
        case RP_REQUIRETEXPOW2:  *value = 0;  return true;
        default:                 return false;
        }
    }
    bool clbkScaleBlt(SURFHANDLE tgt, oapi::UInt32 tx, oapi::UInt32 ty, oapi::UInt32 tw, oapi::UInt32 th,
        SURFHANDLE src, oapi::UInt32 sx, oapi::UInt32 sy, oapi::UInt32 sw, oapi::UInt32 sh, oapi::UInt32 flag) const override
    { return scene_.ScaleBlit(tgt, tx, ty, tw, th, src, sx, sy, sw, sh, flag); }
    void clbkRender2DPanel(SURFHANDLE* surfaces, MESHHANDLE mesh, MATRIX3* tx, bool additive) override
    { clbkRender2DPanel(surfaces, mesh, tx, 1.0f, additive); }
    void clbkRender2DPanel(SURFHANDLE* surfaces, MESHHANDLE mesh, MATRIX3* tx, float alpha, bool additive) override
    {
        if (!mesh) return;
        static const MATRIX3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
        scene_.Panel(surfaces, mesh, tx ? *tx : identity, alpha, additive, RenderCockpitMfd);
    }
#ifdef ORBITER_SHARED_IMGUI
    std::uint64_t GuiTextureId(SURFHANDLE s) override { return scene_.GuiTexture(s); }
#else
    std::uint64_t GuiTextureId(SURFHANDLE) override { return 0; }
#endif
    oapi::Sketchpad* AcquireSketchpad(SURFHANDLE s) override { return OpenCockpitSketchpad(scene_,s); }
    oapi::Sketchpad* AcquireRasterSketchpad(SURFHANDLE s) override { return AcquireSketchpad(s); }
    void ReleaseSketchpadResource(oapi::Sketchpad* pad) override { delete pad; }
    int MeshGroup(DEVMESHHANDLE m, oapi::UInt32 i, GROUPREQUESTSPEC* s) override { return scene_.ReadMeshGroup(m,i,s); }
    MESHHANDLE clbkGetMesh(VISHANDLE v, oapi::UInt i) override { return scene_.DeviceMesh(v,i); }
    int EditMeshGroup(DEVMESHHANDLE m, int i, GROUPEDITSPEC* s) override { return scene_.EditMeshGroup(m,i,s); }
    bool SetMeshTexture(DEVMESHHANDLE m, int i, SURFHANDLE t) override { return scene_.SetMeshTexture(m,i,t); }
    bool clbkSaveSurfaceToImage(SURFHANDLE, const char*, oapi::ImageFileFormat, float) override { return false; }
    bool SetMeshProperty(DEVMESHHANDLE, int, int) override { return false; }
    int SetMeshMaterial(DEVMESHHANDLE m, int i, const MATERIAL* s) override { return scene_.SetMeshMaterial(m,i,s); }
    oapi::ParticleStream* Exhaust(PARTICLESTREAMSPEC* spec, OBJHANDLE object, const double* level,
        const VECTOR3* pos, const VECTOR3* dir) override
    {
        auto* stream = effects_.Create(this,spec);
        stream->Attach(object, pos, dir, level);
        return stream;
    }
    oapi::ParticleStream* Exhaust(PARTICLESTREAMSPEC* spec, OBJHANDLE object, const double* level,
        const VECTOR3& pos, const VECTOR3& dir) override
    {
        auto* stream = effects_.Create(this,spec);
        stream->Attach(object, pos, dir, level);
        return stream;
    }
    oapi::ParticleStream* Reentry(PARTICLESTREAMSPEC* spec, OBJHANDLE ship) override
    { return effects_.Create(this,spec,ship); }

private:
    void RenderPlanetarium()
    {
        if (!loaded_ || !planetarium_ || width_ <= 0 || height_ <= 0) return;
        const auto plnmode = *static_cast<const oapi::UInt32*>(GetConfigParam(CFGPRM_PLANETARIUMFLAG));
        const auto markermode = *static_cast<const oapi::UInt32*>(GetConfigParam(CFGPRM_SURFMARKERFLAG));
        if (!(plnmode & PLN_ENABLE) && !(markermode & MKR_ENABLE)) return;

        MATRIX3 camRot;
        VECTOR3 camPos;
        oapiCameraRotationMatrix(&camRot);
        oapiCameraGlobalPos(&camPos);
        const double tanAp = std::tan(oapiCameraAperture());
        if (!(tanAp > 0.0)) return;
        const double f = 0.5 * height_ / tanAp;
        const double cx = 0.5 * width_, cy = 0.5 * height_;
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kDeg2Rad = kPi / 180.0;

        oapi::Sketchpad* skp = nullptr;
        const auto ensureSkp = [&]() {
            if (!skp) {
                skp = AcquireSketchpad(nullptr);
                skp->SetBackgroundMode(oapi::Sketchpad::BK_TRANSPARENT);
                skp->SetTextAlign(oapi::Sketchpad::CENTER, oapi::Sketchpad::BOTTOM);
            }
        };
        const auto drawDirSegment = [&](const VECTOR3& a, const VECTOR3& b) {
            VECTOR3 ca = tmul(camRot, a);
            VECTOR3 cb = tmul(camRot, b);
            constexpr double zMin = 0.01;
            if (ca.z <= zMin && cb.z <= zMin) return;
            if (ca.z <= zMin) ca += (cb - ca) * ((zMin - ca.z) / (cb.z - ca.z));
            else if (cb.z <= zMin) cb += (ca - cb) * ((zMin - cb.z) / (ca.z - cb.z));
            double ax = cx + ca.x * f / ca.z, ay = cy - ca.y * f / ca.z;
            double bx = cx + cb.x * f / cb.z, by = cy - cb.y * f / cb.z;
            if (!ClipViewportLine(ax, ay, bx, by, double(width_ - 1), double(height_ - 1))) return;
            skp->Line(int(std::lround(ax)), int(std::lround(ay)), int(std::lround(bx)), int(std::lround(by)));
        };
        const auto drawSegmentPairs = [&](const std::vector<VECTOR3>& pts, oapi::UInt32 col) {
            if (pts.size() < 2) return;
            ensureSkp();
            CockpitPen pen(1, 1, col);
            skp->SetPen(&pen);
            for (std::size_t i = 0; i + 1 < pts.size(); i += 2) drawDirSegment(pts[i], pts[i + 1]);
            skp->SetPen(nullptr);
        };
        const auto drawGrid = [&](const MATRIX3* rot, bool gridLines, bool equator, oapi::UInt32 gridCol, oapi::UInt32 eqCol) {
            const auto toEcl = [rot](double latRad, double lngRad) {
                const double cl = std::cos(latRad);
                const VECTOR3 v = _V(cl * std::cos(lngRad), std::sin(latRad), cl * std::sin(lngRad));
                return rot ? tmul(*rot, v) : v;
            };
            ensureSkp();
            if (gridLines) {
                CockpitPen pen(1, 1, gridCol);
                skp->SetPen(&pen);
                constexpr int kSeg = 48;
                for (int latDeg = -75; latDeg <= 75; latDeg += 15) {
                    if (equator && latDeg == 0) continue;
                    const double lat = latDeg * kDeg2Rad;
                    VECTOR3 prev = toEcl(lat, 0.0);
                    for (int s = 1; s <= kSeg; ++s) {
                        const VECTOR3 cur = toEcl(lat, (2.0 * kPi * s) / kSeg);
                        drawDirSegment(prev, cur);
                        prev = cur;
                    }
                }
                for (int m = 0; m < 24; ++m) {
                    const double lng = (m * 15.0) * kDeg2Rad;
                    VECTOR3 prev = toEcl(-0.5 * kPi, lng);
                    for (int s = 1; s <= kSeg; ++s) {
                        const VECTOR3 cur = toEcl((-0.5 + double(s) / kSeg) * kPi, lng);
                        drawDirSegment(prev, cur);
                        prev = cur;
                    }
                }
                skp->SetPen(nullptr);
            }
            if (equator) {
                CockpitPen pen(1, 1, eqCol);
                skp->SetPen(&pen);
                constexpr int kEqSeg = 64;
                VECTOR3 prev = toEcl(0.0, 0.0);
                for (int s = 1; s <= kEqSeg; ++s) {
                    const VECTOR3 cur = toEcl(0.0, (2.0 * kPi * s) / kEqSeg);
                    drawDirSegment(prev, cur);
                    prev = cur;
                }
                skp->SetPen(nullptr);
            }
        };

        if (plnmode & PLN_ENABLE) {
            if (plnmode & PLN_EGRID) drawGrid(nullptr, true, true, 0x660000u, 0xCC0000u);
            if (plnmode & (PLN_CGRID | PLN_EQU)) {
                const MATRIX3 celRot = planetarium_->CelestialRotation();
                drawGrid(&celRot, (plnmode & PLN_CGRID) != 0, (plnmode & PLN_EQU) != 0, 0x590059u, 0xB200B2u);
            }
            if (plnmode & PLN_CONST) drawSegmentPairs(planetarium_->Lines(), 0x334D66u);
            if (plnmode & PLN_CNSTBND) drawSegmentPairs(planetarium_->Bounds(), 0x444422u);
            if (plnmode & PLN_CNSTLABEL) planetarium_->RenderConstellationLabels(&skp, (plnmode & PLN_CNSTLONG) != 0);
            if (plnmode & PLN_CCMARK) planetarium_->RenderCelestialMarkers(&skp);
        }

        if (markermode & MKR_ENABLE) {
            const int baseScale = std::max(4, height_ / 80);
            const oapi::UInt32 nObj = oapiGetObjectCount();
            for (oapi::UInt32 i = 0; i < nObj; ++i) {
                OBJHANDLE hObj = oapiGetObjectByIndex(i);
                const int objtp = oapiGetObjectType(hObj);
                if ((markermode & MKR_CMARK) && (objtp == OBJTP_PLANET || objtp == OBJTP_STAR)) {
                    VECTOR3 pp;
                    oapiGetGlobalPos(hObj, &pp);
                    const VECTOR3 rel = pp - camPos;
                    const double dist = length(rel);
                    if (dist > 1.0) {
                        char name[256] = {};
                        oapiGetObjectName(hObj, name, sizeof(name));
                        planetarium_->EnsureMarkerDrawingContext(&skp, planetarium_->MarkerFont(),
                            planetarium_->MarkerColor(0), planetarium_->MarkerPen(0));
                        planetarium_->RenderMarker(skp, rel / dist, name, "", 0, baseScale);
                    }
                }
                if ((markermode & MKR_SURFMARK) && objtp == OBJTP_PLANET) {
                    const SceneLabelList* list = nullptr;
                    const oapi::UInt32 nlist = RenderSurfaceMarkers(hObj, &list);
                    if (nlist > 0 && list) {
                        VECTOR3 ppos;
                        MATRIX3 prot;
                        oapiGetGlobalPos(hObj, &ppos);
                        oapiGetRotationMatrix(hObj, &prot);
                        const VECTOR3 relCam = camPos - ppos;
                        const double dist = length(relCam);
                        const double apprad = (dist > 1.0) ? oapiGetSize(hObj) / (dist * tanAp) : 0.0;
                        const VECTOR3 cpos = tmul(prot, relCam);
                        for (oapi::UInt32 n = 0; n < nlist; ++n) {
                            if (!list[n].active || apprad * list[n].distfac <= 0.35) continue;
                            const oapi::UInt32 cidx = oapi::UInt32(list[n].colour) < 7u ? oapi::UInt32(list[n].colour) : 6u;
                            const int sz = std::max(3, int(std::lround(height_ / 80.0 * list[n].size)));
                            planetarium_->EnsureMarkerDrawingContext(&skp, planetarium_->MarkerFont(),
                                planetarium_->MarkerColor(cidx), planetarium_->MarkerPen(cidx));
                            for (const auto& ls : list[n].marker) {
                                if (dotp(ls.pos, cpos - ls.pos) < 0.0) continue;
                                const VECTOR3 sp = mul(prot, ls.pos) + ppos;
                                const VECTOR3 rel = sp - camPos;
                                const double d = length(rel);
                                if (d > 1e-3)
                                    planetarium_->RenderMarker(skp, rel / d, ls.label[0], ls.label[1], list[n].shape, sz);
                            }
                        }
                    }
                }
            }
        }
        if (skp) ReleaseSketchpadResource(skp);
    }
    std::unique_ptr<PlanetariumSphere> planetarium_;
    FlightEffects effects_;
    SURFHANDLE exhaustTexture_ = nullptr, trailTexture_ = nullptr;
    std::ofstream effectTrace_;
    SURFHANDLE LoadSurface(const char* name, bool path = false)
    {
        char resolved[4096] = {};
        if (!name || !RenderTexturePath(name, resolved, path, sizeof(resolved))) return nullptr;
        try {
            return scene_.Load(resolved);
        } catch (const std::exception& error) {
            std::clog << clientName << " texture: " << error.what() << '\n';
            return nullptr;
        }
    }
    mutable OrbiterScene scene_;
    SDL_Window* window_ = nullptr;
    SDL_FPoint cameraCursor_{};
    int width_ = 0;
    int height_ = 0;
#ifdef ORBITER_SHARED_IMGUI
    bool guiReady_ = false;
#endif
    SdlFlightJoystick joystick_;
    bool initialized_ = false;
    bool loaded_ = false;
    bool capturePending_ = false;
    Uint64 nextTitle_ = 0;
};

int ORBITER_NATIVE_CALL Initialize(const OrbiterNativeHost*, void** instance, char* error, uint32_t capacity) noexcept
{
    try {
        *instance = static_cast<NativeGraphics*>(new Client);
        return 0;
    } catch (const std::exception& failure) {
        if (capacity) std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}

void ORBITER_NATIVE_CALL Shutdown(void* instance) noexcept
{
    delete static_cast<NativeGraphics*>(instance);
}

const OrbiterNativeModuleDescriptor descriptor{
    sizeof(descriptor), ORBITER_NATIVE_BOOTSTRAP_VERSION, sizeof(void*),
    ORBITER_NATIVE_GRAPHICS, moduleName, ORBITER_NATIVE_SDK_BUILD,
    ORBITER_NATIVE_CPP_ABI, Initialize, Shutdown
};

} // namespace
} // namespace orbiter::vulkan

extern "C" ORBITER_NATIVE_EXPORT const OrbiterNativeModuleDescriptor*
ORBITER_NATIVE_CALL OrbiterNativeQuery(uint32_t version) noexcept
{
    return version == ORBITER_NATIVE_BOOTSTRAP_VERSION ? &orbiter::vulkan::descriptor : nullptr;
}
