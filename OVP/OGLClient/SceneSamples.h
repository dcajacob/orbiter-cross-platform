// Licensed under the MIT License
#pragma once
#include "Config.h"

namespace orbiter::graphics {
// Explicit flight settings take precedence over the native D3D9 legacy setting.
inline int SceneSamples(Config& config, int fallback = 4)
{
    int samples = fallback;
    config.GetInt("SceneAntialias", samples);
    if (samples <= 1) return 1;
    if (samples >= 8) return 8;
    return samples >= 4 ? 4 : 2;
}
}
