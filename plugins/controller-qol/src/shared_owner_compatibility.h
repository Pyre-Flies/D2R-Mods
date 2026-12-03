#pragma once
#include "shared_deposit_signatures.h"
#include <windows.h>
#include <cstring>
#include <cstdint>
#include <cstdio>
namespace QolShared {
inline constexpr unsigned char OwnerVector140[]={0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x28,0x48,0x8d,0x6c,0x24,0x20,0x48,0xc7,0x45,0x00,0xfe,0xff,0xff,0xff,0x48,0x89,0xce,0x48,0x85,0xc9,0x0f,0x84,0xaa,0x00,0x00,0x00,0x48,0x89,0xf1,0xff,0x15,0x7a,0x45,0x69,0x00,0x90,0x48,0x83,0x3e,0x00,0x0f,0x84,0x96,0x00,0x00,0x00,0x48,0x83,0x7e,0x08,0x00,0x0f,0x84};
inline bool OwnerBodyMatches(const unsigned char* p) noexcept {
    // Only the relocated CALL displacement at +0x5F..+0x62 is variable.
    return !std::memcmp(p,SharedOwnerBytes,0x5F) &&
        !std::memcmp(p+0x63,SharedOwnerBytes+0x63,sizeof(SharedOwnerBytes)-0x63);
}
inline bool ValidateOwner(uintptr_t base,char* diag=nullptr,size_t diagSize=0) noexcept {
    if(diag && diagSize) diag[0]='\0';
    __try {
        const auto* p=reinterpret_cast<const unsigned char*>(base+0x23AD80);
        if(!std::memcmp(p,SharedOwnerBytes,sizeof(SharedOwnerBytes))) return true;
        if(!OwnerBodyMatches(p)) {
            if(diag && diagSize) {
                for(size_t i=0;i<sizeof(SharedOwnerBytes);++i) {
                    if(i>=0x5F && i<0x63) continue;
                    if(p[i]!=SharedOwnerBytes[i]) {
                        std::snprintf(diag,diagSize,"body-diff+0x%X(exp=%02X,act=%02X)",
                            static_cast<unsigned>(i),SharedOwnerBytes[i],p[i]);
                        break;
                    }
                }
            }
            return false;
        }
        int32_t displacement{};std::memcpy(&displacement,p+0x5F,4);
        const uintptr_t thunk=base+0x23AD80+0x63+displacement;
        const auto* jump=reinterpret_cast<const unsigned char*>(thunk);
        if(jump[0]!=0xFF || jump[1]!=0x25) {
            if(diag && diagSize) {
                std::snprintf(diag,diagSize,"not-ff25(disp=0x%X,thunk=%02X%02X)",
                    static_cast<unsigned>(displacement),jump[0],jump[1]);
            }
            return false;
        }
        int32_t slotOffset{};std::memcpy(&slotOffset,jump+2,4);
        uintptr_t target{};std::memcpy(&target,reinterpret_cast<const void*>(thunk+6+slotOffset),8);
        const auto coreMod=GetModuleHandleW(L"D2RCore.dll");
        const auto core=reinterpret_cast<uintptr_t>(coreMod);
        const auto ord141=coreMod?reinterpret_cast<uintptr_t>(GetProcAddress(coreMod,MAKEINTRESOURCEA(141))):0;
        const bool vecMatch=core && target==core+0x23EDD0 && (!ord141 || target==ord141) &&
            !std::memcmp(reinterpret_cast<const void*>(target),OwnerVector140,sizeof(OwnerVector140));
        if(!vecMatch && diag && diagSize) {
            const bool bytesOk=!std::memcmp(reinterpret_cast<const void*>(target),OwnerVector140,sizeof(OwnerVector140));
            std::snprintf(diag,diagSize,"target-mismatch(rva=0x%llX,ord141=0x%llX,vec=%u)",
                static_cast<unsigned long long>(core?target-core:target),
                static_cast<unsigned long long>(ord141 && core?ord141-core:ord141),
                bytesOk?1U:0U);
        }
        return vecMatch;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if(diag && diagSize) std::snprintf(diag,diagSize,"seh-fault");
        return false;
    }
}
}
