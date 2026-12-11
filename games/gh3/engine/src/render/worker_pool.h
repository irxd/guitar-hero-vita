// SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
// Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#pragma once

#include <SDL3/SDL_atomic.h>  // SDL_CPUPauseInstruction
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_thread.h>

#include <algorithm>
#include <atomic>

#if defined(__vita__)
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

// Splits one loop over the render thread and kWorkers others (on the Vita: the render thread on
// core 0, the workers on cores 1 and 2). One run() at a time, from one thread, and it returns when
// every item is done. A worker that gets no processor time takes no item: the caller does them all.
class WorkerPool {
public:
    using Fn = void (*)(void* context, int item);

    // Made at the first use and kept until the program ends.
    static WorkerPool& instance() {
        static WorkerPool* pool = new WorkerPool;
        return *pool;
    }

    void run(int count, Fn fn, void* context) {
        if (count <= 0) return;
        if (started_ == 0 || count == 1) {
            for (int i = 0; i < count; ++i) fn(context, i);
            return;
        }
        SDL_LockMutex(mutex_);
        fn_ = fn, context_ = context, next_ = 0, count_ = count;
        left_.store(count, std::memory_order_relaxed);  // the mutex publishes it
        SDL_UnlockMutex(mutex_);
        for (int i = 0; i < std::min(started_, count - 1); ++i) SDL_SignalSemaphore(wake_);
        while (work()) {}
        // What is left is at most one item a worker.
        while (left_.load(std::memory_order_acquire) > 0) SDL_CPUPauseInstruction();
    }

private:
    static constexpr int kWorkers = 2;

    WorkerPool() {
        mutex_ = SDL_CreateMutex();
        wake_ = SDL_CreateSemaphore(0);
        if (mutex_ && wake_) {
#if defined(__vita__)
            // Not on a worker's core: it would take turns with it.
            sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_0);
#endif
            for (int i = 0; i < kWorkers; ++i) {
                SDL_Thread* t = SDL_CreateThread(i == 0 ? &threadMain<0> : &threadMain<1>, i == 0 ? "gh3 worker 1" : "gh3 worker 2", this);
                if (!t) break;
                SDL_DetachThread(t);
                ++started_;
            }
        }
        if (started_ < kWorkers) SDL_Log("worker pool: only %d of %d threads started: %s", started_, kWorkers, SDL_GetError());
        else SDL_Log("worker pool: %d threads", started_);
    }

    template <int kIndex>
    static int SDLCALL threadMain(void* self) {
#if defined(__vita__)
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), kIndex == 0 ? SCE_KERNEL_CPU_MASK_USER_1 : SCE_KERNEL_CPU_MASK_USER_2);
#endif
        WorkerPool& p = *static_cast<WorkerPool*>(self);
        for (;;) {
            SDL_WaitSemaphore(p.wake_);
            while (p.work()) {}
        }
        return 0;
    }

    // Does one item; false: none left. A late worker finds next_ at count_, or takes the next run's item.
    bool work() {
        SDL_LockMutex(mutex_);
        if (next_ >= count_) {
            SDL_UnlockMutex(mutex_);
            return false;
        }
        const int item = next_++;
        const Fn fn = fn_;
        void* context = context_;
        SDL_UnlockMutex(mutex_);
        fn(context, item);
        left_.fetch_sub(1, std::memory_order_acq_rel);  // the caller sees what the item wrote
        return true;
    }

    SDL_Mutex* mutex_ = nullptr;
    SDL_Semaphore* wake_ = nullptr;
    std::atomic<int> left_{0};
    Fn fn_ = nullptr;
    void* context_ = nullptr;
    int next_ = 0, count_ = 0;  // under mutex_
    int started_ = 0;
};
