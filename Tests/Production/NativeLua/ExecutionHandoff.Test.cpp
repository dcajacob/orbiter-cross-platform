// Licensed under the MIT License
#include "Interpreter.h"
#include <atomic>
#include <stdexcept>
#include <thread>
#include <type_traits>

static_assert(std::is_same_v<decltype(&Interpreter::WaitExec), void (Interpreter::*)(oapi::UInt32)>);

int main()
{
    ExecutionHandoff handoff;
    const auto simulator = std::this_thread::get_id();
    std::atomic<bool> checkedInitialOwnership{};
    int frame = 0;
    std::thread worker([&] {
        try {
            handoff.Wait(0);
            std::terminate();
        } catch (const std::runtime_error &) {
            checkedInitialOwnership = true;
        }
        for (int i = 1; i <= 10000; ++i) {
            handoff.Wait(UINT32_MAX);
            if (frame != i - 1) std::terminate();
            if (i == 1) {
                handoff.Wait(0);
                handoff.OnSimulator([&] {
                    if (std::this_thread::get_id() != simulator) std::terminate();
                    // Simulator callbacks may re-enter the current interpreter.
                    handoff.Wait(0);
                    handoff.Release();
                });
                try {
                    handoff.OnSimulator([] { throw std::runtime_error("camera failed"); });
                    std::terminate();
                } catch (const std::runtime_error &e) {
                    if (std::string(e.what()) != "camera failed") std::terminate();
                }
                // Both worker-side execution levels must still be owned.
                handoff.Release();
            }
            frame = i;
            handoff.Release();
        }
    });
    while (!checkedInitialOwnership) std::this_thread::yield();
    // A synchronous chunk nested in its caller must retain the outer turn.
    handoff.Wait(0);
    handoff.Release();
    for (int i = 1; i <= 10000; ++i) {
        handoff.Release();
        handoff.Wait(UINT32_MAX);
        if (frame != i) std::terminate();
    }
    worker.join();
}
