/*
* Copyright (C) 2017 The Android Open Source Project
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
*/
#include "readback_worker_gl.h"

#include <string.h>

#include <chrono>

#ifdef _WIN32
#include <windows.h>

#include <algorithm>
#include <atomic>
#endif

#include "OpenGLESDispatch/DispatchTables.h"
#include "OpenGLESDispatch/EGLDispatch.h"
#include "OpenGLESDispatch/GLESv2Dispatch.h"
#include "color_buffer_gl.h"
#include "context_helper.h"
#include "gfxstream/common/logging.h"
#include "gfxstream/host/color_buffer_interface.h"
#include "render-utils/readback_diagnostics.h"

namespace gfxstream {
namespace host {
namespace gl {
namespace {

#ifdef _WIN32
// Both threads take disjoint ranges. The readback thread can finish the
// entire copy itself if the pool is busy. Only that thread calls GL.
struct FrameCopy {
    uint8_t* dst;
    const uint8_t* src;
    size_t bytes;
    std::atomic<size_t> next{0};

    void copy() {
        constexpr size_t chunk = 256 * 1024;
        for (;;) {
            const size_t start = next.fetch_add(chunk, std::memory_order_relaxed);
            if (start >= bytes) return;
            memcpy(dst + start, src + start, (std::min)(chunk, bytes - start));
        }
    }

    static void CALLBACK assist(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) {
        static_cast<FrameCopy*>(context)->copy();
    }
};
#endif

void copyPixels(void* dst, const void* src, size_t bytes) {
#ifdef _WIN32
    // Keep small frames and low core counts on the single memcpy path.
    if (bytes >= 1920 * 1080 * 4 && GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) >= 4) {
        FrameCopy frame{static_cast<uint8_t*>(dst), static_cast<const uint8_t*>(src), bytes};
        if (auto work = CreateThreadpoolWork(FrameCopy::assist, &frame, nullptr)) {
            SubmitThreadpoolWork(work);
            frame.copy();
            // Cancel a queued callback or join a running one before unmapping
            // the PBO and allowing the caller to publish an even sequence.
            WaitForThreadpoolWorkCallbacks(work, TRUE);
            CloseThreadpoolWork(work);
            return;
        }
    }
#endif
    memcpy(dst, src, bytes);
}

}  // namespace

ReadbackWorkerGl::TrackedDisplay::TrackedDisplay(uint32_t displayId, uint32_t w, uint32_t h)
    : mBufferSize(4 * w * h /* RGBA8 (4 bpp) */),
      mBuffers(4 /* mailbox */,
               0),  // Note, last index is used for duplicating buffer on flush
      mDisplayId(displayId) {}

ReadbackWorkerGl::ReadbackWorkerGl(std::unique_ptr<DisplaySurfaceGl> surface,
                                   std::unique_ptr<DisplaySurfaceGl> flushSurface)
    : mSurface(std::move(surface)),
      mFlushSurface(std::move(flushSurface)) {}

void ReadbackWorkerGl::init() {
    // The context stays bound to the readback thread until deinit().
    mContextSetUp = true;
    if (!mFlushSurface->getContextHelper()->setupContext()) {
        GFXSTREAM_ERROR("Failed to make ReadbackWorkerGl flush surface current.");
    }
}

void ReadbackWorkerGl::deinit() {
    if (!mContextSetUp) {
        return;
    }
    mFlushSurface->getContextHelper()->teardownContext();
    mContextSetUp = false;
}

ReadbackWorkerGl::~ReadbackWorkerGl() {
    // Context not available on exit
}

void ReadbackWorkerGl::initReadbackForDisplay(uint32_t displayId, uint32_t w, uint32_t h) {
    gfxstream::base::AutoLock lock(mLock);

    auto [it, inserted] =  mTrackedDisplays.emplace(displayId, TrackedDisplay(displayId, w, h));
    if (!inserted) {
        GFXSTREAM_ERROR("Double init of TrackeDisplay for display:%d", displayId);
        return;
    }

    TrackedDisplay& display = it->second;

    s_gles2.glGenBuffers(display.mBuffers.size(), &display.mBuffers[0]);
    for (auto buffer : display.mBuffers) {
        s_gles2.glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        s_gles2.glBufferData(GL_PIXEL_PACK_BUFFER, display.mBufferSize, nullptr, GL_STREAM_READ);
    }
    s_gles2.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

void ReadbackWorkerGl::deinitReadbackForDisplay(uint32_t displayId) {
    gfxstream::base::AutoLock lock(mLock);

    auto it = mTrackedDisplays.find(displayId);
    if (it == mTrackedDisplays.end()) {
        GFXSTREAM_ERROR("Double deinit of TrackedDisplay for display:%d", displayId);
        return;
    }

    TrackedDisplay& display = it->second;

    s_gles2.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s_gles2.glBindBuffer(GL_COPY_READ_BUFFER, 0);
    s_gles2.glDeleteBuffers(display.mBuffers.size(), &display.mBuffers[0]);

    mTrackedDisplays.erase(it);
}

ReadbackWorkerGl::DoNextReadbackResult ReadbackWorkerGl::doNextReadback(uint32_t displayId,
                                                                        IColorBuffer* cb,
                                                                        void* fbImage, bool repaint,
                                                                        bool readbackBgra) {
    // if |repaint|, make sure that the current frame is immediately sent down
    // the pipeline and made available to the consumer by priming async
    // readback; doing 4 consecutive reads in a row, which should be enough to
    // fill the 3 buffers in the triple buffering setup and on the 4th, trigger
    // a post callback.
    int numIter = repaint ? 4 : 1;

    DoNextReadbackResult ret = DoNextReadbackResult::OK_NOT_READY_FOR_READ;

    // Mailbox-style triple buffering setup:
    // We want to avoid glReadPixels while in the middle of doing
    // memcpy to the consumer, but also want to avoid latency while
    // that is going on.
    //
    // There are 3 buffer ids, A, B, and C.
    // If we are not in the middle of copying out a frame,
    // set glReadPixels to write to buffer A and copy from buffer B in
    // alternation, so the consumer always gets the latest frame
    // +1 frame of lag in order to not cause blocking on
    // glReadPixels / glMapBufferRange.
    // If we are in the middle of copying out a frame, reset A and B to
    // not be the buffer being copied out, and continue glReadPixels to
    // buffer A and B as before.
    //
    // The resulting invariants are:
    // - glReadPixels is called on a different buffer every time
    //   so we avoid introducing sync points there.
    // - At no time are we mapping/copying a buffer and also doing
    //   glReadPixels on it (avoid simultaneous map + glReadPixels)
    // - glReadPixels and then immediately map/copy the same buffer
    //   doesn't happen either (avoid sync point in glMapBufferRange)
    for (int i = 0; i < numIter; i++) {
        gfxstream::base::AutoLock lock(mLock);
        TrackedDisplay& r = mTrackedDisplays[displayId];
        if (r.mIsCopying) {
            switch (r.mMapCopyIndex) {
                // To keep double buffering effect on
                // glReadPixels, need to keep even/oddness of
                // mReadPixelsIndexEven and mReadPixelsIndexOdd.
                case 0:
                    r.mReadPixelsIndexEven = 2;
                    r.mReadPixelsIndexOdd = 1;
                    break;
                case 1:
                    r.mReadPixelsIndexEven = 0;
                    r.mReadPixelsIndexOdd = 2;
                    break;
                case 2:
                    r.mReadPixelsIndexEven = 0;
                    r.mReadPixelsIndexOdd = 1;
                    break;
            }
        } else {
            r.mReadPixelsIndexEven = 0;
            r.mReadPixelsIndexOdd = 1;
            r.mMapCopyIndex = r.mPrevReadPixelsIndex;
        }

        // Double buffering on buffer A / B part
        uint32_t readAt;
        if (r.m_readbackCount % 2 == 0) {
            readAt = r.mReadPixelsIndexEven;
        } else {
            readAt = r.mReadPixelsIndexOdd;
        }
        r.m_readbackCount++;
        // The newest buffer other than the latest one. Two readbacks in a row
        // can hit the same buffer (buffer 2, when getPixels() moved
        // mMapCopyIndex between two copies), so only move it on a change.
        if (readAt != r.mPrevReadPixelsIndex) {
            r.mPrevPrevReadPixelsIndex = r.mPrevReadPixelsIndex;
        }
        r.mPrevReadPixelsIndex = readAt;

        cb->touch();
        auto cbGl = cb->getColorBufferGl();
        if (cbGl) {
            cbGl->readbackAsync(r.mBuffers[readAt], readbackBgra);
        }

        // It's possible to post callback before any of the async readbacks
        // have written any data yet, which results in a black frame.  Safer
        // option to avoid this glitch is to wait until all 3 potential
        // buffers in our triple buffering setup have had chances to readback.
        lock.unlock();
        if (r.m_readbackCount > 3) {
            ret = DoNextReadbackResult::OK_READY_FOR_READ;
        }
    }

    return ret;
}

void ReadbackWorkerGl::doNextReadbackSync(IColorBuffer* colorBuffer, void* fbImage,
                                          bool readbackBgra) {
    if (!colorBuffer) {
        return;
    }

    ColorBufferGl* colorBufferGl = colorBuffer->getColorBufferGl();
    if (!colorBufferGl) {
        GFXSTREAM_ERROR("Failed to get ColorBufferGl");
        return;
    }

    colorBuffer->touch();

    colorBufferGl->readback(static_cast<unsigned char*>(fbImage), readbackBgra);
}

ReadbackWorkerGl::FlushResult ReadbackWorkerGl::flushPipeline(uint32_t displayId) {
    gfxstream::base::AutoLock lock(mLock);

    auto it = mTrackedDisplays.find(displayId);
    if (it == mTrackedDisplays.end()) {
        GFXSTREAM_ERROR("Failed to find TrackedDisplay for display:%d", displayId);
        return FlushResult::FAIL;
    }
    TrackedDisplay& display = it->second;

    if (display.mIsCopying) {
        // No need to make the last frame available,
        // we are currently being read.
        return FlushResult::OK_NOT_READY_FOR_READ;
    }

    auto src = display.mBuffers[display.mPrevReadPixelsIndex];
    auto srcSize = display.mBufferSize;
    auto dst = display.mBuffers.back();

    // This is not called from a renderthread, so let's activate the context.
    {
        RecursiveScopedContextBind contextBind(mSurface->getContextHelper());
        if (!contextBind.isOk()) {
            GFXSTREAM_ERROR("Failed to make ReadbackWorkerGl surface current, skipping flush.");
            return FlushResult::FAIL;
        }

        // We now copy the last frame into slot 4, where no other thread
        // ever writes.
        s_gles2.glBindBuffer(GL_COPY_READ_BUFFER, src);
        s_gles2.glBindBuffer(GL_COPY_WRITE_BUFFER, dst);
        s_gles2.glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, srcSize);
    }

    display.mMapCopyIndex = display.mBuffers.size() - 1;
    return FlushResult::OK_READY_FOR_READ;
}

void ReadbackWorkerGl::getPixels(uint32_t displayId, void* buf, uint32_t bytes) {
    gfxstream::base::AutoLock lock(mLock);

    auto it = mTrackedDisplays.find(displayId);
    if (it == mTrackedDisplays.end()) {
        GFXSTREAM_ERROR("Failed to find TrackedDisplay for display:%d", displayId);
        return;
    }
    TrackedDisplay& display = it->second;
    display.mIsCopying = true;
    const uint32_t readbacksAtStart = display.m_readbackCount;
    lock.unlock();

    auto buffer = display.mBuffers[display.mMapCopyIndex];
    // Timed in two parts for the readback statistics: the map waits for the
    // GPU to finish the glReadPixels into this buffer; the copy and unmap
    // touch the destination (the screenshot shared memory) page by page.
    const auto mapStart = std::chrono::steady_clock::now();
    s_gles2.glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    void* pixels = s_gles2.glMapBufferRange(GL_COPY_READ_BUFFER, 0, bytes, GL_MAP_READ_BIT);
    const auto copyStart = std::chrono::steady_clock::now();
    if (pixels) {
        copyPixels(buf, pixels, bytes);
    }
    s_gles2.glUnmapBuffer(GL_COPY_READ_BUFFER);
    const auto copyEnd = std::chrono::steady_clock::now();
    const auto us = [](std::chrono::steady_clock::duration d) {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(d).count());
    };
    auto& diagnostics = ReadbackDiagnostics::get();
    diagnostics.readback(ReadbackSource::HostFrameMap, 0, 0, bytes, us(copyStart - mapStart),
                         pixels ? ReadbackOutcome::Returned : ReadbackOutcome::Failed);
    if (pixels) {
        diagnostics.readback(ReadbackSource::HostFrameCopy, 0, 0, bytes,
                             us(copyEnd - copyStart), ReadbackOutcome::Returned);
    }

    lock.lock();
    display.mIsCopying = false;
    // While we copied, doNextReadback() kept mMapCopyIndex on the buffer we
    // were copying and read new frames into the other two. If frames came in,
    // point the next copy at the newest readback that is not the latest one
    // (the latest may still be in flight, as in the normal one-frame-behind
    // case). Without this, a consumer that copies again right away, before the
    // next post, would copy the same buffer a second time. That now happens
    // whenever a copy overlaps posts, since the screenshot shared memory is
    // copied on a thread of its own (ModAVD/ModAVD#254).
    // mPrevPrevReadPixelsIndex is never the buffer of the latest readback
    // (see doNextReadback()), so the copy stays one frame behind, as in the
    // normal case.
    if (display.m_readbackCount != readbacksAtStart) {
        display.mMapCopyIndex = display.mPrevPrevReadPixelsIndex;
    }
    lock.unlock();
}

}  // namespace gl
}  // namespace host
}  // namespace gfxstream
