// Licensed under the MIT License
#pragma once
#include "LinuxJoystickControls.h"
#include <SDL3/SDL.h>
#include <linux/input.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <numeric>
#include <cstring>

namespace orbiter::production {
// Launchpad saves GLFW's stable Linux slot, evdev GUID and ascending BTN_* indices.
// SDL supplies hotplug events and samples. Keep its transient instance IDs private.
class SdlFlightJoystick {
    struct Slot {
        SDL_JoystickID id = 0;
        std::string guid;
    };
    std::array<Slot, 16> slots{};
    LinuxJoystickControls controls;
    SDL_Joystick* selected = nullptr;
    int active = -1;
    bool initialized = false;
    std::vector<int> buttonOrder;
    std::vector<float> axes;
    std::vector<unsigned char> buttons;

    static std::string ProfileGuid(SDL_JoystickID id) {
        SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
        // Linux GLFW GUIDs omit SDL's name CRC and driver signature.
        guid.data[2] = guid.data[3] = guid.data[14] = guid.data[15] = 0;
        if (!SDL_GetJoystickVendorForID(id) || !SDL_GetJoystickProductForID(id) ||
            !SDL_GetJoystickProductVersionForID(id)) {
            const char* name = SDL_GetJoystickNameForID(id);
            std::fill(guid.data+4, guid.data+16, 0);
            if (name) std::copy_n(name, std::min<size_t>(11, std::strlen(name)), guid.data+4);
        }
        char text[33]{};
        SDL_GUIDToString(guid, text, sizeof(text));
        return text;
    }

    static std::vector<int> ButtonOrder(SDL_Joystick* stick) {
        const int count = std::max(0, SDL_GetNumJoystickButtons(stick));
        std::vector<int> order(count);
        std::iota(order.begin(), order.end(), 0);
        const char* path = SDL_GetJoystickPath(stick);
        if (!path || std::strncmp(path, "/dev/input/event", 16) != 0) return order;
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return order;
        unsigned char bits[(KEY_CNT + 7)/8]{};
        const int result = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits);
        close(fd);
        if (result < 0) return order;
        // SDL numbers BTN_JOYSTICK and higher first, then keys below it. GLFW
        // skips keyboard keys and counts from BTN_MISC, leaving hats at the end.
        const auto present = [&](int code) { return bits[code/8] & (1u << (code%8)); };
        std::array<int,KEY_CNT> indices{};
        int index = 0;
        for (int code=BTN_JOYSTICK; code<KEY_MAX; ++code)
            if (present(code)) indices[code]=index++;
        for (int code=0; code<BTN_JOYSTICK; ++code)
            if (present(code)) indices[code]=index++;
        if (index != count) return order; // A non-evdev driver has its own layout.
        order.clear();
        for (int code=BTN_MISC; code<KEY_MAX; ++code)
            if (present(code)) order.push_back(indices[code]);
        return order;
    }

    void Deselect() {
        if (active >= 0) controls.DeviceChanged(active);
        if (selected) SDL_CloseJoystick(selected);
        selected = nullptr;
        active = -1;
    }

public:
    void Open() {
        controls.Open();
        initialized = SDL_InitSubSystem(SDL_INIT_JOYSTICK);
        if (initialized) Refresh();
    }
    void Close() {
        if (!initialized) return;
        Deselect();
        slots = {};
        SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
        initialized = false;
    }
    void Refresh() {
        if (!initialized) return;
        int count = 0;
        auto* ids = SDL_GetJoysticks(&count);
        if (!ids) return;
        for (size_t i=0; i<slots.size(); ++i) {
            if (slots[i].id && std::find(ids,ids+count,slots[i].id)==ids+count) {
                if (int(i)==active) Deselect();
                slots[i]={};
            }
        }
        for (int n=0; n<count; ++n) {
            if (std::any_of(slots.begin(),slots.end(),[&](const Slot& slot){ return slot.id==ids[n]; })) continue;
            auto free=std::find_if(slots.begin(),slots.end(),[](const Slot& slot){ return !slot.id; });
            if (free==slots.end()) break;
            *free={ids[n], ProfileGuid(ids[n])};
        }
        SDL_free(ids);
    }
    std::vector<NativeJoystickDevice> Devices() const {
        std::vector<NativeJoystickDevice> result;
        for (size_t i=0; i<slots.size(); ++i) {
            if (!slots[i].id) continue;
            SDL_Joystick* stick=SDL_OpenJoystick(slots[i].id);
            if (!stick) continue;
            const char* name=SDL_GetJoystickName(stick);
            result.push_back({unsigned(i+1), name ? name : "Joystick", SDL_GetNumJoystickAxes(stick)});
            SDL_CloseJoystick(stick);
        }
        return result;
    }
    void Poll(bool focused, RenderInput& input) {
        if (!initialized) return;
        if (!focused) { controls.Suspend(); return; }
        int slot=controls.SelectedSlot([&](int i) {
            return slots[i].id ? slots[i].guid.c_str() : nullptr;
        });
        if (slot>=0 && !slots[slot].id) slot=-1;
        if (active!=slot) {
            Deselect();
            if (slot>=0 && (selected=SDL_OpenJoystick(slots[slot].id))) {
                active=slot;
                buttonOrder=ButtonOrder(selected);
                axes.resize(std::max(0,SDL_GetNumJoystickAxes(selected)));
            }
        }
        if (!selected) { controls.Poll(-1,nullptr,nullptr,0,nullptr,0,0,0,input); return; }
        for (size_t i=0; i<axes.size(); ++i) {
            const int value=SDL_GetJoystickAxis(selected,int(i));
            axes[i]=value/(value<0 ? 32768.f : 32767.f);
        }
        const int hats=std::max(0,SDL_GetNumJoystickHats(selected));
        buttons.resize(buttonOrder.size()+4*hats);
        for (size_t i=0; i<buttonOrder.size(); ++i) buttons[i]=SDL_GetJoystickButton(selected,buttonOrder[i]);
        unsigned firstHat=0;
        for (int h=0; h<hats; ++h) {
            const unsigned value=SDL_GetJoystickHat(selected,h);
            if (!h) firstHat=value;
            for (int d=0; d<4; ++d) buttons[buttonOrder.size()+4*h+d]=(value & (1u<<d))!=0;
        }
        controls.Poll(active,slots[active].guid.c_str(),axes.data(),int(axes.size()),buttons.data(),
                      int(buttons.size()),int(buttonOrder.size()),firstHat,input);
    }
};
}
