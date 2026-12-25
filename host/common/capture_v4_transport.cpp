// SPDX-License-Identifier: Apache-2.0
#include "gfxstream/host/capture_v4_transport.h"

#include <cstring>
#include <new>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace gfxstream::host::capture_v4_bridge {

namespace wire = modavd::capture_v4;

#ifdef _WIN32
namespace {

uint64_t generateNonZeroNonce(uint64_t avoid = 0) noexcept {
    using BCryptGenRandomFn =
        NTSTATUS(WINAPI*)(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, ULONG);
    static HMODULE bcryptMod =
        LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto genRandom = bcryptMod
                                ? reinterpret_cast<BCryptGenRandomFn>(
                                      GetProcAddress(bcryptMod, "BCryptGenRandom"))
                                : nullptr;

    for (int attempt = 0; attempt < 8; ++attempt) {
        uint64_t val = 0;
        if (genRandom && genRandom(nullptr, reinterpret_cast<PUCHAR>(&val), sizeof(val),
                                   BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0) {
            if (val != 0 && val != avoid) return val;
        }
    }
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t fallback = static_cast<uint64_t>(qpc.QuadPart) ^
                        (static_cast<uint64_t>(GetCurrentProcessId()) << 32) ^ 0x9e3779b97f4a7c15ULL;
    if (fallback == 0 || fallback == avoid) fallback ^= 0x517cc1b727220a95ULL;
    return fallback;
}

bool validatePipeHandle(HANDLE h) noexcept {
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    return GetFileType(h) == FILE_TYPE_PIPE;
}

}  // namespace
#endif

CaptureV4Transport::~CaptureV4Transport() noexcept {
    stop();
}

bool CaptureV4Transport::start(uint64_t readHandle, uint64_t writeHandle) noexcept {
#ifdef _WIN32
    HANDLE r = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(readHandle));
    HANDLE w = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(writeHandle));
    if (!validatePipeHandle(r) || !validatePipeHandle(w) || r == w) {
        return false;
    }

    stop();

    stopping_.store(false, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    admittedSession_.store(0, std::memory_order_release);
    ackOffset_ = 0;
    nextCaptureSeq_ = 1;
    for (auto& f : flights_) f = {};

    readPipe_ = r;
    writePipe_ = w;

    HANDLE thread = CreateThread(nullptr, 0, &CaptureV4Transport::workerProc, this, 0, nullptr);
    if (!thread) {
        readPipe_ = nullptr;
        writePipe_ = nullptr;
        return false;
    }
    workerThread_ = thread;
    return true;
#else
    (void)readHandle;
    (void)writeHandle;
    return false;
#endif
}

void CaptureV4Transport::stop() noexcept {
#ifdef _WIN32
    stopping_.store(true, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    admittedSession_.store(0, std::memory_order_release);

    HANDLE thread = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        thread = static_cast<HANDLE>(workerThread_);
        workerThread_ = nullptr;
        // Cancel synchronous I/O if any.
        if (readPipe_) CancelIoEx(static_cast<HANDLE>(readPipe_), nullptr);
        if (writePipe_) CancelIoEx(static_cast<HANDLE>(writePipe_), nullptr);
    }

    if (thread) {
        WaitForSingleObject(thread, 3000);
        CloseHandle(thread);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (ledger_) {
        ledger_->~Ledger();
        ledger_ = nullptr;
    }
    for (auto& f : flights_) f = {};
    closeHandlesLocked();
#endif
}

bool CaptureV4Transport::isSlotOccupied(uint32_t slotIndex) const noexcept {
    if (slotIndex >= wire::kMaxPendingBundles) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    return flights_[slotIndex].occupied;
}

bool CaptureV4Transport::publishBundle(wire::Bundle& bundle, uint64_t localColorHandle,
                                       uint64_t localDepthHandle, uint64_t localReadyHandle,
                                       uint64_t localRetiredHandle) noexcept {
#ifdef _WIN32
    if (!active_.load(std::memory_order_acquire) || stopping_.load(std::memory_order_acquire)) {
        return false;
    }
    if (bundle.slotIndex >= wire::kMaxPendingBundles) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load(std::memory_order_acquire) || stopping_.load(std::memory_order_acquire) ||
        !ledger_ || !writePipe_ || !receiverAlive()) {
        return false;
    }
    if (flights_[bundle.slotIndex].occupied || ledger_->pendingCount() >= wire::kMaxPendingBundles) {
        return false;
    }

    const uint64_t session = admittedSession_.load(std::memory_order_acquire);
    if (session == 0) return false;

    HANDLE self = GetCurrentProcess();
    HANDLE receiver = static_cast<HANDLE>(receiverProcess_);
    HANDLE dupHandles[4] = {nullptr, nullptr, nullptr, nullptr};
    const uint64_t localHandles[4] = {localColorHandle, localDepthHandle, localReadyHandle,
                                      localRetiredHandle};

    bool ok = true;
    for (size_t i = 0; i < 4; ++i) {
        if (!wire::validHandle(localHandles[i])) {
            ok = false;
            break;
        }
        HANDLE src = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(localHandles[i]));
        if (!DuplicateHandle(self, src, receiver, &dupHandles[i], 0, FALSE,
                             DUPLICATE_SAME_ACCESS) ||
            !dupHandles[i]) {
            ok = false;
            break;
        }
    }

    auto revokeAll = [&]() noexcept {
        for (HANDLE h : dupHandles) {
            if (!h) continue;
            HANDLE closed = nullptr;
            if (DuplicateHandle(receiver, h, self, &closed, 0, FALSE,
                                DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS) &&
                closed) {
                CloseHandle(closed);
            }
        }
    };

    if (!ok) {
        revokeAll();
        return false;
    }

    bundle.token.session = session;
    bundle.token.capture = nextCaptureSeq_;
    bundle.resources[0].receiverHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dupHandles[0]));
    bundle.resources[1].receiverHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dupHandles[1]));
    bundle.ready.receiverHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dupHandles[2]));
    bundle.retired.receiverHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dupHandles[3]));

    if (!wire::valid(bundle) || !ledger_->offer(bundle)) {
        revokeAll();
        return false;
    }

    ++nextCaptureSeq_;
    flights_[bundle.slotIndex] = Flight{
        true,
        bundle.token,
        bundle.retired.object,
        bundle.retired.value,
    };

    const auto encoded = wire::encode(bundle);
    if (!writeAll(encoded.data(), static_cast<uint32_t>(encoded.size()))) {
        active_.store(false, std::memory_order_release);
        stopping_.store(true, std::memory_order_release);
        return false;
    }
    return true;
#else
    (void)bundle;
    (void)localColorHandle;
    (void)localDepthHandle;
    (void)localReadyHandle;
    (void)localRetiredHandle;
    return false;
#endif
}

#ifdef _WIN32
unsigned long __stdcall CaptureV4Transport::workerProc(void* opaque) noexcept {
    if (opaque) {
        static_cast<CaptureV4Transport*>(opaque)->runWorker();
    }
    return 0;
}

bool CaptureV4Transport::receiverAlive() const noexcept {
    return receiverProcess_ && WaitForSingleObject(static_cast<HANDLE>(receiverProcess_), 0) == WAIT_TIMEOUT;
}

void CaptureV4Transport::closeHandlesLocked() noexcept {
    if (readPipe_) {
        CloseHandle(static_cast<HANDLE>(readPipe_));
        readPipe_ = nullptr;
    }
    if (writePipe_) {
        CloseHandle(static_cast<HANDLE>(writePipe_));
        writePipe_ = nullptr;
    }
    if (receiverProcess_) {
        CloseHandle(static_cast<HANDLE>(receiverProcess_));
        receiverProcess_ = nullptr;
    }
}

bool CaptureV4Transport::writeAll(const uint8_t* data, uint32_t len) noexcept {
    uint32_t sent = 0;
    while (sent < len && !stopping_.load(std::memory_order_acquire)) {
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(writePipe_), data + sent, len - sent, &written, nullptr) ||
            written == 0) {
            return false;
        }
        sent += written;
    }
    return sent == len;
}

bool CaptureV4Transport::readExact(uint8_t* dst, uint32_t len) noexcept {
    uint32_t got = 0;
    while (got < len && !stopping_.load(std::memory_order_acquire)) {
        DWORD avail = 0;
        if (!PeekNamedPipe(static_cast<HANDLE>(readPipe_), nullptr, 0, nullptr, &avail, nullptr)) {
            return false;
        }
        if (avail == 0) {
            Sleep(1);
            continue;
        }
        const DWORD toRead = (avail < (len - got)) ? avail : (len - got);
        DWORD readBytes = 0;
        if (!ReadFile(static_cast<HANDLE>(readPipe_), dst + got, toRead, &readBytes, nullptr) ||
            readBytes == 0) {
            return false;
        }
        got += readBytes;
    }
    return got == len;
}

bool CaptureV4Transport::performHandshake(void* /*selfProcess*/) noexcept {
    const uint32_t selfPid = GetCurrentProcessId();
    const uint64_t session = generateNonZeroNonce();

    wire::Hello hello{};
    hello.kind = wire::Kind::Engine;
    hello.enginePid = selfPid;
    hello.receiverPid = 0;
    hello.capabilities = wire::kCapabilities;
    hello.receiverProcessHandle = 0;
    hello.session = session;

    const auto helloBytes = wire::encode(hello);
    if (!writeAll(helloBytes.data(), static_cast<uint32_t>(helloBytes.size()))) {
        return false;
    }

    std::array<uint8_t, wire::kRequestBytes> reqBytes{};
    if (!readExact(reqBytes.data(), static_cast<uint32_t>(reqBytes.size()))) {
        return false;
    }
    wire::Request req{};
    if (!wire::decode(reqBytes.data(), reqBytes.size(), req) || req.peer.enginePid != selfPid ||
        req.peer.session != session) {
        return false;
    }

    wire::EngineHandshake hs(hello, req.peer.receiverPid, /*candidateMode=*/true);
    wire::Control challenge{};
    const uint64_t nonce = generateNonZeroNonce(session);
    if (!hs.challenge(req, nonce, challenge)) {
        return false;
    }
    const auto challengeBytes = wire::encode(challenge);
    if (!writeAll(challengeBytes.data(), static_cast<uint32_t>(challengeBytes.size()))) {
        return false;
    }

    std::array<uint8_t, wire::kControlBytes> proofBytes{};
    if (!readExact(proofBytes.data(), static_cast<uint32_t>(proofBytes.size()))) {
        return false;
    }
    wire::Control proof{};
    if (!wire::decode(proofBytes.data(), proofBytes.size(), proof)) {
        return false;
    }

    wire::Control ready{};
    HANDLE verifiedReceiver = nullptr;
    auto verifyReceiver = [&](uint64_t handleVal, uint32_t expectedPid) noexcept -> bool {
        if (!wire::validHandle(handleVal)) return false;
        HANDLE h = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handleVal));
        if (GetProcessId(h) != expectedPid) return false;
        if (WaitForSingleObject(h, 0) != WAIT_TIMEOUT) return false;
        verifiedReceiver = h;
        return true;
    };
    if (!hs.acceptProof(proof, verifyReceiver, ready) || !verifiedReceiver) {
        return false;
    }
    receiverProcess_ = verifiedReceiver;

    const auto readyBytes = wire::encode(ready);
    if (!writeAll(readyBytes.data(), static_cast<uint32_t>(readyBytes.size()))) {
        return false;
    }

    std::array<uint8_t, wire::kControlBytes> readyAckBytes{};
    if (!readExact(readyAckBytes.data(), static_cast<uint32_t>(readyAckBytes.size()))) {
        return false;
    }
    wire::Control readyAck{};
    if (!wire::decode(readyAckBytes.data(), readyAckBytes.size(), readyAck) ||
        !hs.acceptReadyAck(readyAck)) {
        return false;
    }

    const uint64_t admitted = hs.admittedSession();
    if (admitted == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (ledger_) {
        ledger_->~Ledger();
        ledger_ = nullptr;
    }
    ledger_ = new (ledgerStorage_) wire::Ledger(hs);
    admittedSession_.store(admitted, std::memory_order_release);
    active_.store(true, std::memory_order_release);
    return true;
}

bool CaptureV4Transport::pumpAcks() noexcept {
    for (int iter = 0; iter < 4; ++iter) {
        DWORD avail = 0;
        if (!PeekNamedPipe(static_cast<HANDLE>(readPipe_), nullptr, 0, nullptr, &avail, nullptr)) {
            return false;
        }
        if (avail == 0) {
            return true;
        }
        const DWORD needed = static_cast<DWORD>(wire::kAckBytes - ackOffset_);
        const DWORD toRead = avail < needed ? avail : needed;
        DWORD readBytes = 0;
        if (!ReadFile(static_cast<HANDLE>(readPipe_), ackBuf_.data() + ackOffset_, toRead,
                      &readBytes, nullptr) ||
            readBytes == 0) {
            return false;
        }
        ackOffset_ += readBytes;
        if (ackOffset_ < wire::kAckBytes) {
            continue;
        }
        ackOffset_ = 0;

        wire::Ack ack{};
        if (!wire::decode(ackBuf_.data(), ackBuf_.size(), ack)) {
            return false;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (!ledger_ || !ledger_->confirm(ack)) {
            return false;
        }
        for (auto& f : flights_) {
            if (f.occupied && f.token == ack.token && f.retiredObject == ack.retiredObject &&
                f.retiredValue == ack.retiredValue) {
                f = {};
                break;
            }
        }
    }
    return true;
}

void CaptureV4Transport::runWorker() noexcept {
    if (performHandshake(GetCurrentProcess())) {
        while (!stopping_.load(std::memory_order_acquire) && receiverAlive()) {
            if (!pumpAcks()) break;
            Sleep(1);
        }
    }

    active_.store(false, std::memory_order_release);
    admittedSession_.store(0, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    if (ledger_) {
        ledger_->~Ledger();
        ledger_ = nullptr;
    }
    for (auto& f : flights_) f = {};
    closeHandlesLocked();
}
#endif

}  // namespace gfxstream::host::capture_v4_bridge
