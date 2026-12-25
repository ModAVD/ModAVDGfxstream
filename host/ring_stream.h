// Copyright (C) 2019 The Android Open Source Project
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

#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <vector>

#include "gfxstream/host/address_space_graphics_types.h"
#include "gfxstream/host/asg_awake.h"
#include "gfxstream/host/iostream.h"
#include "render-utils/RenderChannel.h"
#include "render-utils/address_space_graphics_types.h"

namespace gfxstream {

// An IOStream instance that can be used by the host RenderThread to process
// messages from a pair of ring buffers (to host and from host).  It also takes
// a callback that does something when there are no available bytes to read in
// the "to host" ring buffer.
class RingStream final : public IOStream {
  public:
    RingStream(const AsgConsumerCreateInfo& info, size_t bufsize);
    RingStream(const AsgConsumerCreateInfo& info, size_t bufsize, uint32_t awakeSpinUs);
    ~RingStream();

    int writeFully(const void* buf, size_t len) override;
    const unsigned char *readFully( void *buf, size_t len) override;

    void pausePreSnapshot() {
        std::lock_guard<std::mutex> lock(mSnapshotStateMutex);
        mShouldExitForSnapshot = false;
        mInSnapshotOperation = true;
    }

    void resume() {
        std::lock_guard<std::mutex> lock(mSnapshotStateMutex);
        mShouldExitForSnapshot = false;
        mInSnapshotOperation = false;
    }

    bool consumeAbortedReadForSnapshot() {
        return mAbortedReadForSnapshot.exchange(false, std::memory_order_acq_rel);
    }

    void reloadRingConfig();

    // Tells the reading thread that the consumer is being destroyed, so that it
    // stops waiting for the guest. onUnavailableRead() also reports the exit, but
    // the waits that spin on state only the guest can change never call it.
    // Bytes that are already in the rings are still read first, unless the reader
    // sleeps in onUnavailableRead(), which reports the exit before a pending
    // wakeup. Can be called from any thread while the stream is alive, and cannot
    // be undone.
    void requestExit() { mExitRequested.store(true, std::memory_order_release); }

  protected:
    virtual void* allocBuffer(size_t minSize) override final;
    virtual int commitBuffer(size_t size) override final;
    virtual const unsigned char* readRaw(void* buf, size_t* inout_len) override final;
    virtual void* getDmaForReading(uint64_t guest_paddr) override final;
    virtual void unlockDma(uint64_t guest_paddr) override final;

    void onSave(gfxstream::Stream* stream) override;
    unsigned char* onLoad(gfxstream::Stream* stream) override;

    void type1Read(uint32_t available, char* begin, size_t* count, char** current, const char* ptrEnd);
    void type2Read(uint32_t available, size_t* count, char** current, const char* ptrEnd);
    void type3Read(uint32_t available, size_t* count, char** current, const char* ptrEnd);
    bool shouldAbortForSnapshot() const;
    void onPauseForSnapshot();
    void onResumeAfterSnapshot();

    struct asg_context mContext;
    struct asg_ring_config mSavedRingConfig;
    ConsumerCallbacks mCallbacks;

    std::vector<asg_type1_xfer> mType1Xfers;
    std::vector<asg_type2_xfer> mType2Xfers;

    RenderChannel::Buffer mReadBuffer;
    RenderChannel::Buffer mWriteBuffer;
    size_t mReadBufferLeft = 0;

    const size_t mInitialBufSize;
    const uint32_t mAwakeSpinUs;
    host::AsgSpinBudget mSpinBudget{mAwakeSpinUs};
    uint32_t mBufSize = 0;

    // The number of times this RingStream should attempt reading
    // before going to sleep.
    static const uint32_t kMaxUnavailableReads = 8;
    uint32_t mUnavailableReadCount = 0;

    size_t mXmits = 0;
    size_t mTotalRecv = 0;
    bool mBenchmarkEnabled = false;
    std::atomic<bool> mShouldExit{false};
    // Set by requestExit(). Separate from mShouldExit, which ends readRaw()
    // without another look at the rings.
    std::atomic<bool> mExitRequested{false};
    std::atomic<bool> mAbortedReadForSnapshot{false};
    mutable std::mutex mSnapshotStateMutex;
    bool mShouldExitForSnapshot = false;
    bool mInSnapshotOperation = false;
};

}  // namespace gfxstream
