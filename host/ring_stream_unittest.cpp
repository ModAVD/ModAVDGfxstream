// Copyright (C) 2026 The Android Open Source Project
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

// Tests for RingStream's reader side against a fake guest that writes the ASG
// rings directly, and a fake consumer message channel that stands in for the
// one in AddressSpaceGraphicsContext (Wakeup on ASG_NOTIFY_AVAILABLE, Exit
// before the consumer is destroyed).
//
// The "destroy" in these tests does what the emulator does when the guest
// closes a graphics context: queue Exit (never blocking, see
// ~AddressSpaceGraphicsContext), then RenderThread::waitForFinished(),
// which calls RingStream::requestExit() and waits. Each test bounds that wait
// with its own timeout. If the reader is still stuck after the timeout, the
// test fails, unblocks it the way the guest would have (clearing
// transfer_size or setting host_state) so the thread can be joined, and only
// if that does not work either leaks the stream and the thread instead of
// hanging the test binary.
//
// host_state after the exit is not checked: when the reader leaves through a
// received Exit, the next loop pass overwrites EXIT with the waiting state
// before it returns (existing behavior; the guest is gone by then).
//
// Covers both reader modes: run once as is (awake spin, 200 us by default),
// and once with ANDROID_EMU_ASG_AWAKE_SPIN_US=0 (stock reader). The switch is
// read once per process.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "gfxstream/host/address_space_graphics_types.h"
#include "gfxstream/host/asg_awake.h"
#include "gfxstream/host/ring_buffer.h"
#include "ring_stream.h"

namespace gfxstream {
namespace {

using namespace std::chrono_literals;

constexpr uint32_t kBufferSize = 64 * 1024;  // auxiliary buffer, power of two
constexpr uint32_t kFlushInterval = 1024;
constexpr size_t kStreamBufferSize = 16 * 1024;
constexpr size_t kReadChunk = 16 * 1024;
constexpr auto kExitTimeout = 5s;
constexpr auto kRecoverTimeout = 5s;

uint8_t PatternByte(size_t i) { return static_cast<uint8_t>(i % 251); }

// Stands in for MessageChannel<ConsumerCommand, 4> in the emulator's
// AddressSpaceGraphicsContext: at most 4 queued messages, Wakeup is sent with
// trySend (dropped when 4 are queued), and the reader only takes messages
// when it is about to sleep.
class FakeConsumerChannel {
  public:
    enum class Cmd { kWakeup, kExit };
    static constexpr size_t kCapacity = 4;

    bool trySend(Cmd cmd) {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mQueue.size() >= kCapacity) return false;
        mQueue.push_back(cmd);
        mCv.notify_all();
        return true;
    }

    void trySendWakeup() { (void)trySend(Cmd::kWakeup); }

    bool tryReceive(Cmd* cmd) {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mQueue.empty()) return false;
        *cmd = mQueue.front();
        mQueue.pop_front();
        mCv.notify_all();
        return true;
    }

    // Exit as ~AddressSpaceGraphicsContext queues it: never block (it runs
    // with the global lock held), drop the oldest message until Exit fits.
    void sendExit() {
        Cmd dropped;
        while (!trySend(Cmd::kExit)) {
            (void)tryReceive(&dropped);
        }
    }

    AsgOnUnavailableReadStatus receive() {
        std::unique_lock<std::mutex> lock(mMutex);
        ++mWaiters;
        mCv.wait(lock, [this] { return !mQueue.empty(); });
        --mWaiters;
        const Cmd cmd = mQueue.front();
        mQueue.pop_front();
        mCv.notify_all();
        return cmd == Cmd::kExit ? AsgOnUnavailableReadStatus::kExit
                                 : AsgOnUnavailableReadStatus::kContinue;
    }

    int waiters() {
        std::lock_guard<std::mutex> lock(mMutex);
        return mWaiters;
    }

    size_t size() {
        std::lock_guard<std::mutex> lock(mMutex);
        return mQueue.size();
    }

  private:
    std::mutex mMutex;
    std::condition_variable mCv;
    std::deque<Cmd> mQueue;
    int mWaiters = 0;
};

// One ASG context: shared ring storage and auxiliary buffer, the host
// RingStream, and the guest's view of the same memory.
struct Harness {
    Harness() : ringStorage(kAsgConsumerRingStorageSize), buffer(kBufferSize) {
        AsgConsumerCreateInfo info;
        info.version = 1;
        info.ring_storage = ringStorage.data();
        info.buffer = buffer.data();
        info.buffer_size = kBufferSize;
        info.buffer_flush_interval = kFlushInterval;
        info.callbacks.onUnavailableRead = [this] { return channel.receive(); };
        info.callbacks.getPtr = [](uint64_t) -> char* { return nullptr; };
        // The guest maps the storage the host initialized; build the guest
        // pointers first, RingStream (re)initializes the rings and config.
        guest = asg_context_create(ringStorage.data(), buffer.data(), kBufferSize);
        stream = std::make_unique<RingStream>(info, kStreamBufferSize);
    }

    asg_host_state hostState() const {
        return static_cast<asg_host_state>(
            __atomic_load_n(reinterpret_cast<uint32_t*>(guest.host_state), __ATOMIC_SEQ_CST));
    }

    // What the guest's AddressSpaceStream does after it wrote something:
    // ping unless host_state is RENDERING (per guest profiling it keeps
    // pinging in CAN_CONSUME, so the stock reader gets a Wakeup per chunk
    // while it busy-waits on a large transfer).
    void guestNotifyIfNeeded() {
        if (hostState() != ASG_HOST_STATE_RENDERING) {
            channel.trySendWakeup();
        }
    }

    // Guest side of AddressSpaceStream::writeFully() (type 3): announce the
    // size, then push chunks of at most a quarter of the buffer.
    void guestBeginLargeXfer(uint32_t totalSize) {
        __atomic_store_n(&guest.ring_config->transfer_size, totalSize, __ATOMIC_RELEASE);
        __atomic_store_n(&guest.ring_config->transfer_mode, 3u, __ATOMIC_RELEASE);
    }

    void guestWriteLarge(const uint8_t* data, size_t size) {
        const size_t chunkMax = kBufferSize / 4;
        size_t sent = 0;
        while (sent < size) {
            const size_t todo = std::min(chunkMax, size - sent);
            const long chunks = ring_buffer_view_write(guest.to_host_large_xfer.ring,
                                                       &guest.to_host_large_xfer.view,
                                                       data + sent, static_cast<uint32_t>(todo), 1);
            guestNotifyIfNeeded();
            if (chunks == 0) {
                ring_buffer_yield();
                continue;
            }
            sent += todo;
        }
    }

    void guestEndLargeXfer() {
        __atomic_store_n(&guest.ring_config->transfer_mode, 1u, __ATOMIC_RELEASE);
    }

    std::vector<char> ringStorage;
    std::vector<char> buffer;
    FakeConsumerChannel channel;
    asg_context guest;
    std::unique_ptr<RingStream> stream;
};

// The RenderThread side: read until readRaw() gives up, check the bytes.
class Reader {
  public:
    explicit Reader(Harness* h) : mHarness(h), mThread([this] { run(); }) {}

    ~Reader() {
        if (mThread.joinable()) mThread.join();
    }

    size_t received() const { return mReceived.load(); }
    bool patternOk() const { return mPatternOk.load(); }

    bool waitDone(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mMutex);
        return mCv.wait_for(lock, timeout, [this] { return mDone; });
    }

    bool waitReceived(size_t bytes, std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (mReceived.load() < bytes) {
            if (std::chrono::steady_clock::now() > deadline) return false;
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    void detach() { mThread.detach(); }

  private:
    void run() {
        std::vector<uint8_t> buf(kReadChunk);
        size_t total = 0;
        while (true) {
            const size_t n = mHarness->stream->read(buf.data(), buf.size());
            if (n == 0) break;
            for (size_t i = 0; i < n; ++i) {
                if (buf[i] != PatternByte(total + i)) mPatternOk = false;
            }
            total += n;
            mReceived = total;
        }
        std::lock_guard<std::mutex> lock(mMutex);
        mDone = true;
        mCv.notify_all();
    }

    Harness* mHarness;
    std::atomic<size_t> mReceived{0};
    std::atomic<bool> mPatternOk{true};
    std::mutex mMutex;
    std::condition_variable mCv;
    bool mDone = false;
    std::thread mThread;
};

std::vector<uint8_t> MakePattern(size_t size) {
    std::vector<uint8_t> v(size);
    for (size_t i = 0; i < size; ++i) v[i] = PatternByte(i);
    return v;
}

// What ~AddressSpaceGraphicsContext + RendererImpl::addressSpaceGraphicsConsumerDestroy
// do before they block: queue Exit without blocking, then
// RenderThread::waitForFinished() calls requestExit().
void DestroyConsumer(Harness* h) {
    h->channel.sendExit();
    h->stream->requestExit();
}

// Fails the test if the reader did not finish, then tries to unblock it
// like the guest would. Returns false if the reader had to be abandoned.
bool FinishOrRecover(Reader* r, const char* what,
                     const std::function<void()>& unblock) {
    if (r->waitDone(std::chrono::duration_cast<std::chrono::milliseconds>(kExitTimeout))) {
        return true;
    }
    ADD_FAILURE() << "reader still waiting " << kExitTimeout.count()
                  << " s after destroy: " << what;
    unblock();
    if (r->waitDone(std::chrono::duration_cast<std::chrono::milliseconds>(kRecoverTimeout))) {
        return true;
    }
    ADD_FAILURE() << "reader could not be unblocked; leaking it";
    r->detach();
    return false;
}

class RingStreamTest : public ::testing::Test {
  protected:
    static void SetUpTestSuite() {
        const char* env = std::getenv("ANDROID_EMU_ASG_AWAKE_SPIN_US");
        const bool set = env && env[0];
        std::printf("[ RingStream ] spin_us=%u, %s reader (ANDROID_EMU_ASG_AWAKE_SPIN_US %s%s)\n",
                    host::asgAwakeSpinUs(), host::asgAwakeSpinUs() ? "awake spin" : "stock",
                    set ? "= " : "not set", set ? env : "");
    }

    // Abandon (leak) everything if the reader thread is stuck on it.
    void abandon(std::unique_ptr<Harness> h, std::unique_ptr<Reader> r) {
        (void)h.release();
        (void)r.release();
    }
};

// A guest process is killed in the middle of a large (type 3) transfer: it
// announced transfer_size and wrote only half. Destroying the consumer must
// not wait forever (ModAVD hang: the reader spun in readRaw() on
// "inLargeXfer && transfer_size != 0" while a vCPU held the global lock).
TEST_F(RingStreamTest, DestroyDuringPartialLargeXferFinishes) {
    auto h = std::make_unique<Harness>();
    auto r = std::make_unique<Reader>(h.get());

    constexpr uint32_t kTotal = 64 * 1024;
    constexpr uint32_t kWritten = kTotal / 2;
    const auto data = MakePattern(kTotal);

    h->guestBeginLargeXfer(kTotal);
    h->guestWriteLarge(data.data(), kWritten);
    // The guest is killed here: no more writes, transfer_size stays at
    // what the host has not consumed yet.
    // No ASSERT before the destroy below: returning early would join a
    // reader that is still blocked.
    EXPECT_TRUE(r->waitReceived(kWritten, 5000ms)) << "reader got " << r->received();
    std::this_thread::sleep_for(20ms);  // reader now waits for the rest

    DestroyConsumer(h.get());
    const bool ok = FinishOrRecover(r.get(), "partial large transfer", [&] {
        __atomic_store_n(&h->guest.ring_config->transfer_size, 0u, __ATOMIC_RELEASE);
    });
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(kWritten, r->received());
    EXPECT_TRUE(r->patternOk());
}

// Same, with the message channel full of Wakeups (the guest pinged after each
// chunk while the reader busy-waited and took none). Queueing Exit must not
// block the destroying thread, which holds the global lock in the emulator;
// a blocking send there hung before requestExit() was reached.
TEST_F(RingStreamTest, DestroyWithFullChannelDuringPartialLargeXferFinishes) {
    auto h = std::make_unique<Harness>();
    auto r = std::make_unique<Reader>(h.get());

    constexpr uint32_t kTotal = 64 * 1024;
    constexpr uint32_t kWritten = kTotal / 2;
    const auto data = MakePattern(kTotal);

    h->guestBeginLargeXfer(kTotal);
    h->guestWriteLarge(data.data(), kWritten);
    EXPECT_TRUE(r->waitReceived(kWritten, 5000ms)) << "reader got " << r->received();
    std::this_thread::sleep_for(20ms);  // reader now waits for the rest
    // Pings from more chunks, or from the guest's other writes.
    while (h->channel.trySend(FakeConsumerChannel::Cmd::kWakeup)) {
    }
    EXPECT_EQ(FakeConsumerChannel::kCapacity, h->channel.size());

    std::mutex mutex;
    std::condition_variable cv;
    bool destroyed = false;
    std::thread destroyer([&] {
        DestroyConsumer(h.get());
        std::lock_guard<std::mutex> lock(mutex);
        destroyed = true;
        cv.notify_all();
    });
    auto waitDestroyed = [&](std::chrono::seconds t) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, t, [&] { return destroyed; });
    };
    auto unblockReader = [&] {
        __atomic_store_n(&h->guest.ring_config->transfer_size, 0u, __ATOMIC_RELEASE);
    };
    if (!waitDestroyed(kExitTimeout)) {
        ADD_FAILURE() << "queueing Exit still blocked " << kExitTimeout.count()
                      << " s on a full channel";
        unblockReader();  // the reader sleeps and drains the channel
        if (!waitDestroyed(kRecoverTimeout)) {
            ADD_FAILURE() << "destroy could not be unblocked; leaking it";
            destroyer.detach();
            r->detach();
            return abandon(std::move(h), std::move(r));
        }
    }
    destroyer.join();

    const bool ok = FinishOrRecover(r.get(), "partial large transfer, full channel", unblockReader);
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(kWritten, r->received());
    EXPECT_TRUE(r->patternOk());
}

// Bytes in the large transfer ring while transfer_size is 0 (the guest was
// killed between writing them and announcing the size, or wrote garbage):
// type3Read() reads nothing, so readRaw() loops on the same rings without
// ever sleeping. Destroying the consumer must end that loop.
TEST_F(RingStreamTest, DestroyWithStrayLargeXferBytesFinishes) {
    auto h = std::make_unique<Harness>();
    auto r = std::make_unique<Reader>(h.get());

    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (h->channel.waiters() == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            ADD_FAILURE() << "reader never went to sleep";
            break;
        }
        std::this_thread::sleep_for(1ms);
    }

    constexpr uint32_t kStray = 1024;
    const auto data = MakePattern(kStray);
    ring_buffer_view_write(h->guest.to_host_large_xfer.ring, &h->guest.to_host_large_xfer.view,
                           data.data(), kStray, 1);
    h->channel.trySendWakeup();
    std::this_thread::sleep_for(20ms);

    DestroyConsumer(h.get());
    const bool ok = FinishOrRecover(r.get(), "large xfer bytes, transfer_size 0", [&] {
        __atomic_store_n(&h->guest.ring_config->transfer_size, kStray, __ATOMIC_RELEASE);
    });
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(0u, r->received());
}

// The guest announced a large transfer and was killed before writing the
// first chunk, while the reader was already past the large-transfer check
// in the same readRaw() call (it had slept and got a Wakeup). The awake-spin
// pre-sleep recheck counts transfer_size as "data", so without an exit check
// that loop never sleeps and never sees Exit. The stock reader goes to sleep
// here and gets Exit; both must finish.
TEST_F(RingStreamTest, DestroyAfterTransferSizeWithoutDataFinishes) {
    auto h = std::make_unique<Harness>();
    auto r = std::make_unique<Reader>(h.get());

    // Wait until the reader sleeps in onUnavailableRead().
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (h->channel.waiters() == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            ADD_FAILURE() << "reader never went to sleep";
            break;
        }
        std::this_thread::sleep_for(1ms);
    }

    h->guestBeginLargeXfer(32 * 1024);
    // A Wakeup still queued from an earlier ping wakes the reader.
    h->channel.trySendWakeup();
    std::this_thread::sleep_for(20ms);

    DestroyConsumer(h.get());
    const bool ok = FinishOrRecover(r.get(), "transfer_size set, no data", [&] {
        __atomic_store_n(&h->guest.ring_config->transfer_size, 0u, __ATOMIC_RELEASE);
    });
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(0u, r->received());
}

// The host writes back more than fits in from_host and the guest never reads
// it (killed). commitBuffer() waits for space; destroying the consumer must
// end that wait too.
TEST_F(RingStreamTest, DestroyWhileWritingBackToDeadGuestFinishes) {
    auto h = std::make_unique<Harness>();

    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::thread writer([&] {
        const auto reply = MakePattern(2 * kBufferSize);
        h->stream->writeFully(reply.data(), reply.size());
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
        cv.notify_all();
    });
    auto waitDone = [&](std::chrono::seconds t) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, t, [&] { return done; });
    };

    std::this_thread::sleep_for(20ms);
    DestroyConsumer(h.get());
    if (!waitDone(kExitTimeout)) {
        ADD_FAILURE() << "commitBuffer() still waiting " << kExitTimeout.count()
                      << " s after destroy";
        *(h->guest.host_state) = ASG_HOST_STATE_EXIT;  // the only exit it knew
        if (!waitDone(kRecoverTimeout)) {
            ADD_FAILURE() << "writer could not be unblocked; leaking it";
            writer.detach();
            (void)h.release();
            return;
        }
    }
    writer.join();
}

// Normal path: a 1 MiB large transfer in quarter-buffer chunks arrives
// complete and in order, then the consumer is destroyed while idle.
TEST_F(RingStreamTest, FullLargeXferThenDestroy) {
    auto h = std::make_unique<Harness>();
    auto r = std::make_unique<Reader>(h.get());

    constexpr uint32_t kTotal = 1024 * 1024;
    const auto data = MakePattern(kTotal);
    h->guestBeginLargeXfer(kTotal);
    h->guestWriteLarge(data.data(), kTotal);
    EXPECT_TRUE(r->waitReceived(kTotal, 10000ms)) << "reader got " << r->received();
    h->guestEndLargeXfer();
    EXPECT_EQ(0u, __atomic_load_n(&h->guest.ring_config->transfer_size, __ATOMIC_ACQUIRE));

    std::this_thread::sleep_for(20ms);
    DestroyConsumer(h.get());
    const bool ok = FinishOrRecover(r.get(), "idle after a full transfer", [] {});
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(kTotal, r->received());
    EXPECT_TRUE(r->patternOk());
}

// Data that is already in the rings when the consumer is destroyed is still
// read before the reader leaves (exit is only taken where it would wait).
TEST_F(RingStreamTest, DataQueuedBeforeDestroyIsStillRead) {
    auto h = std::make_unique<Harness>();

    constexpr uint32_t kTotal = 32 * 1024;  // fits in the ring
    const auto data = MakePattern(kTotal);
    h->guestBeginLargeXfer(kTotal);
    h->guestWriteLarge(data.data(), kTotal);
    DestroyConsumer(h.get());

    auto r = std::make_unique<Reader>(h.get());
    const bool ok = FinishOrRecover(r.get(), "queued data then exit", [] {});
    if (!ok) return abandon(std::move(h), std::move(r));

    EXPECT_EQ(kTotal, r->received());
    EXPECT_TRUE(r->patternOk());
}

// ANDROID_EMU_ASG_AWAKE_SPIN_US: not set means the default spin (on), 0 is
// off, junk falls back to the default, large values are clamped.
TEST(AsgAwakeSpinUs, DefaultIsOnAndZeroTurnsItOff) {
    EXPECT_EQ(200u, host::kAsgAwakeSpinUsDefault);

    bool invalid = true;
    EXPECT_EQ(host::kAsgAwakeSpinUsDefault, host::parseAsgAwakeSpinUs(nullptr, &invalid));
    EXPECT_FALSE(invalid);
    EXPECT_EQ(host::kAsgAwakeSpinUsDefault, host::parseAsgAwakeSpinUs("", &invalid));
    EXPECT_FALSE(invalid);

    EXPECT_EQ(0u, host::parseAsgAwakeSpinUs("0", &invalid));
    EXPECT_FALSE(invalid);
    EXPECT_EQ(50u, host::parseAsgAwakeSpinUs("50", &invalid));
    EXPECT_FALSE(invalid);
    EXPECT_EQ(200u, host::parseAsgAwakeSpinUs("200"));
    EXPECT_EQ(host::kAsgAwakeSpinUsMax, host::parseAsgAwakeSpinUs("1000000"));
    EXPECT_EQ(host::kAsgAwakeSpinUsMax, host::parseAsgAwakeSpinUs("99999999999999999999"));

    for (const char* junk : {"off", "-5", " 7", "+1"}) {
        invalid = false;
        EXPECT_EQ(host::kAsgAwakeSpinUsDefault, host::parseAsgAwakeSpinUs(junk, &invalid))
            << junk;
        EXPECT_TRUE(invalid) << junk;
    }
}

}  // namespace
}  // namespace gfxstream
