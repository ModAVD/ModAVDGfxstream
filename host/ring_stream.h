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
#include <vector>

#include "gfxstream/host/address_space_graphics_types.h"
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
    ~RingStream();

    int writeFully(const void* buf, size_t len) override;
    const unsigned char *readFully( void *buf, size_t len) override;

    void pausePreSnapshot() {
        mInSnapshotOperation = true;
    }

    void resume() {
        mInSnapshotOperation = false;
    }

    void reloadRingConfig();

    // Asks the reading thread to stop waiting for the guest. Safe to call from
    // any thread while the stream is alive; sticky (never cleared).
    //
    // The ASG consumer is destroyed on a vCPU thread that holds the global
    // lock and then waits for this stream's RenderThread to finish
    // (RenderThread::waitForFinished() calls this first). The Exit message
    // sent before that only reaches readRaw() when it blocks in
    // onUnavailableRead(); several waits never get there: the wait for the
    // rest of a large transfer whose sender was killed, the awake spin and
    // its pre-sleep recheck, an unreadable to_host ring, and commitBuffer()
    // waiting for the guest to drain from_host. Each of them polls this flag
    // and leaves the same way a received Exit does (host_state = EXIT,
    // readRaw() returns nullptr), so the RenderThread finishes and the usual
    // cleanup runs. Data that is already in the rings is still read first:
    // the flag is only looked at where readRaw() would otherwise wait.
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

    // Called on the reading thread at a wait point. If requestExit() was
    // called, switches to the exit state (host_state = EXIT, mShouldExit) and
    // returns true. |hardWait| names a wait that a received Exit could not
    // have ended; it is logged once per stream.
    bool takeExitRequest(const char* hardWait);

    struct asg_context mContext;
    struct asg_ring_config mSavedRingConfig;
    ConsumerCallbacks mCallbacks;

    std::vector<asg_type1_xfer> mType1Xfers;
    std::vector<asg_type2_xfer> mType2Xfers;

    RenderChannel::Buffer mReadBuffer;
    RenderChannel::Buffer mWriteBuffer;
    size_t mReadBufferLeft = 0;

    uint32_t mBufSize = 0;

    // The number of times this RingStream should attempt reading
    // before going to sleep.
    static const uint32_t kMaxUnavailableReads = 8;
    uint32_t mUnavailableReadCount = 0;

    size_t mXmits = 0;
    size_t mTotalRecv = 0;
    bool mBenchmarkEnabled = false;
    bool mShouldExit = false;
    bool mShouldExitForSnapshot = false;
    bool mInSnapshotOperation = false;

    // Set by requestExit() on another thread, read on the reading thread.
    std::atomic<bool> mExitRequested{false};
    bool mExitRequestLogged = false;
};

}  // namespace gfxstream
