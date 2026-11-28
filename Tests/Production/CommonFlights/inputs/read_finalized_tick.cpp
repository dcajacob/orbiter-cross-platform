// Let the stock OpenGL evidence writer read the host's finalized flight tick.
#include "Production/NativeGraphics.h"
#include "TimeData.h"
#include <limits>

extern "C" unsigned OrbiterRemainingStockFinalizedTickV2(unsigned version)
{
    const auto *time = orbiter::production::GetNativeRenderContext().time;
    if (version != 2 || !time || time->FrameCount() >= std::numeric_limits<unsigned>::max())
        return std::numeric_limits<unsigned>::max();
    return static_cast<unsigned>(time->FrameCount());
}
