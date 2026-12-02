// Licensed under the MIT License
#pragma once
#include "Production/NativeAbi.h"
#include "Production/NativeCelestialApi.h"
#include "ConfigFile.h"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

struct Sample {
    double t;
    double rad;
    double param[6];
};

class NativeEphemerisBase : public orbiter::native::CelestialModule {
public:
    using CelestialModule::CelestialModule;

    bool clbkAtmParam(double altitude, orbiter::native::AtmosphereOutput* result) override
    {
        if (!GetAtmosphere())
            return false;
        orbiter::native::AtmosphereInput input{};
        input.alt = altitude;
        input.flag = orbiter::native::Atmosphere::PRM_ALT;
        return GetAtmosphere()->clbkParams(&input, result);
    }
};

#define ORBITER_DEFINE_NATIVE_EPHEMERIS_MODULE(ProviderClass, ProviderName) \
namespace { \
int ORBITER_NATIVE_CALL OrbiterNativeEphemerisInit( \
    const OrbiterNativeHost* host, void** value, char* error, std::uint32_t capacity) noexcept \
{ \
    try { \
        if (!host || host->struct_size != sizeof(*host) || !host->context || !value) \
            throw std::runtime_error("Missing celestial initialization context"); \
        const auto& context = *static_cast<const orbiter::native::CelestialInit*>(host->context); \
        *value = static_cast<orbiter::native::CelestialModule*>(new ProviderClass(context)); \
        return 0; \
    } catch (const std::exception& problem) { \
        std::snprintf(error, capacity, "%s", problem.what()); \
        return 1; \
    } catch (...) { \
        std::snprintf(error, capacity, "Unexpected celestial initialization failure"); \
        return 1; \
    } \
} \
void ORBITER_NATIVE_CALL OrbiterNativeEphemerisShutdown(void* value) noexcept \
{ \
    delete static_cast<orbiter::native::CelestialModule*>(value); \
} \
const OrbiterNativeModuleDescriptor orbiterNativeEphemerisDescriptor = { \
    sizeof(orbiterNativeEphemerisDescriptor), ORBITER_NATIVE_BOOTSTRAP_VERSION, sizeof(void*), \
    ORBITER_NATIVE_CELESTIAL, (ProviderName), ORBITER_NATIVE_SDK_BUILD, \
    ORBITER_NATIVE_CPP_ABI, OrbiterNativeEphemerisInit, OrbiterNativeEphemerisShutdown \
}; \
} \
extern "C" ORBITER_NATIVE_EXPORT const OrbiterNativeModuleDescriptor* ORBITER_NATIVE_CALL \
OrbiterNativeQuery(std::uint32_t version) noexcept \
{ \
    return version == ORBITER_NATIVE_BOOTSTRAP_VERSION ? &orbiterNativeEphemerisDescriptor : nullptr; \
}
