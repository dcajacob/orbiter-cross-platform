// Licensed under the MIT License
#pragma once

#ifdef _WIN32
#include "GraphicsAPI.h"
#else
#include "Production/NativeGraphics.h"
#endif

#include "../OGLClient/OrbitalAppearance.h"
#include <array>
#include <iostream>
#include <string>

namespace orbiter::vulkan {

#ifdef ORBITER_DXVK_NATIVE
inline constexpr char clientName[] = "D3D9/DXVK";
inline constexpr char moduleName[] = "Community D3D9 client (DXVK Native)";
inline constexpr char captureDirEnv[] = "ORBITER_D3D9_CAPTURE_DIR";
inline constexpr char captureFpsEnv[] = "ORBITER_D3D9_CAPTURE_FPS";
inline constexpr char traceEnv[] = "ORBITER_D3D9_FRAME_TRACE";
inline constexpr char windowTitle[] = "Orbiter [D3D9/DXVK]";
inline constexpr char frameFile[] = "d3d9-frame.bmp";
#else
inline constexpr char clientName[] = "Vulkan";
inline constexpr char moduleName[] = "Native Vulkan client";
inline constexpr char captureDirEnv[] = "ORBITER_VULKAN_CAPTURE_DIR";
inline constexpr char captureFpsEnv[] = "ORBITER_VULKAN_CAPTURE_FPS";
inline constexpr char traceEnv[] = "ORBITER_VULKAN_FRAME_TRACE";
inline constexpr char windowTitle[] = "Orbiter [Vulkan]";
inline constexpr char frameFile[] = "vulkan-frame.bmp";
#endif

inline void SceneLog(std::string message)
{
#ifdef _WIN32
    oapiWriteLog(message.data());
#else
    std::clog << message << '\n';
#endif
}

inline VECTOR3 Add(const VECTOR3& a, const VECTOR3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline VECTOR3 Subtract(const VECTOR3& a, const VECTOR3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline VECTOR3 Scale(const VECTOR3& v, double s)
{
    return {v.x * s, v.y * s, v.z * s};
}

inline double Dot(const VECTOR3& a, const VECTOR3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline std::array<VECTOR3, 3> Axes(const MATRIX3& m)
{
    return {{{m.m11, m.m21, m.m31}, {m.m12, m.m22, m.m32}, {m.m13, m.m23, m.m33}}};
}

struct SceneFrame {
    VECTOR3 origin{};
    std::array<VECTOR3, 3> axes{};

    VECTOR3 Rotate(const VECTOR3& v) const
    {
        return Add(Add(Scale(axes[0], v.x), Scale(axes[1], v.y)), Scale(axes[2], v.z));
    }

    VECTOR3 ToGlobal(const VECTOR3& local) const { return Add(origin, Rotate(local)); }

    VECTOR3 ToLocal(const VECTOR3& global) const
    {
        const auto local = Subtract(global, origin);
        return {Dot(axes[0], local), Dot(axes[1], local), Dot(axes[2], local)};
    }
};

inline VECTOR3 DirectionIn(const SceneFrame& frame, const VECTOR3& v)
{
    return {Dot(v, frame.axes[0]), Dot(v, frame.axes[1]), Dot(v, frame.axes[2])};
}

// Positions and camera axes in the body's rotating frame, in double precision.
struct BodyView {
    OBJHANDLE body = nullptr;
    bool atmosphere = false;
    std::array<float,4> cloudWindow{};
    double cloudAltitude = 0, cloudRotation = 0, cloudShadow = 0;
    orbiter::graphics::OrbitalAppearance orbital;
    std::array<float,4> atmScatter{}; // rgb extinction per km, w = topKm
    std::array<float,4> atmColor{};   // rgb color0, w = scaleHeightKm
    SceneFrame camera, ground;
    VECTOR3 sun{};
    double radius = 1.0, altitude = 0.0, horizontal = 1.0, vertical = 1.0;
};
using EarthView = BodyView;

inline SceneFrame ObjectFrame(OBJHANDLE object)
{
    MATRIX3 rotation;
    VECTOR3 position;
    oapiGetRotationMatrix(object, &rotation);
    oapiGetGlobalPos(object, &position);
    return {position, Axes(rotation)};
}

inline VECTOR3 SunPosition()
{
    VECTOR3 sun{};
    if (const auto body = oapiGetGbodyByIndex(0)) oapiGetGlobalPos(body, &sun);
    return sun;
}

} // namespace orbiter::vulkan
