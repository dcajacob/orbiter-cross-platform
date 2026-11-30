// Licensed under the MIT License
#pragma once

#include "Production/NativeInstrumentTarget.h"
#include <memory>

namespace orbiter::vulkan {

std::unique_ptr<orbiter::production::NativeGraphicsContext> SaveInstrumentGraphicsContext();
std::unique_ptr<orbiter::production::NativeGraphicsContext> ActivateInstrumentMainContext();
std::unique_ptr<orbiter::production::NativeInstrumentTarget> CreateInstrumentRenderTarget(int width, int height);

} // namespace orbiter::vulkan
