#pragma once

#include <D2RLPlugin/api.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <windows.h>

namespace TerrainProbe::NativeGuard {

inline bool TryReadByte(uintptr_t address, unsigned char& out) noexcept {
    if (!address) return false;
    __try {
        out = *reinterpret_cast<const unsigned char*>(address);
        return true;
    } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
        return false;
    }
}

inline bool TryReadBytes(uintptr_t address, unsigned char* out, size_t count) noexcept {
    if (!address || !out || count == 0) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), count);
        return true;
    } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
        return false;
    }
}

inline void FormatHex8(const unsigned char* bytes, size_t count, char (&out)[24]) noexcept {
    const size_t n = bytes ? (std::min)(count, size_t{8}) : 0;
    if (n == 0) {
        std::snprintf(out, sizeof(out), "<none>");
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(out + i * 2, sizeof(out) - i * 2, "%02X", bytes[i]);
    }
}

inline bool FindFirstDiff(
    uintptr_t base,
    uintptr_t rva,
    const unsigned char* expected,
    size_t size,
    size_t& outOffset,
    unsigned char (&outGot)[8],
    size_t& outDumpLen) noexcept
{
    outOffset = 0;
    outDumpLen = 0;
    if (size == 0) return false;
    if (!base || !expected) return true;
    for (size_t i = 0; i < size; ++i) {
        unsigned char live{};
        if (!TryReadByte(base + rva + i, live)) {
            outOffset = i;
            outDumpLen = 0;
            return true;
        }
        if (live != expected[i]) {
            outOffset = i;
            const size_t avail = (std::min)(size - i, size_t{8});
            if (TryReadBytes(base + rva + i, outGot, avail)) {
                outDumpLen = avail;
            } else {
                outGot[0] = live;
                outDumpLen = 1;
            }
            return true;
        }
    }
    return false;
}

inline constexpr bool IsCodeGuard(uintptr_t rva) noexcept {
    // .text spans [0x1000, 0x1CB0000) in 3.3.93787 and 3.4.95032 (D2RLoader 1.4.0-beta).
    // Excludes .rdata data string guards (e.g. Guard46 0x1DF3760 and Guard47 0x1DF43D8).
    return rva >= 0x1000 && rva < 0x1CB0000;
}

inline bool IsCallToRva(uintptr_t siteRva, const unsigned char* instr5, uintptr_t expectedTarget) noexcept {
    if (!instr5 || instr5[0] != 0xE8) return false;
    int32_t rel32{};
    std::memcpy(&rel32, instr5 + 1, 4);
    const int64_t target = static_cast<int64_t>(siteRva + 5) + static_cast<int64_t>(rel32);
    return target == static_cast<int64_t>(expectedTarget);
}

inline bool CheckGuardAllowingMahoCalls(
    const D2RL::PluginContext* ctx,
    uintptr_t rva,
    const unsigned char* expected,
    size_t size,
    size_t& outFailOffset,
    bool allowMahoAndProfiler = true) noexcept
{
    outFailOffset = 0;
    if (!ctx || !ctx->exeBase || !expected || size == 0 ||
        size > (std::numeric_limits<uint32_t>::max)()) {
        return false;
    }

    if (!allowMahoAndProfiler) {
        unsigned char dummyGot[8]{};
        size_t dummyLen = 0;
        if (FindFirstDiff(ctx->exeBase, rva, expected, size, outFailOffset, dummyGot, dummyLen)) {
            return false;
        }
        return ctx->CheckExpectedBytes(rva, expected, static_cast<uint32_t>(size));
    }

    size_t segStart = 0;
    size_t lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
    unsigned char lastStrippedModRm = 0;

    for (size_t i = 0; i < size; ++i) {
        unsigned char liveByte{};
        if (!TryReadByte(ctx->exeBase + rva + i, liveByte)) {
            outFailOffset = i;
            return false;
        }
        if (liveByte == expected[i]) {
            continue;
        }

        // A. D2RLoader 1.4.0-beta strips Blizzard's 12-byte profiler flag check:
        //   call 0x12A5A20; movzx eax|ecx, byte ptr [rax+0x118]
        // into xor eax|ecx, eax|ecx; nop x10.
        if (i >= segStart && i + 12 <= size &&
            IsCallToRva(rva + i, expected + i, 0x12A5A20) &&
            expected[i + 5] == 0x0F && expected[i + 6] == 0xB6 &&
            (expected[i + 7] == 0x80 || expected[i + 7] == 0x88) &&
            expected[i + 8] == 0x18 && expected[i + 9] == 0x01 &&
            expected[i + 10] == 0x00 && expected[i + 11] == 0x00) {
            unsigned char live12[12]{};
            const unsigned char expectedZeroModRm = (expected[i + 7] == 0x80) ? 0xC0u : 0xC9u;
            bool nopsOk = TryReadBytes(ctx->exeBase + rva + i, live12, sizeof(live12)) &&
                (live12[0] == 0x33 || live12[0] == 0x31) &&
                live12[1] == expectedZeroModRm;
            if (nopsOk) {
                for (size_t k = 2; k < sizeof(live12); ++k) {
                    if (live12[k] != 0x90) {
                        nopsOk = false;
                        break;
                    }
                }
            }
            if (nopsOk) {
                if (i > segStart) {
                    if (!ctx->CheckExpectedBytes(
                            rva + segStart,
                            expected + segStart,
                            static_cast<uint32_t>(i - segStart))) {
                        outFailOffset = segStart;
                        return false;
                    }
                }
                lastStrippedProfilerEnd = i + 12;
                lastStrippedModRm = expectedZeroModRm;
                segStart = i + 12;
                i += 11;
                continue;
            }
        }

        // A2. D2RLoader 1.4.0-beta strips Blizzard's 12-byte profiler TLS pointer read:
        //   call 0x12A5A20; mov reg64, qword ptr [rax+0x120]
        // into xor reg32/reg64, reg32/reg64; nop... (e.g. 45 33 ED 90*9 for r13, 33 C0 90*10 for rax).
        if (i >= segStart && i + 12 <= size &&
            IsCallToRva(rva + i, expected + i, 0x12A5A20) &&
            (expected[i + 5] == 0x48 || expected[i + 5] == 0x4C) &&
            expected[i + 6] == 0x8B &&
            (expected[i + 7] & 0xC7u) == 0x80u &&
            expected[i + 8] == 0x20 && expected[i + 9] == 0x01 &&
            expected[i + 10] == 0x00 && expected[i + 11] == 0x00) {
            unsigned char live12[12]{};
            const unsigned reg = (expected[i + 7] >> 3) & 7u;
            const unsigned char zeroModRm = static_cast<unsigned char>(0xC0u | (reg << 3) | reg);
            if (TryReadBytes(ctx->exeBase + rva + i, live12, sizeof(live12))) {
                auto allNopsFrom = [&](size_t startIdx) noexcept {
                    for (size_t k = startIdx; k < sizeof(live12); ++k) {
                        if (live12[k] != 0x90) return false;
                    }
                    return true;
                };
                bool strippedTlsOk = allNopsFrom(0);
                if (!strippedTlsOk && expected[i + 5] == 0x48) {
                    const bool xor32 = (live12[0] == 0x31 || live12[0] == 0x33) &&
                        live12[1] == zeroModRm && allNopsFrom(2);
                    const bool xor64 = live12[0] == 0x48 &&
                        (live12[1] == 0x31 || live12[1] == 0x33) &&
                        live12[2] == zeroModRm && allNopsFrom(3);
                    strippedTlsOk = xor32 || xor64;
                } else if (!strippedTlsOk && expected[i + 5] == 0x4C) {
                    strippedTlsOk = (live12[0] == 0x45 || live12[0] == 0x4D) &&
                        (live12[1] == 0x31 || live12[1] == 0x33) &&
                        live12[2] == zeroModRm && allNopsFrom(3);
                }
                if (strippedTlsOk) {
                    if (i > segStart) {
                        if (!ctx->CheckExpectedBytes(
                                rva + segStart,
                                expected + segStart,
                                static_cast<uint32_t>(i - segStart))) {
                            outFailOffset = segStart;
                            return false;
                        }
                    }
                    lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                    segStart = i + 12;
                    i += 11;
                    continue;
                }
            }
        }

        // B. Adjacent near je -> jmp rewrite immediately following a stripped 12-byte profiler check + test al|cl, al|cl:
        //   0F 84 disp32 -> E9 (disp32 + 1) 90 (e.g., Guard43 +0x51)
        if (i >= segStart && i + 6 <= size &&
            lastStrippedProfilerEnd != (std::numeric_limits<size_t>::max)() &&
            i == lastStrippedProfilerEnd + 2 &&
            expected[i - 2] == 0x84 &&
            expected[i - 1] == lastStrippedModRm &&
            expected[i] == 0x0F && expected[i + 1] == 0x84) {
            unsigned char live6[6]{};
            if (TryReadBytes(ctx->exeBase + rva + i, live6, sizeof(live6)) &&
                live6[0] == 0xE9 && live6[5] == 0x90) {
                int32_t expDisp{};
                int32_t liveDisp{};
                std::memcpy(&expDisp, expected + i + 2, 4);
                std::memcpy(&liveDisp, live6 + 1, 4);
                if (static_cast<int64_t>(liveDisp) == static_cast<int64_t>(expDisp) + 1) {
                    if (i > segStart) {
                        if (!ctx->CheckExpectedBytes(
                                rva + segStart,
                                expected + segStart,
                                static_cast<uint32_t>(i - segStart))) {
                            outFailOffset = segStart;
                            return false;
                        }
                    }
                    lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                    segStart = i + 6;
                    i += 5;
                    continue;
                }
            }
        }

        // C. Adjacent short je|jne -> jmp rewrite:
        //   74 disp8 -> EB disp8 (Guard48 +0x1F / Body[4] +0x2B after stripped profiler+test,
        //   or Guard48 +0x299 immediately preceding call 0x12A5A20);
        //   75 disp8 -> EB disp8 (Guard48 +0x2AF / Body[4] +0x225 immediately preceding call 0x12A5D30).
        if (i >= segStart && i + 2 <= size && (expected[i] == 0x74 || expected[i] == 0x75)) {
            const bool afterStrippedTest =
                expected[i] == 0x74 &&
                lastStrippedProfilerEnd != (std::numeric_limits<size_t>::max)() &&
                i == lastStrippedProfilerEnd + 2 &&
                expected[i - 2] == 0x84 &&
                expected[i - 1] == lastStrippedModRm;
            const bool beforeProfilerCall =
                expected[i] == 0x74 &&
                i + 7 <= size &&
                IsCallToRva(rva + i + 2, expected + i + 2, 0x12A5A20);
            const bool beforeEmitCall =
                expected[i] == 0x75 &&
                i + 7 <= size &&
                IsCallToRva(rva + i + 2, expected + i + 2, 0x12A5D30);
            if (afterStrippedTest || beforeProfilerCall || beforeEmitCall) {
                unsigned char live2[2]{};
                if (TryReadBytes(ctx->exeBase + rva + i, live2, sizeof(live2)) &&
                    live2[0] == 0xEB && live2[1] == expected[i + 1]) {
                    if (i > segStart) {
                        if (!ctx->CheckExpectedBytes(
                                rva + segStart,
                                expected + segStart,
                                static_cast<uint32_t>(i - segStart))) {
                            outFailOffset = segStart;
                            return false;
                        }
                    }
                    lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                    segStart = i + 2;
                    i += 1;
                    continue;
                }
            }
        }

        // D2. Full NOP'd profiler-emit block:
        //   call 0x12A5D30 ... rdtsc ... mov [rdi|rsi+0x28], rax
        // Any interleaved non-profiler instructions (where live != 0x90) are still verified against expected.
        if (i >= segStart && i + 5 <= size &&
            IsCallToRva(rva + i, expected + i, 0x12A5D30)) {
            const size_t scanLimit = (std::min)(size, i + size_t{0x60});
            size_t rdtscPos = 0;
            for (size_t p = i + 5; p + 2 <= scanLimit; ++p) {
                if (expected[p] == 0x0F && expected[p + 1] == 0x31) {
                    rdtscPos = p;
                    break;
                }
            }
            size_t blockEnd = 0;
            if (rdtscPos != 0) {
                for (size_t q = rdtscPos + 2; q + 4 <= scanLimit; ++q) {
                    if (expected[q] == 0x48 && expected[q + 1] == 0x89 &&
                        (expected[q + 2] == 0x47 || expected[q + 2] == 0x46) &&
                        expected[q + 3] == 0x28) {
                        blockEnd = q + 4;
                        break;
                    }
                }
            }
            if (blockEnd > i + 5 && blockEnd - i <= 0x60) {
                unsigned char liveBlock[0x60]{};
                const size_t blockLen = blockEnd - i;
                if (TryReadBytes(ctx->exeBase + rva + i, liveBlock, blockLen)) {
                    const bool headNop =
                        liveBlock[0] == 0x90 && liveBlock[1] == 0x90 && liveBlock[2] == 0x90 &&
                        liveBlock[3] == 0x90 && liveBlock[4] == 0x90;
                    const bool headXorEax =
                        (liveBlock[0] == 0x31 || liveBlock[0] == 0x33) && liveBlock[1] == 0xC0 &&
                        liveBlock[2] == 0x90 && liveBlock[3] == 0x90 && liveBlock[4] == 0x90;
                    const bool headXorRax =
                        liveBlock[0] == 0x48 && (liveBlock[1] == 0x31 || liveBlock[1] == 0x33) &&
                        liveBlock[2] == 0xC0 && liveBlock[3] == 0x90 && liveBlock[4] == 0x90;
                    const bool headMovZero =
                        liveBlock[0] == 0xB8 && liveBlock[1] == 0x00 && liveBlock[2] == 0x00 &&
                        liveBlock[3] == 0x00 && liveBlock[4] == 0x00;
                    if (headNop || headXorEax || headXorRax || headMovZero) {
                        bool bodyOk = true;
                        for (size_t k = 5; k < blockLen; ++k) {
                            if (liveBlock[k] != 0x90 && liveBlock[k] != expected[i + k]) {
                                bodyOk = false;
                                break;
                            }
                        }
                        if (!bodyOk) {
                            for (size_t k = 5; k < blockLen; ++k) {
                                if (liveBlock[k] != 0x90 && liveBlock[k] != expected[i + k]) {
                                    outFailOffset = i + k;
                                    break;
                                }
                            }
                            return false;
                        }
                        if (i > segStart) {
                                if (!ctx->CheckExpectedBytes(
                                        rva + segStart,
                                        expected + segStart,
                                        static_cast<uint32_t>(i - segStart))) {
                                    outFailOffset = segStart;
                                    return false;
                                }
                            }
                            size_t runStart = 5;
                            while (runStart < blockLen) {
                                if (liveBlock[runStart] == 0x90) {
                                    ++runStart;
                                    continue;
                                }
                                size_t runEnd = runStart + 1;
                                while (runEnd < blockLen && liveBlock[runEnd] != 0x90) {
                                    ++runEnd;
                                }
                                if (!ctx->CheckExpectedBytes(
                                        rva + i + runStart,
                                        expected + i + runStart,
                                        static_cast<uint32_t>(runEnd - runStart))) {
                                    outFailOffset = i + runStart;
                                    return false;
                                }
                                runStart = runEnd;
                            }
                            lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                            segStart = blockEnd;
                            i = blockEnd - 1;
                            continue;
                    }
                }
            }
        }

        // D. Standalone stripped 5-byte profiler calls (call 0x12A5A20 or call 0x12A5D30):
        //   rewritten to 90*5, (31|33) C0 90*3, 48 (31|33) C0 90*2, or B8 00 00 00 00.
        if (i >= segStart && i + 5 <= size &&
            (IsCallToRva(rva + i, expected + i, 0x12A5A20) ||
             IsCallToRva(rva + i, expected + i, 0x12A5D30))) {
            unsigned char live5[5]{};
            if (TryReadBytes(ctx->exeBase + rva + i, live5, sizeof(live5))) {
                const bool isAllNop =
                    live5[0] == 0x90 && live5[1] == 0x90 && live5[2] == 0x90 &&
                    live5[3] == 0x90 && live5[4] == 0x90;
                const bool isXorEax =
                    (live5[0] == 0x31 || live5[0] == 0x33) && live5[1] == 0xC0 &&
                    live5[2] == 0x90 && live5[3] == 0x90 && live5[4] == 0x90;
                const bool isXorRax =
                    live5[0] == 0x48 && (live5[1] == 0x31 || live5[1] == 0x33) &&
                    live5[2] == 0xC0 && live5[3] == 0x90 && live5[4] == 0x90;
                const bool isMovEaxZero =
                    live5[0] == 0xB8 && live5[1] == 0x00 && live5[2] == 0x00 &&
                    live5[3] == 0x00 && live5[4] == 0x00;
                if (isAllNop || isXorEax || isXorRax || isMovEaxZero) {
                    if (i > segStart) {
                        if (!ctx->CheckExpectedBytes(
                                rva + segStart,
                                expected + segStart,
                                static_cast<uint32_t>(i - segStart))) {
                            outFailOffset = segStart;
                            return false;
                        }
                    }
                    lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                    segStart = i + 5;
                    i += 4;
                    continue;
                }
            }
        }

        // E. .maho / .koishi / .satori E8 call redirect (targetRva in [0x3E00000, 0x4000000)).
        bool matchedMahoCall = false;
        for (size_t back = 1; back <= 4 && back <= i; ++back) {
            const size_t callOff = i - back;
            if (callOff < segStart || callOff + 5 > size || expected[callOff] != 0xE8) {
                continue;
            }
            unsigned char liveOp{};
            int32_t rel32{};
            if (!TryReadByte(ctx->exeBase + rva + callOff, liveOp) || liveOp != 0xE8 ||
                !TryReadBytes(ctx->exeBase + rva + callOff + 1, reinterpret_cast<unsigned char*>(&rel32), 4)) {
                continue;
            }
            const int64_t targetRva = static_cast<int64_t>(rva + callOff + 5) + static_cast<int64_t>(rel32);
            if (targetRva >= 0x3E00000 && targetRva < 0x4000000) {
                if (callOff + 1 > segStart) {
                    if (!ctx->CheckExpectedBytes(
                            rva + segStart,
                            expected + segStart,
                            static_cast<uint32_t>(callOff + 1 - segStart))) {
                        outFailOffset = segStart;
                        return false;
                    }
                }
                lastStrippedProfilerEnd = (std::numeric_limits<size_t>::max)();
                segStart = callOff + 5;
                i = callOff + 4;
                matchedMahoCall = true;
                break;
            }
        }
        if (!matchedMahoCall) {
            outFailOffset = i;
            return false;
        }
    }

    if (segStart < size) {
        if (!ctx->CheckExpectedBytes(
                rva + segStart,
                expected + segStart,
                static_cast<uint32_t>(size - segStart))) {
            outFailOffset = segStart;
            return false;
        }
    }
    return true;
}

} // namespace TerrainProbe::NativeGuard
