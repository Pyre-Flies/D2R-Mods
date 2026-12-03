#pragma once
#include "ground_supply_model.h"
#include "ground_supply_budget.h"
#include "ground_supply_profile.h"
#include "native_guard.h"
#include <D2RLPlugin/api.h>
#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace TerrainProbe::GroundSupply {
inline std::atomic<bool> enabled{},inGame{};
inline std::atomic_flag busy=ATOMIC_FLAG_INIT;
inline std::atomic<uint64_t> expandedCalls{},forwardedCalls{},refusedCalls{};
inline std::atomic<uint64_t> noAdditionCalls{};
inline std::atomic<uint64_t> budgetRefusals{},clockRefusals{},readRefusals{},unstableRefusals{},invalidRefusals{};
inline std::atomic<unsigned> lastAdded{};
inline uintptr_t base{};
inline int64_t budgetTicks{};
inline void* originalAddress{};
using Worker=uintptr_t(__fastcall*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t);
inline bool Read(uintptr_t address,void* output,size_t size) noexcept {
    if(!address || size>4096 || address>0x7fffffffffffULL-size) return false;
    SIZE_T copied{};
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),output,size,&copied)!=FALSE && copied==size;
}
inline uintptr_t __fastcall Hook(uintptr_t owner,uintptr_t view,uintptr_t arg3,uintptr_t arg4) noexcept {
    const auto original=reinterpret_cast<Worker>(originalAddress);
    if(!enabled.load() || !inGame.load() || reinterpret_cast<uintptr_t>(_ReturnAddress())!=base+Native::CallerReturn || busy.test_and_set())
        return original(owner,view,arg3,arg4);
    const auto clock=[](int64_t& value) noexcept {
        LARGE_INTEGER counter{};
        if(!QueryPerformanceCounter(&counter)) return false;
        value=counter.QuadPart;return true;
    };
    int64_t start{};
    const bool started=clock(start);
    const auto raw=[](uintptr_t address,void* output,size_t size) noexcept {return Read(address,output,size);};
    BudgetReader read{clock,raw,start,budgetTicks,start};
    if(!started) read.failure=ReadFailure::Clock;
    unsigned added{};Status status{};
    const auto result=Forward(true,base,owner,view,arg3,arg4,read,original,added,status);
    lastAdded.store(added);
    if(added) ++expandedCalls;else ++forwardedCalls;
    if(status==Status::Complete && !added) ++noAdditionCalls;
    if(status==Status::Refused || status==Status::Unstable) {
        ++refusedCalls;
        if(read.failure==ReadFailure::Budget) ++budgetRefusals;
        else if(read.failure==ReadFailure::Clock) ++clockRefusals;
        else if(read.failure==ReadFailure::Memory) ++readRefusals;
        else if(status==Status::Unstable) ++unstableRefusals;
        else ++invalidRefusals;
    }
    busy.clear();return result;
}
inline bool Guards(const D2RL::PluginContext* ctx) noexcept {
    if (!ctx || !ctx->exeBase) return false;
    bool valid = true;
    for (size_t bodyIndex = 0; bodyIndex < std::size(Native::Bodies); ++bodyIndex) {
        const auto& body = Native::Bodies[bodyIndex];
        size_t diffOff = 0;
        if (!NativeGuard::CheckGuardAllowingMahoCalls(ctx, body.rva, body.bytes, body.size, diffOff, true)) {
            unsigned char liveDiff[8]{};
            size_t dumpLen = 0;
            const size_t avail = (diffOff < body.size) ? (std::min)(body.size - diffOff, size_t{8}) : 0;
            if (avail > 0 && NativeGuard::TryReadBytes(ctx->exeBase + body.rva + diffOff, liveDiff, avail)) {
                dumpLen = avail;
            }
            char hexExp[24]{};
            char hexGot[24]{};
            NativeGuard::FormatHex8(body.bytes + diffOff, avail, hexExp);
            if (dumpLen > 0) {
                NativeGuard::FormatHex8(liveDiff, dumpLen, hexGot);
            } else {
                std::snprintf(hexGot, sizeof(hexGot), "<unreadable>");
            }
            D2RL::LogWarnF(ctx,
                "GroundSupply b28: body[%zu] mismatch rva=0x%llx first_diff=+0x%zx (0x%llx) exp=%s got=%s.",
                bodyIndex,
                static_cast<unsigned long long>(body.rva),
                diffOff,
                static_cast<unsigned long long>(body.rva + diffOff),
                hexExp,
                hexGot);
            valid = false;
        }
    }
    if (!valid) return false;
    if (!ctx->CheckExpectedBytes(Native::Entry, Native::Head, sizeof(Native::Head))) {
        D2RL::LogWarnF(ctx,
            "GroundSupply b28: entry head CheckExpectedBytes failed at rva=0x%llx.",
            static_cast<unsigned long long>(Native::Entry));
        return false;
    }
    return true;
}
inline void Install(const D2RL::PluginContext* ctx) noexcept {
    if(!Guards(ctx)) {ctx->LogWarn("GroundSupply b28: exact native guards refused; existing terrain behavior preserved.");return;}
    LARGE_INTEGER frequency{};
    if(!QueryPerformanceFrequency(&frequency) || frequency.QuadPart<=0) {
        ctx->LogWarn("GroundSupply b28: performance clock unavailable; existing terrain behavior preserved.");return;
    }
    budgetTicks=frequency.QuadPart/125+(frequency.QuadPart%125!=0);
    HMODULE pinned{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&Hook),&pinned)) return;
    base=ctx->exeBase;
    if(!ctx->InstallInlineHook(Native::Entry,Native::Head,sizeof(Native::Head),reinterpret_cast<void*>(&Hook),&originalAddress) || !originalAddress) {
        ctx->LogWarn("GroundSupply b28: loader-owned hook refused; existing terrain behavior preserved.");return;
    }
    enabled.store(true);
    ctx->LogInfo("GroundSupply b28 admitted: native-level existing-room neighbor extension for fallback ground, clipped to 22-cell cache; 8ms performance-counter read budget; shared room selection, AI and targeting unchanged. Restart-only test.");
}
}
