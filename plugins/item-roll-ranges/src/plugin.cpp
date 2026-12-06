#include <windows.h>
#include <intrin.h>
#include <D2RLPlugin/context.h>
#include <D2RLPlugin/api.h>
#include <D2RLChat/native_commands.h>
#include <D2RLPlugin/data_tables.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "policy.h"
#include "display_config.h"
#include "../../shared/chat_config.h"
#include <mutex>
#include "always_profile.h"
#include "hint_text.h"
#include "provider_profile.h"
#include "range_text.h"
#include "affixes.h"
#include "affix_profile.h"
#include "source_profile.h"
#include "special_profile.h"
#include "unique_range_profile.h"
#include "header_profile.h"
#include "level_profile.h"
#include "header_text.h"
#include "base_ranges.h"
#include "weapon_profile.h"
#include "visibility_profile.h"
#include "socket_profile.h"
#include "contribution_model.h"
#include "contribution_definitions.h"
#include "contribution_profile.h"
#include "property_rolls.h"
#include "runeword_sources.h"
#include "property_source_profile.h"
#include "scaling_affixes.h"
#include "scaling_profile.h"
#include <deque>
#include <vector>
#include <utility>

extern "C" void HeaderBuilderEntry();
extern "C" std::uint64_t __fastcall AlwaysButtonAdapter(void*,unsigned,unsigned) noexcept;

namespace {
using PanelFn = bool(__fastcall*)(int);
PanelFn testPanel{};
std::atomic<bool> active{false};
std::atomic<bool> loaded{false};
std::atomic<bool> contributionsReady{false};
std::atomic<bool> scalingReady{false};
std::atomic<bool> propertySourcesReady{false};
std::atomic<bool> poisonDisplayReady{false};
std::atomic<bool> randomSkillsReady{false};
std::atomic<bool> quantityRateReady{false};
std::atomic<bool> alwaysReady{false};
std::atomic<bool> levelsReady{false};
std::atomic<bool> alwaysConfigured{false};
std::atomic<bool> alwaysEnabled{false};
D2RLChat::NativeCommands rollCommands;
thread_local std::optional<std::uint64_t> tooltipModifiers;
using ModifierQueryFn=std::uint64_t(__fastcall*)();
using KeyDownFn=int(__fastcall*)(int);
using ButtonQueryFn=std::uint64_t(__fastcall*)(void*,unsigned,unsigned);
using WidgetTooltipFn=std::uint64_t(__fastcall*)(const char*,void*,void*,const char*);
using QolForceOverrideFn=bool(__cdecl*)() noexcept;
using QolObserveResultFn=void(__cdecl*)(bool) noexcept;
using QolSetForceOverrideFn=void(__cdecl*)(QolForceOverrideFn,QolObserveResultFn) noexcept;
ModifierQueryFn originalModifiers{};
KeyDownFn originalKeyDown{};
ButtonQueryFn originalButtons{};
WidgetTooltipFn originalWidget{};
QolSetForceOverrideFn qolBridgeSetter{};
void** modifierSlot{};void** buttonSlot{};void** widgetSlot{};
std::uintptr_t modifierReturn{},buttonReturn{},widgetReturn{};
const D2RL::PluginContext* contributionContext{};
const D2RL::DataTableService* contributionTables{};
using PropertiesFn=std::uint64_t(__fastcall*)(void*,char*,int,int,int,int,int,int,const void*,void*);
PropertiesFn originalProperties{};
void** propertiesSlot{};
std::uintptr_t propertiesReturn{};
const unsigned char* coreBase{};
using SingleFn=bool(__fastcall*)(void*,const void*,int,int,bool,char*,int);
using TablesFn=const unsigned char*(__fastcall*)(unsigned char);
using EligibleFn=int(__fastcall*)(void*,const void*);
using RangeHelperFn=int(__fastcall*)(void*,void*,int,int,int,int,char*,int);
RangeHelperFn originalRangeHelper{};
void** rangeHelperSlot{};
std::uintptr_t rangeHelperReturn{}, rangeHelperActualReturn{};
using SpecialFn=int(__fastcall*)(void*,int,char*,std::size_t,unsigned char);
SpecialFn originalSpecial{};
void** specialSlot{};
std::uintptr_t specialReturn{};
SingleFn originalSingle{};
TablesFn getTables{};
EligibleFn eligibleAffix{};
void** singleSlot{};
std::uintptr_t singleReturn{};
struct CapturedLine {
    std::string key; int stat{},layer{}; bool grouped{}; unsigned group{};
    bool operator==(const CapturedLine&) const = default;
};
thread_local std::vector<CapturedLine>* captureLines{};
thread_local bool rendering{};
wchar_t diagnosticPath[MAX_PATH]{};
std::atomic<unsigned> diagnostics{0};
bool Readable(const void*,std::size_t) noexcept;
using UniqueRowFn=const unsigned char*(__fastcall*)(unsigned char,unsigned);
UniqueRowFn originalUniqueRow{};
void** uniqueRowSlot{};
void** visibilityTablesSlot{};
bool Allowed() noexcept;
bool AlwaysRequested() noexcept {return alwaysReady.load(std::memory_order_acquire) && alwaysEnabled.load() && Allowed();}
__declspec(noinline) std::uint64_t __fastcall AlwaysModifierAdapter() noexcept {
    const auto value=originalModifiers();
    const bool tooltipCaller=reinterpret_cast<std::uintptr_t>(_ReturnAddress())==modifierReturn;
    if(tooltipCaller)tooltipModifiers=value;
    const bool enabled=alwaysReady.load(std::memory_order_acquire) && alwaysEnabled.load();
    return RollRanges::AlwaysKeyboard(value,tooltipCaller,
        tooltipCaller && enabled && Allowed(),enabled);
}
bool __cdecl AlwaysButtonShouldForce() noexcept {
    return alwaysReady.load(std::memory_order_acquire) && alwaysEnabled.load() && Allowed();
}
void __cdecl ObserveAlwaysButtonResult(bool) noexcept {}
__declspec(noinline) int __fastcall AlwaysKeyDownAdapter(int vk) noexcept {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if(coreBase && alwaysReady.load(std::memory_order_acquire) && alwaysEnabled.load() && Allowed()){
        const auto base=reinterpret_cast<std::uintptr_t>(coreBase);
        int which=0;
        if(caller==base+0x52e7b1)which=1;
        else if(caller==base+0x52e7bf)which=2;
        else if(caller==base+0x52e7ce)which=3;
        else if(caller==base+0x52e7ee || caller==base+0x52e7fe)which=4;
        else if(caller==base+0x52e816)which=5;
        else if(caller==base+0x52e889)which=6;
        if(which!=0 && Readable(coreBase+AlwaysProfile::HotkeyBindingRva,sizeof(std::uint64_t))){
            const auto binding=Affixes::Read<std::uint64_t>(coreBase,AlwaysProfile::HotkeyBindingRva);
            const auto vk0=static_cast<std::uint16_t>(binding&0xffffu);
            const auto mod0=static_cast<std::uint16_t>((binding>>16)&0xffffu);
            const auto vk1=static_cast<std::uint16_t>((binding>>32)&0xffffu);
            const auto mod1=static_cast<std::uint16_t>((binding>>48)&0xffffu);
            const bool usePrimary=(vk0!=0);
            const auto activeVk=usePrimary?vk0:vk1;
            const auto activeMod=usePrimary?mod0:mod1;
            if(activeVk!=0 && activeMod<=3){
                unsigned req=0;
                if(activeVk==0x10)req|=1u;
                else if(activeVk==0x11)req|=2u;
                else if(activeVk==0x12)req|=4u;
                if(activeMod==1)req|=1u;
                else if(activeMod==2)req|=2u;
                else if(activeMod==3)req|=4u;
                if(which==1)return (req&1u)!=0?1:0;
                if(which==2)return (req&2u)!=0?1:0;
                if(which==3)return (req&4u)!=0?1:0;
                if(which==4)return 0;
                if(which==5)return usePrimary?1:0;
                if(which==6)return !usePrimary?1:0;
            }
        }
    }
    return originalKeyDown(vk);
}
__declspec(noinline) std::uint64_t __fastcall AlwaysForcedButtons(void* device,unsigned user,unsigned mask) noexcept {
    // The selector already qualified this query. Preserve the predecessor call
    // and every other return bit; a setting change applies to the next query.
    return originalButtons(device,user,mask)|1u;
}
extern "C" ButtonQueryFn __fastcall SelectAlwaysButtonTarget(void* device,unsigned user,unsigned mask,
    std::uintptr_t caller) noexcept {
    const bool tooltipCaller=caller==buttonReturn;
    const bool enabled=alwaysReady.load(std::memory_order_acquire) && alwaysEnabled.load();
    const bool force=RollRanges::AlwaysController(0,tooltipCaller,
        tooltipCaller && enabled && Allowed(),enabled,device!=nullptr,user,mask)!=0;
    // The assembly entry tail-forwards the unmodified arguments and original
    // return address. QOL can still qualify its exact Core tooltip caller.
    return force?&AlwaysForcedButtons:originalButtons;
}
bool TooltipSelectorScope(const void* stack,std::uintptr_t caller,bool unique) noexcept {
    if (!coreBase) return false;
    const auto base=reinterpret_cast<std::uintptr_t>(coreBase);
    if (caller!=base+(unique?0x377cfc:0x377b2e) || !Readable(stack,0x138)) return false;
    const auto* bytes=static_cast<const unsigned char*>(stack);
    return Affixes::Read<std::uintptr_t>(bytes,0x50)==base+(unique?0x376e3c:0x376e22) &&
        Affixes::Read<std::uintptr_t>(bytes,0x130)==base+0x81977c;
}
const unsigned char* VisibleUniqueRow(const unsigned char* row,std::array<unsigned char,0x15c>& snapshot) noexcept {
    if (!Readable(row,snapshot.size()) || !(row[0x2c]&8) || (row[0x2c]&4)) return row;
    std::memcpy(snapshot.data(),row,snapshot.size());snapshot[0x2c]&=~8u;
    return snapshot.data();
}
struct SetVisibilityView {
    std::array<unsigned char,0x13b8> tables{};
    std::vector<unsigned char> rows;
    const unsigned char* cachedTables{};
    const unsigned char* cachedRows{};
    std::uint64_t cachedCount{};
    int cachedRecord{-1};
    unsigned char cachedFlags{};
};
const unsigned char* VisibleSetTables(const unsigned char* tables,const unsigned char* source,SetVisibilityView& snapshot) {
    if (!Readable(tables,0x13b8) || !Readable(source,0x18) || Affixes::Read<unsigned>(source,0)!=4) return tables;
    const auto* data=Affixes::Read<const unsigned char*>(source,0x10);
    if (!Readable(data,0x38) || Affixes::Read<unsigned>(data,0)!=5) return tables;
    const int record=Affixes::Read<int>(data,0x34);
    const auto count=Affixes::Read<std::uint64_t>(tables,0x13b0);
    const auto* rows=Affixes::Read<const unsigned char*>(tables,0x13a8);
    if (record<0 || count>32768 || static_cast<std::uint64_t>(record)>=count || !Readable(rows,count*0x1cc)) return tables;
    const auto* row=rows+static_cast<std::size_t>(record)*0x1cc;
    if (!(row[0x2c]&8) || (row[0x2c]&4)) return tables;
    if (active.load(std::memory_order_relaxed) &&
        snapshot.cachedTables==tables && snapshot.cachedRows==rows &&
        snapshot.cachedCount==count && snapshot.cachedRecord==record &&
        snapshot.cachedFlags==row[0x2c] && snapshot.rows.size()==static_cast<std::size_t>(count)*0x1cc)
        return snapshot.tables.data();
    // Copy the full SetItems table so no adjacent record in the temporary view is zeroed.
    snapshot.rows.resize(static_cast<std::size_t>(count)*0x1cc);
    std::memcpy(snapshot.rows.data(),rows,snapshot.rows.size());
    snapshot.rows[static_cast<std::size_t>(record)*0x1cc+0x2c]&=~8u;
    std::memcpy(snapshot.tables.data(),tables,snapshot.tables.size());
    const auto* copied=snapshot.rows.data();std::memcpy(snapshot.tables.data()+0x13a8,&copied,sizeof(copied));
    snapshot.cachedTables=tables;snapshot.cachedRows=rows;snapshot.cachedCount=count;
    snapshot.cachedRecord=record;snapshot.cachedFlags=row[0x2c];
    return snapshot.tables.data();
}
__declspec(noinline) const unsigned char* __fastcall UniqueVisibilityAdapter(unsigned char bank,unsigned record) noexcept {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto* stack=_AddressOfReturnAddress();
    const auto* row=originalUniqueRow(bank,record);
    if (!TooltipSelectorScope(stack,caller,true) || !Allowed()) return row;
    thread_local std::array<unsigned char,0x15c> snapshot;
    return VisibleUniqueRow(row,snapshot);
}
__declspec(noinline) const unsigned char* __fastcall SetVisibilityAdapter(unsigned char bank) noexcept {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto* stack=static_cast<const unsigned char*>(_AddressOfReturnAddress());
    const auto* tables=getTables(bank);
    if (!TooltipSelectorScope(stack,caller,false) || !Allowed()) return tables;
    try {
        // Saved parent RBX is the source unit in the guarded eligibility frame.
        const auto* source=Affixes::Read<const unsigned char*>(stack,0x30);
        thread_local SetVisibilityView snapshot;
        return VisibleSetTables(tables,source,snapshot);
    } catch (...) {return tables;}
}

struct NativeText { const char* data; std::size_t size; };
using BuilderFn=NativeText*(__fastcall*)(void*,void*,void*,void*,int,unsigned char,unsigned char,void*,void*);
using AssignFn=void*(__fastcall*)(NativeText*,const char*,std::size_t);
using ArmorFn=const unsigned char*(__fastcall*)(unsigned char,unsigned);
using LookupFn=const char*(__fastcall*)(const NativeText*,const NativeText*,bool);
BuilderFn originalBuilder{};
AssignFn originalAssign{};
ArmorFn getArmor{};
LookupFn lookupHeader{};
using SocketCapacityFn=unsigned char(__fastcall*)(void*);
SocketCapacityFn nativeSocketCapacity{};
void** builderSlot{}; void** assignSlot{};
std::uintptr_t builderReturn{},assignReturn{},socketAssignReturn{};
struct HeaderProof { NativeText* receiver{}; std::string actual,annotated; };
thread_local HeaderProof pendingHeader;
struct SocketOverrideProof { NativeText* receiver{}; std::string key,label; };
thread_local SocketOverrideProof pendingSocketOverride;
struct PropertyOverflowProof { const void* source{}; std::string bounded,full; };
thread_local PropertyOverflowProof pendingPropertyOverflow;
using DamageFn=std::uint64_t(__fastcall*)(unsigned char,void*,char*,void*);
DamageFn originalDamage{};
void** damageSlot{};
std::uintptr_t damageReturn{};
struct DamageCapture { void* source{}; std::string actual; };
thread_local DamageCapture* captureDamage{};
__declspec(noinline) std::uint64_t __fastcall DamageAdapter(unsigned char mode,void* item,char* output,void* context) noexcept {
    const bool scoped=reinterpret_cast<std::uintptr_t>(_ReturnAddress())==damageReturn &&
        captureDamage && captureDamage->source==item;
    const auto result=originalDamage(mode,item,output,context);
    if (scoped && Readable(output,1024)) {
        try {
            const auto size=strnlen(output,1024);
            if (size<1024) captureDamage->actual.assign(output,size);
        } catch (...) { }
    }
    return result;
}
bool Held() noexcept;
bool Allowed() noexcept;
const void* NativeOverlay() noexcept;
bool RangeFromOverlay(const void*) noexcept;
thread_local bool fixedHeaderRequested{};
struct PropertyRequest { const void* source{}; unsigned id{}; bool held{}; };
thread_local PropertyRequest pendingPropertyRequest;
void BeginPropertyRequest(const void* source,bool held) noexcept {
    pendingPropertyRequest={};
    if(held && Readable(source,12))pendingPropertyRequest={source,
        Affixes::Read<unsigned>(static_cast<const unsigned char*>(source),8),true};
}
PropertyRequest TakePropertyRequest(bool callerMatches,bool nested) noexcept {
    if(!callerMatches || nested)return {};
    const auto request=pendingPropertyRequest;pendingPropertyRequest={};return request;
}
bool MatchingPropertyRequest(const PropertyRequest& request,const void* source) noexcept {
    return request.held && request.source==source && Readable(source,12) &&
        Affixes::Read<unsigned>(static_cast<const unsigned char*>(source),0)==4 &&
        Affixes::Read<unsigned>(static_cast<const unsigned char*>(source),8)==request.id;
}
bool AddUnobservedCompositeIdentities(std::vector<CapturedLine>& lines,std::string_view actual,
    std::span<const Affixes::Rolled> rolled,std::span<const Affixes::Property> properties,
    Affixes::LayerEncoding encoding,std::span<const Affixes::PropertyGroup> groups,
    const unsigned char* itemStats,std::size_t itemStatCount) {
    const bool poisonPossible=std::any_of(rolled.begin(),rolled.end(),[&](const auto& d){return Affixes::Contributes(d.row,properties,57,0,encoding,groups);});
    const auto inActual=[&](std::string_view key){
        for(const auto text:RangeText::Lines(actual))
            if(RangeText::Analyze(text).key==key)return true;
        return false;
    };
    std::vector<std::string> candidates;
    for (const auto text:RangeText::Lines(actual)) {
        const auto key=RangeText::Analyze(text).key;
        // Poison adds a duration token. Other damage families retain their
        // two-number matching rule; unrelated scalar lines stay excluded.
        const auto numbers=std::count(key.begin(),key.end(),'#');
        if (numbers!=2 && !(numbers==3 && poisonPossible)) continue;
        if (key.find('/')!=std::string::npos) continue;
        bool observed=false;
        for (const auto& line:lines) if (line.key==key) { observed=true; break; }
        if (!observed) candidates.push_back(key);
    }
    if (candidates.empty()) return false;
    constexpr std::array families{
        std::array{21,22,23,24}, std::array{48,49,-1,-1},
        std::array{50,51,-1,-1}, std::array{52,53,-1,-1},
        std::array{54,55,56,-1}, std::array{57,58,59,-1}};
    std::vector<std::string> observedSources;
    for (const auto& line:lines) {
        if (!inActual(line.key)) continue;
        bool composite=false;
        for (const auto& family:families)
            for (const int member:family) composite |= member>=0 && line.stat==member;
        if (!composite) continue;
        const auto label=Affixes::Label(rolled,properties,line.stat,line.layer,encoding,groups);
        if (!label.empty() && std::find(observedSources.begin(),observedSources.end(),label)==observedSources.end())
            observedSources.push_back(label);
    }
    struct FamilySource { int stat; std::uint16_t priority; std::string label; };
    std::vector<FamilySource> sources;
    for (const auto& family:families) {
        bool observed=false;
        for (const auto& line:lines) {
            if (!inActual(line.key)) continue;
            for (const int member:family) observed |= member>=0 && line.stat==member;
        }
        if (observed) continue;
        std::string familyLabel;
        int familyStat=-1;
        for (const int stat:family) {
            if (stat<0 || stat==56 || stat==59) continue;
            const auto label=Affixes::Label(rolled,properties,stat,0,encoding,groups);
            if (label.empty()) continue;
            if (std::find(observedSources.begin(),observedSources.end(),label)!=observedSources.end()) continue;
            if (familyStat<0) familyStat=stat;
            for (const auto& affix:rolled) {
                if (!Affixes::Contributes(affix.row,properties,stat,0,encoding,groups)) continue;
                const auto named=Affixes::NamedLabel(affix);
                if (familyLabel.find(named)==std::string::npos) {
                    if (!familyLabel.empty()) familyLabel+=' ';
                    familyLabel+=named;
                }
            }
        }
        if (familyStat<0) continue;
        if (!itemStats || familyStat>=static_cast<int>(itemStatCount)) return false;
        sources.push_back({familyStat,Affixes::Read<std::uint16_t>(
            itemStats+static_cast<std::size_t>(familyStat)*0x144,0x30),std::move(familyLabel)});
    }
    if (sources.size()!=candidates.size()) return false;
    std::sort(sources.begin(),sources.end(),[](const FamilySource& a,const FamilySource& b) {
        return a.priority<b.priority;
    });
    for(std::size_t n=0;n<sources.size();++n)
        if(std::count(candidates[n].begin(),candidates[n].end(),'#')==3 && sources[n].stat!=57)return false;
    for (std::size_t n=1;n<sources.size();++n)
        if (sources[n-1].priority==sources[n].priority) return false;
    // Core appends lower display priorities first; D2R lays those buffer lines
    // out bottom-to-top. Exact cardinality plus distinct priorities provides a
    // locale-independent map.
    for (std::size_t n=0;n<candidates.size();++n)
        lines.push_back({std::move(candidates[n]),sources[n].stat,0,false,0});
    return true;
}
__declspec(noinline) bool __fastcall SingleAdapter(void* unit,const void* row,int value,int layer,bool grouped,char* output,int mode) noexcept {
    const bool scoped=reinterpret_cast<std::uintptr_t>(_ReturnAddress())==singleReturn && captureLines;
    const bool result=originalSingle(unit,row,value,layer,grouped,output,mode);
    if (scoped && result && Readable(row,0x44) && Readable(output,256)) {
        try {
            const auto n=strnlen(output,256);
            if (n && n<256 && captureLines->size()<256)
                captureLines->push_back({RangeText::Analyze({output,n}).key,
                    Affixes::Read<std::uint16_t>(static_cast<const unsigned char*>(row),0),layer,grouped,
                    Affixes::Read<std::uint16_t>(static_cast<const unsigned char*>(row),0x3a)});
        } catch (...) { /* Observation failure cannot change native output. */ }
    }
    return result;
}
// Core formats paired damage families and some equal-bound actual values
// through this helper, bypassing SingleAdapter. Capture identity generically;
// active-table source reconciliation below decides whether it is attributable.
void CaptureRangeIdentity(int stat,int layer,const char* output) noexcept {
    if (!captureLines || !Readable(output,256)) return;
    try {
        const auto n=strnlen(output,256);
        if (n && n<256 && captureLines->size()<256)
            captureLines->push_back({RangeText::Analyze({output,n}).key,stat,layer,false,0});
    } catch (...) { }
}
__declspec(noinline) int __fastcall RangeHelperAdapter(void* unit,void* stats,int stat,int layer,
    int low,int high,char* output,int mode) noexcept {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool scoped=captureLines && (caller==rangeHelperReturn || caller==rangeHelperActualReturn);
    const int result=originalRangeHelper(unit,stats,stat,layer,low,high,output,mode);
    if (scoped && result) CaptureRangeIdentity(stat,layer,output);
    return result;
}
void CaptureSpecialDamage(int stat,std::string_view appended) noexcept {
    if (!captureLines || (stat!=17 && stat!=18)) return;
    while (!appended.empty() && (appended.front()=='\n' || appended.front()=='\r')) appended.remove_prefix(1);
    while (!appended.empty() && (appended.back()=='\n' || appended.back()=='\r')) appended.remove_suffix(1);
    if (appended.empty() || appended.size()>=256 || appended.find('\n')!=appended.npos || appended.find('\r')!=appended.npos) return;
    try {
        if (captureLines->size()<256)
            captureLines->push_back({RangeText::Analyze(appended).key,stat,0,false,0});
    } catch (...) { }
}
int ObserveSpecial(bool callerMatches,void* context,int stat,char* output,std::size_t capacity,unsigned char flags) noexcept {
    const bool scoped=callerMatches && captureLines &&
        (stat==17 || stat==18) && capacity>0 && capacity<=65536 && Readable(output,capacity);
    const auto before=scoped?strnlen(output,capacity):capacity;
    const int result=originalSpecial(context,stat,output,capacity,flags);
    if (scoped && result && before<capacity) {
        const auto after=strnlen(output,capacity);
        if (after>before && after<capacity) CaptureSpecialDamage(stat,{output+before,after-before});
    }
    return result;
}
__declspec(noinline) int __fastcall SpecialAdapter(void* context,int stat,char* output,
                                                  std::size_t capacity,unsigned char flags) noexcept {
    return ObserveSpecial(reinterpret_cast<std::uintptr_t>(_ReturnAddress())==specialReturn,context,stat,output,capacity,flags);
}
// Read-only property definition expansion. Group IDs use high WORD 1, not
// Properties-table indices. Bounds and depth prevent malformed/cyclic groups.
void AddUniqueSource(const unsigned char* spec,const unsigned char* groups,std::size_t groupCount,
                     std::size_t propertyCount,std::vector<Affixes::Rolled>& out,unsigned depth=0,bool scalarAllowed=true,const char* sourceTag="[U]",bool unconditional=true) {
    if (depth>4 || out.size()>128) return;
    const auto id=Affixes::Read<std::uint32_t>(spec,0);
    if (id==0xffffffffu) return;
    if ((id>>16)==1) {
        const auto index=id&0xffff;
        if (index>=groupCount) return;
        const auto* row=groups+index*0xc8;
        if (row[4]>2) return;
        const int specLow=Affixes::Read<int>(spec,8),specHigh=Affixes::Read<int>(spec,12);
        const bool applyAll=(row[4]==0);
        const bool singlePick=(row[4]==1||row[4]==2)&&specLow==specHigh&&specLow<=1;
        unsigned viable=0;
        std::size_t expandedCount=0;
        bool choicePossible=depth==0 && scalarAllowed && singlePick;
        auto emptyEntry=[](const unsigned char* entry,std::uint32_t entryProp) noexcept {
            return entryProp==0xffffffffu || std::all_of(entry,entry+24,[](unsigned char b){return b==0;});
        };
        for(unsigned n=0;n<8;++n){
            const auto* entry=row+8+n*24;
            const auto entryProp=Affixes::Read<std::uint32_t>(entry,0);
            if(emptyEntry(entry,entryProp))continue;
            ++viable;
            const int parMin=Affixes::Read<int>(entry,4),parMax=Affixes::Read<int>(entry,8);
            if(parMax<parMin || entryProp>=propertyCount){choicePossible=false;continue;}
            if(parMin<parMax){
                if(parMin<0 || parMax-parMin>24){choicePossible=false;continue;}
                expandedCount+=static_cast<std::size_t>(parMax-parMin+1);
            }else{
                ++expandedCount;
            }
        }
        const bool choice=choicePossible && expandedCount>=2 && expandedCount<=32 && out.size()+expandedCount<=128;
        const auto pool=static_cast<unsigned>(out.size()+1);
        unsigned choiceIdx=0;
        for (unsigned n=0;n<8;++n) {
            const auto* entry=row+8+n*24;
            const auto entryProp=Affixes::Read<std::uint32_t>(entry,0);
            if (emptyEntry(entry,entryProp)) continue;
            const int parMin=Affixes::Read<int>(entry,4),parMax=Affixes::Read<int>(entry,8);
            if (choice) {
                for (int par=parMin;par<=parMax;++par) {
                    unsigned char child[16]{};
                    std::memcpy(child,entry,4); std::memcpy(child+4,&par,4);
                    std::memcpy(child+8,entry+12,8);
                    const auto first=out.size();
                    AddUniqueSource(child,groups,groupCount,propertyCount,out,depth+1,true,sourceTag,false);
                    for(auto at=first;at<out.size();++at){out[at].choicePool=pool;out[at].choiceEntry=choiceIdx+1;}
                    ++choiceIdx;
                }
                continue;
            }
            unsigned char child[16]{};
            std::memcpy(child,entry,4); std::memcpy(child+4,entry+4,4);
            std::memcpy(child+8,entry+12,8);
            const bool exactParam=(parMin==parMax);
            AddUniqueSource(child,groups,groupCount,propertyCount,out,depth+1,
                scalarAllowed && exactParam && (applyAll || singlePick),sourceTag,
                unconditional && exactParam && (applyAll || (viable==1 && singlePick)));
        }
    } else if ((id>>16)==0 && id<propertyCount) {
        Affixes::Row row{};
        std::memcpy(row.bytes.data()+0x24,spec,16);
        const int absent=-1;
        std::memcpy(row.bytes.data()+0x34,&absent,4);
        std::memcpy(row.bytes.data()+0x44,&absent,4);
        out.push_back({id,row,false,0,sourceTag,scalarAllowed,unconditional});
    }
}
std::string UniqueRange(void* source,const CapturedLine& line,const std::vector<Affixes::Rolled>& sources,
                        std::span<const Affixes::Property> properties,const unsigned char* tables,
                        std::string_view actual) {
    if (line.grouped || line.layer || !originalSingle || actual.empty()) return {};
    const Affixes::Rolled* match=nullptr; unsigned matches=0;
    for (const auto& candidate:sources) if (Affixes::Contributes(candidate.row,properties,line.stat,line.layer)) { match=&candidate; ++matches; }
    int low{},high{};
    if (matches!=1 || !match || !Affixes::UniqueScalarBounds(*match,properties,line.stat,line.layer,low,high)) return {};
    const auto* stats=Affixes::Read<const unsigned char*>(tables,0x1258);
    const auto count=Affixes::Read<std::uint64_t>(tables,0x1260);
    if (line.stat<0 || count>4096 || static_cast<std::uint64_t>(line.stat)>=count || !Readable(stats,count*0x144)) return {};
    const auto* row=stats+static_cast<std::size_t>(line.stat)*0x144;
    // Reviewed descfunc 1/19/20 format the supplied display-unit integer through
    // their native template (including inverted signs such as enemy resistance).
    if (row[0x32]!=19 && row[0x32]!=20 && (row[0x32]!=1 || row[0x50] || row[0x14])) return {};
    char lower[256]{},upper[256]{};
    if (!originalSingle(source,row,low,0,false,lower,1) || !originalSingle(source,row,high,0,false,upper,1)) return {};
    const auto ln=strnlen(lower,256),hn=strnlen(upper,256);
    if (ln==256 || hn==256) return {};
    std::string found; unsigned actualMatches=0;
    for (auto text:RangeText::Lines(actual)) if (RangeText::Analyze(text).key==line.key) {
        ++actualMatches; found=RangeText::EndpointRange(text,{lower,ln},{upper,hn});
    }
    return actualMatches==1?found:std::string{};
}
#include "contribution_adapter.h"
std::optional<int> ActiveLevelCap(const unsigned char* tables) {
    if(!scalingReady.load() || !Readable(tables,0x14f0))return {};
    const auto* rows=Affixes::Read<const unsigned char*>(tables,0x14e0);
    const auto count=Affixes::Read<std::uint64_t>(tables,0x14e8);
    if(!Readable(rows,36))return {};
    return ScalingAffixes::LevelCap({rows,36},static_cast<std::size_t>(count));
}
std::string ScalingRange(void* source,const CapturedLine& line,std::span<const Affixes::Rolled> definitions,
    std::span<const Affixes::Property> properties,const unsigned char* metadata,
    const Contributions::Snapshot& snapshot,int cap,std::string_view actual) {
    if(line.grouped || line.layer || !originalSingle || !Readable(metadata,0x144) ||
       Affixes::Read<std::uint16_t>(metadata,0)!=line.stat)return {};
    long long coefficient=0;unsigned matches=0;
    for(const auto& affix:definitions)if(Affixes::Contributes(affix.row,properties,line.stat,0)) {
        const auto value=ScalingAffixes::Coefficient(affix,properties,line.stat);
        if(!value)return {};coefficient+=*value;++matches;
    }
    if(!matches || coefficient>INT_MAX ||
       Contributions::Value(snapshot.own,static_cast<unsigned>(line.stat))!=coefficient ||
       Contributions::Value(snapshot.total,static_cast<unsigned>(line.stat))!=coefficient)return {};
    const auto bounds=ScalingAffixes::Bounds({metadata,0x144},static_cast<int>(coefficient),cap);
    if(!bounds)return {};
    char lower[256]{},upper[256]{};
    if(!originalSingle(source,metadata,bounds->first,0,false,lower,1) ||
       !originalSingle(source,metadata,bounds->second,0,false,upper,1))return {};
    const auto ln=strnlen(lower,256),hn=strnlen(upper,256);if(ln==256 || hn==256)return {};
    unsigned count=0;std::string range;
    for(const auto text:RangeText::Lines(actual))if(RangeText::Analyze(text).key==line.key){
        ++count;range=RangeText::EndpointRange(text,{lower,ln},{upper,hn});}
    return count==1?range:std::string{};
}
std::string FixedProcRange(const CapturedLine& line,std::span<const Affixes::Rolled> definitions,
    std::span<const Affixes::Property> properties,Affixes::LayerEncoding encoding,
    const Contributions::Snapshot& snapshot,std::string_view actual) {
    if(line.grouped || line.stat<0 || line.layer<0)return {};
    unsigned matches=0;std::optional<std::pair<int,int>> operands;
    for(const auto& affix:definitions)if(Affixes::Contributes(affix.row,properties,line.stat,line.layer,encoding)){
        ++matches;operands=ScalingAffixes::Proc(affix,properties,line.stat,line.layer,encoding);}
    if(matches!=1 || !operands)return {};
    const auto key=std::uint64_t{static_cast<unsigned>(line.stat)}<<32 | static_cast<unsigned>(line.layer);
    const auto find=[&](const Contributions::Stats& stats){
        for(const auto& value:stats)if(value.key==key)return value.value;
        return std::int64_t{0};};
    if(find(snapshot.own)!=operands->first || find(snapshot.total)!=operands->first)return {};
    unsigned count=0;std::string range;
    for(const auto text:RangeText::Lines(actual))if(RangeText::Analyze(text).key==line.key){
        ++count;range=RangeText::FixedProcChance(text,operands->first,operands->second);}
    return count==1?range:std::string{};
}
void ScalingParts(const CapturedLine& line,std::span<const Affixes::Rolled> definitions,
    std::span<const Affixes::Property> properties,const unsigned char* metadata,int cap,
    std::string_view actual,RangeText::Label& label) {
    if(!label.replaceNativeRange || line.layer || line.grouped || cap<1 || cap>255)return;
    std::vector<int> coefficients;std::vector<RangeText::OwnedContribution> parts;
    long long coefficient=0;
    for(const auto& affix:definitions)if(Affixes::Contributes(affix.row,properties,line.stat,0)){
        const auto value=ScalingAffixes::Coefficient(affix,properties,line.stat);
        if(!value)return;const auto bounds=ScalingAffixes::Bounds({metadata,0x144},*value,cap);
        if(!bounds)return;coefficient+=*value;coefficients.push_back(*value);
        parts.push_back({bounds->first,bounds->second,{},Affixes::NamedLabel(affix)});
    }
    if(parts.size()<2 || parts.size()>6 || coefficient>INT_MAX)return;
    unsigned matches=0;std::vector<long long> numbers;
    for(const auto text:RangeText::Lines(actual))if(RangeText::Analyze(text).key==line.key){
        ++matches;numbers=HeaderText::Numbers(text);}
    if(matches!=1 || numbers.size()!=1 || numbers[0]<0 || numbers[0]>INT_MAX)return;
    const auto factor=1ll<<metadata[0x51];
    std::vector<int> values;bool found=false;
    for(int level=1;level<=cap;++level){
        std::vector<int> candidate;long long sum=0;
        for(const auto c:coefficients){const auto v=static_cast<int>(static_cast<long long>(c)*level/factor);candidate.push_back(v);sum+=v;}
        // A merged coefficient can round differently from separate coefficients.
        // Refuse that decomposition rather than inventing a rounding remainder.
        if(sum!=coefficient*level/factor)return;
        if(sum==numbers[0]){if(found && candidate!=values)return;values=std::move(candidate);found=true;}
    }
    if(!found)return;
    for(std::size_t n=0;n<parts.size();++n)parts[n].value=values[n];
    label.ownedParts=std::move(parts);label.ownedTotal=static_cast<int>(numbers[0]);
}
// Recover identities when Core has no clone and its actual formatter bypasses
// the range observers. Match exact native localized text to owned leaf stats.
void AddOwnedScalarIdentities(void* source,const Contributions::Snapshot& snapshot,
    std::string_view actual,std::span<const Affixes::Rolled> definitions,
    std::span<const Affixes::Property> properties,Affixes::LayerEncoding encoding,
    std::span<const Affixes::PropertyGroup> groups,const unsigned char* metadata,std::size_t count,
    std::vector<CapturedLine>& observed) {
    if(snapshot.own.size()>256 || snapshot.total.size()>256)return;
    Contributions::Stats combined=snapshot.total;
    for(const auto& ownVal:snapshot.own){
        const auto s=static_cast<unsigned>(ownVal.key>>32);
        const bool ownOnly=(ownVal.key&0xffffffffu)==0 && (s==16 || s==17 || s==18 || s==20 || (s>=21 && s<=24) || s==31 || s==75);
        std::int64_t val=ownVal.value;
        if(ownOnly)for(const auto& sock:snapshot.sockets)val+=Contributions::Value(sock.values,s);
        auto it=std::find_if(combined.begin(),combined.end(),[&](const auto& c){return c.key==ownVal.key;});
        if(it==combined.end())combined.push_back(ownVal);
        else if(ownOnly || it->value==0)it->value=val;
    }
    std::vector<CapturedLine> candidates;std::set<unsigned> seenGroups;
    for(const auto& value:combined){
        const auto stat=static_cast<unsigned>(value.key>>32),layer=static_cast<unsigned>(value.key);
        if(stat>=count || layer>INT_MAX)continue;
        if(!layer && ((stat==18 && Contributions::Value(combined,17)==value.value) ||
                      (stat==23 && Contributions::Value(combined,21)==value.value) ||
                      (stat==24 && Contributions::Value(combined,22)==value.value)))continue;
        if(stat==204 && encoding.skillBits>0 && encoding.skillBits<16 && encoding.skillMask==((1u<<encoding.skillBits)-1)){
            if(Affixes::ChargeSourceLabel(definitions,properties,static_cast<int>(layer),encoding,groups).empty())continue;
            const auto skillLevel=static_cast<long long>(layer&encoding.skillMask);
            const auto remaining=static_cast<long long>(value.value&0xff),maximum=static_cast<long long>((value.value>>8)&0xff);
            if(skillLevel<=0 || maximum<=0)continue;
            std::string matchedKey;unsigned matches=0;
            for(const auto line:RangeText::Lines(actual)){
                const auto key=RangeText::Analyze(line).key;
                if(key.find("(#/#")==std::string::npos)continue;
                const auto numbers=HeaderText::Numbers(line);
                if(numbers.size()==3 && numbers[0]==skillLevel && numbers[1]==remaining && numbers[2]==maximum){
                    matchedKey=key;++matches;
                }
            }
            if(matches==1)candidates.push_back({std::move(matchedKey),204,static_cast<int>(layer),false,0});
            continue;
        }
        if(stat>=195 && stat<=201 && layer){
            if(encoding.skillBits>0 && encoding.skillBits<16 && value.value>0 && value.value<=100000){
                const int skillLevel=static_cast<int>(layer&encoding.skillMask);
                if(skillLevel>0){
                    std::string matchedKey;unsigned matches=0;
                    for(const auto line:RangeText::Lines(actual))if(!RangeText::FixedProcChance(line,static_cast<int>(value.value),skillLevel).empty()){
                        matchedKey=RangeText::Analyze(line).key;++matches;}
                    if(matches==1)candidates.push_back({std::move(matchedKey),static_cast<int>(stat),static_cast<int>(layer),false,0});
                }
            }
            continue;
        }
        if(!originalSingle)continue;
        const auto* row=metadata+stat*0x144;
        const auto desc=Affixes::Read<std::uint16_t>(row,0x32);
        if(!desc || (((desc!=19 && desc!=1) || layer) && !(stat==83 && desc==13 && layer<8) && !propertySourcesReady.load()))continue;
        if(layer && (stat>=195 && stat<=204))continue;
        if(Affixes::Read<std::uint16_t>(row,0)!=stat)continue;
        const auto group=Affixes::Read<std::uint16_t>(row,0x3a);
        bool useGroup=false;
        if(group){
            if(!propertySourcesReady.load() || layer)continue;
            if(seenGroups.contains(group))continue;
            bool same=true;unsigned members=0;
            for(std::size_t member=0;member<count;++member)if(Affixes::Read<std::uint16_t>(metadata+member*0x144,0x3a)==group){
                ++members;same&=Contributions::Value(combined,static_cast<unsigned>(member))==value.value && metadata[member*0x144+0x14]==row[0x14];
            }
            if(same && members>=2 && members<=7){
                // Defer seenGroups insertion until the grouped line matches actual.
                useGroup=true;
            }
        }
        if(Affixes::Label(definitions,properties,static_cast<int>(stat),static_cast<int>(layer),encoding,groups).empty())continue;
        const auto normalized=Contributions::Normalize(value.value,row[0x14]);if(!normalized)continue;
        char text[256]{};
        if(!originalSingle(source,row,*normalized,static_cast<int>(layer),useGroup,text,1))continue;
        const auto size=strnlen(text,256);if(!size || size==256)continue;
        const auto key=RangeText::Analyze({text,size}).key;
        unsigned matches=0;
        for(const auto line:RangeText::Lines(actual))if(RangeText::Analyze(line).key==key)++matches;
        if(matches==1){
            if(useGroup)seenGroups.insert(group);
            candidates.push_back({key,static_cast<int>(stat),static_cast<int>(layer),useGroup,useGroup?group:0u});
        }else if(useGroup && originalSingle(source,row,*normalized,static_cast<int>(layer),false,text,1)){
            const auto singleSize=strnlen(text,256);
            if(singleSize && singleSize<256){
                const auto singleKey=RangeText::Analyze({text,singleSize}).key;
                unsigned singleMatches=0;
                for(const auto line:RangeText::Lines(actual))if(RangeText::Analyze(line).key==singleKey)++singleMatches;
                if(singleMatches==1)candidates.push_back({singleKey,static_cast<int>(stat),static_cast<int>(layer),false,0u});
            }
        }
    }
    for(auto& candidate:candidates){
        if(std::count_if(candidates.begin(),candidates.end(),[&](const CapturedLine& other){return other.key==candidate.key;})!=1)continue;
        auto existing=std::find_if(observed.begin(),observed.end(),[&](const CapturedLine& old){return old.key==candidate.key;});
        if(existing==observed.end())observed.push_back(candidate);
        else if(candidate.grouped && !existing->grouped)*existing=candidate;
    }
}
std::vector<RangeText::Label> AffixLabels(void* source,const std::vector<CapturedLine>& lines,std::string_view actual={}) noexcept {
    try {
        if (!getTables || !eligibleAffix || (lines.empty() && actual.empty()) || !Readable(source,0x1be)) return {};
        const auto* unit=static_cast<const unsigned char*>(source);
        if (Affixes::Read<unsigned>(unit,0)!=4 || unit[0x1bd]>=4) return {};
        const auto* data=Affixes::Read<const unsigned char*>(unit,0x10);
        if (!data || reinterpret_cast<std::uintptr_t>(data)<28 || !Readable(data-28,0x64)) return {};
        const int quality=Affixes::Read<int>(data,0);
        if (quality<2 || quality>9) return {};
        const auto* tables=getTables(unit[0x1bd]);
        if (!Readable(tables,0x1618)) return {};
        const auto* rows=Affixes::Read<const Affixes::Row*>(tables,0x15e8);
        const auto rowCount=Affixes::Read<std::uint64_t>(tables,0x15f0);
        const auto start= reinterpret_cast<std::uintptr_t>(rows);
        const auto suffixStart=Affixes::Read<std::uintptr_t>(tables,0x1600);
        const auto prefixStart=Affixes::Read<std::uintptr_t>(tables,0x1608);
        const auto autoStart=Affixes::Read<std::uintptr_t>(tables,0x1610);
        if (!rowCount || rowCount>32768 || suffixStart!=start || prefixStart<start || autoStart<prefixStart ||
            autoStart-start>rowCount*sizeof(Affixes::Row) || (prefixStart-start)%sizeof(Affixes::Row) ||
            (autoStart-start)%sizeof(Affixes::Row) || !Readable(rows,static_cast<std::size_t>(rowCount)*sizeof(Affixes::Row))) return {};
        const auto prefixIndex=(prefixStart-start)/sizeof(Affixes::Row),autoIndex=(autoStart-start)/sizeof(Affixes::Row);
        const auto* props=Affixes::Read<const Affixes::Property*>(tables,0x240);
        const auto propCount=Affixes::Read<std::uint64_t>(tables,0x248);
        if (!propCount || propCount>32768 || !Readable(props,static_cast<std::size_t>(propCount)*sizeof(Affixes::Property))) return {};
        const std::span<const Affixes::Property> properties(props,static_cast<std::size_t>(propCount));
        std::span<const Affixes::PropertyGroup> groups;
        const auto* groupRows=Affixes::Read<const Affixes::PropertyGroup*>(tables,0x258);
        const auto groupCount=Affixes::Read<std::uint64_t>(tables,0x260);
        if (groupCount && groupCount<32768 &&
            Readable(groupRows,static_cast<std::size_t>(groupCount)*sizeof(Affixes::PropertyGroup)))
            groups={groupRows,static_cast<std::size_t>(groupCount)};
        std::vector<Affixes::Rolled> rolled;
        for (unsigned n=0;n<6 && (quality==4 || quality==6 || quality==8);++n) {
            const auto id=Affixes::Read<std::uint32_t>(data-24,n*4);
            if (!id || id>autoIndex) continue;
            bool duplicate=false; for (const auto& a:rolled) if (a.id==id) duplicate=true;
            if (duplicate) continue;
            const auto index=static_cast<std::size_t>(id-1);
            const bool prefix=index>=prefixIndex;
            const auto first=prefix?prefixIndex:0, last=prefix?autoIndex:prefixIndex;
            const auto& row=rows[index];
            const auto tier=Affixes::Tier(row,{rows+first,last-first},quality!=4,
                Affixes::Read<std::uint16_t>(data,0x40),[&](const Affixes::Row& candidate) { return eligibleAffix(source,&candidate)!=0; },
                scalingReady.load()?properties:std::span<const Affixes::Property>{});
            rolled.push_back({id,row,prefix,tier});
        }
        const auto autoId=Affixes::Read<std::uint32_t>(data-28,0);
        if (autoId>autoIndex && autoId<=rowCount) {
            const auto& row=rows[autoId-1];
            // Automagic is an inherent base-item modifier, not a rolled prefix
            // or suffix. Keep its internal table term out of the player UI.
            rolled.push_back({autoId,row,false,0,"[Base]",true});
        }
        if (quality==7) {
            const int record=Affixes::Read<int>(data,0x34);
            const auto* unique=Affixes::Read<const unsigned char*>(tables,0x13c8);
            const auto count=Affixes::Read<std::uint64_t>(tables,0x13d0);
            const auto* uniqueGroups=reinterpret_cast<const unsigned char*>(groupRows);
            if (record>=0 && count<32768 && static_cast<std::uint64_t>(record)<count &&
                Readable(unique,count*0x15c) && (groupCount==0 || !groups.empty())) {
                const auto* recordRow=unique+record*0x15c;
                // Flag8 suppresses Core's range clone for Renewed Sunders.
                // It does not erase the original item's unique provenance.
                for (unsigned n=0;n<12;++n)
                    AddUniqueSource(recordRow+0x98+n*16,uniqueGroups,groups.size(),properties.size(),rolled);
            }
        }
        if (quality==5) {
            const int record=Affixes::Read<int>(data,0x34);
            const auto* sets=Affixes::Read<const unsigned char*>(tables,0x13a8);
            const auto count=Affixes::Read<std::uint64_t>(tables,0x13b0);
            if (record>=0 && count<=32768 && static_cast<std::uint64_t>(record)<count &&
                Readable(sets,count*0x1cc) && (groupCount==0 || !groups.empty())) {
                // Core's qualified set selector copies these nine permanent
                // properties. Conditional set bonuses start at +0x128.
                const auto* recordRow=sets+static_cast<std::size_t>(record)*0x1cc;
                for(unsigned n=0;n<9;++n)AddUniqueSource(recordRow+0x98+n*16,
                    reinterpret_cast<const unsigned char*>(groupRows),groups.size(),properties.size(),rolled,0,true,"[Set]");
            }
        }
        const Affixes::LayerEncoding encoding{Affixes::Read<unsigned>(tables,0x14d0),
                                              Affixes::Read<unsigned>(tables,0x14d4)};
        const auto* itemStats=Affixes::Read<const unsigned char*>(tables,0x1258);
        const auto itemStatCount=Affixes::Read<std::uint64_t>(tables,0x1260);
        const bool itemStatsValid=itemStatCount && itemStatCount<=4096 &&
            Readable(itemStats,static_cast<std::size_t>(itemStatCount)*0x144);
        const auto scalingSnapshot=(scalingReady.load()||propertySourcesReady.load())?CaptureItemContributions(source):std::optional<Contributions::Snapshot>{};
        if(scalingSnapshot && (scalingSnapshot->identity.flags&0x04000000u)){
            const auto word=ReadWordDefinitions(*scalingSnapshot,properties,groups);
            if(word)rolled.insert(rolled.end(),word->begin(),word->end());
        }
        const auto gatheredSources=itemStatsValid?GatherSourceGroups(source,rolled,{rows,static_cast<std::size_t>(rowCount)},prefixIndex,autoIndex,properties,scalingSnapshot):std::optional<SourceGroups>{};
        auto allDefinitions=rolled;
        auto identityDefinitions=rolled;
        if(gatheredSources){
            allDefinitions.insert(allDefinitions.end(),gatheredSources->corruption.begin(),gatheredSources->corruption.end());
            allDefinitions.insert(allDefinitions.end(),gatheredSources->craft.begin(),gatheredSources->craft.end());
            allDefinitions.insert(allDefinitions.end(),gatheredSources->enchantment.begin(),gatheredSources->enchantment.end());
            identityDefinitions=allDefinitions;
            for(std::size_t g=1;g<gatheredSources->groups.size();++g)
                identityDefinitions.insert(identityDefinitions.end(),gatheredSources->groups[g].definitions.begin(),gatheredSources->groups[g].definitions.end());
        }
        std::vector<CapturedLine> observed=lines;
        auto identityEncoding=encoding;identityEncoding.randomSkills=randomSkillsReady.load();
        if(scalingSnapshot && itemStatsValid)AddOwnedScalarIdentities(source,*scalingSnapshot,actual,identityDefinitions,properties,
            identityEncoding,groups,itemStats,static_cast<std::size_t>(itemStatCount),observed);
        // Composite damage lines can bypass both native identity observers.
        // Require an exact line/family count; loaded native display priorities
        // provide the locale-independent mapping for different source labels.
        if (itemStatsValid) AddUnobservedCompositeIdentities(observed,actual,identityDefinitions,properties,
            encoding,groups,itemStats,static_cast<std::size_t>(itemStatCount));
        std::vector<RangeText::Label> labels;
        const auto levelCap=ActiveLevelCap(tables);
        const auto auxOverlap=[&](int stat,int layer,bool grouped,unsigned groupId,std::string_view key)->bool{
            if(!scalingSnapshot || scalingSnapshot->auxiliary.empty() || stat<0)return false;
            const auto& aux=scalingSnapshot->auxiliary;
            const unsigned ustat=static_cast<unsigned>(stat),ulayer=layer>0?static_cast<unsigned>(layer):0u;
            if(!grouped){
                if(Contributions::Value(aux,ustat,ulayer))return true;
                if(!ulayer && (ustat==17 || ustat==18) && (Contributions::Value(aux,17) || Contributions::Value(aux,18)))return true;
                if(!ulayer && ((ustat>=21 && ustat<=24) || (ustat>=48 && ustat<=55)) && std::count(key.begin(),key.end(),'#')==2){
                    const unsigned lo=(ustat>=21 && ustat<=24)?((ustat&1)?ustat:ustat-1):(ustat&~1u);
                    if(Contributions::Value(aux,lo) || Contributions::Value(aux,lo+1))return true;
                }
                if(!ulayer && stat>=57 && stat<=59 && (Contributions::Value(aux,57) || Contributions::Value(aux,58) || Contributions::Value(aux,59)))return true;
            }else if(groupId && itemStatsValid){
                for(std::size_t n=0;n<itemStatCount;++n)
                    if(Affixes::Read<std::uint16_t>(itemStats+n*0x144,0x3a)==groupId && Contributions::Value(aux,static_cast<unsigned>(n)))return true;
            }
            return false;
        };
        for (const auto& line:observed) {
            if(line.stat==361 || line.stat==362 || (line.stat>=367 && line.stat<=376) ||
               (line.stat>=384 && line.stat<=386) || (line.stat>=392 && line.stat<=398) ||
               (line.stat>=404 && line.stat<=412) || line.stat==419 || line.stat==420 ||
               line.stat==433 || (line.stat>=438 && line.stat<=440) || line.stat==443 ||
               auxOverlap(line.stat,line.layer,line.grouped,line.group,line.key))continue;
            if(line.stat==204 && !line.grouped){
                std::string key=line.key;
                if(!actual.empty()){
                    unsigned exact=0;
                    for(const auto text:RangeText::Lines(actual))if(RangeText::Analyze(text).key==key)++exact;
                    if(!exact){
                        std::string candidate;unsigned matches=0;
                        for(const auto text:RangeText::Lines(actual)){
                            const auto actualKey=RangeText::Analyze(text).key;
                            const auto open=actualKey.find("(#/#");
                            if(open==std::string::npos || !actualKey.ends_with(')'))continue;
                            const auto normalized=actualKey.substr(0,open)+"#"+actualKey.substr(open+4,actualKey.size()-open-5);
                            if(normalized==key){candidate=actualKey;++matches;}
                        }
                        if(matches==1)key=std::move(candidate);
                    }
                }
                if(std::none_of(labels.begin(),labels.end(),[&](const auto& old){return old.key==key;})){
                    RangeText::Label label{std::move(key),Affixes::ChargeSourceLabel(allDefinitions,properties,line.layer,encoding,groups)};
                    label.sourceOnly=true;labels.push_back(std::move(label));
                }
                continue;
            }
            int endpointMin=-1,endpointMax=-1;
            const bool twoNumberDamage=!line.grouped && !line.layer &&
                ((line.stat>=21 && line.stat<=24) || (line.stat>=48 && line.stat<=55)) &&
                std::count(line.key.begin(),line.key.end(),'#')==2;
            if (twoNumberDamage) {
                endpointMin=(line.stat>=21 && line.stat<=24)?((line.stat&1)?line.stat:line.stat-1):(line.stat&~1);
                endpointMax=endpointMin+1;
            }
            std::string text;
            if (line.grouped) {
                if (!line.group || !itemStatsValid) continue;
                std::vector<int> members;
                for (std::size_t n=0;n<itemStatCount;++n) {
                    const auto* row=itemStats+n*0x144;
                    if (Affixes::Read<std::uint16_t>(row,0x3a)==line.group)
                        members.push_back(Affixes::Read<std::uint16_t>(row,0));
                }
                text=Affixes::GroupLabel(allDefinitions,properties,members,line.layer,encoding,groups);
            } else if (twoNumberDamage) {
                for (const auto& affix:allDefinitions) {
                    if (!Affixes::Contributes(affix.row,properties,endpointMin,0,encoding,groups) &&
                        !Affixes::Contributes(affix.row,properties,endpointMax,0,encoding,groups)) continue;
                    if (affix.source && text.find(affix.source)!=std::string::npos) continue;
                    if (!text.empty()) text+=' ';
                    text+=Affixes::NamedLabel(affix);
                }
            } else text=Affixes::Label(allDefinitions,properties,line.stat,line.layer,encoding,groups);
            if (!text.empty()) {
                RangeText::Label label{line.key,std::move(text)};
                bool complete=!line.grouped && (quality==4 || quality==6 || quality==8);
                const bool compositeDamage=!line.layer &&
                    ((line.stat>=21 && line.stat<=24) || (line.stat>=48 && line.stat<=59));
                bool completePaired=endpointMin>=0 && (quality==4 || quality==6 || quality==8);
                for (const auto& affix:allDefinitions) {
                    const bool contributes=Affixes::Contributes(affix.row,properties,line.stat,line.layer,encoding,groups) ||
                        (endpointMin>=0 && (Affixes::Contributes(affix.row,properties,endpointMin,0,encoding,groups) ||
                                            Affixes::Contributes(affix.row,properties,endpointMax,0,encoding,groups)));
                    if (!contributes) continue;
                    if (compositeDamage) {
                        const auto named=Affixes::NamedLabel(affix);
                        if (std::find(label.unknownSources.begin(),label.unknownSources.end(),named)==label.unknownSources.end())
                            label.unknownSources.push_back(named);
                    }
                    auto plain=affix;
                    if (plain.source && plain.uniqueScalar && std::string_view(plain.source)=="[Base]") plain.source=nullptr;
                    int low{},high{};
                    if (!Affixes::ScalarBounds(plain,properties,line.stat,line.layer,low,high)) complete=false;
                    else label.parts.push_back({low,high,Affixes::NamedLabel(affix)});
                    int minLow{},minHigh{},maxLow{},maxHigh{};
                    if (!completePaired || !Affixes::DamageEndpointBounds(plain,properties,
                            endpointMin,endpointMax,minLow,minHigh,maxLow,maxHigh,true)) completePaired=false;
                    else label.pairedParts.push_back({minLow,minHigh,maxLow,maxHigh,
                        Affixes::NamedLabel(affix)});
                }
                if (!complete) label.parts.clear();
                // A missing prefix is actionable only with a witnessed source
                // that actually varies. Fixed/non-numeric lines stay quiet.
                if (complete) for (const auto& part:label.parts)
                    label.rangeExpected |= part.low<part.high;
                if (!completePaired || label.pairedParts.size()<2) label.pairedParts.clear();
                label.allowPartialNativeRange=complete && label.parts.size()>1 &&
                    (line.stat==17 || line.stat==18) && line.layer==0;
                if (quality==7) {
                    label.fallbackRange=UniqueRange(source,line,allDefinitions,properties,tables,actual);
                    if (!scalingSnapshot || !HasRecipeExtras(*scalingSnapshot)) {
                        for (const auto& affix:rolled) {
                            int lo{},hi{};
                            if (Affixes::UniqueScalarBounds(affix,properties,line.stat,line.layer,lo,hi))
                                label.rangeExpected=true;
                        }
                    }
                }
                if(scalingSnapshot && !line.grouped){
                    if(line.stat>=0 && itemStatsValid && static_cast<std::uint64_t>(line.stat)<itemStatCount && levelCap){
                        const auto range=ScalingRange(source,line,allDefinitions,properties,itemStats+static_cast<std::size_t>(line.stat)*0x144,
                            *scalingSnapshot,*levelCap,actual);
                        if(!range.empty()){label.fallbackRange=range;label.replaceNativeRange=true;}
                        ScalingParts(line,allDefinitions,properties,itemStats+static_cast<std::size_t>(line.stat)*0x144,*levelCap,actual,label);
                    }
                    if(label.fallbackRange.empty()){
                        label.fallbackRange=FixedProcRange(line,allDefinitions,properties,encoding,*scalingSnapshot,actual);
                        // Native ranges can describe the proc level rather than
                        // its chance. A verified chance prefix takes precedence.
                        if(!label.fallbackRange.empty())label.replaceNativeRange=true;
                    }
                }
                bool duplicate=false;
                for (const auto& previous:labels) if (previous.key==label.key) {
                    // The same line can be observed in both actual/range passes,
                    // including the two physical damage stats17/18.
                    if (previous.text==label.text) duplicate=true;
                }
                if (!duplicate) labels.push_back(std::move(label));
            }
        }
        if(scalingSnapshot && itemStatsValid && (quality==4 || quality==6 || quality==8)){
            const std::array<ContributionModel::Group,1> own={ContributionModel::Group{scalingSnapshot->own,rolled,""}};
            for(auto& label:labels){
                if(!label.ownedParts.empty() || label.parts.empty())continue;
                const auto found=std::find_if(observed.begin(),observed.end(),[&](const CapturedLine& line){return line.key==label.key;});
                if(found==observed.end() || found->layer || found->grouped || found->stat<0 || static_cast<std::uint64_t>(found->stat)>=itemStatCount ||
                   auxOverlap(found->stat,found->layer,found->grouped,found->group,found->key))continue;
                const auto stat=static_cast<unsigned>(found->stat);
                if(stat!=16 && stat!=17 && stat!=18 && stat!=20 && !(stat>=21&&stat<=24) && stat!=31 &&
                   Contributions::Value(scalingSnapshot->own,stat)!=Contributions::Value(scalingSnapshot->total,stat))continue;
                // A ranged source is useful even when Core supplied no clone.
                const auto proven=ContributionModel::Build(label.key,stat,itemStats[stat*0x144+0x14],own,properties);
                if(proven){label.ownedParts=proven->ownedParts;label.ownedTotal=proven->ownedTotal;}
            }
        }
        if(gatheredSources){
            AddOwnedSourceLabels(*gatheredSources,observed,actual,properties,itemStats,static_cast<std::size_t>(itemStatCount),encoding,groups,labels);
        }
        if(itemStatsValid && propertySourcesReady.load()){
            if(gatheredSources)AddLinkedSourceLabels(*gatheredSources,observed,actual,properties,itemStats,static_cast<std::size_t>(itemStatCount),labels,groups);
            else if(scalingSnapshot && scalingSnapshot->sockets.empty() && !(scalingSnapshot->identity.flags&0x04000000u) &&
                    (quality==4 || quality==5 || quality==6 || quality==7 || quality==8) && !HasRecipeExtras(*scalingSnapshot)){
                SourceGroups own;own.capture=*scalingSnapshot;PermanentSetTotals(own.capture);own.groups.push_back({own.capture.own,rolled,""});
                AddLinkedSourceLabels(own,observed,actual,properties,itemStats,static_cast<std::size_t>(itemStatCount),labels,groups);
            }
        }
        if(scalingSnapshot && itemStatsValid && propertySourcesReady.load())
            AddIntrinsicUndeadLabel(source,tables,*scalingSnapshot,rolled,
                {rows,static_cast<std::size_t>(rowCount)},prefixIndex,autoIndex,properties,
                itemStats,static_cast<std::size_t>(itemStatCount),actual,labels,gatheredSources);
        return labels;
    } catch (...) { return {}; }
}
bool TextReadable(const NativeText* text,bool allowEmpty=false) noexcept {
    return Readable(text,sizeof(NativeText)) && (text->size>0 || allowEmpty) && text->size<=65536 &&
        (!text->size || Readable(text->data,text->size));
}
std::string DefenseHeaderKey() {
    NativeText resourceGroup{reinterpret_cast<const char*>(HeaderProfile::ResourceGroup),3}, name{"ItemStats1h",11};
    const auto* format=lookupHeader(&resourceGroup,&name,true);
    if (!Readable(format,128)) return {};
    const auto length=strnlen(format,128);
    const std::string_view pattern(format,length);
    const auto number=pattern.find("%d");
    if (length==128 || number==pattern.npos || pattern.find('%',number+2)!=pattern.npos ||
        pattern.find('%')!=number) return {};
    return RangeText::Analyze(std::string(pattern.substr(0,number))+"0"+std::string(pattern.substr(number+2))).key;
}
std::optional<int> RawDefense(const unsigned char* stats,unsigned at) {
    const auto* entries=Affixes::Read<const unsigned char*>(stats,at);
    const auto count=Affixes::Read<std::uint64_t>(stats,at+8);
    if (count>4096 || (count && !Readable(entries,static_cast<std::size_t>(count)*16))) return {};
    std::optional<int> value;
    for (std::size_t n=0;n<count;++n) if (Affixes::Read<std::uint64_t>(entries+n*16,0)==(std::uint64_t{31}<<32)) {
        if (value) return {};
        value=Affixes::Read<int>(entries+n*16,8);
    }
    return value;
}
std::optional<int> RawOperand(const unsigned char* stats,unsigned at,unsigned stat) {
    const auto* entries=Affixes::Read<const unsigned char*>(stats,at);
    const auto count=Affixes::Read<std::uint64_t>(stats,at+8);
    if (count>4096 || (count && !Readable(entries,static_cast<std::size_t>(count)*16))) return {};
    int value=0; bool found=false;
    for (std::size_t n=0;n<count;++n) if (Affixes::Read<std::uint64_t>(entries+n*16,0)==(std::uint64_t{stat}<<32)) {
        if (found) return {};
        found=true; value=Affixes::Read<int>(entries+n*16,8);
    }
    return value;
}
std::optional<int> ModifierOperand(const unsigned char* unit,unsigned stat) {
    // Attached socket lists are valid siblings of the host's permanent lists.
    // The shared capture proves ownership/order and excludes socket operands
    // from this host-generation check; nested socket copies are never counted.
    if(const auto sources=CaptureItemContributions(unit)) {
        const auto value=Contributions::Value(sources->own,stat);
        if(value<0||value>1000000)return {};
        return static_cast<int>(value);
    }
    const auto* parent=Affixes::Read<const unsigned char*>(unit,0x88);
    if (!Readable(parent,0xb8) || Affixes::Read<int>(parent,0x1c)>=0) return {};
    auto* child=Affixes::Read<const unsigned char*>(parent,0x90);
    std::array<const unsigned char*,64> visited{};
    unsigned count=0; long long total=0;
    while (child) {
        if (count==visited.size() || !Readable(child,0x80) ||
            std::find(visited.begin(),visited.begin()+count,child)!=visited.begin()+count ||
            Affixes::Read<const unsigned char*>(child,0)!=unit ||
            Affixes::Read<const unsigned char*>(child,0x78)!=parent ||
            Affixes::Read<int>(child,0x1c)<0 || Affixes::Read<int>(child,0x18)!=-1 ||
            Affixes::Read<unsigned>(child,0x20)!=0) return {};
        visited[count++]=child;
        const auto value=RawOperand(child,0x30,stat);
        if (!value) return {};
        total+=*value;
        if (total<0 || total>1000000) return {};
        child=Affixes::Read<const unsigned char*>(child,0x68);
    }
    return static_cast<int>(total);
}
std::optional<std::pair<int,int>> ArmorBaseRange(const unsigned char* unit,const unsigned char* data,
    const unsigned char* row) {
    const auto* stats=Affixes::Read<const unsigned char*>(unit,0x88);
    if (!Readable(stats,0xb8) || !Readable(row,0xdc)) return {};
    const auto intrinsic=RawDefense(stats,0x30);
    const int low=Affixes::Read<int>(row,0xd4),high=Affixes::Read<int>(row,0xd8);
    if (!intrinsic || low<0 || high<low || high==INT_MAX || !high) return {};
    const bool ethereal=(Affixes::Read<unsigned>(data,0x18)&0x00400000)!=0;
    if (Affixes::Read<unsigned>(data,0)==1) {
        // Crude/cracked/damaged armor is not a normal-range roll. Do not
        // accept unsupported ethereal/custom bases merely by inverting totals.
        const auto reducedLow=BaseRanges::LowArmor(low),reducedHigh=BaseRanges::LowArmor(high);
        if (!ethereal && reducedLow && reducedHigh && *intrinsic>=*reducedLow && *intrinsic<=*reducedHigh)
            return std::pair{*reducedLow,*reducedHigh};
        return {};
    }
    const auto baseLow=BaseRanges::Intrinsic(low,ethereal),baseHigh=BaseRanges::Intrinsic(high,ethereal);
    if (!baseLow || !baseHigh) return {};
    if (*intrinsic>=*baseLow && *intrinsic<=*baseHigh) return std::pair{*baseLow,*baseHigh};
    // Generated ED armor has a fixed maxac+1 intrinsic base. Upgraded and
    // custom cases must still agree with one of the witnessed base shapes.
    const auto percent=ModifierOperand(unit,16);
    const auto enhancedBase=BaseRanges::Intrinsic(high+1,ethereal);
    if (percent && *percent>0 && enhancedBase && *intrinsic==*enhancedBase)
        return std::pair{*intrinsic,*intrinsic};
    return {};
}
std::string DamageHeaderKey(std::string_view name) {
    NativeText group{reinterpret_cast<const char*>(HeaderProfile::ResourceGroup),3},key{name.data(),name.size()};
    const auto* format=lookupHeader(&group,&key,true);
    if (!Readable(format,256)) return {};
    const auto size=strnlen(format,256);
    if (size==256) return {};
    std::string pattern(format,size);
    unsigned count=0;
    for (std::size_t at=0;(at=pattern.find('%',at))!=pattern.npos;) {
        if (pattern.substr(at,2)!="%d") return {};
        pattern.replace(at,2,"0"); ++count; ++at;
    }
    return count==2?RangeText::Analyze(pattern).key:std::string{};
}
std::optional<std::pair<int,int>> WeaponBaseRange(const unsigned char* unit,const unsigned char* data,
    const unsigned char* row,unsigned minimum,unsigned maximum,unsigned minOffset,unsigned maxOffset) {
    const auto* stats=Affixes::Read<const unsigned char*>(unit,0x88);
    if (!Readable(stats,0xb8) || !Readable(row,0x115) || !row[minOffset] || row[minOffset]>row[maxOffset]) return {};
    const bool ethereal=(Affixes::Read<unsigned>(data,0x18)&0x00400000)!=0;
    const bool lowQuality=Affixes::Read<unsigned>(data,0)==1;
    if (lowQuality && ethereal) return {};
    const auto low=lowQuality?BaseRanges::LowWeapon(row[minOffset]):BaseRanges::Intrinsic(row[minOffset],ethereal);
    const auto high=lowQuality?BaseRanges::LowWeapon(row[maxOffset]):BaseRanges::Intrinsic(row[maxOffset],ethereal);
    const auto observedLow=RawOperand(stats,0x30,minimum),observedHigh=RawOperand(stats,0x30,maximum);
    if (!low || !high || !observedLow || !observedHigh || *low!=*observedLow || *high!=*observedHigh) return {};
    return std::pair{*low,*high};
}
std::string AnnotateWeaponHeader(std::string_view text,std::string_view actual,const unsigned char* unit,
    const unsigned char* data,const unsigned char* row) {
    struct Mode { const char* key; unsigned minimum,maximum,minOffset,maxOffset; };
    constexpr Mode modes[]={{"ItemStats1l",21,22,0x10f,0x110},{"ItemStats1m",23,24,0x113,0x114},
        {"strItemStatThrowDamageRange",159,160,0x111,0x112}};
    std::string result(text);
    for (const auto& mode:modes) {
        const auto key=DamageHeaderKey(mode.key);
        if (key.empty()) continue;
        unsigned count=0;
        for (const auto line:RangeText::Lines(actual)) if (RangeText::Analyze(line).key==key) {
            ++count;
        }
        if (count!=1) continue;
        result=HeaderText::Damage(result,actual,key,WeaponBaseRange(unit,data,row,mode.minimum,mode.maximum,
            mode.minOffset,mode.maxOffset));
    }
    return result;
}
bool FixedHeaderRequest(bool keyboard,std::uint64_t keys,std::uint64_t nativeButtons) noexcept {
    return keyboard?(keys&2)!=0:(nativeButtons&0xff)==1;
}
std::string SocketHeaderAnchorKey(const char* name) {
    NativeText group{reinterpret_cast<const char*>(HeaderProfile::ResourceGroup),3},key{name,std::strlen(name)};
    const auto* format=lookupHeader(&group,&key,true);if(!Readable(format,256))return {};
    const auto size=strnlen(format,256);if(size==256)return {};
    std::string pattern(format,size);unsigned count=0;
    for(std::size_t at=0;(at=pattern.find('%',at))!=pattern.npos;++at){
        if(at+1==pattern.size() || (pattern[at+1]!='d' && pattern[at+1]!='i' && pattern[at+1]!='u'))return {};
        pattern.replace(at,2,"0");++count;
    }
    return count?RangeText::Analyze(pattern).key:std::string{};
}
struct SocketCapacityCacheEntry {
    bool valid{};
    const void* source{};
    std::array<unsigned char,0x18> unitHeader{};
    unsigned char unitBank{};
    std::array<unsigned char,0x38> itemDataBytes{};
    std::int64_t current{};
    SocketCapacityFn capacityFn{};
    TablesFn tablesFn{};
    unsigned char baseCap{};
    unsigned char itemCap{};
};
thread_local std::array<SocketCapacityCacheEntry,16> socketCapacityCache{};
unsigned char ItemSocketCapacityWithBase(void* source,std::int64_t current,unsigned char baseCap) {
    if(!nativeSocketCapacity)return 0;
    if(!baseCap || baseCap>6 || !getTables || !Readable(source,0x1be))return baseCap;
    const auto* unit=static_cast<const unsigned char*>(source);
    if(Affixes::Read<unsigned>(unit,0)!=4 || unit[0x1bd]>=4)return baseCap;
    const auto* data=Affixes::Read<const unsigned char*>(unit,0x10);
    if(!Readable(data,0x38))return baseCap;
    const int quality=Affixes::Read<int>(data,0),record=Affixes::Read<int>(data,0x34);
    if((quality!=5 && quality!=7) || record<0)return baseCap;
    const auto* tables=getTables(unit[0x1bd]);
    if(!Readable(tables,0x13d8))return baseCap;
    const auto* props=Affixes::Read<const Affixes::Property*>(tables,0x240);
    const auto propCount=Affixes::Read<std::uint64_t>(tables,0x248);
    if(!propCount || propCount>32768 || !Readable(props,static_cast<std::size_t>(propCount)*sizeof(Affixes::Property)))return baseCap;
    const auto* groupRows=Affixes::Read<const unsigned char*>(tables,0x258);
    const auto groupCount=Affixes::Read<std::uint64_t>(tables,0x260);
    if(groupCount>32768 || (groupCount && !Readable(groupRows,static_cast<std::size_t>(groupCount)*sizeof(Affixes::PropertyGroup))))return baseCap;
    std::vector<Affixes::Rolled> defs;
    if(quality==7){
        const auto* unique=Affixes::Read<const unsigned char*>(tables,0x13c8);
        const auto count=Affixes::Read<std::uint64_t>(tables,0x13d0);
        if(count>=32768 || static_cast<std::uint64_t>(record)>=count || !Readable(unique,static_cast<std::size_t>(count)*0x15c))return baseCap;
        const auto* row=unique+static_cast<std::size_t>(record)*0x15c;
        for(unsigned n=0;n<12;++n)AddUniqueSource(row+0x98+n*16,groupRows,static_cast<std::size_t>(groupCount),static_cast<std::size_t>(propCount),defs);
    } else {
        const auto* sets=Affixes::Read<const unsigned char*>(tables,0x13a8);
        const auto count=Affixes::Read<std::uint64_t>(tables,0x13b0);
        if(count>32768 || static_cast<std::uint64_t>(record)>=count || !Readable(sets,static_cast<std::size_t>(count)*0x1cc))return baseCap;
        const auto* row=sets+static_cast<std::size_t>(record)*0x1cc;
        for(unsigned n=0;n<9;++n)AddUniqueSource(row+0x98+n*16,groupRows,static_cast<std::size_t>(groupCount),static_cast<std::size_t>(propCount),defs,0,true,"[Set]");
    }
    int specMax=0;
    for(const auto& d:defs){
        if(!d.unconditionalScalar)continue;
        const int id=d.row.Number(0x24);
        if(id<0 || static_cast<std::uint64_t>(id)>=propCount)continue;
        const auto* p=props[static_cast<std::size_t>(id)].bytes.data();
        for(unsigned slot=0;slot<7;++slot){
            if(p[0x18+slot]==14 && Affixes::Read<std::uint16_t>(p,0x20+slot*2)==194){
                const int hi=d.row.Number(0x30),par=d.row.Number(0x28);
                const int candidate=hi>0?hi:par;
                if(candidate>specMax)specMax=candidate;
            }
        }
    }
    if(specMax<=0 || specMax>6)return baseCap;
    const int floor=current>0 && current<=6?static_cast<int>(current):1;
    return static_cast<unsigned char>(std::clamp(specMax,floor,static_cast<int>(baseCap)));
}
std::pair<unsigned char,unsigned char> ResolveItemSocketCapacities(void* source,std::int64_t current=0) {
    if(!nativeSocketCapacity)return {unsigned char{0},unsigned char{0}};
    const bool useCache=active.load(std::memory_order_relaxed);
    std::array<unsigned char,0x18> unitHeader{};
    unsigned char unitBank{};
    std::array<unsigned char,0x38> itemDataBytes{};
    bool canKey=false;
    if(useCache && Readable(source,0x1be)){
        const auto* unit=static_cast<const unsigned char*>(source);
        const auto* data=Affixes::Read<const unsigned char*>(unit,0x10);
        if(Readable(data,0x38)){
            std::memcpy(unitHeader.data(),unit,unitHeader.size());
            unitBank=unit[0x1bd];
            std::memcpy(itemDataBytes.data(),data,itemDataBytes.size());
            canKey=true;
            for(std::size_t i=0;i<socketCapacityCache.size();++i){
                const auto& e=socketCapacityCache[i];
                if(e.valid && e.source==source && e.unitBank==unitBank && e.current==current &&
                   e.capacityFn==nativeSocketCapacity && e.tablesFn==getTables &&
                   e.unitHeader==unitHeader && e.itemDataBytes==itemDataBytes)
                    return {e.baseCap,e.itemCap};
            }
        }
    }
    const auto baseCap=nativeSocketCapacity(source);
    const auto itemCap=ItemSocketCapacityWithBase(source,current,baseCap);
    if(canKey){
        std::rotate(socketCapacityCache.rbegin(),socketCapacityCache.rbegin()+1,socketCapacityCache.rend());
        socketCapacityCache[0]={true,source,unitHeader,unitBank,itemDataBytes,current,nativeSocketCapacity,getTables,baseCap,itemCap};
    }
    return {baseCap,itemCap};
}
unsigned char ItemSocketCapacity(void* source,std::int64_t current) {
    return ResolveItemSocketCapacities(source,current).second;
}
const std::vector<std::string>& SocketHeaderAnchors() {
    struct AnchorCache { ULONGLONG tick{}; LookupFn fn{}; std::vector<std::string> anchors{}; };
    thread_local AnchorCache cache{};
    const bool useCache=active.load(std::memory_order_relaxed);
    const auto now=useCache?(GetTickCount64()>>6):0ull;
    if(useCache && cache.fn==lookupHeader && cache.tick==now && cache.anchors.size()==9)
        return cache.anchors;
    cache.anchors.clear();
    cache.anchors.reserve(9);
    for(const auto* anchorName:{"ItemStats1p","ItemStats1e","ItemStats1f","ItemStats1d","ItemStats1i",
                         "ItemStats1h","ItemStats1l","ItemStats1m","strItemStatThrowDamageRange"})
        cache.anchors.push_back(SocketHeaderAnchorKey(anchorName));
    cache.fn=lookupHeader;
    cache.tick=now;
    return cache.anchors;
}
bool FormatSocketCapacityLabel(unsigned char maximum,std::string& key,std::string& label) {
    if(!lookupHeader || !maximum || maximum>6)return false;
    NativeText group{reinterpret_cast<const char*>(HeaderProfile::ResourceGroup),3},
        name{HeaderProfile::SocketLabel,sizeof(HeaderProfile::SocketLabel)-1};
    const auto* format=lookupHeader(&group,&name,true);if(!Readable(format,128))return false;
    const auto size=strnlen(format,128);if(size==128)return false;
    const std::string_view pattern(format,size);const auto at=pattern.find('%');
    if(at==pattern.npos || at+1>=pattern.size() ||
       (pattern[at+1]!='d' && pattern[at+1]!='i' && pattern[at+1]!='u') ||
       pattern.find('%',at+2)!=pattern.npos)return false;
    key=RangeText::Analyze(std::string(pattern.substr(0,at))+"0"+std::string(pattern.substr(at+2))).key;
    if(key.empty())return false;
    label=std::string(pattern.substr(0,at))+std::to_string(maximum)+std::string(pattern.substr(at+2));
    return true;
}
std::string AnnotateSocketHeader(void* source,std::string_view text) {
    if(!nativeSocketCapacity || !lookupHeader)return std::string(text);
    const auto snapshot=CaptureItemContributions(source);if(!snapshot)return std::string(text);
    const auto current=Contributions::Value(snapshot->primary,194);
    if(current<1 || current>6)return std::string(text);
    const auto maximum=ItemSocketCapacity(source,current);if(maximum<current || maximum>6)return std::string(text);
    std::string key,label;
    if(!FormatSocketCapacityLabel(maximum,key,label))return std::string(text);
    for(const auto line:RangeText::Lines(text))if(RangeText::Analyze(line).key==key)return std::string(text);
    return HeaderText::SocketCapacity(text,key,label,SocketHeaderAnchors());
}
std::string AnnotateLevelHeader(std::string_view text,const unsigned char* data,const unsigned char* row) {
    if(!levelsReady.load(std::memory_order_acquire) || !lookupHeader ||
       !Readable(data,LevelProfile::ItemLevelOffset+sizeof(int)) ||
       !Readable(row,LevelProfile::QualityLevelOffset+1))return std::string(text);
    const int itemLevel=Affixes::Read<int>(data,LevelProfile::ItemLevelOffset);
    if(itemLevel<1)return std::string(text);
    const auto qualityLevel=row[LevelProfile::QualityLevelOffset];
    const auto label="(Ilvl: "+std::to_string(itemLevel)+", Qlvl: "+std::to_string(qualityLevel)+")";
    // The qualified builder's full tooltip is bottom-to-top. Normal/magic
    // titles occupy one line; verify Core's exact item-level suffix before
    // using that line when no numeric header exists. Do not guess multi-line
    // rare/set/unique title boundaries or titles without the suffix.
    std::string_view title;
    const auto quality=Affixes::Read<unsigned>(data,0);
    const auto lines=RangeText::Lines(text);
    if(quality>=1 && quality<=4 && !lines.empty()){
        const auto candidate=lines.back();std::string plain;
        for(std::size_t n=0;n<candidate.size();){char color{};const auto token=RangeText::Color(candidate,n,color);
            if(token)n+=token;else plain+=candidate[n++];}
        const auto suffix=" ("+std::to_string(itemLevel)+")";
        const auto numbers=HeaderText::Numbers(candidate);
        if(plain.size()>suffix.size() && plain.ends_with(suffix) && numbers.size()==1 && numbers[0]==itemLevel)title=candidate;
    }
    return HeaderText::LevelInfo(text,label,SocketHeaderAnchors(),title);
}
extern "C" void ObserveHeaderRequest(std::uint64_t,std::uintptr_t caller,const unsigned char* frame) noexcept {
    fixedHeaderRequested=false;
    (void)std::exchange(tooltipModifiers,std::nullopt);
    if (caller!=builderReturn || !Allowed() || RangeFromOverlay(NativeOverlay()) || !Readable(frame,0x18f0)) return;
    // Core consumes this as a byte: mov cl,1 leaves upper ECX unspecified.
    const auto keyboard=Affixes::Read<unsigned char>(frame,0x18ef);
    if (keyboard>1) return;
    fixedHeaderRequested=(Affixes::Read<std::uint32_t>(frame,0x18e8)==1);

}
struct HeaderBuilderCacheKey {
    ULONGLONG tickBucket{};
    const void* clientContext{};
    const void* playerUnit{};
    const void* sourceItem{};
    bool hasClone{};
    int flags{};
    unsigned char d{};
    unsigned char e{};
    bool hasDefinitions{};
    bool countInputPresent{};
    std::uint64_t countInputValue{};
    unsigned char defenseFlag{};
    int ownerLevel{};
    bool hasPlayerHeader{};
    std::array<unsigned char,0x18> playerHeader{};
    std::array<unsigned char,0x18> unitHeader{};
    unsigned char unitBank{};
    std::array<unsigned char,0x64> itemDataBytes{};
    std::optional<Contributions::Snapshot> contributions{};
    unsigned featureFlags{};
    LookupFn lookupFn{};
    ArmorFn armorFn{};
    SocketCapacityFn capacityFn{};
    bool operator==(const HeaderBuilderCacheKey&) const = default;
};
struct HeaderBuilderCacheEntry {
    bool valid{};
    HeaderBuilderCacheKey key{};
    std::string resultText{};
    bool hasPendingHeader{};
    std::string pendingActual{};
    std::string pendingAnnotated{};
    bool hasSocketOverride{};
    std::string socketKey{};
    std::string socketLabel{};
};
thread_local std::array<HeaderBuilderCacheEntry,16> headerBuilderCache{};
thread_local const void* currentTooltipPlayer{};
int PlayerUnitLevel(const void* unitPtr) noexcept {
    const auto* unit=static_cast<const unsigned char*>(unitPtr);
    if(!unit || !Readable(unit,0x90) || Affixes::Read<unsigned>(unit,0)!=0)return 0;
    const auto* stats=Affixes::Read<const unsigned char*>(unit,0x88);
    if(!stats || !Readable(stats,0xb8))return 0;
    for(const std::size_t vecOff:{std::size_t{0xa8},std::size_t{0x30}}){
        if(vecOff==0xa8 && !Contributions::ExtendedFlags(Affixes::Read<unsigned>(stats,0x1c)))continue;
        const auto* entries=Affixes::Read<const unsigned char*>(stats,vecOff);
        const auto count=Affixes::Read<std::uint64_t>(stats,vecOff+8);
        if(!entries || !count || count>512 || !Readable(entries,static_cast<std::size_t>(count)*16))continue;
        for(std::uint64_t i=0;i<count;++i){
            const auto raw=Affixes::Read<std::uint64_t>(entries,static_cast<std::size_t>(i)*16);
            if(raw==(std::uint64_t{12}<<32))
                return Affixes::Read<int>(entries,static_cast<std::size_t>(i)*16+8);
        }
    }
    return 0;
}
int ResolveOwnerLevel(const void* source) noexcept {
    if(Readable(source,0x18)){
        const auto* unit=static_cast<const unsigned char*>(source);
        const auto* itemData=Affixes::Read<const unsigned char*>(unit,0x10);
        if(Readable(itemData,0xa8)){
            const auto* ctrl=Affixes::Read<const unsigned char*>(itemData,0xa0);
            if(ctrl && Readable(ctrl,0x10) && Affixes::Read<unsigned>(ctrl,8)!=0){
                if(const int lvl=PlayerUnitLevel(Affixes::Read<const void*>(itemData,0x98));lvl>0)return lvl;
            }
            if(const int lvl=PlayerUnitLevel(Affixes::Read<const void*>(itemData,0x90));lvl>0)return lvl;
        }
    }
    return PlayerUnitLevel(currentTooltipPlayer);
}
std::optional<HeaderBuilderCacheKey> CaptureHeaderBuilderCacheKey(const void* b,const void* c,void* item,
    int flags,unsigned char d,unsigned char e,const void* f,const void* g,const unsigned char* frame) {
    if(!active.load(std::memory_order_acquire) || !Readable(item,0x1be) || !Readable(frame+0x18a8,1))return {};
    const auto* unitBytes=static_cast<const unsigned char*>(item);
    if(Affixes::Read<unsigned>(unitBytes,0)!=4 || unitBytes[0x1bd]>=4)return {};
    const auto* itemData=Affixes::Read<const unsigned char*>(unitBytes,0x10);
    if(reinterpret_cast<std::uintptr_t>(itemData)<0x1001c || !Readable(itemData-28,0x64))return {};
    HeaderBuilderCacheKey key{};
    key.tickBucket=GetTickCount64()>>8;
    key.clientContext=b;
    key.playerUnit=c;
    key.sourceItem=item;
    key.hasClone=RangeFromOverlay(NativeOverlay());
    key.flags=flags;
    key.d=d;
    key.e=e;
    key.hasDefinitions=(f!=nullptr);
    if(g && Readable(g,16)){
        const auto* countBytes=static_cast<const unsigned char*>(g);
        key.countInputPresent=countBytes[8]!=0;
        if(key.countInputPresent)key.countInputValue=Affixes::Read<std::uint64_t>(countBytes,0);
    }
    key.defenseFlag=frame[0x18a8];
    key.ownerLevel=c?PlayerUnitLevel(c):ResolveOwnerLevel(item);
    if(c && Readable(c,0x18)){
        key.hasPlayerHeader=true;
        std::memcpy(key.playerHeader.data(),c,key.playerHeader.size());
    }
    std::memcpy(key.unitHeader.data(),unitBytes,key.unitHeader.size());
    key.unitBank=unitBytes[0x1bd];
    std::memcpy(key.itemDataBytes.data(),itemData-28,key.itemDataBytes.size());
    key.contributions=CaptureItemContributions(item);
    key.featureFlags=(contributionsReady.load()?1u:0u)|(scalingReady.load()?2u:0u)|
        (propertySourcesReady.load()?4u:0u)|(poisonDisplayReady.load()?8u:0u)|
        (randomSkillsReady.load()?16u:0u)|(quantityRateReady.load()?32u:0u)|
        (levelsReady.load()?64u:0u)|(alwaysEnabled.load()?128u:0u);
    key.lookupFn=lookupHeader;
    key.armorFn=getArmor;
    key.capacityFn=nativeSocketCapacity;
    return key;
}
NativeText* RunHeaderBuilder(bool fromBuilder,const unsigned char* frame,void* a,void* b,void* c,void* item,
    int flags,unsigned char d,unsigned char e,void* f,void* g) noexcept {
    const bool scoped=fromBuilder && (Held() || fixedHeaderRequested || AlwaysRequested());
    fixedHeaderRequested=false;
    // Properties are built later in this same qualified Core tooltip operation.
    // Keep only request/source identity, and consume it at that caller once.
    if(fromBuilder){
        currentTooltipPlayer=c;
        BeginPropertyRequest(item,scoped);
        pendingSocketOverride={};
        pendingPropertyOverflow={};
    }
    if (scoped) pendingHeader={};
    std::optional<HeaderBuilderCacheKey> headerCacheKey;
    if(scoped && a && Readable(a,0x28) && originalAssign){
        try {
            headerCacheKey=CaptureHeaderBuilderCacheKey(b,c,item,flags,d,e,f,g,frame);
            if(headerCacheKey){
                for(std::size_t slot=0;slot<headerBuilderCache.size();++slot){
                    auto& entry=headerBuilderCache[slot];
                    if(entry.valid && entry.key==*headerCacheKey){
                        auto* raw=static_cast<std::uint64_t*>(a);
                        raw[0]=reinterpret_cast<std::uint64_t>(raw+3);
                        raw[1]=0;
                        raw[2]=0x800000000000000full;
                        reinterpret_cast<char*>(raw+3)[0]=0;
                        if(g && Readable(g,9))static_cast<unsigned char*>(g)[8]=0;
                        auto* cachedResult=static_cast<NativeText*>(a);
                        originalAssign(cachedResult,entry.resultText.data(),entry.resultText.size());
                        if(entry.hasPendingHeader)
                            pendingHeader={cachedResult,entry.pendingActual,entry.pendingAnnotated};
                        if(entry.hasSocketOverride)
                            pendingSocketOverride={cachedResult,entry.socketKey,entry.socketLabel};
                        if(slot>0)std::rotate(headerBuilderCache.begin(),headerBuilderCache.begin()+slot,headerBuilderCache.begin()+slot+1);
                        return cachedResult;
                    }
                }
            }
        } catch (...) { headerCacheKey.reset(); }
    }
    DamageCapture damage{scoped?item:nullptr,{}};
    NativeText* result;
    {
        struct CaptureGuard {
            DamageCapture* previous;
            explicit CaptureGuard(DamageCapture* capture):previous(captureDamage) { captureDamage=capture; }
            ~CaptureGuard(){captureDamage=previous;}
        } guard(scoped?&damage:nullptr);
        result=originalBuilder(a,b,c,item,flags,d,e,f,g);
    }
    if(fromBuilder && result && Allowed() && nativeSocketCapacity){
        try {
            const auto [baseCap,itemCap]=ResolveItemSocketCapacities(item,0);

            if(itemCap && itemCap!=baseCap){
                std::string key,label;
                if(FormatSocketCapacityLabel(itemCap,key,label))
                    pendingSocketOverride={result,std::move(key),std::move(label)};
            }
        } catch (...) { }
    }
    if (!scoped || !TextReadable(result,true) || !Readable(frame+0x18a8,1)) return result;
    try {
        const auto* unit=static_cast<const unsigned char*>(item);
        if (!Readable(unit,0x1be) || Affixes::Read<unsigned>(unit,0)!=4 || unit[0x1bd]>=4) return result;
        const auto* armor=getArmor(unit[0x1bd],Affixes::Read<unsigned>(unit,4));
        if (!Readable(armor,0xdc)) return result; // Shared base-item row getter.
        const auto* data=Affixes::Read<const unsigned char*>(unit,0x10);
        if (!Readable(data,0x1c) || !(Affixes::Read<unsigned>(data,0x18)&0x10)) return result;
        if (!damage.actual.empty()) {
            const auto changed=AnnotateWeaponHeader({result->data,result->size},damage.actual,unit,data,armor);
            if (changed.size()<=65536 && changed!=std::string_view(result->data,result->size))
                originalAssign(result,changed.data(),changed.size());
        }
        const std::string_view actual{result->size?result->data:"",result->size};
        const auto key=DefenseHeaderKey();
        const auto baseRange=ArmorBaseRange(unit,data,armor);
        const auto value=key.empty()?std::optional<long long>{}:HeaderText::Value(actual,key);
        const auto fixed=key.empty()?std::string(actual):HeaderText::Fixed(actual,key,baseRange.has_value(),baseRange);
        auto changed=AnnotateLevelHeader(AnnotateSocketHeader(item,fixed),data,armor);
        auto propOverflow=std::move(pendingPropertyOverflow); pendingPropertyOverflow={};
        if(propOverflow.source==item && !propOverflow.bounded.empty() && !propOverflow.full.empty()){
            std::string_view needle=propOverflow.bounded;
            auto pos=changed.find(needle);
            if(pos==std::string::npos && needle.size()>16){
                for(std::size_t trim=1;trim<=8 && pos==std::string::npos;++trim){
                    const auto candidate=needle.substr(0,needle.size()-trim);
                    pos=changed.find(candidate);
                    if(pos!=std::string::npos)needle=candidate;
                }
            }
            if(pos!=std::string::npos && changed.find(needle,pos+1)==std::string::npos)
                changed.replace(pos,needle.size(),propOverflow.full);
        }
        if (frame[0x18a8] && value) {
            // Core will publish its range replacement next. Keep only an owned
            // text proof and receiver identity; no item/stat/table pointers.
            if (changed.size()<=65536)
                pendingHeader={result,std::string(actual),changed};
        } else if (changed.size()<=65536 && changed!=actual) {
            originalAssign(result,changed.data(),changed.size());
        }
        if (headerCacheKey && TextReadable(result,true)) {
            std::rotate(headerBuilderCache.rbegin(),headerBuilderCache.rbegin()+1,headerBuilderCache.rend());
            const bool hasPending=(pendingHeader.receiver==result);
            const bool hasSock=(pendingSocketOverride.receiver==result);
            headerBuilderCache[0]={true,*headerCacheKey,
                std::string(result->size?result->data:"",result->size),
                hasPending,hasPending?pendingHeader.actual:std::string{},hasPending?pendingHeader.annotated:std::string{},
                hasSock,hasSock?pendingSocketOverride.key:std::string{},hasSock?pendingSocketOverride.label:std::string{}};
        }
    } catch (...) { /* Keep native output if observation/allocation fails. */ }
    return result;
}
extern "C" __declspec(noinline) NativeText* __fastcall HeaderBuilderAdapter(void* a,void* b,void* c,void* item,
    int flags,unsigned char d,unsigned char e,void* f,void* g) noexcept {
    const bool fromBuilder=reinterpret_cast<std::uintptr_t>(_ReturnAddress())==builderReturn;
    // Frame is qualified byte-for-byte; derive its address before the native
    // call. No frame, item or definition memory is written by this adapter.
    const auto* frame=static_cast<const unsigned char*>(_AddressOfReturnAddress())+8+0x80;
    return RunHeaderBuilder(fromBuilder,frame,a,b,c,item,flags,d,e,f,g);
}
void* PublishHeader(bool permitted,NativeText* text,const char* data,std::size_t size) noexcept {
    if (permitted &&
        TextReadable(text,true) && size<=65536 && (!size || Readable(data,size))) {
        try {
            auto proof=std::move(pendingHeader); pendingHeader={};
            if (proof.receiver==text && proof.actual==std::string_view(text->size?text->data:"",text->size))
                return originalAssign(text,proof.annotated.data(),proof.annotated.size());
            if (!Held() && !AlwaysRequested()) return originalAssign(text,data,size);
            const auto changed=HeaderText::Merge({text->size?text->data:"",text->size},{size?data:"",size});
            if (changed.size()<=65536) return originalAssign(text,changed.data(),changed.size());
        } catch (...) { }
    }
    return originalAssign(text,data,size);
}
void* PublishSocketOverride(bool permitted,NativeText* text,const char* data,std::size_t size) noexcept {
    if(permitted && TextReadable(text,true) && size<=65536 && (!size || Readable(data,size))){
        try {
            auto proof=std::move(pendingSocketOverride); pendingSocketOverride={};
            if(proof.receiver==text && !proof.key.empty() && !proof.label.empty()){
                const std::string_view input{size?data:"",size};
                const auto changed=HeaderText::ReplaceSocketCapacity(input,proof.key,proof.label);
                if(changed.size()<=65536 && changed!=input)
                    return originalAssign(text,changed.data(),changed.size());
            }
        } catch (...) { }
    }
    return originalAssign(text,data,size);
}
__declspec(noinline) void* __fastcall HeaderAssignAdapter(NativeText* text,const char* data,std::size_t size) noexcept {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if(caller==socketAssignReturn && socketAssignReturn)
        return PublishSocketOverride(Allowed(),text,data,size);
    // Core has restored TLS by this point; pendingHeader owns the earlier proof.
    return PublishHeader(caller==assignReturn && Allowed(),text,data,size);
}
void* SourceFromOverlay(const void* overlay,void* item) noexcept {
    if (!Readable(overlay,16)) return nullptr;
    void* source{}; void* clone{};
    std::memcpy(&source,overlay,8);
    std::memcpy(&clone,static_cast<const unsigned char*>(overlay)+8,8);
    if (!source) return nullptr;
    // The provider installs an overlay even when no range clone was created.
    if (!clone && source==item) return Readable(source,0x90)?source:nullptr;
    if (source==clone || clone!=item) return nullptr;
    return Readable(source,0x90)?source:nullptr;
}
const void* NativeOverlay() noexcept {
    // Mirrors Core's existing range formatter TLS lookup.
    if (!coreBase || !Readable(coreBase+0x9bf4a4,4)) return nullptr;
    const auto index=Affixes::Read<std::uint32_t>(coreBase,0x9bf4a4);
    if (index>=1088) return nullptr;
    auto slots=reinterpret_cast<void**>(__readgsqword(0x58));
    if (!Readable(slots+index,8)) return nullptr;
    const auto block=static_cast<const unsigned char*>(slots[index]);
    if (!block || !Readable(block+0x1e98,8)) return nullptr;
    return Affixes::Read<const void*>(block,0x1e98);
}
bool RangeFromOverlay(const void* overlay) noexcept {
    if (!Readable(overlay,16)) return false;
    const auto* bytes=static_cast<const unsigned char*>(overlay);
    const auto* source=Affixes::Read<const unsigned char*>(bytes,0);
    const auto* clone=Affixes::Read<const unsigned char*>(bytes,8);
    return source && clone && source!=clone && Readable(source,0x90) && Readable(clone,0x90) &&
        Affixes::Read<unsigned>(source,0)==4 && Affixes::Read<unsigned>(clone,0)==4;
}
void* SourceItem(void* item) noexcept {
    const auto* overlay=NativeOverlay();
    return overlay?SourceFromOverlay(overlay,item):item;
}
void TraceProperties(unsigned annotated,unsigned unmatched,const char* actual,const char* result,const char* ranged="",
                     unsigned labeled=0,unsigned captured=0,const std::vector<CapturedLine>* identities=nullptr,
                     const std::vector<RangeText::Label>* sourceLabels=nullptr) noexcept {
    // Production builds keep formatter dumps disabled. A bounded, explicit
    // coverage build can enable them for deterministic Item Spawner audits.
#ifndef ITEM_ROLL_RANGES_COVERAGE_DIAGNOSTICS
    // Preprocessed out (not if constexpr): MSVC still emits C4702/C4505 for
    // the body and its thread_local, and /WX turns those into errors.
    (void)annotated; (void)unmatched; (void)actual; (void)result; (void)ranged;
    (void)labeled; (void)captured; (void)identities; (void)sourceLabels;
#else
    {
        if (!diagnosticPath[0]) return;
        // Comparison tooltips alternate every frame; deduplicate the complete set.
        thread_local std::vector<std::string> seen;
        for (const auto& previous:seen) if (previous==actual) return;
        if (seen.size()>=32 || diagnostics.fetch_add(1)>=32) return;
        try { seen.emplace_back(actual); } catch (...) { return; }
        char message[14000]{};
        const int n=std::snprintf(message,sizeof(message),
            "v1.4.0+rev.0 properties annotated=%u unmatched=%u labeled=%u captured=%u\r\nACTUAL: %.4095s\r\nRANGED: %.4095s\r\nRESULT: %.4095s\r\n",annotated,unmatched,labeled,captured,actual,ranged,result);
        if (n<=0 || n>=static_cast<int>(sizeof(message))) return;
        HANDLE file=CreateFileW(diagnosticPath,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return;
        DWORD written{}; WriteFile(file,message,static_cast<DWORD>(n),&written,nullptr); CloseHandle(file);
        if (identities) {
            HANDLE details=CreateFileW(diagnosticPath,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (details!=INVALID_HANDLE_VALUE) {
                for (const auto& line:*identities) {
                    char entry[256]{};
                    const int length=std::snprintf(entry,sizeof(entry),"IDENTITY stat=%d layer=%d grouped=%u key=%.160s\r\n",line.stat,line.layer,line.grouped?1u:0u,line.key.c_str());
                    if (length>0 && length<static_cast<int>(sizeof(entry))) WriteFile(details,entry,static_cast<DWORD>(length),&written,nullptr);
                }
                CloseHandle(details);
            }
        }
        if (sourceLabels) {
            HANDLE details=CreateFileW(diagnosticPath,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (details!=INVALID_HANDLE_VALUE) {
                for (const auto& label:*sourceLabels) {
                    char entry[512]{};
                    const int length=std::snprintf(entry,sizeof(entry),
                        "LABEL sources=%zu parts=%zu key=%.160s text=%.220s\r\n",
                        label.unknownSources.size(),label.parts.size(),label.key.c_str(),label.text.c_str());
                    if (length>0 && length<static_cast<int>(sizeof(entry))) WriteFile(details,entry,static_cast<DWORD>(length),&written,nullptr);
                }
                CloseHandle(details);
            }
        }
    }
#endif
}

bool Foreground() noexcept {
    DWORD pid{};
    auto window = GetForegroundWindow();
    return window && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId();
}
bool Allowed() noexcept {
    if (!active.load(std::memory_order_acquire) || !Foreground()) return false;
    return RollRanges::Allowed(true, {testPanel(0x1), testPanel(0x18), testPanel(0x19), testPanel(0xb)});
}
bool Held() noexcept {
    // Core creates a distinct range clone only after its native input decision.
    // Leave Ctrl/RT queries untouched so Controller QOL can remap them normally.
    return Allowed() && RangeFromOverlay(NativeOverlay());
}
std::optional<std::string> CopyNativeString(const char* text,std::size_t limit) {
    if(!text)return {};
    std::string copy;
    while(copy.size()<limit){
        const auto* next=text+copy.size();MEMORY_BASIC_INFORMATION memory{};
        if(!Readable(next,1) || !VirtualQuery(next,&memory,sizeof(memory)))return {};
        const auto end=reinterpret_cast<std::uintptr_t>(memory.BaseAddress)+memory.RegionSize;
        const auto available=std::min(limit-copy.size(),end-reinterpret_cast<std::uintptr_t>(next));
        if(!available)return {};
        const auto length=strnlen(next,available);copy.append(next,length);
        if(length<available)return copy;
    }
    return {};
}
__declspec(noinline) std::uint64_t __fastcall AlwaysWidgetAdapter(const char* text,void* position,void* layout,const char* footer) noexcept {
    if(reinterpret_cast<std::uintptr_t>(_ReturnAddress())==widgetReturn && AlwaysRequested() &&
       lookupHeader){
        try {
            const auto actual=CopyNativeString(footer,16384);
            NativeText group{reinterpret_cast<const char*>(HeaderProfile::ResourceGroup),3},
                key{AlwaysProfile::HintKey,sizeof(AlwaysProfile::HintKey)-1};
            const auto hint=CopyNativeString(lookupHeader(&group,&key,true),1024);
            if(actual && hint){
                const auto changed=RollRanges::RemoveRangeHint(*actual,*hint);
                if(changed!=*actual)return originalWidget(text,position,layout,changed.c_str());
            }
        }catch(...){ /* Preserve the complete native footer on any refusal. */ }
    }
    return originalWidget(text,position,layout,footer);
}
struct PropertyCacheKey {
    const void* source{};
    bool hasClone{};
    int capacity{};
    int mode{};
    int state1{};
    int state2{};
    int flags{};
    int extra{};
    int ownerLevel{};
    bool countInputPresent{};
    std::uint64_t countInputValue{};
    std::string initialPrefix{};
    std::array<unsigned char,0x18> unitHeader{};
    unsigned char unitBank{};
    std::array<unsigned char,0x64> itemDataBytes{};
    std::optional<Contributions::Snapshot> contributions{};
    unsigned featureFlags{};
    bool operator==(const PropertyCacheKey&) const = default;
};
struct PropertyCacheEntry {
    bool valid{};
    PropertyCacheKey key{};
    std::uint64_t completedResult{};
    bool hasCountOutput{};
    std::array<unsigned char,16> countOutput{};
    std::vector<CapturedLine> captured{};
    std::string propertyActual{},propertyRanged{};
    std::size_t nativeBudget{};
    bool checkOverflow{};
    std::vector<RangeText::Label> sourceLabels{};
    RangeText::Result merged{};
    std::string overflowFull{};
    bool hasOverflow{};
};
thread_local std::array<PropertyCacheEntry,16> propertyRenderCache{};
std::optional<PropertyCacheKey> CaptureSourceSnapshot(void* source,void* item,std::string_view initialPrefix,
    int capacity,int mode,int state1,int state2,int flags,int extra,const void* definitions,const void* count) {
    if(definitions)return {};
    if(!Readable(source,0x1be))return {};
    const auto* unitBytes=static_cast<const unsigned char*>(source);
    const auto* itemData=Affixes::Read<const unsigned char*>(unitBytes,0x10);
    if(reinterpret_cast<std::uintptr_t>(itemData)<0x1001c || !Readable(itemData-28,0x64))return {};
    PropertyCacheKey key{};
    key.source=source;
    key.hasClone=(source!=item);
    key.capacity=capacity;
    key.mode=mode;
    key.state1=state1;
    key.state2=state2;
    key.flags=flags;
    key.extra=extra;
    key.ownerLevel=ResolveOwnerLevel(source);
    if(count && Readable(count,16)){
        const auto* countBytes=static_cast<const unsigned char*>(count);
        key.countInputPresent=countBytes[8]!=0;
        if(key.countInputPresent)key.countInputValue=Affixes::Read<std::uint64_t>(countBytes,0);
    }
    key.initialPrefix.assign(initialPrefix);
    std::memcpy(key.unitHeader.data(),unitBytes,key.unitHeader.size());
    key.unitBank=unitBytes[0x1bd];
    std::memcpy(key.itemDataBytes.data(),itemData-28,key.itemDataBytes.size());
    key.contributions=CaptureItemContributions(source);
    key.featureFlags=(contributionsReady.load()?1u:0u)|(scalingReady.load()?2u:0u)|
        (propertySourcesReady.load()?4u:0u)|(poisonDisplayReady.load()?8u:0u)|
        (randomSkillsReady.load()?16u:0u)|(quantityRateReady.load()?32u:0u);
    return key;
}
bool AdmitPropertyFormatter(const unsigned char* game,const void* target) noexcept {
    // Qualified native entry only: executable memory is not a composition contract.
    constexpr unsigned char entry[]={0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,
        0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    return game && target==game+0x2dc4b0 && Readable(target,sizeof(entry)) && std::memcmp(target,entry,sizeof(entry))==0;
}
std::uint64_t RenderProperties(void* source,void* item,char* output,int capacity,int mode,
    int state1,int state2,int flags,int extra,const void* definitions,void* count) noexcept {
    // Admission permits only the qualified native formatter, never an arbitrary
    // companion callback. Actual/source and ranged/clone passes use separate
    // buffers/count arguments. No-clone paths call it once; clone paths twice.
    struct RenderingGuard { RenderingGuard(){rendering=true;} ~RenderingGuard(){rendering=false;} } guard;
    std::vector<char> actual, ranged;
    std::uint64_t completedResult{};bool completed{};
    try {
        const auto cap=static_cast<std::size_t>(capacity);
        const auto initial=strnlen(output,cap);
        if (initial==cap) return originalProperties(item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
        const auto* earlySourceData=Readable(source,0x18)?Affixes::Read<const unsigned char*>(static_cast<const unsigned char*>(source),0x10):nullptr;
        const bool earlySetBonus=Readable(earlySourceData,4) && Affixes::Read<unsigned>(earlySourceData,0)==5 &&
            ((state1>=165 && state1<=170)||(state2>=165 && state2<=170));
        const std::size_t earlyNativeBudget=(cap-initial)>16?(cap-initial-16):(cap-initial);
        const bool earlyCheckOverflow=cap-initial<16384;
        const auto cacheSnapshot=active.load(std::memory_order_acquire)?
            CaptureSourceSnapshot(source,earlySetBonus?source:item,std::string_view(output,initial),capacity,mode,state1,state2,flags,extra,
                earlySetBonus?(source==item?definitions:nullptr):definitions,
                earlySetBonus?(source==item?count:nullptr):count):
            std::optional<PropertyCacheKey>{};
        if(cacheSnapshot){
            for(std::size_t slot=0;slot<propertyRenderCache.size();++slot){
                auto& entry=propertyRenderCache[slot];
                if(entry.valid && entry.key==*cacheSnapshot &&
                   entry.nativeBudget==earlyNativeBudget && entry.checkOverflow==earlyCheckOverflow &&
                   entry.merged.text.size()<cap-initial){
                    if(entry.hasOverflow)pendingPropertyOverflow={source,entry.merged.text,entry.overflowFull};
                    if(count && entry.hasCountOutput && Readable(count,16))
                        std::memcpy(count,entry.countOutput.data(),entry.countOutput.size());
                    std::memcpy(output+initial,entry.merged.text.c_str(),entry.merged.text.size()+1);
                    if(slot>0)std::rotate(propertyRenderCache.begin(),propertyRenderCache.begin()+slot,propertyRenderCache.begin()+slot+1);
                    return entry.completedResult;
                }
            }
        }
        if(earlySetBonus){
            struct OptionalCount { std::uint64_t value{}; bool present{}; unsigned char pad[7]{}; } none{};
            const auto res=originalProperties(source,output,capacity,mode,state1,state2,flags,extra,
                source==item?definitions:nullptr,source==item?count:&none);
            const auto outLen=strnlen(output,cap);
            if(cacheSnapshot && outLen>=initial && outLen<cap && std::memcmp(output,cacheSnapshot->initialPrefix.data(),initial)==0){
                std::rotate(propertyRenderCache.rbegin(),propertyRenderCache.rbegin()+1,propertyRenderCache.rend());
                std::array<unsigned char,16> countOutput{};
                const bool hasCountOutput=(source==item) && count && Readable(count,16);
                if(hasCountOutput)std::memcpy(countOutput.data(),count,countOutput.size());
                RangeText::Result merged{};
                merged.text.assign(output+initial,outLen-initial);
                propertyRenderCache[0]={true,*cacheSnapshot,res,hasCountOutput,countOutput,{},{},{},
                    earlyNativeBudget,earlyCheckOverflow,{},std::move(merged),{},false};
            }
            return res;
        }
        const std::size_t internalCap=(mode==1 && state1==2 && state2==3 && flags==4 && extra==5)?cap:std::max<std::size_t>(cap,16384);
        const int internalCapacity=static_cast<int>(internalCap);
        actual.assign(internalCap,0);ranged.assign(internalCap,0);
        std::memcpy(actual.data(),output,initial+1);
        std::memcpy(ranged.data(),output,initial+1);
        struct OptionalCount { std::uint64_t value{}; bool present{}; unsigned char pad[7]{}; } none;
        std::vector<CapturedLine> captured;
        std::uint64_t actualResult{};
        {
            struct CaptureGuard {
                std::vector<CapturedLine>* previous;
                explicit CaptureGuard(std::vector<CapturedLine>& lines):previous(captureLines) { captureLines=&lines; }
                ~CaptureGuard() { captureLines=previous; }
            } capture(captured);
            actualResult=originalProperties(source,actual.data(),internalCapacity,mode,state1,state2,flags,extra,
                source==item?definitions:nullptr,source==item?count:&none);
        }
        completedResult=actualResult;completed=true;
        // No clone means the native actual text is already the complete result.
        // Preserve its arguments/return and avoid a duplicate formatter pass.
        if (source==item) ranged=actual;
        std::uint64_t result=actualResult;
        if (source!=item) {
            // Some native actual-value paths bypass Core's property observer.
            // Capture identities from the range pass too; use only the source
            // item for affix metadata and the actual pass for displayed values.
            struct RangeCaptureGuard {
                std::vector<CapturedLine>* previous;
                explicit RangeCaptureGuard(std::vector<CapturedLine>& lines):previous(captureLines) { captureLines=&lines; }
                ~RangeCaptureGuard() { captureLines=previous; }
            } capture(captured);
            result=originalProperties(item,ranged.data(),internalCapacity,mode,state1,state2,flags,extra,definitions,count);
            completedResult=result;
        }
        const auto actualLength=strnlen(actual.data(),internalCap), rangedLength=strnlen(ranged.data(),internalCap);
        if (actualLength==internalCap || rangedLength==internalCap || actualLength>=cap) {
            const auto copyLen=std::min<std::size_t>(actualLength<internalCap?actualLength:rangedLength,cap-1);
            std::memcpy(output,actualLength<internalCap?actual.data():ranged.data(),copyLen); output[copyLen]=0; return result;
        }
        // Native callers append several passes to one tooltip. Never parse an
        // earlier pass's generated range/source markup a second time.
        if(actualLength<initial || rangedLength<initial ||
           std::memcmp(actual.data(),output,initial) || std::memcmp(ranged.data(),output,initial)) {
            std::memcpy(output,actual.data(),actualLength+1);return result;
        }
        // Native state selectors 165..170 are activated set properties, not
        // the nine permanent SetItems definitions used by AffixLabels.
        const auto* sourceData=Readable(source,0x18)?Affixes::Read<const unsigned char*>(static_cast<const unsigned char*>(source),0x10):nullptr;
        const bool setBonus=Readable(sourceData,4) && Affixes::Read<unsigned>(sourceData,0)==5 &&
            ((state1>=165 && state1<=170)||(state2>=165 && state2<=170));
        if(setBonus){std::memcpy(output,actual.data(),actualLength+1);return result;}
        const auto propertyActual=std::string_view(actual.data()+initial,actualLength-initial);
        const auto propertyRanged=std::string_view(ranged.data()+initial,rangedLength-initial);
        const std::size_t nativeBudget=(cap-initial)>16?(cap-initial-16):(cap-initial);
        const bool checkOverflow=cap-initial<16384;
        if(cacheSnapshot){
            for(std::size_t slot=0;slot<propertyRenderCache.size();++slot){
                auto& entry=propertyRenderCache[slot];
                if(entry.valid && entry.key==*cacheSnapshot &&
                   entry.captured==captured && entry.propertyActual==propertyActual &&
                   entry.propertyRanged==propertyRanged && entry.nativeBudget==nativeBudget &&
                   entry.checkOverflow==checkOverflow){
                    if(entry.hasOverflow)pendingPropertyOverflow={source,entry.merged.text,entry.overflowFull};
                    std::memcpy(output+initial,entry.merged.text.c_str(),entry.merged.text.size()+1);
                    TraceProperties(entry.merged.annotated,entry.merged.unmatched,actual.data(),output,ranged.data(),entry.merged.labeled,
                        static_cast<unsigned>(captured.size()),&captured,&entry.sourceLabels);
                    if(slot>0)std::rotate(propertyRenderCache.begin(),propertyRenderCache.begin()+slot,propertyRenderCache.begin()+slot+1);
                    return result;
                }
            }
        }
        const auto sourceLabels=AffixLabels(source,captured,propertyActual);
        auto merged=RangeText::Merge(propertyActual,propertyRanged,nativeBudget,sourceLabels);
        std::string overflowFull;
        bool hasOverflow=false;
        if(checkOverflow && !merged.text.empty()){
            auto full=RangeText::Merge(propertyActual,propertyRanged,16384,sourceLabels,
                RangeText::Lines(propertyActual).size()>14);
            if(RangeText::Lines(full.text).size()>26)
                full=RangeText::Merge(propertyActual,propertyRanged,16384,sourceLabels,true);
            if(full.text!=merged.text && full.text.size()<=16384){
                overflowFull= full.text;
                hasOverflow=true;
                pendingPropertyOverflow={source,merged.text,std::move(full.text)};
            }
        }
        if(cacheSnapshot){
            std::rotate(propertyRenderCache.rbegin(),propertyRenderCache.rbegin()+1,propertyRenderCache.rend());
            std::array<unsigned char,16> countOutput{};
            const bool hasCountOutput=count && Readable(count,16);
            if(hasCountOutput)std::memcpy(countOutput.data(),count,countOutput.size());
            propertyRenderCache[0]={true,*cacheSnapshot,result,hasCountOutput,countOutput,captured,std::string(propertyActual),std::string(propertyRanged),
                nativeBudget,checkOverflow,sourceLabels,merged,std::move(overflowFull),hasOverflow};
        }
        std::memcpy(output+initial,merged.text.c_str(),merged.text.size()+1);
        TraceProperties(merged.annotated,merged.unmatched,actual.data(),output,ranged.data(),merged.labeled,
            static_cast<unsigned>(captured.size()),&captured,&sourceLabels);
        return result;
    } catch (...) {
        // Post-render allocation/merge failure must not execute another pass.
        if(completed){
            std::memcpy(output,actual.data(),actual.size());output[capacity-1]=0;
            return completedResult;
        }
        return originalProperties(item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
    }
}
struct PossibleRollPropertyKey {
    unsigned classId{};
    unsigned char unitBank{};
    unsigned quality{};
    unsigned itemFlags{};
    int ilvl{};
    std::uint16_t version{};
    int capacity{};
    int mode{};
    int state1{};
    int state2{};
    int flags{};
    int extra{};
    std::uint64_t countVal{};
    std::array<unsigned char,48> defsBytes{};
    bool operator==(const PossibleRollPropertyKey&) const = default;
};
struct PossibleRollPropertyEntry {
    bool valid{};
    PossibleRollPropertyKey key{};
    std::uint64_t result{};
    std::array<unsigned char,16> countOutput{};
    std::string text{};
};
thread_local std::array<PossibleRollPropertyEntry,32> possibleRollPropertyCache{};
std::optional<std::uint64_t> TryPossibleRollProperties(void* item,char* output,int capacity,int mode,
    int state1,int state2,int flags,int extra,const void* definitions,void* count) noexcept {
    try {
        if(!output || capacity<=1 || capacity>65536 || !Readable(output,static_cast<std::size_t>(capacity)) || output[0]!=0)return {};
        if(!definitions || !count || !Readable(count,16))return {};
        const auto* countBytes=static_cast<const unsigned char*>(count);
        if(!countBytes[8])return {};
        const auto countVal=Affixes::Read<std::uint64_t>(countBytes,0);
        if(countVal<1 || countVal>3 || !Readable(definitions,static_cast<std::size_t>(countVal)*16))return {};
        if(!Readable(item,0x1be))return {};
        const auto* unitBytes=static_cast<const unsigned char*>(item);
        if(Affixes::Read<unsigned>(unitBytes,0)!=4)return {};
        const auto* itemData=Affixes::Read<const unsigned char*>(unitBytes,0x10);
        if(!Readable(itemData,0x44))return {};
        PossibleRollPropertyKey key{
            Affixes::Read<unsigned>(unitBytes,4),
            unitBytes[0x1bd],
            Affixes::Read<unsigned>(itemData,0),
            Affixes::Read<unsigned>(itemData,0x18),
            Affixes::Read<int>(itemData,0x2c),
            Affixes::Read<std::uint16_t>(itemData,0x40),
            capacity,mode,state1,state2,flags,extra,countVal,{}
        };
        std::memcpy(key.defsBytes.data(),definitions,static_cast<std::size_t>(countVal)*16);
        for(std::size_t slot=0;slot<possibleRollPropertyCache.size();++slot){
            auto& entry=possibleRollPropertyCache[slot];
            if(entry.valid && entry.key==key && entry.text.size()<static_cast<std::size_t>(capacity)){
                std::memcpy(output,entry.text.c_str(),entry.text.size()+1);
                std::memcpy(count,entry.countOutput.data(),entry.countOutput.size());
                if(slot>0)std::rotate(possibleRollPropertyCache.begin(),possibleRollPropertyCache.begin()+slot,possibleRollPropertyCache.begin()+slot+1);
                return entry.result;
            }
        }
        const auto res=originalProperties(item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
        const auto outLen=strnlen(output,static_cast<std::size_t>(capacity));
        if(outLen<static_cast<std::size_t>(capacity)){
            std::rotate(possibleRollPropertyCache.rbegin(),possibleRollPropertyCache.rbegin()+1,possibleRollPropertyCache.rend());
            std::array<unsigned char,16> countOutput{};
            std::memcpy(countOutput.data(),count,countOutput.size());
            possibleRollPropertyCache[0]={true,key,res,countOutput,std::string(output,outLen)};
        }
        return res;
    } catch (...) { return {}; }
}
std::uint64_t RunPropertiesAdapter(std::uintptr_t callerAddr,bool allowed,void* item,char* output,int capacity,int mode,
    int state1,int state2,int flags,int extra,const void* definitions,void* count) noexcept {
    const bool callerMatches=callerAddr==propertiesReturn;
    if(!callerMatches && !rendering && active.load(std::memory_order_acquire) && coreBase &&
       callerAddr==reinterpret_cast<std::uintptr_t>(coreBase)+0x42690f){
        if(const auto cached=TryPossibleRollProperties(item,output,capacity,mode,state1,state2,flags,extra,definitions,count))
            return *cached;
    }
    const auto request=TakePropertyRequest(callerMatches,rendering);
    void* rawSource=callerMatches && !rendering?SourceItem(item):nullptr;
    void* source=rawSource;
    const bool scoped=callerMatches && !rendering && allowed &&
        (Held() || (scalingReady.load() && MatchingPropertyRequest(request,source)));
    if(!scoped)source=nullptr;
    if (scoped && !source) TraceProperties(0,0,"Overlay source unavailable; native fallback.","");
    const auto* sourceBytes=static_cast<const unsigned char*>(source);
    const auto* itemData=Readable(source,0x18)?Affixes::Read<const unsigned char*>(sourceBytes,0x10):nullptr;
    const bool identified=Readable(source,4) && Affixes::Read<unsigned>(sourceBytes,0)==4 &&
        Readable(itemData,0x1c) && (Affixes::Read<unsigned>(itemData,0x18)&0x10)!=0;
    if (!identified || !output || capacity<=1 || capacity>65536 || !Readable(output,static_cast<std::size_t>(capacity))) {
        if (!scoped && rawSource && rawSource!=item && Readable(rawSource,4) &&
            Affixes::Read<unsigned>(static_cast<const unsigned char*>(rawSource),0)==4) {
            struct OptionalCount { std::uint64_t value{}; bool present{}; unsigned char pad[7]{}; } none{};
            return originalProperties(rawSource,output,capacity,mode,state1,state2,flags,extra,nullptr,&none);
        }
        return originalProperties(item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
    }
    return RenderProperties(source,item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
}
__declspec(noinline) std::uint64_t __fastcall PropertiesAdapter(void* item,char* output,int capacity,int mode,
    int state1,int state2,int flags,int extra,const void* definitions,void* count) noexcept {
    return RunPropertiesAdapter(reinterpret_cast<std::uintptr_t>(_ReturnAddress()),Allowed(),
        item,output,capacity,mode,state1,state2,flags,extra,definitions,count);
}
bool Executable(const void* address) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD)) return false;
    const auto protection = info.Protect & 0xff;
    return protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
        protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
}
struct ReadableRegion {
    std::uintptr_t base{};
    std::size_t size{};
};
struct ReadableRegionCache {
    std::uint64_t tick{};
    std::size_t count{};
    std::size_t next{};
    std::array<ReadableRegion,64> regions{};
};
thread_local ReadableRegionCache readableRegionCache{};
bool Readable(const void* address, std::size_t length) noexcept {
    if (!address) return false;
    const auto addr = reinterpret_cast<std::uintptr_t>(address);
    if (length > UINTPTR_MAX - addr) return false;
    const bool canCache = active.load(std::memory_order_relaxed);
    const std::uint64_t now = canCache ? (GetTickCount64() >> 6) : 0;
    if (canCache) {
        if (readableRegionCache.tick != now) {
            readableRegionCache.tick = now;
            readableRegionCache.count = 0;
            readableRegionCache.next = 0;
        }
        for (std::size_t i = 0; i < readableRegionCache.count; ++i) {
            const auto& region = readableRegionCache.regions[i];
            if (addr >= region.base && addr - region.base <= region.size &&
                length <= region.size - (addr - region.base)) {
                return true;
            }
        }
    }
    MEMORY_BASIC_INFORMATION info{};
    if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(info.BaseAddress);
    if (offset > info.RegionSize || length > info.RegionSize - offset) return false;
    if (canCache) {
        readableRegionCache.regions[readableRegionCache.next] = {reinterpret_cast<std::uintptr_t>(info.BaseAddress), info.RegionSize};
        readableRegionCache.next = (readableRegionCache.next + 1) % readableRegionCache.regions.size();
        if (readableRegionCache.count < readableRegionCache.regions.size()) ++readableRegionCache.count;
    }
    return true;
}
bool Match(const unsigned char* base, std::size_t rva, const unsigned char* expected, std::size_t size) noexcept {
    return Readable(base+rva, size) && std::memcmp(base+rva, expected, size) == 0;
}
bool IsSupportedBuildVersion(const char* version) noexcept {
    return version != nullptr &&
           (std::strncmp(version, "3.3", 3) == 0 || std::strncmp(version, "3.4", 3) == 0) &&
           (version[3] == '\0' || version[3] == '.');
}
bool VerifyProviderImage(HMODULE module) noexcept {
    if (!module) return false;
    const auto* base = reinterpret_cast<const unsigned char*>(module);
    IMAGE_DOS_HEADER dos{};
    if (!Readable(base, sizeof(dos))) return false;
    std::memcpy(&dos, base, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)) ||
        dos.e_lfanew > 0x1000L) {
        return false;
    }
    IMAGE_NT_HEADERS64 nt{};
    if (!Readable(base + dos.e_lfanew, sizeof(nt))) return false;
    std::memcpy(&nt, base + dos.e_lfanew, sizeof(nt));
    return nt.Signature == IMAGE_NT_SIGNATURE &&
           nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
           nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
           nt.FileHeader.TimeDateStamp == 0x6B0F6E5Bu &&
           nt.OptionalHeader.SizeOfImage == 0x170F000u;
}
bool Exchange(void** slot, void* expected, void* replacement) noexcept {
    // Aligned data pointers only; no executable bytes or game input state are patched.
    DWORD old{};
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    auto found = InterlockedCompareExchangePointer(slot, replacement, expected);
    DWORD ignored{};
    const bool restored = VirtualProtect(slot, sizeof(void*), old, &ignored) != FALSE;
    // A successful exchange stays valid even if restoring protection fails. The
    // caller performs ownership-checked rollback; the module is already pinned.
    return found == expected && restored;
}
void RestoreAlways() noexcept {
    alwaysReady.store(false,std::memory_order_release);
    tooltipModifiers.reset();
    if(qolBridgeSetter){qolBridgeSetter(nullptr,nullptr);qolBridgeSetter=nullptr;}
    if(modifierSlot)Exchange(modifierSlot,reinterpret_cast<void*>(&AlwaysModifierAdapter),reinterpret_cast<void*>(originalModifiers));
    if(buttonSlot)Exchange(buttonSlot,reinterpret_cast<void*>(&AlwaysButtonAdapter),reinterpret_cast<void*>(originalButtons));
    if(widgetSlot)Exchange(widgetSlot,reinterpret_cast<void*>(&AlwaysWidgetAdapter),reinterpret_cast<void*>(originalWidget));
}
bool InstallAlways(const unsigned char* base,const unsigned char* game,const D2RL::PluginContext* context) noexcept {
    modifierSlot=buttonSlot=widgetSlot=nullptr;
    if(!context || !context->GetApi() || !context->GetApi()->installInlineHook)return false;
    if(!Match(base,AlwaysProfile::KeyboardHoldHeadRva,AlwaysProfile::KeyboardHoldHead,sizeof(AlwaysProfile::KeyboardHoldHead)) ||
       !Match(base,AlwaysProfile::KeyboardHoldPrimRva,AlwaysProfile::KeyboardHoldPrim,sizeof(AlwaysProfile::KeyboardHoldPrim)) ||
       !Match(base,AlwaysProfile::KeyboardHoldSecRva,AlwaysProfile::KeyboardHoldSec,sizeof(AlwaysProfile::KeyboardHoldSec)) ||
       !Match(base,AlwaysProfile::ControllerCallRva,AlwaysProfile::ControllerCall,sizeof(AlwaysProfile::ControllerCall)) ||
       !Readable(base+AlwaysProfile::HotkeyBindingRva,sizeof(std::uint64_t)) ||
       !Match(game,0x120a100,AlwaysProfile::KeyDownEntry,sizeof(AlwaysProfile::KeyDownEntry)))return false;

    bool controllerReady=false;
    if(const auto qol=GetModuleHandleW(L"Controller QOL Updates.dll")){
        if(const auto setter=reinterpret_cast<QolSetForceOverrideFn>(GetProcAddress(qol,"QolNativeRangesSetForceOverride"))){
            setter(&AlwaysButtonShouldForce,&ObserveAlwaysButtonResult);
            qolBridgeSetter=setter;
            buttonReturn=reinterpret_cast<std::uintptr_t>(base)+AlwaysProfile::ControllerReturn;
            controllerReady=true;
        }
    }
    if(!controllerReady){
        if(!Match(game,0x13ca70,AlwaysProfile::ControllerEntry,sizeof(AlwaysProfile::ControllerEntry)))return false;
        buttonReturn=reinterpret_cast<std::uintptr_t>(base)+AlwaysProfile::ControllerReturn;
        if(!context->InstallInlineHook(0x13ca70,AlwaysProfile::ControllerEntry,static_cast<std::uint32_t>(sizeof(AlwaysProfile::ControllerEntry)),
                reinterpret_cast<void*>(&AlwaysButtonAdapter),reinterpret_cast<void**>(&originalButtons))){
            RestoreAlways();return false;
        }
    }
    if(!context->InstallInlineHook(0x120a100,AlwaysProfile::KeyDownEntry,static_cast<std::uint32_t>(sizeof(AlwaysProfile::KeyDownEntry)),
            reinterpret_cast<void*>(&AlwaysKeyDownAdapter),reinterpret_cast<void**>(&originalKeyDown))){
        RestoreAlways();return false;
    }
    // Hint suppression is independent: a conflicting UI owner keeps its own
    // footer rather than disabling proven native range requests.
    if(Match(base,AlwaysProfile::WidgetCallRva,AlwaysProfile::WidgetCall,sizeof(AlwaysProfile::WidgetCall)) &&
       Match(base,AlwaysProfile::HintKeyRva,reinterpret_cast<const unsigned char*>(AlwaysProfile::HintKey),sizeof(AlwaysProfile::HintKey)) &&
       Match(game,0x843ca0,AlwaysProfile::WidgetEntry,sizeof(AlwaysProfile::WidgetEntry))){
        widgetReturn=reinterpret_cast<std::uintptr_t>(base)+AlwaysProfile::WidgetReturn;
        if(!context->InstallInlineHook(0x843ca0,AlwaysProfile::WidgetEntry,static_cast<std::uint32_t>(sizeof(AlwaysProfile::WidgetEntry)),
                reinterpret_cast<void*>(&AlwaysWidgetAdapter),reinterpret_cast<void**>(&originalWidget))){
            context->LogWarn("Item Roll Ranges: optional always-show hint filter refused; native footer retained.");
        }
    }else context->LogWarn("Item Roll Ranges: optional always-show hint witnesses refused; native footer retained.");
    alwaysReady.store(true,std::memory_order_release);return true;
}
bool ValidRollCommand(std::string_view args) noexcept {
    return args=="on" || args=="off" || args=="status" || args=="toggle" || args.empty();
}
void SyncAlwaysShowSetting(bool value) noexcept;
bool ApplyRollCommand(std::string_view args) noexcept {
    static std::mutex mutex;
    const std::lock_guard guard(mutex);
    if(!ValidRollCommand(args) || !active.load() || !alwaysReady.load())return false;
    if(args=="status")return true;
    const bool next=args=="on"?true:args=="off"?false:!alwaysEnabled.load();
    if(!ChatConfig::Save(contributionContext,"display",{{"always_show_ranges",next}},65537))return false;
    alwaysConfigured.store(next,std::memory_order_release);alwaysEnabled.store(next);SyncAlwaysShowSetting(next);return true;
}
void RollChatCommand(const char* args,void*) noexcept {
    if(!contributionContext)return;
    const auto length=args?strnlen_s(args,17):0;
    const std::string_view argument(args?args:"",length);
    if(length>16 || !ValidRollCommand(argument)){
        contributionContext->WriteConsoleMessage("AlwaysShowRolls: use on, off, toggle or status.",D2RL::ConsoleMessageKind::Warning);return;
    }
    if(!active.load() || !alwaysReady.load()){
        contributionContext->WriteConsoleMessage("AlwaysShowRolls: range adapters unavailable.",D2RL::ConsoleMessageKind::Warning);return;
    }
    if(!ApplyRollCommand(argument)){
        contributionContext->WriteConsoleMessage("AlwaysShowRolls: config save failed; setting unchanged.",D2RL::ConsoleMessageKind::Warning);return;
    }
    contributionContext->WriteConsoleMessage(alwaysEnabled.load()?"AlwaysShowRolls: ON (saved).":"AlwaysShowRolls: OFF (hold Ctrl/RT for ranges).");
    if(argument!="status")contributionContext->LogInfo(alwaysEnabled.load()?"AlwaysShowRolls: ON (saved).":"AlwaysShowRolls: OFF (saved).");
}
void LoadDisplaySettings(const D2RL::PluginContext* context) noexcept {
    alwaysConfigured.store(false,std::memory_order_release);
    try {
        std::vector<char> text(65537,0);std::uint32_t required{};
        if(!context->ReadConfig(text.data(),65536,&required) || strnlen(text.data(),text.size())==text.size()){
            context->LogWarn("Item Roll Ranges: display config unavailable/oversized; ordinary hold mode retained.");return;
        }
        const auto settings=RollRanges::ParseDisplayConfig(text.data());
        if(!settings.valid){context->LogWarn("Item Roll Ranges: invalid/duplicate always_show_ranges; ordinary hold mode retained.");return;}
        alwaysConfigured.store(settings.alwaysShowRanges,std::memory_order_release);
    }catch(...){context->LogWarn("Item Roll Ranges: display config read failed; ordinary hold mode retained.");}
}
void Restore() noexcept {
    RestoreAlways();
    levelsReady.store(false,std::memory_order_release);
    nativeSocketCapacity=nullptr;socketAssignReturn=0;currentTooltipPlayer=nullptr;pendingPropertyRequest={};pendingSocketOverride={};headerBuilderCache={};propertyRenderCache={};possibleRollPropertyCache={};socketCapacityCache={};ClearContributionSnapshotCache();readableRegionCache={};
    active.store(false, std::memory_order_release);
    contributionsReady.store(false);
    scalingReady.store(false);
    propertySourcesReady.store(false);
    poisonDisplayReady.store(false);
    randomSkillsReady.store(false);
    quantityRateReady.store(false);
    if (uniqueRowSlot) Exchange(uniqueRowSlot,reinterpret_cast<void*>(&UniqueVisibilityAdapter),reinterpret_cast<void*>(originalUniqueRow));
    if (visibilityTablesSlot) Exchange(visibilityTablesSlot,reinterpret_cast<void*>(&SetVisibilityAdapter),reinterpret_cast<void*>(getTables));
    if (damageSlot) Exchange(damageSlot,reinterpret_cast<void*>(&DamageAdapter),reinterpret_cast<void*>(originalDamage));
    if (assignSlot) Exchange(assignSlot,reinterpret_cast<void*>(&HeaderAssignAdapter),reinterpret_cast<void*>(originalAssign));
    if (builderSlot) Exchange(builderSlot,reinterpret_cast<void*>(&HeaderBuilderEntry),reinterpret_cast<void*>(originalBuilder));
    if (specialSlot) Exchange(specialSlot,reinterpret_cast<void*>(&SpecialAdapter),reinterpret_cast<void*>(originalSpecial));
    if (rangeHelperSlot) Exchange(rangeHelperSlot,reinterpret_cast<void*>(&RangeHelperAdapter),reinterpret_cast<void*>(originalRangeHelper));
    if (singleSlot) Exchange(singleSlot,reinterpret_cast<void*>(&SingleAdapter),reinterpret_cast<void*>(originalSingle));
    if (propertiesSlot) Exchange(propertiesSlot,reinterpret_cast<void*>(&PropertiesAdapter),reinterpret_cast<void*>(originalProperties));
}
bool Install(const D2RL::PluginContext* context) noexcept {
    if (!IsSupportedBuildVersion(context->buildVersion)) { context->LogWarn("Item Roll Ranges: unsupported D2R build version; no adapters installed."); return false; }
    const auto core = GetModuleHandleW(L"D2RCore.dll");
    if (!core) { context->LogError("Item Roll Ranges: D2RCore.dll is not loaded."); return false; }
    if (!VerifyProviderImage(core)) { context->LogError("Item Roll Ranges: unsupported D2RCore PE fingerprint; requires the qualified 1.4.0-beta build. No adapters installed."); return false; }
    if (!context->GetApi()->installInlineHook || !context->GetApi()->checkExpectedBytes) {
        context->LogError("Item Roll Ranges: D2RLoader InstallInlineHook API unavailable."); return false;
    }
    auto* base = reinterpret_cast<unsigned char*>(core);
    // This profile is tied to the installed provider; all dependencies are
    // fingerprinted before installing any detour. See docs/NATIVE-CONTRACT.md.
    if (GetProcAddress(core, "BuildItemTooltipWithStatRanges") != reinterpret_cast<FARPROC>(base+0xa0d280) ||
        GetProcAddress(core, "FormatItemPropertiesWithTooltipOverlay") != reinterpret_cast<FARPROC>(base+0xa0d8b0)) return false;
    using namespace ProviderProfile;
    if (!Match(base, SelectionRva, Selection, sizeof(Selection)) ||
        !Match(base, ControllerCallRva, ControllerCall, sizeof(ControllerCall)) ||
        !Match(base, PanelWitnessRva, PanelWitness, sizeof(PanelWitness)) ||
        !Match(base, WideCopyRva, WideCopy, sizeof(WideCopy)) ||
        !Match(base, WideReadRva, WideRead, sizeof(WideRead)) ||
        !Match(base, WideRangeCallerRva, WideRangeCaller, sizeof(WideRangeCaller)) ||
        !Match(base, WideActualRva, WideActual, sizeof(WideActual)) ||
        !Match(base, PropertiesOverlayRva, PropertiesOverlay, sizeof(PropertiesOverlay)) ||
        !Match(base, OverlayScopeRva, OverlayScope, sizeof(OverlayScope)) ||
        !Match(base, AffixSelectionRva, AffixSelection, sizeof(AffixSelection)) ||
        !Match(base, SingleObserverCallerRva, SingleObserverCaller, sizeof(SingleObserverCaller)) ||
        !Match(base, EligibleCallerRva, EligibleCaller, sizeof(EligibleCaller)) ||
        !Match(base, ActualPairCallerRva, ActualPairCaller, sizeof(ActualPairCaller))) { context->LogError("Item Roll Ranges: live Core instruction witness mismatch; possible native-hook conflict."); return false; }
    coreBase=base;
    nativeSocketCapacity=Match(base,HeaderProfile::SocketCapacityRva,HeaderProfile::SocketCapacity,sizeof(HeaderProfile::SocketCapacity)) &&
        Match(base,HeaderProfile::SocketLabelCallerRva,HeaderProfile::SocketLabelCaller,sizeof(HeaderProfile::SocketLabelCaller)) &&
        Match(base,HeaderProfile::SocketLabelRva,reinterpret_cast<const unsigned char*>(HeaderProfile::SocketLabel),sizeof(HeaderProfile::SocketLabel))?
        reinterpret_cast<SocketCapacityFn>(base+HeaderProfile::SocketCapacityRva):nullptr;
    if(!nativeSocketCapacity)context->LogWarn("Item Roll Ranges: optional socket capacity witness refused; native count retained.");
    const auto* game=reinterpret_cast<const unsigned char*>(context->exeBase);
    levelsReady.store(Match(game,LevelProfile::ItemLevelRva,LevelProfile::ItemLevel,sizeof(LevelProfile::ItemLevel)) &&
        Match(game,LevelProfile::QualityLevelRva,LevelProfile::QualityLevel,sizeof(LevelProfile::QualityLevel)),
        std::memory_order_release);
    if(!levelsReady.load())context->LogWarn("Item Roll Ranges: optional item/quality-level witnesses refused; level line omitted.");
    scalingReady.store(std::all_of(std::begin(ScalingProfile::Witnesses),std::end(ScalingProfile::Witnesses),
        [&](const auto& w){return Match(w.core?base:game,w.rva,w.bytes,w.size);}));
    if(!scalingReady.load())context->LogWarn("Item Roll Ranges: scaling/proc witnesses refused; existing ranges and tier families retained.");
    const bool socketSourcesReady=std::all_of(std::begin(SocketProfile::Witnesses),std::end(SocketProfile::Witnesses),
        [&](const auto& witness) {return Match(game,witness.rva,witness.bytes,witness.size);});
    if (!socketSourcesReady) context->LogWarn("Item Roll Ranges: socket ownership witnesses refused; existing tooltip behavior retained.");
    propertySourcesReady.store(socketSourcesReady && std::all_of(std::begin(PropertySourceProfile::Witnesses),std::end(PropertySourceProfile::Witnesses),
        [&](const auto& w){return Match(w.core?base:game,w.rva,w.bytes,w.size);}));
    if(!propertySourcesReady.load())context->LogWarn("Item Roll Ranges: linked-property/runeword witnesses refused; existing ranges retained.");
    constexpr unsigned char poisonDamage[]={0x8b,0x4f,0x10,0x8b,0xc1,0x0f,0xaf,0x47,0x08,0x0f,0xaf,0x4f,0x0c,0x83,0xe8,0x80,0xc1,0xf8,0x08,0x83,0xe9,0x80,0xc1,0xf9,0x08};
    constexpr unsigned char poisonSeconds[]={0xb8,0x1f,0x85,0xeb,0x51,0xf7,0x6f,0x10,0xc1,0xfa,0x03,0x8b,0xc2,0xc1,0xe8,0x1f,0x03,0xd0};
    poisonDisplayReady.store(propertySourcesReady.load() && Match(game,0x2d8d31,poisonDamage,sizeof(poisonDamage)) && Match(game,0x2d8f08,poisonSeconds,sizeof(poisonSeconds)));
    if(!poisonDisplayReady.load())context->LogWarn("Item Roll Ranges: optional poison display witnesses refused; native poison text retained.");
    randomSkillsReady.store(propertySourcesReady.load() && std::all_of(std::begin(PropertySourceProfile::RandomSkillWitnesses),std::end(PropertySourceProfile::RandomSkillWitnesses),
        [&](const auto& w){return Match(game,w.rva,w.bytes,w.size);}) &&
        Readable(game+PropertySourceProfile::RandomSkillDispatchRva,sizeof(void*)) &&
        Affixes::Read<std::uintptr_t>(game,PropertySourceProfile::RandomSkillDispatchRva)==reinterpret_cast<std::uintptr_t>(game)+PropertySourceProfile::RandomSkillEntryRva);
    if(!randomSkillsReady.load())context->LogWarn("Item Roll Ranges: optional random-skill witnesses refused; native random-skill text retained.");
    quantityRateReady.store(propertySourcesReady.load() && std::all_of(std::begin(PropertySourceProfile::QuantityWitnesses),std::end(PropertySourceProfile::QuantityWitnesses),
        [&](const auto& w){return Match(game,w.rva,w.bytes,w.size);}));
    if(!quantityRateReady.load())context->LogWarn("Item Roll Ranges: optional quantity cadence witnesses refused; native quantity text retained.");
    contributionsReady.store(socketSourcesReady&&std::all_of(std::begin(ContributionProfile::Witnesses),std::end(ContributionProfile::Witnesses),
        [&](const auto& w){return Match(w.core?base:game,w.rva,w.bytes,w.size);}));
    contributionContext=context;contributionTables=nullptr;
    if(context->QueryService(&contributionTables)!=D2RL::ServiceQueryResult::Success||
       !D2RL::HasDataTableServiceField(contributionTables,D2RL::DataTableServiceRequiredSize))contributionTables=nullptr;
    if(!contributionTables)context->LogWarn("Item Roll Ranges: optional active table service unavailable; rune/gem/corruption source breakdowns retained as native output.");
    if(!contributionsReady.load())context->LogWarn("Item Roll Ranges: optional contribution witnesses refused; existing ranges retained.");
    // D2RCore 1.4.0-beta natively exposes Unique/Set roll rows (no row[0x2c]&8 filter);
    // leave VisibilityProfile slots untouched under Protected Core.
    uniqueRowSlot=nullptr;
    visibilityTablesSlot=nullptr;
    originalUniqueRow=nullptr;
    for (const auto& witness:HeaderProfile::Witnesses)
        if (!Match(witness.core?base:game,witness.rva,witness.bytes,witness.size)) {
            context->LogError("Item Roll Ranges: Defense header instruction witness mismatch."); return false;
        }
    for (const auto& witness:WeaponProfile::Witnesses)
        if (!Match(witness.core?base:game,witness.rva,witness.bytes,witness.size)) {
            context->LogError("Item Roll Ranges: weapon header instruction witness mismatch."); return false;
        }
    damageSlot=nullptr;
    damageReturn=reinterpret_cast<std::uintptr_t>(base)+0xa0a4b6;
    builderSlot=nullptr;
    assignSlot=nullptr;
    getArmor=reinterpret_cast<ArmorFn>(const_cast<unsigned char*>(game)+0x314110);
    lookupHeader=reinterpret_cast<LookupFn>(base+0x435450);
    if (!Executable(reinterpret_cast<void*>(getArmor)) ||
        !Executable(reinterpret_cast<void*>(lookupHeader))) {
        context->LogError("Item Roll Ranges: Defense header helper conflict."); return false;
    }
    builderReturn=reinterpret_cast<std::uintptr_t>(base)+0x420048;
    assignReturn=reinterpret_cast<std::uintptr_t>(base)+0x42038d;
    socketAssignReturn=nativeSocketCapacity && Match(base,HeaderProfile::SocketAssignCallerRva,HeaderProfile::SocketAssignCaller,sizeof(HeaderProfile::SocketAssignCaller))?
        reinterpret_cast<std::uintptr_t>(base)+HeaderProfile::SocketAssignReturnRva:0;
    for (const auto& witness:AffixProfile::Witnesses)
        if (!Match(game,witness.rva,witness.bytes,witness.size)) { context->LogError("Item Roll Ranges: game affix/formatter instruction witness mismatch."); return false; }
    for (const auto& witness:SourceProfile::Witnesses)
        if (!Match(game,witness.rva,witness.bytes,witness.size)) { context->LogError("Item Roll Ranges: source/property layout witness mismatch."); return false; }
    for (const auto& witness:SpecialProfile::Witnesses)
        if (!Match(witness.core?base:game,witness.rva,witness.bytes,witness.size)) { context->LogError("Item Roll Ranges: special damage formatter witness mismatch."); return false; }
    for (const auto& witness:UniqueRangeProfile::Witnesses)
        if (!Match(game,witness.rva,witness.bytes,witness.size)) { context->LogError("Item Roll Ranges: unique scalar range witness mismatch."); return false; }
    specialSlot=nullptr;
    specialReturn=reinterpret_cast<std::uintptr_t>(base)+0x4cddf6;
    rangeHelperSlot=nullptr;
    rangeHelperReturn=reinterpret_cast<std::uintptr_t>(base)+0x4cded2;
    rangeHelperActualReturn=reinterpret_cast<std::uintptr_t>(base)+0x4cdf1d;
    singleSlot=nullptr;
    getTables=reinterpret_cast<TablesFn>(const_cast<unsigned char*>(game)+0x300a90);
    eligibleAffix=reinterpret_cast<EligibleFn>(const_cast<unsigned char*>(game)+0x3d4220);
    if (!Executable(reinterpret_cast<void*>(getTables)) ||
        !Executable(reinterpret_cast<void*>(eligibleAffix))) { context->LogError("Item Roll Ranges: affix/formatter helper conflict."); return false; }
    singleReturn=reinterpret_cast<std::uintptr_t>(base)+0x4ce10a;
    propertiesSlot=nullptr;
    propertiesReturn=reinterpret_cast<std::uintptr_t>(base)+0xa0d93b;
    testPanel = reinterpret_cast<PanelFn>(const_cast<unsigned char*>(game)+0x0ce500);
    if (!AdmitPropertyFormatter(game,game+0x2dc4b0)) {
        context->LogError("Item Roll Ranges: property formatter entry conflict; unknown predecessors are unsupported.");return false;
    }
    if (!Executable(reinterpret_cast<void*>(testPanel))) return false;
    constexpr unsigned char kBuilderEntry[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0xf8,0xb1,0xff,0xff};
    constexpr unsigned char kAssignEntry[]={0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18};
    constexpr unsigned char kDamageEntry[]={0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
    constexpr unsigned char kSpecialEntry[]={0x48,0x89,0x5c,0x24,0x10,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x60,0xfd,0xff,0xff};
    constexpr unsigned char kRangeHelperEntry[]={0x40,0x56,0x57,0x41,0x54,0x41,0x57,0x48,0x81,0xec,0x88,0x00,0x00,0x00};
    constexpr unsigned char kSingleEntry[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x78,0xf6,0xff,0xff};
    constexpr unsigned char kPropertiesEntry[]={0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    if (!Match(game,0x2bd480,kBuilderEntry,sizeof(kBuilderEntry)) ||
        !Match(game,0x080cf0,kAssignEntry,sizeof(kAssignEntry)) ||
        !Match(game,0x2c0fb0,kDamageEntry,sizeof(kDamageEntry)) ||
        !Match(game,0x2db800,kSpecialEntry,sizeof(kSpecialEntry)) ||
        !Match(game,0x2d6330,kRangeHelperEntry,sizeof(kRangeHelperEntry)) ||
        !Match(game,0x2d6520,kSingleEntry,sizeof(kSingleEntry)) ||
        !Match(game,0x2dc4b0,kPropertiesEntry,sizeof(kPropertiesEntry))) {
        context->LogError("Item Roll Ranges: game formatter prologue mismatch; possible native-hook conflict.");return false;
    }
    // A delayed caller can have fetched our pointer before Restore. Pinning
    // keeps code/original targets available until process exit after unload.
    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&PropertiesAdapter), &pinned)) return false;
    wchar_t modulePath[MAX_PATH]{};
    const DWORD pathLength=GetModuleFileNameW(pinned,modulePath,MAX_PATH);
    if (pathLength && pathLength<MAX_PATH) {
        auto slash=wcsrchr(modulePath,L'\\');
        if (slash) { *slash=0; slash=wcsrchr(modulePath,L'\\'); }
        if (slash) {
            *slash=0;
            swprintf_s(diagnosticPath,L"%s\\logs\\item-roll-ranges-format.log",modulePath);
        }
    }
    if (!context->InstallInlineHook(0x2db800,kSpecialEntry,static_cast<std::uint32_t>(sizeof(kSpecialEntry)),reinterpret_cast<void*>(&SpecialAdapter),reinterpret_cast<void**>(&originalSpecial)) ||
        !context->InstallInlineHook(0x2c0fb0,kDamageEntry,static_cast<std::uint32_t>(sizeof(kDamageEntry)),reinterpret_cast<void*>(&DamageAdapter),reinterpret_cast<void**>(&originalDamage)) ||
        !context->InstallInlineHook(0x2bd480,kBuilderEntry,static_cast<std::uint32_t>(sizeof(kBuilderEntry)),reinterpret_cast<void*>(&HeaderBuilderEntry),reinterpret_cast<void**>(&originalBuilder)) ||
        !context->InstallInlineHook(0x080cf0,kAssignEntry,static_cast<std::uint32_t>(sizeof(kAssignEntry)),reinterpret_cast<void*>(&HeaderAssignAdapter),reinterpret_cast<void**>(&originalAssign)) ||
        !context->InstallInlineHook(0x2d6330,kRangeHelperEntry,static_cast<std::uint32_t>(sizeof(kRangeHelperEntry)),reinterpret_cast<void*>(&RangeHelperAdapter),reinterpret_cast<void**>(&originalRangeHelper)) ||
        !context->InstallInlineHook(0x2d6520,kSingleEntry,static_cast<std::uint32_t>(sizeof(kSingleEntry)),reinterpret_cast<void*>(&SingleAdapter),reinterpret_cast<void**>(&originalSingle)) ||
        !context->InstallInlineHook(0x2dc4b0,kPropertiesEntry,static_cast<std::uint32_t>(sizeof(kPropertiesEntry)),reinterpret_cast<void*>(&PropertiesAdapter),reinterpret_cast<void**>(&originalProperties))) {
        context->LogError("Item Roll Ranges: inline hook installation failed; keeping adapters inactive.");
        Restore();
        return false;
    }
    alwaysEnabled.store(alwaysConfigured.load(std::memory_order_acquire));
    if(!InstallAlways(base,game,context))
        context->LogWarn("Item Roll Ranges: always-show query admission failed; ordinary hold mode retained.");
    active.store(true, std::memory_order_release);
    context->LogInfo(propertySourcesReady.load()?"Item Roll Ranges: active linked-property/runeword source model admitted.":"Item Roll Ranges: active linked-property/runeword source model unavailable.");
    context->LogInfo(alwaysReady.load() && alwaysEnabled.load()?"Item Roll Ranges display mode: always show ranges.":"Item Roll Ranges display mode: native Ctrl/controller hold.");
    context->LogInfo("Item Roll Ranges 1.4.0+rev.0 by PyreFly: Ctrl / RT(R2), or QOL range override; inventory, stash, Cube and vendor only. Actual values, native ranges, named P/S tiers and guarded stacked-damage details. Unsupported or ambiguous provenance is omitted.");
    return true;
}
}

#include <D2RLSettings/settings.h>
namespace {
constexpr D2RLSettings::DropdownChoice kRollRangeChoices[] {
    { "Hold Ctrl / RT", "false" },
    { "Always Show", "true" },
};
D2RLSettings::Dropdown alwaysShowSetting;
void OnAlwaysShowSettingChanged(int32_t selectedIndex) noexcept {
    const bool value = (selectedIndex == 1);
    alwaysConfigured.store(value,std::memory_order_release);
    alwaysEnabled.store(value,std::memory_order_release);
    if(contributionContext)
        contributionContext->LogInfo(value?"AlwaysShowRolls: ON (saved).":"AlwaysShowRolls: OFF (saved).");
}
void SyncAlwaysShowSetting(bool value) noexcept {
    (void)alwaysShowSetting.ReloadFromConfig(false);
    alwaysShowSetting.SetValue(value ? 1 : 0,false,false);
}
}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
    static const D2RL::PluginInfo info{sizeof(D2RL::PluginInfo), D2RL_PLUGIN_ABI_VERSION,
        "item-roll-ranges", "Item Roll Ranges", "1.4.0+rev.0", "PyreFly",
        "Hold Ctrl or RT/R2 (R1/RB with Controller QOL) for native item stat ranges in item-management screens.",
        D2RL::PluginFlags::Client | D2RL::PluginFlags::NativeHooks, {}};
    return &info;
}
D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
    if (!context || !context->GetApi() || loaded.exchange(true)) return false;
    LoadDisplaySettings(context);
    if (Install(context)) {
        if (alwaysReady.load()) {
            alwaysShowSetting.Register(context, {
                .key          = "always_show_ranges",
                .label        = "Item Roll Ranges",
                .tooltip      = "Choose whether item stat roll ranges and affix tiers are shown while holding Ctrl / RT(R2) or always.",
                .section      = D2RLSettings::Section::Ui,
                .choices      = kRollRangeChoices,
                .choiceCount  = 2,
                .defaultValue = 0,
                .onChanged    = OnAlwaysShowSettingChanged,
                .tomlSection  = "display",
            });
            alwaysShowSetting.SetValue(alwaysConfigured.load(std::memory_order_acquire) ? 1 : 0, false, false);
        }
        try {
            if(!rollCommands.Start(context) || !rollCommands.Register("alwaysshowrolls",RollChatCommand,nullptr,"Toggle always-show rolls; on, off, status."))
                context->LogWarn("Item Roll Ranges: /AlwaysShowRolls registration unavailable; config still applies.");
        }catch(...){context->LogWarn("Item Roll Ranges: chat registration failed; config still applies.");}
        return true;
    }
    loaded.store(false);
    context->LogError("Item Roll Ranges: unsupported/unavailable provider or slot conflict; adapters not activated. See NATIVE-CONTRACT.md.");
    return false;
}
D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept { alwaysShowSetting.Shutdown(); rollCommands.Stop(); alwaysEnabled.store(false); Restore(); loaded.store(false); }

