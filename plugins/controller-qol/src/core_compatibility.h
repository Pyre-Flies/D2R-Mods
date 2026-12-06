#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Shared admission for every private D2RCore address. Never accept a new hash
// without recovering and reviewing the associated code and data RVAs.
namespace QolCore {
inline bool VerifyFileHash(HMODULE module, const unsigned char (&expected)[32], unsigned char* actual=nullptr, bool* readable=nullptr) noexcept {
    if(readable)*readable=false;
    if (!module) return false;
    wchar_t path[32768]{};
    if (!GetModuleFileNameW(module,path,32768)) return false;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE algorithm=nullptr; BCRYPT_HASH_HANDLE hash=nullptr;
    unsigned char digest[32]{}; unsigned char buffer[65536]; DWORD got=0;
    bool ok=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0;
    if(ok) ok=BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0;
    while(ok) {
        if(!ReadFile(file,buffer,sizeof(buffer),&got,nullptr)) {ok=false;break;}
        if(!got) break;
        ok=BCryptHashData(hash,buffer,got,0)>=0;
    }
    if(ok) ok=BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    CloseHandle(file);
    if(ok && actual)std::memcpy(actual,digest,32);
    if(readable)*readable=ok;
    return ok && std::memcmp(digest,expected,32)==0;
}
inline bool VerifyCore(HMODULE module) noexcept {
    constexpr unsigned char expected[32]={0xae,0x1e,0xa9,0xb7,0xf9,0x7a,0xf5,0xb8,0x9a,0x55,0x02,0x81,0xe6,0xa6,0xc6,0xb6,0xe9,0xc7,0x4e,0x73,0xac,0x87,0x59,0xe6,0x55,0x8b,0x40,0xe7,0x51,0x42,0x8c,0xd0};
    constexpr unsigned char query[]={0x55,0x56,0x48,0x83,0xec,0x28,0x48,0x8d,0x6c,0x24,0x20};
    unsigned char actual[sizeof(query)]{};
    SIZE_T read{};
    return VerifyFileHash(module,expected) &&
        ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<unsigned char*>(module)+0x456440,
            actual,sizeof(actual),&read) && read==sizeof(actual) &&
        std::memcmp(actual,query,sizeof(query))==0;
}

inline bool FollowMahoSlot(uintptr_t jumpAddr, uintptr_t& targetOut, uintptr_t* slotOut = nullptr) noexcept {
    targetOut = 0;
    if (slotOut) *slotOut = 0;
    if (!jumpAddr) return false;
    __try {
        const auto* jump = reinterpret_cast<const unsigned char*>(jumpAddr);
        if (jump[0] != 0xFF || jump[1] != 0x25) return false;
        int32_t slotDisp{};
        std::memcpy(&slotDisp, jump + 2, sizeof(slotDisp));
        const uintptr_t slotAddr = jumpAddr + 6 + static_cast<intptr_t>(slotDisp);
        if (slotOut) *slotOut = slotAddr;
        std::memcpy(&targetOut, reinterpret_cast<const void*>(slotAddr), sizeof(targetOut));
        return targetOut != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        targetOut = 0;
        if (slotOut) *slotOut = 0;
        return false;
    }
}

inline bool FollowMahoCall(uintptr_t base, uintptr_t callSiteRva, uintptr_t& targetOut) noexcept {
    targetOut = 0;
    if (!base) return false;
    __try {
        const uintptr_t callAddr = base + callSiteRva;
        const auto* call = reinterpret_cast<const unsigned char*>(callAddr);
        if (call[0] != 0xE8) return false;
        int32_t disp{};
        std::memcpy(&disp, call + 1, sizeof(disp));
        const uintptr_t thunk = callAddr + 5 + static_cast<intptr_t>(disp);
        return FollowMahoSlot(thunk, targetOut);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        targetOut = 0;
        return false;
    }
}

inline bool MatchRelocatedCalls(
    uintptr_t base,
    uintptr_t rva,
    const unsigned char* expected,
    size_t size,
    const size_t* callOffsets,
    size_t callCount,
    uintptr_t core,
    const char* const* exportNames,
    char* diagOut = nullptr,
    size_t diagSize = 0,
    size_t nopOffset = 0,
    size_t nopLen = 0) noexcept {
    if (diagOut && diagSize) diagOut[0] = '\0';
    if (!base || !expected || !size) return false;
    __try {
        const auto* actual = reinterpret_cast<const unsigned char*>(base + rva);
        if (std::memcmp(actual, expected, size) == 0) return true;
        if (!core || !callOffsets || !exportNames || !callCount) return false;
        bool nopChecked = false;
        bool nopIsAll90 = false;
        if (nopLen > 0 && nopOffset + nopLen <= size) {
            nopIsAll90 = true;
            for (size_t k = 0; k < nopLen; ++k) {
                if (actual[nopOffset + k] != 0x90) {
                    nopIsAll90 = false;
                    break;
                }
            }
            bool nopMatchesExpected = true;
            for (size_t k = 0; k < nopLen; ++k) {
                if (actual[nopOffset + k] != expected[nopOffset + k]) {
                    nopMatchesExpected = false;
                    break;
                }
            }
            nopChecked = (nopIsAll90 || nopMatchesExpected);
        }
        for (size_t i = 0; i < size; ++i) {
            bool relocated = false;
            for (size_t c = 0; c < callCount; ++c) {
                if (i >= callOffsets[c] + 1 && i <= callOffsets[c] + 4) {
                    relocated = true;
                    break;
                }
            }
            if (relocated) continue;
            if (nopChecked && i >= nopOffset && i < nopOffset + nopLen) continue;
            if (actual[i] != expected[i]) {
                if (diagOut && diagSize) {
                    const size_t wLen = (size - i < 16) ? (size - i) : 16;
                    char actHex[49]{}, expHex[49]{};
                    for (size_t k = 0; k < wLen; ++k) {
                        std::snprintf(actHex + k * 3, 4, k + 1 < wLen ? "%02X " : "%02X", actual[i + k]);
                        std::snprintf(expHex + k * 3, 4, k + 1 < wLen ? "%02X " : "%02X", expected[i + k]);
                    }
                    std::snprintf(diagOut, diagSize, "byte diff@+0x%zX actual=[%s] expected=[%s]", i, actHex, expHex);
                }
                return false;
            }
        }
        const auto coreMod = reinterpret_cast<HMODULE>(core);
        for (size_t c = 0; c < callCount; ++c) {
            uintptr_t target{};
            const auto expectedTarget = reinterpret_cast<uintptr_t>(GetProcAddress(coreMod, exportNames[c]));
            if (!FollowMahoCall(base, rva + callOffsets[c], target) || !expectedTarget || target != expectedTarget) {
                if (diagOut && diagSize) {
                    const unsigned long long tgtOff = (target >= core) ? static_cast<unsigned long long>(target - core) : 0ULL;
                    const unsigned long long expOff = (expectedTarget >= core) ? static_cast<unsigned long long>(expectedTarget - core) : 0ULL;
                    std::snprintf(diagOut, diagSize, "call[%zu]@+0x%zX target=0x%llX(core+0x%llX) expected=%s(core+0x%llX)",
                        c, callOffsets[c], static_cast<unsigned long long>(target), tgtOff,
                        exportNames[c] ? exportNames[c] : "(null)", expOff);
                }
                return false;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (diagOut && diagSize) std::snprintf(diagOut, diagSize, "exception at rva=0x%llX", static_cast<unsigned long long>(rva));
        return false;
    }
}

inline bool MatchProfilerStrippedBuffer(
    uintptr_t rva,
    const unsigned char* buf,
    const unsigned char* expected,
    size_t size,
    size_t stripOffset,
    const unsigned char* strippedPrefix,
    size_t stripLen,
    size_t branchOffset,
    size_t entryEnd,
    size_t exitBranchOffset,
    size_t exitEnd,
    char* diagOut = nullptr,
    size_t diagSize = 0) noexcept {
    if (diagOut && diagSize) diagOut[0] = '\0';
    if (!buf || !expected || !strippedPrefix || !size || size > 3072 ||
        stripOffset + stripLen > branchOffset || branchOffset + 1 >= entryEnd ||
        entryEnd > exitBranchOffset || exitBranchOffset + 1 >= exitEnd || exitEnd > size) {
        if (diagOut && diagSize) std::snprintf(diagOut, diagSize, "rva=0x%llX invalid range", static_cast<unsigned long long>(rva));
        return false;
    }
    if (std::memcmp(buf, expected, size) == 0) return true;
    size_t failIdx = size;
    for (size_t idx = 0; idx < size; ++idx) {
        bool ok = true;
        if (idx >= stripOffset && idx < stripOffset + stripLen) {
            ok = (buf[idx] == strippedPrefix[idx - stripOffset]);
        } else if (idx == branchOffset || idx == exitBranchOffset) {
            ok = (buf[idx] == expected[idx] || buf[idx] == 0xEB);
        } else if (idx > branchOffset + 1 && idx < entryEnd) {
            continue;
        } else if (idx > exitBranchOffset + 1 && idx < exitEnd) {
            continue;
        } else {
            ok = (buf[idx] == expected[idx]);
        }
        if (!ok) {
            failIdx = idx;
            break;
        }
    }
    if (failIdx == size) return true;
    if (diagOut && diagSize) {
        const size_t wLen = (size - failIdx < 16) ? (size - failIdx) : 16;
        char actHex[49]{}, expHex[49]{};
        for (size_t k = 0; k < wLen; ++k) {
            std::snprintf(actHex + k * 3, 4, k + 1 < wLen ? "%02X " : "%02X", buf[failIdx + k]);
            std::snprintf(expHex + k * 3, 4, k + 1 < wLen ? "%02X " : "%02X", expected[failIdx + k]);
        }
        std::snprintf(diagOut, diagSize, "rva=0x%llX diff@+0x%zX actual=[%s] expected=[%s]",
            static_cast<unsigned long long>(rva), failIdx, actHex, expHex);
    }
    return false;
}

inline bool MatchProfilerStrippedBody(
    uintptr_t base,
    uintptr_t rva,
    const unsigned char* expected,
    size_t size,
    size_t stripOffset,
    const unsigned char* strippedPrefix,
    size_t stripLen,
    size_t branchOffset,
    size_t entryEnd,
    size_t exitBranchOffset,
    size_t exitEnd,
    char* diagOut = nullptr,
    size_t diagSize = 0) noexcept {
    if (diagOut && diagSize) diagOut[0] = '\0';
    if (!base || !expected || !strippedPrefix || !size || size > 3072 ||
        stripOffset + stripLen > branchOffset || branchOffset + 1 >= entryEnd ||
        entryEnd > exitBranchOffset || exitBranchOffset + 1 >= exitEnd || exitEnd > size) {
        if (diagOut && diagSize) std::snprintf(diagOut, diagSize, "rva=0x%llX invalid range", static_cast<unsigned long long>(rva));
        return false;
    }
    unsigned char buf[3072]{};
    const auto* remote = reinterpret_cast<const unsigned char*>(base + rva);
    SIZE_T got{};
    for (size_t off = 0; off < size; off += 64) {
        const size_t chunk = (size - off < 64) ? (size - off) : 64;
        if (!ReadProcessMemory(GetCurrentProcess(), remote + off, buf + off, chunk, &got) || got != chunk) {
            if (diagOut && diagSize) std::snprintf(diagOut, diagSize, "rva=0x%llX unreadable at +0x%zX", static_cast<unsigned long long>(rva), off);
            return false;
        }
    }
    return MatchProfilerStrippedBuffer(
        rva, buf, expected, size, stripOffset, strippedPrefix, stripLen,
        branchOffset, entryEnd, exitBranchOffset, exitEnd, diagOut, diagSize);
}

inline void FormatMismatchDiff(
    uintptr_t base,
    uintptr_t rva,
    const unsigned char* expected,
    size_t size,
    char* out,
    size_t outSize) noexcept {
    if (!out || !outSize) return;
    out[0] = '\0';
    if (!base || !expected || !size) {
        std::snprintf(out, outSize, "rva=0x%llX unavailable", static_cast<unsigned long long>(rva));
        return;
    }
    SIZE_T got{};
    const auto* remote = reinterpret_cast<const unsigned char*>(base + rva);
    size_t diffOffset = size;
    unsigned char actualWindow[16]{};
    unsigned char expectedWindow[16]{};
    size_t windowLen = 0;
    for (size_t off = 0; off < size; off += 16) {
        const size_t chunk = (size - off < 16) ? (size - off) : 16;
        unsigned char buf[16]{};
        if (!ReadProcessMemory(GetCurrentProcess(), remote + off, buf, chunk, &got) || got != chunk) {
            std::snprintf(out, outSize, "rva=0x%llX unreadable at +0x%zX",
                static_cast<unsigned long long>(rva), off);
            return;
        }
        for (size_t j = 0; j < chunk; ++j) {
            if (buf[j] != expected[off + j]) {
                diffOffset = off + j;
                windowLen = (size - diffOffset < 16) ? (size - diffOffset) : 16;
                if (!ReadProcessMemory(GetCurrentProcess(), remote + diffOffset, actualWindow, windowLen, &got) || got != windowLen) {
                    windowLen = 0;
                }
                std::memcpy(expectedWindow, expected + diffOffset, windowLen);
                break;
            }
        }
        if (diffOffset < size) break;
    }
    if (diffOffset == size) {
        std::snprintf(out, outSize, "rva=0x%llX matched (%zu B)", static_cast<unsigned long long>(rva), size);
        return;
    }
    char actHex[49]{}, expHex[49]{};
    for (size_t i = 0; i < windowLen; ++i) {
        std::snprintf(actHex + i * 3, 4, i + 1 < windowLen ? "%02X " : "%02X", actualWindow[i]);
        std::snprintf(expHex + i * 3, 4, i + 1 < windowLen ? "%02X " : "%02X", expectedWindow[i]);
    }
    std::snprintf(out, outSize, "rva=0x%llX diff@+0x%zX actual=[%s] expected=[%s]",
        static_cast<unsigned long long>(rva), diffOffset, actHex, expHex);
}

}
