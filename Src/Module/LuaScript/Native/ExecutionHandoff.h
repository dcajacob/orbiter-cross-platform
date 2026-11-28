// Licensed under the MIT License
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <functional>
#include <future>
#include <utility>
#include <stdexcept>
#include <thread>

// LuaInline alternates a single interpreter worker with the simulator thread.
// The creator starts with execution permission. Nested calls (ProcessChunk)
// keep the permission until the outermost EndExec releases it.
class ExecutionHandoff {
public:
    void Wait(std::uint32_t timeout)
    {
        const auto caller = std::this_thread::get_id();
        std::unique_lock lock(mutex);
        auto ready = [&] { return hostTurn == (caller == simulator) && (!depth || owner == caller); };
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
        for (;;) {
            if (timeout == UINT32_MAX) {
                changed.wait(lock, ready);
            } else if (!changed.wait_until(lock, deadline, ready)) {
                throw std::runtime_error("Timed out waiting for Orbiter interpreter execution");
            }
            owner = caller;
            ++depth;
            if (caller != simulator || !simulatorCall) return;
            // Run the graphics callback on the simulator thread while the worker
            // is blocked, then let the same Lua statement continue in this tick.
            auto *call = std::exchange(simulatorCall, nullptr);
            lock.unlock();
            (*call)();  // packaged_task sends any exception back to the worker
            lock.lock();
            --depth;
            hostTurn = false;
            changed.notify_all();
        }
    }

    void OnSimulator(std::function<void()> action)
    {
        const auto caller = std::this_thread::get_id();
        if (caller == simulator) {
            action();
            return;
        }
        std::packaged_task<void()> call(std::move(action));
        auto result = call.get_future();
        std::unique_lock lock(mutex);
        if (!depth || owner != caller || simulatorCall)
            throw std::logic_error("Interpreter worker does not own execution");
        const unsigned workerDepth = std::exchange(depth, 0);
        simulatorCall = &call;
        hostTurn = true;
        changed.notify_all();
        changed.wait(lock, [&] { return !hostTurn && !depth && !simulatorCall; });
        owner = caller;
        depth = workerDepth;
        lock.unlock();
        result.get();
    }

    void Release()
    {
        std::lock_guard lock(mutex);
        if (!depth || owner != std::this_thread::get_id())
            throw std::logic_error("Interpreter execution released by a thread without permission");
        if (--depth == 0) {
            hostTurn = !hostTurn;
            changed.notify_all();
        }
    }

private:
    const std::thread::id simulator = std::this_thread::get_id();
    std::thread::id owner = simulator;
    std::mutex mutex;
    std::condition_variable changed;
    std::packaged_task<void()> *simulatorCall = nullptr;
    bool hostTurn = true;
    unsigned depth = 1;
};
