// Licensed under the MIT License
#pragma once
#include "NativeParticle.h"
#include <memory>
#include <vector>
#include <cstdint>

namespace orbiter::production {
// View-space positions preserve local precision with the camera in solar-system coordinates.
struct EffectVertex { float position[3], paint[3], uv[2]; };
struct EffectBatch { SURFHANDLE texture; unsigned first, count; bool additive; };
struct EffectFrame {
    std::vector<EffectVertex> vertices;
    std::vector<EffectBatch> batches;
    unsigned flames = 0, smoke = 0, glow = 0, reentry = 0;
};

class FlightEffects {
public:
    FlightEffects();
    ~FlightEffects();
    oapi::ParticleStream* Create(NativeGraphics*, PARTICLESTREAMSPEC*, OBJHANDLE reentry = nullptr);
    void Advance();
    EffectFrame& Build(SURFHANDLE exhaust, SURFHANDLE contrail);
    void Clear();
private:
    class Stream;
    std::vector<std::unique_ptr<Stream>> streams_;
    EffectFrame frame_;
    unsigned seed_ = 1;
    double previous_ = -1;
};
}
