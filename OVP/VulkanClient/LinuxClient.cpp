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
#include <cstdio>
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

class Client final : public NativeGraphics {
public:
    ~Client() override { Close(); }

    void Open() override
    {
        Require(SDL_InitSubSystem(SDL_INIT_VIDEO), "Initialize SDL video");
        initialized_ = true;
        joystick_.Open();
        scene_.SetVisualRegistration([](OBJHANDLE h,VISHANDLE v) {
            if (v) RenderRegisterVisual(h,v); else RenderUnregisterVisual(h);
        });
        const auto& config = GetNativeRenderContext().configuration->CfgDevPrm;
        SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
        if (config.bFullscreen) flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        window_ = SDL_CreateWindow(windowTitle, config.WinW, config.WinH, flags);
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
            struct StarLoader final : oapi::CelestialSphere {
                explicit StarLoader(oapi::SphereClient* client) : oapi::CelestialSphere(client) {}
                bool EclDir2WindowPos(const VECTOR3&, int&, int&) const override { return false; }
                std::vector<oapi::CelestialSphere::StarRenderRec> Read() const { return LoadStars(); }
            };
            StarLoader loader(this);
            const auto stars = loader.Read();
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
    void VisualEvent(OBJHANDLE, VISHANDLE, oapi::UInt32, std::uintptr_t) override {}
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
