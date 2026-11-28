// Copyright 2022 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <future>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gfxstream/common/logging.h"
#include "gfxstream/host/astc_cpu_decompressor.h"
#include "astcenc.h"

namespace gfxstream {
namespace host {
namespace vk {
namespace {

constexpr uint32_t kNumThreads = 2;

using Clock = std::chrono::steady_clock;

// Decoder contexts alive in all caches (for the statistics).
std::atomic<size_t> gLiveContexts{0};

const astcenc_swizzle kSwizzle = {ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};

// Used by std::unique_ptr to release the context when the pointer is destroyed
struct AstcencContextDeleter {
    void operator()(astcenc_context* c) { astcenc_context_free(c); }
};

using AstcencContextUniquePtr = std::unique_ptr<astcenc_context, AstcencContextDeleter>;

// Creates a new astcenc_context and wraps it in a smart pointer.
// It is not needed to call astcenc_context_free() on the returned pointer.
// blockWith, blockSize: ASTC block size for the context
// Error: (output param) Where to put the error status. Must not be null.
// Returns nullptr in case of error.
AstcencContextUniquePtr makeDecoderContext(uint32_t blockWidth, uint32_t blockHeight,
                                           astcenc_error* error) {
    astcenc_config config = {};
    *error =
        // TODO(gregschlom): Do we need to pass ASTCENC_PRF_LDR_SRGB here?
        astcenc_config_init(ASTCENC_PRF_LDR, blockWidth, blockHeight, 1, ASTCENC_PRE_FASTEST,
                            ASTCENC_FLG_DECOMPRESS_ONLY, &config);
    if (*error != ASTCENC_SUCCESS) {
        return nullptr;
    }

    astcenc_context* context;
    *error = astcenc_context_alloc(&config, kNumThreads, &context);
    if (*error != ASTCENC_SUCCESS) {
        return nullptr;
    }
    return AstcencContextUniquePtr(context);
}


#if !defined(__clang__) && defined(_MSC_VER)
// AVX2 support detection for Visual Studio
#include <intrin.h>
bool cpuSupportsAvx2()
{
    int data[4];
    __cpuid(data, 0);
    if (data[0] >= 7) {
        __cpuidex(data, 7, 0);
        return data[1] & (1 << 5);  // AVX2 = Bank 7, EBX, bit 5
    }
    return false;
}
#elif defined(__aarch64__)
bool cpuSupportsAvx2()
{
    return false;
}
#else
// AVX2 support detection for GCC and Clang
#include <cpuid.h>
bool cpuSupportsAvx2()
{
    unsigned int data[4];
    if (__get_cpuid_count(7, 0, &data[0], &data[1], &data[2], &data[3])) {
        return data[1] & (1 << 5);  // AVX2 = Bank 7, EBX, bit 5
    }
    return false;
}
#endif

// Returns whether the ASTC decoder can be used on this machine. It might not be available if the
// CPU doesn't support AVX2 instructions for example. Since this call is a bit expensive and never
// changes, the result should be cached.
bool isAstcDecoderAvailable() {
    if (!cpuSupportsAvx2()) return false;
    astcenc_error error;
    // Try getting an arbitrary context. If it works, the decoder is available.
    auto context = makeDecoderContext(5, 5, &error);
    return context != nullptr;
}

// Caches and manages astcenc_context objects.
//
// Each context is fairly large (around 30 MB) and takes a while to construct, so it's important to
// reuse them as much as possible.
//
// While context objects can be reused across multiple threads, they must be used sequentially. To
// avoid having to lock and manage access between threads, we keep one cache per thread. This avoids
// any concurrency issues, at the cost of extra memory.
//
// MAS local (ModAVD/ModAVD#254): contexts unused for a while are freed by evictIdle(). Without it
// a cache could grow to ~400 MB, since there are 13 possible ASTC block sizes, and keep it until
// the emulator exits (Arknights alone: 4 sizes, 130 MB).
//
// Thread-safety: not thread safe. The owner calls everything under one lock, and that same lock
// is held for the whole time a context returned by get() is in use, so evictIdle() can never free
// a context that is being used.
class AstcDecoderContextCache {
   public:
    ~AstcDecoderContextCache() { gLiveContexts -= contextCount(); }

    // Returns a context object for a given ASTC block size, along with the error code if the
    // context initialization failed.
    // In this case, the context will be null, and the status code will be non-zero.
    // |now| becomes the last use of the context; |built| tells whether it was built just now.
    std::pair<astcenc_context*, astcenc_error> get(uint32_t blockWidth, uint32_t blockHeight,
                                                   Clock::time_point now, bool* built) {
        Value& value = mContexts[{blockWidth, blockHeight}];
        *built = false;
        if (value.context == nullptr) {
            value.context = makeDecoderContext(blockWidth, blockHeight, &value.error);
            if (value.context) {
                *built = true;
                ++gLiveContexts;
            }
        }
        value.lastUse = now;
        return {value.context.get(), value.error};
    }

    // Takes the entries last used |idle| or longer before |now| out of the cache. Returns their
    // contexts; the caller frees them (outside the lock).
    std::vector<AstcencContextUniquePtr> evictIdle(Clock::time_point now, Clock::duration idle) {
        std::vector<AstcencContextUniquePtr> freed;
        for (auto it = mContexts.begin(); it != mContexts.end();) {
            if (now - it->second.lastUse >= idle) {
                if (it->second.context) {
                    freed.push_back(std::move(it->second.context));
                    --gLiveContexts;
                }
                it = mContexts.erase(it);
            } else {
                ++it;
            }
        }
        return freed;
    }

    // The oldest last use of any entry, if there is one.
    std::optional<Clock::time_point> oldestUse() const {
        std::optional<Clock::time_point> oldest;
        for (const auto& [key, value] : mContexts) {
            if (!oldest || value.lastUse < *oldest) oldest = value.lastUse;
        }
        return oldest;
    }

    size_t contextCount() const {
        size_t count = 0;
        for (const auto& [key, value] : mContexts) count += value.context != nullptr;
        return count;
    }

   private:
    // Holds the data we use as the cache key
    struct Key {
        uint32_t blockWidth;
        uint32_t blockHeight;

        bool operator==(const Key& other) const {
            return blockWidth == other.blockWidth && blockHeight == other.blockHeight;
        }
    };

    struct Value {
        AstcencContextUniquePtr context = nullptr;
        astcenc_error error = ASTCENC_SUCCESS;
        Clock::time_point lastUse{};
    };

    // Computes the hash of a Key
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            // blockWidth and blockHeight are < 256 (actually, < 16), so this is safe
            return k.blockWidth << 8 | k.blockHeight;
        }
    };

    std::unordered_map<Key, Value, KeyHash> mContexts;
};

// Thread-safety: all public methods are thread-safe
class WorkerThread {
   public:
    explicit WorkerThread() : mThread(&WorkerThread::main, this) {}

    // Terminates the thread. Call wait() to wait until the thread fully exits.
    void terminate() {
        std::lock_guard lock(mWorkerMutex);
        mTerminated = true;
        mWorkerCondition.notify_one();
    }

    // Blocks until the thread exits.
    void wait() { mThread.join(); }

    std::future<astcenc_error> decompress(astcenc_context* context, uint32_t threadIndex,
                                          const uint8_t* data, size_t dataLength,
                                          astcenc_image* image) {
        std::lock_guard lock(mWorkerMutex);
        mTask = std::packaged_task<astcenc_error()>{[=] {
            return astcenc_decompress_image(context, data, dataLength, image, &kSwizzle,
                                            threadIndex);
        }};
        mWorkerCondition.notify_one();
        return mTask.get_future();
    }

   private:
    // Thread's main loop
    void main() {
        while (true) {
            std::packaged_task<astcenc_error()> task;
            {
                std::unique_lock lock(mWorkerMutex);
                mWorkerCondition.wait(lock, [this] { return mTask.valid() || mTerminated; });
                if (mTerminated) return;
                task = std::move(mTask);
            }
            task();
        }
    }

    bool mTerminated = false;
    std::condition_variable mWorkerCondition = {};  // Signals availability of work
    std::mutex mWorkerMutex = {};                   // Mutex used with mWorkerCondition.
    std::packaged_task<astcenc_error()> mTask = {};
    std::thread mThread = {};
};

// Performs ASTC decompression of an image on the CPU
class AstcCpuDecompressorImpl : public AstcCpuDecompressor {
   public:
    explicit AstcCpuDecompressorImpl(const AstcCpuDecompressorOptions& options)
        : AstcCpuDecompressor(),
          mContextCache(std::make_unique<AstcDecoderContextCache>()),
          mIdleTimeout(options.idleTimeout),
          mKeepAll(options.keepAll),
          mNow(options.now ? options.now : &Clock::now) {
        if (!mKeepAll && options.backgroundEviction) {
            mEvictionThread = std::thread(&AstcCpuDecompressorImpl::evictionMain, this);
        }
    }

    ~AstcCpuDecompressorImpl() override {
        // Stop the eviction thread first; it needs mMutex to wake up and leave.
        if (mEvictionThread.joinable()) {
            {
                std::lock_guard lock(mMutex);
                mStopping = true;
            }
            mEvictionCondition.notify_one();
            mEvictionThread.join();
        }
        // Stop the worker threads, otherwise the process would hang upon exit.
        std::lock_guard global_lock(mMutex);
        for (auto& worker : mWorkerThreads) {
            worker.terminate();
            worker.wait();
        }
    }

    bool available() const override {
        static bool available = isAstcDecoderAvailable();
        return available;
    }

    int32_t decompress(const uint32_t imgWidth, const uint32_t imgHeight, const uint32_t blockWidth,
                       const uint32_t blockHeight, const uint8_t* astcData, size_t astcDataLength,
                       uint8_t* output) override {
        std::array<std::future<astcenc_error>, kNumThreads> futures;

        // Held until the context is no longer used: eviction takes the same lock.
        std::lock_guard global_lock(mMutex);

        const auto buildStart = Clock::now();
        bool built = false;
        auto [context, context_status] =
            mContextCache->get(blockWidth, blockHeight, mNow(), &built);
        if (built) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - buildStart)
                                  .count();
            GFXSTREAM_INFO("MAS: astc-cpu context %ux%u built in %.1f ms, %zu live", blockWidth,
                           blockHeight, ms, gLiveContexts.load());
            mEvictionCondition.notify_one();
        }
        if (context_status != ASTCENC_SUCCESS) return context_status;

        astcenc_image image = {
            .dim_x = imgWidth,
            .dim_y = imgHeight,
            .dim_z = 1,
            .data_type = ASTCENC_TYPE_U8,
            .data = reinterpret_cast<void**>(&output),
        };

        for (uint32_t i = 0; i < kNumThreads; ++i) {
            futures[i] = mWorkerThreads[i].decompress(context, i, astcData, astcDataLength, &image);
        }

        astcenc_error result = ASTCENC_SUCCESS;

        // Wait for all threads to be done
        for (auto& future : futures) {
            astcenc_error status = future.get();
            if (status != ASTCENC_SUCCESS) {
                result = status;
            }
        }

        astcenc_decompress_reset(context);

        return result;
    }

    const char* getStatusString(int32_t statusCode) const override {
        const char* msg = astcenc_get_error_string((astcenc_error)statusCode);
        return msg ? msg : "ASTCENC_UNKNOWN_STATUS";
    }

    size_t contextCount() const override {
        std::lock_guard lock(mMutex);
        return mContextCache->contextCount();
    }

    size_t evictIdleContexts() override {
        std::vector<AstcencContextUniquePtr> idle;
        {
            std::lock_guard lock(mMutex);
            idle = takeIdleLocked();
        }
        return release(std::move(idle));
    }

   private:
    // The idle contexts, taken out of the cache under mMutex. They are freed (and logged) by
    // release() after mMutex is unlocked, so a decompress() waiting for the lock does not also
    // wait for astcenc_context_free() and the log line.
    std::vector<AstcencContextUniquePtr> takeIdleLocked() {
        if (mKeepAll) return {};
        return mContextCache->evictIdle(mNow(), mIdleTimeout);
    }

    static size_t release(std::vector<AstcencContextUniquePtr>&& contexts) {
        const size_t freed = contexts.size();
        contexts.clear();
        if (freed) {
            GFXSTREAM_INFO("MAS: astc-cpu freed %zu idle context(s), %zu live", freed,
                           gLiveContexts.load());
        }
        return freed;
    }

    // Sleeps until the oldest entry has been idle for the timeout, then frees what is idle.
    // Sleeps without a timeout while the cache is empty; decompress() wakes it after building a
    // context.
    void evictionMain() {
        std::unique_lock lock(mMutex);
        while (!mStopping) {
            const auto oldest = mContextCache->oldestUse();
            if (!oldest) {
                mEvictionCondition.wait(lock);
                continue;
            }
            const auto deadline = *oldest + mIdleTimeout;
            if (Clock::now() < deadline) {
                mEvictionCondition.wait_until(lock, deadline);
                continue;
            }
            auto idle = takeIdleLocked();
            lock.unlock();
            release(std::move(idle));
            lock.lock();
        }
    }

    std::unique_ptr<AstcDecoderContextCache> mContextCache;
    // Locked while calling `decompress()`, and while evicting.
    mutable std::mutex mMutex;
    std::array<WorkerThread, kNumThreads> mWorkerThreads;
    const Clock::duration mIdleTimeout;
    const bool mKeepAll;
    Clock::time_point (*const mNow)();
    std::condition_variable mEvictionCondition;
    bool mStopping = false;
    std::thread mEvictionThread;
};

AstcCpuDecompressorOptions globalOptions() {
    AstcCpuDecompressorOptions options;
    const char* keepAll = std::getenv("ANDROID_EMU_ASTC_CTX_KEEP_ALL");
    options.keepAll = keepAll && std::strcmp(keepAll, "1") == 0;
    return options;
}

}  // namespace

AstcCpuDecompressor& AstcCpuDecompressor::get() {
    // MAS local (ModAVD/ModAVD#254): never destroyed. Its destructor waits for the eviction and
    // worker threads under mMutex, and at process exit Windows ends all other threads before the
    // static destructors run: a thread ended while holding mMutex (the eviction thread freeing
    // contexts, or a render thread in decompress()) would make the exit hang. The threads and
    // the memory go with the process.
    static AstcCpuDecompressorImpl* const instance = new AstcCpuDecompressorImpl(globalOptions());
    return *instance;
}

std::unique_ptr<AstcCpuDecompressor> AstcCpuDecompressor::create(
    const AstcCpuDecompressorOptions& options) {
    return std::make_unique<AstcCpuDecompressorImpl>(options);
}

size_t AstcCpuDecompressor::liveContextCount() { return gLiveContexts.load(); }

}  // namespace vk
}  // namespace host
}  // namespace gfxstream
