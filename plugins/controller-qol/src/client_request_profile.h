#pragma once
#include <windows.h>
#include "core_compatibility.h"
#include "plugin_coexistence.h"
#include <cstdint>
#include <cstring>
namespace QolClientRequest {
// Loader dispatch captured read-only; see REMOTE-ID-TRANSFER-TRACE.md.
inline constexpr unsigned char Thunk[]={0xff,0x25,0xde,0xf6,0xff,0xff};
inline constexpr unsigned char CoreEntry[]={
    0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x56,0x57,0x53,0x48,0x83,0xec,0x50,0x48,0x8d,
    0x6c,0x24,0x50,0x48,0xc7,0x45,0xf8,0xfe,0xff,0xff,0xff,0x48,0x89,0xcf,0x48,0x85,
    0xc9,0x0f,0x94,0xc0,0x85,0xd2,0x0f,0x9e,0xc1,0x08,0xc1,0x0f,0x85,0xa9,0x01,0x00,
    0x00,0x89,0xd6,0x89,0xd3,0x81,0xfa,0x01,0x02,0x00,0x00,0x73,0x37,0xff,0x15,0x25,
    0x7d,0xea,0xff,
};
inline bool Guard(uintptr_t game,uintptr_t core,const char** refusal=nullptr) noexcept {
    if(refusal)*refusal="request-thunk-or-slot";
    if(!game || !core)return false;
    __try {
        uintptr_t target{};
        const auto expected = reinterpret_cast<uintptr_t>(
            GetProcAddress(reinterpret_cast<HMODULE>(core), "SendClientGameplayPacket"));
        const bool callOk = expected && QolCore::FollowMahoCall(game, 0xEC85F, target) && target == expected;
        const bool legacyOk = !std::memcmp(reinterpret_cast<const void*>(game+0x3e2b73c),Thunk,sizeof(Thunk)) &&
            *reinterpret_cast<const uintptr_t*>(game+0x3e2ae20)==core+0xA142F0;
        return (callOk || legacyOk) &&
            QolCoexistence::Send(core,CoreEntry,sizeof(CoreEntry),refusal);
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
}
