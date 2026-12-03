#pragma once
#include "compatibility.h"
#include <D2RLPlugin/context.h>
#include <atomic>

namespace DayNight {
inline constexpr size_t GameCallerPrologueSize = 43;

// Caller serializes commands and shutdown. No native callback is installed here.
class Runtime {
    uintptr_t host_{},core_{};
    bool ready_{},enabled_{},hookMode_{};
    std::atomic<bool> hookEnabled_{};
    const D2RL::PluginContext* hookCtx_{};
    OwnedPatch patch_;
public:
    bool Enabled() const noexcept {return enabled_;}
    bool HookEnabled() const noexcept {return hookMode_ && ready_ && hookEnabled_.load(std::memory_order_acquire);}
    bool Healthy() const noexcept {
        if(hookMode_) return ready_ && host_!=0;
        return ready_ && (!enabled_ || patch_.Owned()) && NativeGuards(host_,core_,enabled_);
    }
    bool Admit(uintptr_t host,uintptr_t core) noexcept {
        if(ready_ || patch_.Installed() || !NativeGuards(host,core)) return false;
        host_=host;core_=core;enabled_=false;hookMode_=false;hookEnabled_.store(false);hookCtx_=nullptr;ready_=true;return true;
    }
    bool AdmitSdkHook(const D2RL::PluginContext* ctx,void* hookFn,void** originalOut) noexcept {
        if(ready_ || patch_.Installed() || !ctx || !ctx->exeBase || !hookFn || !originalOut) return false;
        if(!ctx->CheckExpectedBytes(Profile::GameCallerRva,Profile::GameCaller.data(),static_cast<uint32_t>(GameCallerPrologueSize)) ||
           !ctx->CheckExpectedBytes(Profile::NativeSetterRva,Profile::NativeSetter.data(),static_cast<uint32_t>(Profile::NativeSetter.size())) ||
           !ctx->CheckExpectedBytes(Profile::RendererGetterRva,Profile::RendererGetter.data(),static_cast<uint32_t>(Profile::RendererGetter.size())))
            return false;
        if(!ctx->InstallInlineHook(Profile::GameCallerRva,Profile::GameCaller.data(),static_cast<uint32_t>(GameCallerPrologueSize),hookFn,originalOut) || !*originalOut)
            return false;
        host_=ctx->exeBase;core_=0;hookCtx_=ctx;hookMode_=true;enabled_=false;hookEnabled_.store(false);ready_=true;return true;
    }
    bool SetEnabled(bool value) noexcept {
        if(!Healthy()) return false;
        if(value==enabled_) return true;
        if(hookMode_) {
            hookEnabled_.store(value,std::memory_order_release);
            enabled_=value;
            return true;
        }
        const auto result=value?patch_.Install(core_+Profile::CoreBlockRva,Profile::OriginalBlock,Profile::EnabledBlock):patch_.Stop();
        if(result!=(value?PatchResult::Applied:PatchResult::Restored)) {
            patch_.Stop();ready_=false;enabled_=false;return false;
        }
        enabled_=value;return true;
    }
    PatchResult Stop() noexcept {
        if(hookMode_) {
            hookEnabled_.store(false,std::memory_order_release);
            ready_=false;enabled_=false;hookMode_=false;host_=core_=0;hookCtx_=nullptr;
            return PatchResult::Restored;
        }
        const auto result=patch_.Stop();ready_=false;enabled_=false;host_=core_=0;return result;
    }
};
}
