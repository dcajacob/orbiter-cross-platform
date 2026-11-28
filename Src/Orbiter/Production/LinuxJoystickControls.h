// Licensed under the MIT License
#pragma once
#include "JoystickMapping.h"
#include "VelocityOneTouchpad.h"
#include "NativeGraphics.h"
#include "Camera.h"
#include "Config.h"
#include <chrono>

namespace orbiter::production {
class LinuxJoystickControls {
    NativeJoystickState cockpitJoystick;
    std::optional<JoystickMapping> joystickMapping;
    VelocityOneTouchpad joystickTouchpad;
    std::array<bool, 256> previousJoystickButtons{}, armedJoystickButtons{};
    int joystickKeyDevice = -1;
    std::chrono::steady_clock::time_point lastPoll{};
    struct JoystickQuickLook {
        Camera* camera = nullptr;
        Body* target = nullptr;
        bool internal = false;
        ExtCamMode mode = CAMERA_TARGETRELATIVE;
        double phi = 0, theta = 0;

        bool Matches(Camera* view) const
        {
            return camera == view && target == view->Target() && internal == view->IsInternal()
                && (internal || mode == view->GetExtMode());
        }

        void SetDirection(double p, double t) const
        {
            if (internal) {
                // Cancel residual smoothing or an in-progress recenter before snapping.
                camera->ResetCockpitDir(p, t);
                camera->SetCockpitDir(p, t);
            } else {
                camera->AddPhi(2 * (p - camera->Phi()));
                camera->AddTheta(2 * (t - camera->Theta()));
            }
        }

        void Restore(Camera* view)
        {
            if (Matches(view))
                SetDirection(phi, theta);
            camera = nullptr;
        }
    };

    JoystickQuickLook joystickQuickLook;

    void UpdateJoystickCamera(const JoystickMapping& mapping, unsigned rawHat, int physicalButtons,
                              const float* axes, int axisCount, double elapsed)
    {
        const unsigned mode = mapping.CameraControls();
        const unsigned hat = mapping.H1LookDirections(rawHat, physicalButtons);
        auto* camera = GetNativeRenderContext().camera;
        if (joystickQuickLook.camera && !joystickQuickLook.Matches(camera))
            joystickQuickLook = {};
        if (hat && (camera->IsInternal() || camera->GetExtMode() != CAMERA_GROUNDOBSERVER)) {
            if (!joystickQuickLook.camera)
                joystickQuickLook = {camera, camera->Target(), camera->IsInternal(), camera->GetExtMode(),
                                     camera->Phi(), camera->Theta()};
            // Use the same direction conventions as H2 in each view.
            const double angle = (camera->IsInternal() ? 45.0 : -45.0) * RAD;
            joystickQuickLook.SetDirection((bool(hat & 8) - bool(hat & 2)) * angle,
                                           (bool(hat & 1) - bool(hat & 4)) * angle);
            return;
        }
        joystickQuickLook.Restore(camera);

        // H2 is a spring-centered stick. Ignore center noise and rescale beyond it.
        constexpr int deadzone = 1400;
        if (!(mode & JoystickMapping::LookWithH2) || !axes || axisCount <= 4)
            return;
        const double x = NativeJoystickAxis(axes[3], deadzone) / 1000.0;
        const double y = NativeJoystickAxis(axes[4], deadzone) / 1000.0;
        if (x == 0 && y == 0)
            return;
        const double step = std::clamp(elapsed, 0.0, 0.05) / std::max(1.0, std::hypot(x, y));
        if (camera->IsInternal()) {
            // The engine consumes Rotate on its next fixed input step.
            camera->Rotate(-x * step, -y * step, true);
        } else if (camera->GetExtMode() == CAMERA_GROUNDOBSERVER) {
            camera->Rotate(-x * step, -y * step);
        } else {
            camera->ShiftPhi(x * step);
            camera->ShiftTheta(y * step);
        }
    }

    void AddJoystickKeyEvents(const JoystickMapping& mapping, int device, const unsigned char* buttons,
                              int count, int physicalButtons, VelocityOneTouchpad::State touchpad, FlightInput& input)
    {
        const bool sameDevice = device == joystickKeyDevice;
        joystickKeyDevice = buttons ? device : -1;
        if (!sameDevice)
            armedJoystickButtons.fill(false);
        if (device < 0 || !buttons)
            return;
        std::vector<unsigned> triggered;
        for (unsigned i = 0; i < mapping.buttonKeys.size() && int(i) < count; ++i) {
            const auto shortcut = mapping.buttonKeys[i];
            const bool down = buttons[i] == 1;
            if (!down)
                armedJoystickButtons[i] = true;
            else if (sameDevice && armedJoystickButtons[i] && !previousJoystickButtons[i]) {
                if (shortcut && std::find(triggered.begin(), triggered.end(), shortcut) == triggered.end())
                    triggered.push_back(shortcut);
                else if (int(i) < physicalButtons && mapping.UsesH2Recenter(i)) {
                    auto* camera = GetNativeRenderContext().camera;
                    if (camera->IsInternal()) {
                        if (joystickQuickLook.Matches(camera))
                            joystickQuickLook.phi = joystickQuickLook.theta = 0;
                        else
                            camera->ResetCockpitDir();
                    }
                }
            }
            previousJoystickButtons[i] = down;
        }
        if (touchpad.pressed && std::find(triggered.begin(), triggered.end(), mapping.touchpadKey) == triggered.end())
            triggered.push_back(mapping.touchpadKey);
        constexpr std::array<unsigned, 6> modifiers{OAPI_KEY_LSHIFT, OAPI_KEY_RSHIFT,
            OAPI_KEY_LCONTROL, OAPI_KEY_RCONTROL, OAPI_KEY_LALT, OAPI_KEY_RALT};
        for (const auto shortcut : triggered) {
            const unsigned key = shortcut & 255;
            if (input.keys[key])
                continue;
            const auto chord = JoystickModifierKeys(shortcut);
            for (const auto modifier : modifiers) {
                const bool wanted = std::find(chord.begin(), chord.end(), modifier) != chord.end();
                if (wanted != bool(input.keys[modifier]))
                    input.events.push_back({modifier, wanted});
            }
            input.events.push_back({key, true});
            input.events.push_back({key, false});
            for (const auto modifier : modifiers) {
                const bool wanted = std::find(chord.begin(), chord.end(), modifier) != chord.end();
                if (wanted != bool(input.keys[modifier]))
                    input.events.push_back({modifier, bool(input.keys[modifier])});
            }
        }

        // Keep immediate controls such as camera slew responsive while held.
        // Keyboard input takes priority, and each poll has one modifier chord.
        if (!input.events.empty() || std::any_of(input.keys.begin(), input.keys.end(), [](char key) { return key != 0; }))
            return;
        std::optional<std::array<unsigned, 3>> heldModifiers;
        const auto hold = [&](unsigned shortcut) {
            const auto chord = JoystickModifierKeys(shortcut);
            if (heldModifiers && *heldModifiers != chord)
                return;
            heldModifiers = chord;
            input.keys[shortcut & 255] = char(0x80);
            for (const auto modifier : chord)
                if (modifier)
                    input.keys[modifier] = char(0x80);
        };
        for (unsigned i = 0; i < mapping.buttonKeys.size() && int(i) < count; ++i)
            if (mapping.buttonKeys[i] && armedJoystickButtons[i] && buttons[i])
                hold(mapping.buttonKeys[i]);
        if (touchpad.down)
            hold(mapping.touchpadKey);
    }
public:
    void Open() {
        cockpitJoystick.Reset();
        joystickMapping = JoystickMapping::Read(GetNativeRenderContext().configuration->Root);
        joystickTouchpad.Reset();
        joystickKeyDevice = -1;
        joystickQuickLook = {};
        lastPoll = std::chrono::steady_clock::now();
    }
    template<class DeviceGuid> int SelectedSlot(DeviceGuid guid) const {
        if (joystickMapping) return joystickMapping->ConnectedSlot(guid);
        const unsigned index = GetNativeRenderContext().configuration->CfgJoystickPrm.Joy_idx;
        return index > 0 && index <= 16 ? int(index)-1 : -1;
    }
    void DeviceChanged(int device) {
        cockpitJoystick.DeviceChanged(device);
        if (device == joystickKeyDevice) joystickKeyDevice = -1;
    }
    void Suspend() {
        joystickKeyDevice = -1;
        joystickTouchpad.Reset();
        if (joystickQuickLook.camera) joystickQuickLook.Restore(GetNativeRenderContext().camera);
        lastPoll = std::chrono::steady_clock::now();
    }
    void Poll(int device, const char* guid, const float* axes, int count,
              const unsigned char* buttons, int buttonsCount, int physicalButtons,
              unsigned hat, RenderInput& input) {
        auto& render = GetNativeRenderContext();
        const auto& prm = render.configuration->CfgJoystickPrm;
        const auto now = std::chrono::steady_clock::now();
        const double cameraElapsed = std::chrono::duration<double>(now - lastPoll).count();
        lastPoll = now;
        const int alternateButton = joystickMapping ? joystickMapping->alternate : -1;
        const bool alternate = joystickMapping
            ? buttons && alternateButton >= 0 && alternateButton < buttonsCount && buttons[alternateButton] == 1
            : NativeJoystickAlternate(buttons, buttonsCount, guid ? guid : "");
        VelocityOneTouchpad::State touchpad;
        if (joystickMapping && joystickMapping->touchpadKey && guid && IsVelocityOnePcMode(guid))
            touchpad = joystickTouchpad.Poll(true);
        else
            joystickTouchpad.Reset();
        if (joystickMapping)
            AddJoystickKeyEvents(*joystickMapping, device, buttons, buttonsCount, physicalButtons, touchpad, input.flight);
        input.close = input.close || std::any_of(input.flight.events.begin(), input.flight.events.end(),
            [](const FlightKeyEvent& event) { return event.code == OAPI_KEY_ESCAPE && event.down; });
        if (joystickMapping && device >= 0)
            UpdateJoystickCamera(*joystickMapping, hat, physicalButtons, axes, count, cameraElapsed);
        else if (joystickQuickLook.camera)
            joystickQuickLook.Restore(render.camera);
        if (joystickMapping) {
            const auto samples = joystickMapping->Samples(axes, axes ? count : 0);
            const int throttle = joystickMapping->axes[3];
            // A custom mapping always requires deliberate throttle movement
            // on connection, including when a device reconnects in flight.
            cockpitJoystick.Poll(axes ? device : -1, samples.data(), int(samples.size()), 2,
                throttle >= 0 && throttle < count ? 3 : -1,
                prm.Deadzone, prm.ThrottleSaturation, true, input.flight);
        } else {
            cockpitJoystick.Poll(axes ? device : -1,axes,count,render.joystickTwistAxis,
                NativeThrottleAxis(prm.ThrottleAxis,render.joystickThrottleAxis),
                prm.Deadzone,prm.ThrottleSaturation,prm.bThrottleIgnore,input.flight,render.joystickThrottleInverted);
        }
        input.flight.alternate=axes && alternate;
    }
};
}
