#include <D2RLPlugin/api.h>
#include <windows.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "aim_policy.h"
#include "aim_config.h"
#include "snap_policy.h"
#include "native_profile.h"
#include "native_input_profile.h"
#include "coexistence_policy.h"
#include "cast_observer_policy.h"
#include "skill_toggle.h"
#include "skill_discovery.h"
#include "tree_layout.h"
#include "tree_layout_profile.h"
#include "general_skill_profile.h"
#include "filter_focus_signatures.h"
#include "controller_input.h"
#include "physical_input.h"
#include "core_compatibility.h"
#include "controller_aim.h"
#include "live_settings.h"
#include "materials_signatures.h"
#include "portal_priority.h"

namespace {
using LookupFn = void(__fastcall*)(void*,void*,bool,float*,float*) noexcept;
using UnitTestFn = bool(__fastcall*)(void*,void*,void*) noexcept;
using PointScoreFn = float(__fastcall*)(void*,void*,const float*,int,int) noexcept;
using CastFn = int(__fastcall*)(void*,void*,unsigned,unsigned,unsigned,void*) noexcept;
using GetObjectFn = void*(__fastcall*)();
using ReadAimFn = void(__fastcall*)(void*,void*,float*,float*);
using ActiveSkillFn = int(__fastcall*)(void*,unsigned);
using GetPlayerFn = void*(__fastcall*)(unsigned);
using AxisFn = void*(__fastcall*)(void*,Aim::Point*,unsigned);
using SelectedFn = void*(__fastcall*)(void*,int) noexcept;

using InGameFn = bool(__cdecl*)() noexcept;

const D2RL::PluginContext* ctx{};
const D2RL::OverlayService* overlay{};
const D2RL::ThreadService* threads{};
InGameFn inGame{};
LookupFn originalLookup{};
UnitTestFn originalUnitTest{};
PointScoreFn originalPointScore{};
CastFn originalCast{};
SelectedFn originalSelected{};
std::atomic<unsigned> selectedSuppressionCount{};
std::atomic<unsigned> nativeUnitSelectionReports{}, nativeUnitCandidateReports{};
std::atomic<bool> ready{}, installed{}, enabled{false}, inSession{}, queued{}, reverseY{};
std::atomic<bool> installAttempted{};
std::atomic<float> requestedDistance{Aim::DefaultDistance};
std::atomic<unsigned> lookupCount{}, scoringCount{}, castCount{};
std::atomic<int> previewSkill{-1};
std::atomic<bool> manualAim{false};
std::atomic<bool> requireStickRelease{false};
Aim::LiveSkills skillSettings{}; // Immutable baseline plus atomic per-skill UI overrides.
std::atomic<bool> castObserverInstalled{false};
std::atomic<unsigned> controllerPlayerId{};
std::atomic<std::uint64_t> controllerTick{};
std::atomic<bool> rendererAdmitted{};
std::atomic<bool> clipCorrectionAdmitted{};
std::atomic<bool> uiModeAdmitted{};
std::atomic<unsigned> overlayReports{};
std::atomic<unsigned> projectionReports{}, lastProjectionStatus{99};
SRWLOCK stateLock=SRWLOCK_INIT;
Aim::Point retainedOffset{};
bool retainedOffsetValid{};
Aim::CursorMotion cursorMotion{};
Aim::MotionSettings motionSettings{}; // immutable after plugin load
std::atomic<std::shared_ptr<const Aim::MotionSettings>> reloadedMotion{};
bool startupConfigured{};
Aim::MotionSettings ReadMotionSettings() noexcept {
    const auto settings=reloadedMotion.load();return settings?*settings:motionSettings;
}
Aim::SnapBook snapBook{}; // under stateLock
bool whirlLockActive{}; // same lock; cannot inherit another skill's retained target

struct View {
    bool valid{}, target{}, projectionValid{};
    int skill{-1}, activeSkill{-1};
    unsigned playerId{}, targetId{}, projectionStatus{},readStage{};
    float axis{}, distance{Aim::DefaultDistance};
    Aim::Point player{}, facing{}, center{}, destination{}, targetPosition{}, stick{};
    Aim::Projection projection{};
    std::uint64_t tick{}, targetTick{}, projectionTick{};
    Aim::SnapDiagnostics snapDiagnostics{};
};
View published{}, lastLookup{};
struct CastMarker { bool valid{}; unsigned playerId{}; Aim::Point position{}; std::uint64_t tick{}; };
CastMarker lastCastMarker{};
std::atomic<unsigned> candidateCount{}, previewCandidateReports{};
std::atomic<unsigned> activeSnapTraceReports{}, idleSnapTraceReports{};
struct CandidateTrace { bool active{}; unsigned calls{}; float nativeScore{-1}, returnedScore{-1}; Aim::TargetCategoryObservation categories{}; int category{-1}; };
thread_local CandidateTrace candidateTrace{};
struct PendingTeleport {
    bool active{};
    unsigned sequence{}, playerId{};
    Aim::Point start{}, requested{};
    std::uint64_t tick{};
};
PendingTeleport pending{};
float observedDisplacement{-1};
std::atomic<std::uint64_t> lastUiTick{};
std::atomic<std::uint64_t> frameCallbacks{},lastGroundDraw{};
struct ScoringWindow { bool active{}, candidate{}; void* player{}; Aim::Point center{}; bool nativeUnits{}; };
thread_local ScoringWindow scoringWindow{};

template<class T> T NativeFunction(std::uintptr_t rva) noexcept {
    return reinterpret_cast<T>(ctx->exeBase+rva);
}
template<class T> T Field(const void* object,std::size_t offset) noexcept {
    T value{};
    std::memcpy(&value,static_cast<const unsigned char*>(object)+offset,sizeof(value));
    return value;
}
bool Foreground() noexcept {
    DWORD process{};
    GetWindowThreadProcessId(GetForegroundWindow(),&process);
    return process==GetCurrentProcessId();
}
bool BlockingPanelOpen() noexcept {
    if(!uiModeAdmitted.load(std::memory_order_relaxed) || !ctx || !ctx->exeBase) return false;
    const auto testMode=NativeFunction<bool(__fastcall*)(int)>(0xce500);
    // Suppress aim preview and reticle while fullscreen controller item panels are open
    // (Stash 0x18, Cube 0x19, Inventory 0x01, Vendor 0x0B) so right-stick menu actions
    // such as Stash Search dropdown scrolling never move or render the aim reticle.
    return testMode(0x18) || testMode(0x19) || testMode(0x01) || testMode(0x0b);
}
// All native calls are on their natural caller or the SDK UI thread. No unit
// pointer is published to the render callback or retained between frames.
bool ReadView(void* expectedPlayer, View& result, bool allowPreview=false) noexcept {
    const auto settings=ReadMotionSettings();
    result.readStage=1;
    if (!installed.load() || !enabled.load() || !inSession.load() || !inGame || !inGame() || !Foreground()) return false;
    __try {
        result.readStage=2;
        const auto index=NativeFunction<unsigned(__fastcall*)()>(Native::IndexRva)();
        if(index>=8 || !NativeFunction<bool(__fastcall*)()>(Native::ControllerModeRva)()) return false;
        if(BlockingPanelOpen()) {
            manualAim.store(false);
            requireStickRelease.store(true);
            return false;
        }
        result.readStage=3;
        void* const player=NativeFunction<GetPlayerFn>(Native::LocalPlayerRva)(index);
        if(!player || (expectedPlayer && player!=expectedPlayer) || Field<unsigned>(player,0)!=0) return false;
        controllerPlayerId.store(Field<unsigned>(player,8)); controllerTick.store(GetTickCount64());
        result.readStage=4;
        void* const aim=NativeFunction<GetObjectFn>(Native::GetAimRva)();
        if(!aim) return false;
        int skill=NativeFunction<ActiveSkillFn>(Native::ActiveSkillRva)(aim,index);
        // This is an observed native request, before any preview fallback. It
        // also confirms saved discovered skills on remote clients without a
        // local game scheduler or a compulsory visit to the skill tree.
        skillSettings.Confirm(skill);
        result.activeSkill=skill;
        result.readStage=5;
        // Active skill is -1 after release. UI-only distance adjustment may
        // retain the last test skill. Passive candidate observation may also use
        // it, but native scoring overrides and Lookup still require an active skill.
        if(Aim::ReleaseForSkill(skill,skillSettings)) {
            manualAim.store(false); previewSkill.store(-1);
            requireStickRelease.store(true);
            AcquireSRWLockExclusive(&stateLock);
            snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={};
            ReleaseSRWLockExclusive(&stateLock);
            return false;
        }
        if(skill==-1 && allowPreview) {
            skill=previewSkill.load();
            if(skill==-1) { // UI input bootstrap, never a cast authorization.
                for(const auto& entry:skillSettings.baseline.entries) if(skillSettings.Enabled(entry.id)) { skill=entry.id; break; }
            }
        }
        result.readStage=6;
        if(!skillSettings.Enabled(skill)) return false;
        if(result.activeSkill>=0) previewSkill.store(skill);
        result.skill=skill;
        result.readStage=7;
        result.playerId=Field<unsigned>(player,8);
        NativeFunction<ReadAimFn>(Native::ReadAimRva)(aim,player,&result.player.x,&result.facing.x);
        Aim::Point offset{};
        bool haveOffset{};
        AcquireSRWLockShared(&stateLock);
        offset=retainedOffset; haveOffset=retainedOffsetValid;
        ReleaseSRWLockShared(&stateLock);
        if(!haveOffset) {
            Aim::Point initial{};
            if(!Aim::Center(result.player,result.facing,Aim::DefaultDistance,initial)) return false;
            offset={initial.x-result.player.x,initial.y-result.player.y};
            AcquireSRWLockExclusive(&stateLock);
            if(!retainedOffsetValid) { retainedOffset=offset; retainedOffsetValid=true; }
            offset=retainedOffset;
            ReleaseSRWLockExclusive(&stateLock);
        }
        result.center={result.player.x+offset.x,result.player.y+offset.y};
        result.distance=std::hypot(offset.x,offset.y);
        if(!Aim::ValidWorld(result.center)) return false;
        result.readStage=8;
        Aim::Point axis{};
        void* const input=NativeFunction<GetObjectFn>(Native::InputRva)();
        if(!input) return false;
        NativeFunction<AxisFn>(Native::SecondaryAxisRva)(input,&axis,index);
        if(!Aim::Finite(axis) || std::abs(axis.x)>1.05f || std::abs(axis.y)>1.05f) return false;
        result.axis=axis.y;
        result.stick=axis;
        const bool deliberate=Aim::DeliberateStick(axis,settings.deadzone);
        if(!deliberate) requireStickRelease.store(false);
        if(deliberate && !requireStickRelease.load()) manualAim.store(true);
        result.readStage=9;
        if(!allowPreview && !manualAim.load()) return false;
        result.destination=result.center;
        result.tick=GetTickCount64();
        result.valid=true;
        result.readStage=10;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {result.readStage=11;return false;}
}

bool ReadMonster(void* unit, Aim::Point& position, unsigned& id) noexcept {
    __try {
        if(!unit || Field<unsigned>(unit,0)!=1) return false;
        const auto path=Field<const unsigned char*>(unit,0x38);
        if(!path) return false;
        // Native LookupSkillTarget uses the same 16.16 dynamic-path values.
        position={static_cast<float>(Field<unsigned>(path,0))/65536.0f,
            static_cast<float>(Field<unsigned>(path,4))/65536.0f};
        id=Field<unsigned>(unit,8);
        return Aim::ValidWorld(position);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ReadTargetIdentity(void* unit,unsigned& type,unsigned& id) noexcept {
    __try {
        if(!unit) return false;
        type=Field<unsigned>(unit,0); id=Field<unsigned>(unit,8);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Called with stateLock held. Facing and native selected-target caches are not
// inputs: normal turn-to-cast cannot move the cursor or re-rank the same point.
void ResolveSelection(View& view,bool allowPreview=false) noexcept {
    const auto settings=ReadMotionSettings();
    // Telekinesis retains the game's selected unit. The monster-only coordinate
    // book must neither replace it nor display a different target as its lock.
    if(Aim::UsesNativeUnitTarget(view.skill)) { whirlLockActive=false; return; }
    const bool groundPreview=allowPreview && view.activeSkill==-1 && skillSettings.Enabled(view.skill) && !skillSettings.Snaps(view.skill);
    if(!manualAim.load() || !settings.snapping || (!skillSettings.Snaps(view.skill) && !groundPreview)) { whirlLockActive=false; return; }
    const bool whirl=view.skill==Aim::Whirlwind;
    if(whirl && (!whirlLockActive || std::hypot(view.stick.x,view.stick.y)>settings.deadzone)) snapBook.retained={};
    whirlLockActive=whirl;
    const auto chosen=snapBook.Choose(view.playerId,view.center,view.player,view.tick,&view.snapDiagnostics,settings.snapRadius,settings.switchAdvantage,whirl);
    if(chosen.valid) {
        Aim::Point endpoint=chosen.position;
        if(!whirl && view.activeSkill==view.skill && skillSettings.Snaps(view.skill))
            endpoint=chosen.motion.Destination(view.player,chosen.position,view.tick,skillSettings.LeadMillisecondsPerTile(view.skill),
                skillSettings.LeadMaxMilliseconds(view.skill),skillSettings.LeadMaxTiles(view.skill));
        if(whirl && !Aim::WhirlwindEndpoint(view.player,chosen.position,endpoint,settings.whirlwindPassThrough?settings.whirlwindPassThroughDistance:0)) return;
        view.target=true; view.targetTick=chosen.tick;
        view.targetId=chosen.id; view.destination=endpoint; view.targetPosition=chosen.position;
    }
}

void* __fastcall Selected(void* controller,int skill) noexcept {
    const auto settings=ReadMotionSettings();
    const int previousPreview=settings.verbose?previewSkill.load():-1;
    void* const nativeTarget=originalSelected(controller,skill);
    View view{};
    // Active local controller skill only. Never use idle preview to suppress
    // native interactions, mouse targeting, or another skill's selected unit.
    if(!ReadView(nullptr,view,false)) return nativeTarget;
    if(Aim::UsesNativeUnitTarget(skill) && skill==view.activeSkill) {
        if(settings.verbose) {
            unsigned type{}, id{};
            const bool readable=ReadTargetIdentity(nativeTarget,type,id);
            const auto now=GetTickCount64();
            const std::uint64_t identity=(static_cast<std::uint64_t>(type)<<32)|id;
            static thread_local std::uint64_t lastIdentity{}, lastReport{};
            // Repeated queries in one frame must not consume the whole trace budget.
            if((!lastReport || identity!=lastIdentity || now-lastReport>=1000) && nativeUnitSelectionReports.fetch_add(1)<64) {
                lastIdentity=identity; lastReport=now;
                char message[224];
                std::snprintf(message,sizeof(message),"[QOL/AimUnit] selected skill=%d previousPreview=%d present=%u readable=%u type=%u id=%u; native unit route retained.",
                    skill,previousPreview,nativeTarget!=nullptr,readable,type,id);
                ctx->LogInfo(message);
            }
        }
        return nativeTarget;
    }
    if(!Aim::CoordinateRoute(manualAim.load(),skill,view.activeSkill,skillSettings)) return nativeTarget;
    if(settings.verbose && nativeTarget) {
        const auto count=selectedSuppressionCount.fetch_add(1)+1;
        if(count<=32) {
            char message[160];
            std::snprintf(message,sizeof(message),"[QOL/Aim] coordinate route #%u skill=%d: native selected unit suppressed; Lookup supplies cursor/snap coordinates.",count,skill);
            ctx->LogInfo(message);
        }
    }
    return nullptr;
}

void __fastcall Lookup(void* controller,void* player,bool adjust,float* x,float* y) noexcept {
    const auto settings=ReadMotionSettings();
    originalLookup(controller,player,adjust,x,y);
    View view{};
    if(!x || !y || !ReadView(player,view)) return;
    previewSkill.store(view.skill);
    // Native Lookup already consumed the selected unit; preserve its output as
    // well as Selected's identity for item/object operations.
    if(Aim::UsesNativeUnitTarget(view.skill)) return;
    View preview{};
    AcquireSRWLockExclusive(&stateLock);
    if(settings.verbose) preview=published;
    ResolveSelection(view);
    lastLookup=view;
    ReleaseSRWLockExclusive(&stateLock);
    __try { *x=view.destination.x; *y=view.destination.y; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return; }
    if(settings.verbose) {
        const auto count=lookupCount.fetch_add(1)+1;
        if(count<=128) {
            char trace[320];
            std::snprintf(trace,sizeof(trace),"[QOL/AimTrace] lookup=%u skill=%d previewSkill=%d previewActive=%d previewId=%u previewAge=%llu chosenId=%u player=(%.2f,%.2f) facing=(%.3f,%.3f).",
                count,view.skill,preview.skill,preview.activeSkill,preview.targetId,
                static_cast<unsigned long long>(preview.valid && view.tick>=preview.tick?view.tick-preview.tick:999999),
                view.targetId,view.player.x,view.player.y,view.facing.x,view.facing.y);
            ctx->LogInfo(trace);
            char message[256];
            std::snprintf(message,sizeof(message),"[QOL/Aim] lookup #%u skill=%d range=%.2f center=(%.2f,%.2f) destination=(%.2f,%.2f) target=%s id=%u.",
                count,view.skill,view.distance,view.center.x,view.center.y,view.destination.x,view.destination.y,view.target?"monster":"ground",view.targetId);
            ctx->LogInfo(message);
            if(view.target && view.skill!=Aim::Whirlwind && skillSettings.LeadMillisecondsPerTile(view.skill) &&
                Aim::DistanceSquared(view.destination,view.targetPosition)>0.0001f) {
                char lead[320];
                std::snprintf(lead,sizeof(lead),"[QOL/AimLead] skill=%d id=%u travelMsPerTile=%u capMs=%u capTiles=%u target=(%.2f,%.2f) cast=(%.2f,%.2f) lead=%.2f.",
                    view.skill,view.targetId,skillSettings.LeadMillisecondsPerTile(view.skill),skillSettings.LeadMaxMilliseconds(view.skill),skillSettings.LeadMaxTiles(view.skill),view.targetPosition.x,view.targetPosition.y,
                    view.destination.x,view.destination.y,std::sqrt(Aim::DistanceSquared(view.destination,view.targetPosition)));
                ctx->LogInfo(lead);
            }
            if(skillSettings.Snaps(view.skill)) {
                const auto& d=view.snapDiagnostics;
                char detail[280];
                std::snprintf(detail,sizeof(detail),"[QOL/Aim] snap decision lookup=%u fresh=%u expired=%u outsideCircle=%u outsideRange=%u lastRejected=%u rejectedAge=%llu targetAge=%llu centerDistance=%.2f.",
                    count,d.fresh,d.expired,d.outsideCircle,d.outsideRange,d.rejectedId,
                    static_cast<unsigned long long>(d.rejectedTick && view.tick>=d.rejectedTick?view.tick-d.rejectedTick:999999),
                    static_cast<unsigned long long>(view.target && view.tick>=view.targetTick?view.tick-view.targetTick:999999),
                    view.target?std::sqrt(Aim::DistanceSquared(view.center,view.destination)):-1.0f);
                ctx->LogInfo(detail);
            }
        }
    }
    AcquireSRWLockExclusive(&stateLock);
    // Keep the UI-thread projection if it is still recent.
    if(Aim::Fresh(view.tick,published.tick,150)) {
        view.projection=published.projection; view.projectionValid=published.projectionValid;
        view.projectionTick=published.projectionTick;
    }
    published=view;
    ReleaseSRWLockExclusive(&stateLock);
}

bool __fastcall UnitTest(void* controller,void* player,void* candidate) noexcept {
    const auto settings=ReadMotionSettings();
    const ScoringWindow previous=scoringWindow;
    scoringWindow={};
    View view{};
    Aim::Point position{}; unsigned id{};
    const bool haveView=ReadView(player,view,true);
    const auto mode=haveView && manualAim.load() && settings.snapping?
        (skillSettings.Snaps(view.activeSkill)?Aim::ObservationMode::MeteorCircle:
        (view.activeSkill==-1?Aim::ObservationMode::MeteorPreviewCircle:Aim::ObservationMode::None)):Aim::ObservationMode::None;
    unsigned unitType{}, unitId{};
    const bool nativeUnit=haveView && settings.snapping &&
        ReadTargetIdentity(candidate,unitType,unitId) &&
        Aim::NativeUnitScoring(manualAim.load(),view.activeSkill,view.skill,unitType,skillSettings);
    const bool observe=mode!=Aim::ObservationMode::None && !Aim::UsesNativeUnitTarget(view.skill) && ReadMonster(candidate,position,id);
    // Acquire around the armed reticle before Lookup needs the first target.
    // Natural enumeration still validates candidates; idle monster ranking is
    // changed deliberately. Active ground/disabled skills do not inherit it.
    if(observe && Aim::OverrideScoring(manualAim.load(),view.activeSkill,skillSettings,view.skill)) {
        Aim::Point scoringCenter=view.center;
        // Retain only the same freshly observed enemy, not every nearby unit.
        AcquireSRWLockShared(&stateLock);
        const auto held=snapBook.retained;
        const bool whirlHeld=whirlLockActive;
        ReleaseSRWLockShared(&stateLock);
        if(whirlHeld && view.skill==Aim::Whirlwind && std::hypot(view.stick.x,view.stick.y)<=settings.deadzone &&
            held.valid && held.playerId==view.playerId && held.id==id &&
            Aim::Fresh(view.tick,held.tick,Aim::SnapBook::Lifetime) &&
            Aim::DistanceSquared(view.player,position)<=Aim::MaximumDistance*Aim::MaximumDistance)
            scoringCenter=position;
        scoringWindow={true,true,player,scoringCenter};
    }
    // Reuse the naturally enumerated candidate's native position and category.
    // The original UnitTest and Selected retain skill/category eligibility and
    // final unit identity; no object pointer enters the monster snap cache.
    if(nativeUnit) scoringWindow={true,true,player,view.center,true};
    const auto previousTrace=candidateTrace;
    candidateTrace={observe || nativeUnit,0,-1,-1};
    const bool result=originalUnitTest(controller,player,candidate);
    const auto trace=candidateTrace;
    candidateTrace=previousTrace;
    scoringWindow=previous;
    if(settings.verbose && nativeUnit && trace.calls && trace.returnedScore>=0 && nativeUnitCandidateReports.fetch_add(1)<64) {
        char message[224];
        std::snprintf(message,sizeof(message),"[QOL/AimUnit] candidate active=%d preview=%d type=%u id=%u nativeResult=%u scoreCalls=%u native=%.3f returned=%.3f.",
            view.activeSkill,view.skill,unitType,unitId,result,trace.calls,trace.nativeScore,trace.returnedScore);
        ctx->LogInfo(message);
    }
    if(observe) {
        unsigned currentId{};
        const bool stillReadable=ReadMonster(candidate,position,currentId) && currentId==id;
        const bool eligible=result && stillReadable && trace.categories.EnemyOnly();
        AcquireSRWLockExclusive(&stateLock);
        snapBook.Observe(view.playerId,id,position,GetTickCount64(),eligible);
        ReleaseSRWLockExclusive(&stateLock);
        if(settings.verbose) {
            const auto count=candidateCount.fetch_add(1)+1;
            const bool previewNear=mode==Aim::ObservationMode::MeteorPreviewCircle && Aim::Score(view.center,position,settings.snapRadius)>=0;
            auto& traceReports=view.activeSkill>=0?activeSnapTraceReports:idleSnapTraceReports;
            if(Aim::Score(view.center,position,settings.snapRadius)>=0 && traceReports.fetch_add(1)<128) {
                const float facingDot=(position.x-view.player.x)*view.facing.x+(position.y-view.player.y)*view.facing.y;
                char detail[384];
                std::snprintf(detail,sizeof(detail),"[QOL/AimTrace] candidate=%u active=%d previewSkill=%d override=%u eligible=%u scoreCalls=%u category=%d native=%.3f returned=%.3f facingDot=%.3f centerDistance=%.2f tick=%llu.",
                    id,view.activeSkill,view.skill,Aim::OverrideScoring(manualAim.load(),view.activeSkill,skillSettings,view.skill),eligible,
                    trace.calls,trace.category,trace.nativeScore,trace.returnedScore,facingDot,
                    std::sqrt(Aim::DistanceSquared(view.center,position)),static_cast<unsigned long long>(view.tick));
                ctx->LogInfo(detail);
            }
            const bool reportPreview=previewNear && previewCandidateReports.fetch_add(1)<24;
            if(reportPreview || (count<=64 && (eligible || count<=8))) {
                char message[192];
                std::snprintf(message,sizeof(message),"[QOL/Aim] candidate #%u id=%u eligible=%u source=%s center=(%.2f,%.2f) position=(%.2f,%.2f).",
                    count,id,eligible,mode==Aim::ObservationMode::MeteorPreviewCircle?"preview-circle":"active-snap",view.center.x,view.center.y,position.x,position.y);
                ctx->LogInfo(message);
            }
        }
    }
    return result;
}

float __fastcall PointScore(void* controller,void* player,const float* position,int category,int profile) noexcept {
    const auto settings=ReadMotionSettings();
    const float nativeScore=originalPointScore(controller,player,position,category,profile);
    if(candidateTrace.active) {
        // Category observation is functional: preserve the NPC/snap-cache gate
        // even when all diagnostic counters and score copies are disabled.
        candidateTrace.categories.Observe(category);
        if(settings.verbose) {
            ++candidateTrace.calls; candidateTrace.nativeScore=nativeScore; candidateTrace.returnedScore=nativeScore;
            candidateTrace.category=category;
        }
    }
    if(!installed.load() || !enabled.load() || !inSession.load() || !manualAim.load() || !scoringWindow.active || scoringWindow.player!=player) return nativeScore;
    // Keep NPC/friendly/dead/unknown categories on native geometry, including
    // idle preview after casting. Objects/items are allowed only for native-unit
    // Telekinesis preparation, and never enter the enemy snap cache.
    if(!Aim::ReticleScoringCategory(category,scoringWindow.nativeUnits)) return nativeScore;
    // Replace geometry only inside admitted native candidate enumeration. Native
    // visibility, hostility/category and skill validation still execute.
    float score=-1;
    __try {
        if(scoringWindow.candidate && position) score=Aim::Score(scoringWindow.center,{position[0],position[1]},settings.snapRadius);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return nativeScore; }
    if(settings.verbose && candidateTrace.active) candidateTrace.returnedScore=score;
    if(settings.verbose) {
        const auto count=scoringCount.fetch_add(1)+1;
        if(count<=8) {
            char message[160];
            std::snprintf(message,sizeof(message),"[QOL/Aim] Aim circle score #%u category=%d profile=%d native=%.3f circle=%.3f.",count,category,profile,nativeScore,score);
            ctx->LogInfo(message);
        }
    }
    return score;
}

bool CaptureCast(void* player,void* selectedSkill,unsigned x,unsigned y,int& skill,PendingTeleport& sample) noexcept {
    __try {
        const void* record=selectedSkill?Field<const void*>(selectedSkill,0):nullptr;
        if(!record || !player) return false;
        skill=Field<unsigned short>(record,0);
        // Cast's source/thread is not classified. Match a recent copied local
        // controller observation; never call UI/controller getters from Cast.
        if(!inSession.load() || Field<unsigned>(player,0)!=0 ||
            Field<unsigned>(player,8)!=controllerPlayerId.load() ||
            !Aim::Fresh(GetTickCount64(),controllerTick.load(),250)) return false;
        if(!skillSettings.Enabled(skill)) {
            manualAim.store(false); previewSkill.store(-1);
            requireStickRelease.store(true);
            AcquireSRWLockExclusive(&stateLock);
            snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={};
            ReleaseSRWLockExclusive(&stateLock);
            return false;
        }
        if(!manualAim.load()) return false;
        const auto path=Field<const unsigned char*>(player,0x38);
        if(!path || x>65534 || y>65534 || !x || !y) return false;
        sample.playerId=Field<unsigned>(player,8);
        sample.start={static_cast<float>(Field<unsigned short>(path,2)),static_cast<float>(Field<unsigned short>(path,6))};
        sample.requested={static_cast<float>(x),static_cast<float>(y)};
        sample.tick=GetTickCount64();
        sample.active=skill==Aim::Teleport;
        return Aim::ValidWorld(sample.start);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int __fastcall Cast(void* game,void* player,unsigned x,unsigned y,unsigned flag,void* selectedSkill) noexcept {
    const auto settings=ReadMotionSettings();
    PendingTeleport sample{};
    int skill{};
    const bool observed=installed.load() && enabled.load() && castObserverInstalled.load() && CaptureCast(player,selectedSkill,x,y,skill,sample);
    // Pass-through observer: never rewrites packets, coordinates or server rules.
    const int result=originalCast(game,player,x,y,flag,selectedSkill);
    if(observed) {
        sample.sequence=settings.verbose?castCount.fetch_add(1)+1:0;
        if(settings.verbose && sample.sequence<=128) {
            char message[224];
            std::snprintf(message,sizeof(message),"[QOL/Aim] cast #%u skill=%d start=(%.0f,%.0f) request=(%u,%u) distance=%.2f result=%d (source unclassified).",
                sample.sequence,skill,sample.start.x,sample.start.y,x,y,std::sqrt(Aim::DistanceSquared(sample.start,sample.requested)),result);
            ctx->LogInfo(message);
        }
        View lookup{};
        AcquireSRWLockShared(&stateLock); lookup=lastLookup; ReleaseSRWLockShared(&stateLock);
        if(lookup.valid && lookup.playerId==sample.playerId && lookup.skill==skill && Aim::Fresh(sample.tick,lookup.tick,200)) {
            AcquireSRWLockExclusive(&stateLock);
            lastCastMarker={true,sample.playerId,sample.requested,sample.tick};
            ReleaseSRWLockExclusive(&stateLock);
            if(settings.verbose && sample.sequence<=128) {
                char alignment[224];
                std::snprintf(alignment,sizeof(alignment),"[QOL/Aim] recent lookup comparison cast=%u target=%u snapped=%u age=%llu ms coordinateError=%.2f (temporal match, not transaction proof).",
                    sample.sequence,lookup.targetId,lookup.target,static_cast<unsigned long long>(sample.tick-lookup.tick),
                    std::sqrt(Aim::DistanceSquared(sample.requested,lookup.destination)));
                ctx->LogInfo(alignment);
            }
        }
        if(sample.active) {
            AcquireSRWLockExclusive(&stateLock); pending=sample; observedDisplacement=-1; ReleaseSRWLockExclusive(&stateLock);
        }
    }
    return result;
}

// Use the complete native XY wrapper. It owns its collision-result buffer;
// the plugin supplies only the two floats written explicitly by the wrapper.
bool ProbeProjection(View& view,float width,float height) noexcept {
    view.projectionStatus=1;
    if(!rendererAdmitted.load() || width<640 || height<360) return false;
    __try {
        void* renderer=NativeFunction<GetObjectFn>(Native::RendererRva)();
        if(!renderer) return false;
        const float step=std::min(width,height)*0.15f;
        const Aim::Point origin{width*0.5f,height*0.5f};
        const Aim::Point screens[]={origin,{origin.x+step,origin.y},{origin.x,origin.y+step},{origin.x+step,origin.y+step}};
        Aim::Point worlds[4]{};
        for(unsigned i=0;i<4;++i) {
            std::uint64_t packed{}; std::memcpy(&packed,&screens[i],sizeof(packed));
            view.projectionStatus=2;
            if(!NativeFunction<bool(__fastcall*)(void*,float*,float*,std::uint64_t)>(Native::PickWitnessRva)(
                renderer,&worlds[i].x,&worlds[i].y,packed)) return false;
            view.projectionStatus=3;
            if(!Aim::ValidWorld(worlds[i])) return false;
        }
        const Aim::Point predicted{worlds[1].x+worlds[2].x-worlds[0].x,worlds[1].y+worlds[2].y-worlds[0].y};
        view.projectionStatus=4;
        if(Aim::DistanceSquared(predicted,worlds[3])>0.25f || Aim::DistanceSquared(worlds[0],view.player)>400 ||
            Aim::DistanceSquared(worlds[0],worlds[1])<1 || Aim::DistanceSquared(worlds[0],worlds[1])>2500) return false;
        view.projection={origin,worlds[0],worlds[1],worlds[2],step};
        Aim::Point test{};
        const bool valid=view.projection.Project(view.center,test);
        view.projectionStatus=valid?6:5;
        return valid;
    } __except(EXCEPTION_EXECUTE_HANDLER) { view.projectionStatus=7; return false; }
}

std::atomic<int> treeSkill{-1};
std::atomic<std::uint64_t> treeTick{};
std::atomic<std::uint64_t> treeSaveFailureUntil{};
Aim::TreePress treePress{}; // UI thread only.
Aim::TreeSequence treeSequence{};
std::atomic<bool> treeReset{true};
bool treeAdmitted=false;
bool generalTreeAdmitted=false;
struct TreeIcon {int skill{};Aim::ScreenRect rect{};};
struct TreeView {bool valid{},stripValid{};std::uint64_t tick{};Aim::ScreenRect strip{};unsigned count{};std::array<TreeIcon,64> icons{};};
TreeView treePublished{}; // Copied values only, under stateLock.
bool treeLayoutAdmitted=false;
int ReadTreeButtonSkill(unsigned char* node) noexcept {
    const int id=GeneralSkillNative::ReadId(reinterpret_cast<uintptr_t>(node),ctx->exeBase,generalTreeAdmitted,
        [](uintptr_t address) noexcept {return *reinterpret_cast<const uintptr_t*>(address);},
        [](uintptr_t address) noexcept {return *reinterpret_cast<const int*>(address);});
    if(!skillSettings.Contains(id))return -1;
    skillSettings.Confirm(id); // Copied ID from the guarded live tree, also works remotely.
    return id;
}
bool ReadWidgetBounds(unsigned char* node,Aim::ScreenRect& result) noexcept {
    std::array<Aim::LayoutNode,16> chain{};std::array<unsigned char*,16> seen{};unsigned count=0;
    __try {
        while(node && count<chain.size()) {
            for(unsigned i=0;i<count;++i)if(seen[i]==node)return false;
            seen[count]=node;
            const auto r=reinterpret_cast<const int*>(node+0x70);
            chain[count++]={static_cast<float>(r[0]),static_cast<float>(r[1]),static_cast<float>(r[2]),static_cast<float>(r[3]),
                *reinterpret_cast<float*>(node+0x48),*reinterpret_cast<float*>(node+0x4c),*reinterpret_cast<float*>(node+0x80),node[0x52]!=0};
            node=*reinterpret_cast<unsigned char**>(node+0x30);
        }
        return !node && Aim::LayoutBounds({chain.data(),count},result);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void GatherTreeIcons(unsigned char* node,TreeView& result,unsigned depth,unsigned& budget) noexcept {
    if(!node || depth>5 || !budget)return;
    --budget;
    if(!node[0x51])return; // Ancestor visibility is required, not just the icon.
    const auto type=*reinterpret_cast<uintptr_t*>(node)-ctx->exeBase;
    if(type==GeneralSkillNative::ClassButton || type==GeneralSkillNative::GeneralButton) {
        const int id=ReadTreeButtonSkill(node);
        Aim::ScreenRect rect{};
        if(id>0 && result.count<result.icons.size() && ReadWidgetBounds(node,rect))result.icons[result.count++]={id,rect};
        return;
    }
    if(type!=0x1fd82b0 && type!=0x1d82da0 && type!=0x1d72670)return;
    const auto count=*reinterpret_cast<std::uint64_t*>(node+0x60);
    auto children=*reinterpret_cast<unsigned char***>(node+0x58);
    if(count>96 || (count && !children))return;
    for(std::uint64_t i=0;i<count;++i)if(children[i] && *reinterpret_cast<unsigned char**>(children[i]+0x30)==node)GatherTreeIcons(children[i],result,depth+1,budget);
}
bool FindControlStrip(unsigned char* node,Aim::ScreenRect& rect,unsigned depth,unsigned& budget,bool matchLegendFallback=false) noexcept {
    if(!node || depth>6 || !budget)return false;
    --budget;if(!node[0x51])return false;
    const auto vtable=*reinterpret_cast<uintptr_t*>(node);
    if(!matchLegendFallback && vtable==ctx->exeBase+0x1d740c8) {
        auto name=*reinterpret_cast<char**>(node+8);
        if(name && std::memcmp(name,"legendBG",9)==0)return ReadWidgetBounds(node,rect);
    }
    if(matchLegendFallback && vtable==ctx->exeBase+0x1d76550) {
        auto name=*reinterpret_cast<char**>(node+8);
        if(name && std::memcmp(name,"Legend",7)==0)return ReadWidgetBounds(node,rect);
    }
    auto count=*reinterpret_cast<std::uint64_t*>(node+0x60);auto children=*reinterpret_cast<unsigned char***>(node+0x58);
    if(count>128 || (count && !children))return false;
    for(std::uint64_t i=0;i<count;++i)if(children[i] && *reinterpret_cast<unsigned char**>(children[i]+0x30)==node && FindControlStrip(children[i],rect,depth+1,budget,matchLegendFallback))return true;
    return false;
}
unsigned char* FindControllerOverlayNode(unsigned char* node,unsigned depth,unsigned& budget) noexcept {
    if(!node || depth>2 || !budget)return nullptr;
    --budget;if(!node[0x51])return nullptr;
    auto name=*reinterpret_cast<char**>(node+8);
    if(name && std::memcmp(name,"ControllerOverlay",18)==0)return node;
    auto count=*reinterpret_cast<std::uint64_t*>(node+0x60);auto children=*reinterpret_cast<unsigned char***>(node+0x58);
    if(count>128 || (count && !children))return nullptr;
    for(std::uint64_t i=0;i<count;++i) {
        if(!children[i] || *reinterpret_cast<unsigned char**>(children[i]+0x30)!=node)continue;
        if(auto found=FindControllerOverlayNode(children[i],depth+1,budget))return found;
    }
    return nullptr;
}
TreeView ReadTreeLayout(std::uint64_t now) noexcept {
    TreeView result{};
    if(!treeAdmitted || !treeLayoutAdmitted || !inGame || !inGame() || !Foreground() || !ControllerQoL::IsControllerUiActive())return result;
    __try {
        auto manager=*reinterpret_cast<unsigned char**>(ctx->exeBase+0x3440170);if(!manager)return result;
        auto focus=*reinterpret_cast<unsigned char**>(manager+0xd0);if(!focus)return result;
        auto root=*reinterpret_cast<unsigned char**>(focus+0x188);
        if(!root || !root[0x51] || *reinterpret_cast<uintptr_t*>(root)!=ctx->exeBase+0x1fd82b0)return result;
        unsigned budget=256;GatherTreeIcons(root,result,0,budget);
        unsigned overlayBudget=256;
        if(auto controllerOverlay=FindControllerOverlayNode(manager,0,overlayBudget)) {
            budget=256;result.stripValid=FindControlStrip(controllerOverlay,result.strip,0,budget,false);
            if(!result.stripValid) {
                budget=256;result.stripValid=FindControlStrip(controllerOverlay,result.strip,0,budget,true);
            }
        }
        if(!result.stripValid) {
            budget=2048;result.stripValid=FindControlStrip(manager,result.strip,0,budget,false);
        }
        result.valid=true;result.tick=now;
    } __except(EXCEPTION_EXECUTE_HANDLER){result={};}
    return result;
}
int FocusedTreeSkill() noexcept {
    if(!treeAdmitted || !inGame || !inGame() || !Foreground() || !ControllerQoL::IsControllerUiActive()) return -1;
    __try {
        auto manager=*reinterpret_cast<unsigned char**>(ctx->exeBase+0x3440170);
        if(!manager)return -1;
        auto focus=*reinterpret_cast<unsigned char**>(manager+0xd0);
        if(!focus)return -1;
        auto widget=*reinterpret_cast<unsigned char**>(focus+0x190);
        auto root=*reinterpret_cast<unsigned char**>(focus+0x188);
        if(!widget || !root || !widget[0x51] || !root[0x51] ||
           *reinterpret_cast<uintptr_t*>(root)!=ctx->exeBase+0x1fd82b0)return -1;
        auto ancestor=widget;
        bool belongs=false;
        for(unsigned n=0;n<8 && ancestor;++n) {
            if(!ancestor[0x51])return -1;
            if(ancestor==root){belongs=true;break;}
            if(ancestor!=widget) {
                const auto type=*reinterpret_cast<uintptr_t*>(ancestor)-ctx->exeBase;
                if(type!=0x1d82da0 && type!=0x1d72670)return -1;
            }
            ancestor=*reinterpret_cast<unsigned char**>(ancestor+0x30);
        }
        if(!belongs)return -1;
        return ReadTreeButtonSkill(widget);
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
void SkillTreeTick(std::uint64_t now) noexcept {
    const auto settings=ReadMotionSettings();
    if(treeReset.exchange(false)){treePress={};treeSequence={};}
    const int id=FocusedTreeSkill();
    treeSkill.store(id);treeTick.store(now);
    const auto tree=ReadTreeLayout(now);
    AcquireSRWLockExclusive(&stateLock);treePublished=tree;ReleaseSRWLockExclusive(&stateLock);
    const auto input=ControllerQoL::ReadControllerInput();
    const bool valid=settings.skillTreeToggle && skillSettings.CanToggle(id);
    std::uint64_t sequence{};
    const bool pressed=ControllerQoL::NativeRightStickPresses(sequence)?treeSequence.Update(sequence,valid):
        treePress.Update(valid,(input.buttons&0x80)!=0,input.valid);
    if(!pressed)return;
    try {
        const bool value=!skillSettings.Enabled(id);
        // No runtime change unless the preserved document is successfully saved.
        const bool saved=QolSkillDiscovery::Save(id,value);
        if(!saved) {
            treeSaveFailureUntil.store(now+3000);
            ctx->LogWarn("[QOL/Aim] Skill-tree toggle could not save configuration; setting unchanged.");return;
        }
        AcquireSRWLockExclusive(&stateLock);
        snapBook={};whirlLockActive=false;lastLookup={};lastCastMarker={};
        ReleaseSRWLockExclusive(&stateLock);
        if(!value && previewSkill.load()==id)previewSkill.store(-1);
        if(settings.verbose) {
            char message[192];std::snprintf(message,sizeof(message),"[QOL/Aim] Skill-tree R3: skill=%d aim=%s; saved numeric configuration.",id,value?"ON":"OFF");ctx->LogInfo(message);
        }
    } catch(...) {treeSaveFailureUntil.store(now+3000);ctx->LogWarn("[QOL/Aim] Skill-tree toggle failed; setting unchanged.");}
}

void __cdecl UiTick(const D2RL::PluginContext*,void*) noexcept {
    const auto settings=ReadMotionSettings();
    queued.store(false);
    if(!ready.load()) return;
    View view{};
    const auto now=GetTickCount64();
    SkillTreeTick(now);
    const auto previousTick=lastUiTick.exchange(now);
    const float seconds=previousTick && now>=previousTick ? static_cast<float>(now-previousTick)/1000.0f : 0;
    if(ReadView(nullptr,view,true)) {
        requestedDistance.store(view.distance);
        view.destination=view.center;
        // The targeting-controller pointer is deliberately not retained here.
        // Lookup publishes actual native selections; this callback shows aim.
        AcquireSRWLockShared(&stateLock);
        view.projection=published.projection; view.projectionTick=published.projectionTick; view.projectionValid=published.projectionValid;
        ReleaseSRWLockShared(&stateLock);
        if(!Aim::Fresh(now,view.projectionTick,static_cast<std::uint64_t>(1000.0f/settings.projectionHz))) {
            view.projectionValid=false; view.projectionTick=now;
            D2RL::Overlay::Metrics metrics{}; metrics.structSize=sizeof(metrics);
            if(overlay->getMetrics(ctx,&metrics)==D2RL::Overlay::Result::Success)
                view.projectionValid=ProbeProjection(view,metrics.screenWidth,metrics.screenHeight);
            if(settings.verbose && lastProjectionStatus.exchange(view.projectionStatus)!=view.projectionStatus && projectionReports.load()<8) {
                projectionReports.fetch_add(1);
                char message[192];
                std::snprintf(message,sizeof(message),"[QOL/Aim] projection status=%u (0=metrics unavailable,1=renderer unavailable,2=ray miss,3=world bounds,4=geometry check,5=singular,6=ready,7=exception,8=disabled).",view.projectionStatus);
                ctx->LogInfo(message);
            }
        }
        AcquireSRWLockExclusive(&stateLock);
        Aim::Point offset=retainedOffset;
        const bool moved=view.projectionValid && cursorMotion.Advance(view.stick,view.projection,reverseY.load(),seconds,settings,offset);
        const Aim::Point next{view.player.x+offset.x,view.player.y+offset.y};
        if(manualAim.load() && moved && Aim::ValidWorld(next)) {
            retainedOffset=offset;
            view.center=next; view.destination=next;
            view.distance=std::hypot(offset.x,offset.y); requestedDistance.store(view.distance);
        } else if(!view.projectionValid || !Aim::ValidWorld(next)) cursorMotion={};
        ReleaseSRWLockExclusive(&stateLock);
    } else {
        AcquireSRWLockExclusive(&stateLock); cursorMotion={}; ReleaseSRWLockExclusive(&stateLock);
    }
    PendingTeleport completed{};
    float displacement=-1;
    AcquireSRWLockExclusive(&stateLock);
    if(view.valid) ResolveSelection(view,true);
    else { snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={}; }
    if(pending.active && view.valid && view.playerId==pending.playerId && now>=pending.tick) {
        displacement=std::sqrt(Aim::DistanceSquared(pending.start,view.player));
        if(displacement>0.75f || now-pending.tick>1200) {
            completed=pending; pending={}; observedDisplacement=displacement;
        }
    }
    published=view;
    ReleaseSRWLockExclusive(&stateLock);
    if(settings.verbose && completed.active && completed.sequence<=128) {
        char message[200];
        std::snprintf(message,sizeof(message),"[QOL/Aim] Teleport sample #%u displacement=%.2f requested=%.2f elapsed=%llu ms (single-cast test; movement can affect measurement).",
            completed.sequence,displacement,std::sqrt(Aim::DistanceSquared(completed.start,completed.requested)),static_cast<unsigned long long>(now-completed.tick));
        ctx->LogInfo(message);
    }
}

void Line(D2RL::Overlay::CanvasHandle canvas,Aim::Point a,Aim::Point b,D2RL::Overlay::Color color) noexcept {
    D2RL::Overlay::LineRequest request{sizeof(request),0,canvas,{a.x,a.y},{b.x,b.y},color,2,0};
    overlay->drawLine(ctx,&request);
}
void Cross(D2RL::Overlay::CanvasHandle canvas,Aim::Point p,D2RL::Overlay::Color color) noexcept {
    Line(canvas,{p.x-5,p.y},{p.x+5,p.y},color); Line(canvas,{p.x,p.y-5},{p.x,p.y+5},color);
}
// A narrow, strong dark edge separates the light core from bright spell effects.
// Keep the existing two draws per segment and avoid adding glow or animation.
struct ReticleSegment {Aim::Point start,end;};
void ReticleShape(D2RL::Overlay::CanvasHandle canvas,const ReticleSegment* segments,unsigned count,D2RL::Overlay::Color color,float scale,float thickness) noexcept {
    const float coreWidth=1.5f*scale*thickness;
    // Draw the whole border before any colored segments. Interleaving the two
    // passes lets later borders paint over the earlier core at connected joints.
    for(unsigned pass=0;pass<2;++pass)for(unsigned i=0;i<count;++i) {
        const auto& segment=segments[i];
        const D2RL::Overlay::LineRequest request{sizeof(request),0,canvas,
            {segment.start.x,segment.start.y},{segment.end.x,segment.end.y},
            pass?color:D2RL::Overlay::Color{0.015f,0.018f,0.022f,std::min(1.0f,color.alpha*1.2f)},
            pass?coreWidth:coreWidth+2.3f*scale,0};
        overlay->drawLine(ctx,&request);
    }
}
void ReticleStroke(D2RL::Overlay::CanvasHandle canvas,Aim::Point a,Aim::Point b,D2RL::Overlay::Color color,float scale,float thickness=1) noexcept {
    const ReticleSegment segment{a,b};ReticleShape(canvas,&segment,1,color,scale,thickness);
}
void GroundReticle(D2RL::Overlay::CanvasHandle canvas,const Aim::Projection& projection,Aim::Point world,float scale,float alpha,Aim::Point correction={}) noexcept {
    const auto settings=ReadMotionSettings();
    const auto& configured=settings.groundReticleColor;
    const D2RL::Overlay::Color color{configured.red,configured.green,configured.blue,configured.alpha*alpha};
    std::array<ReticleSegment,32> segments{};unsigned count=0;
    // Four broken ground-plane arcs: an aiming mark, not a skill-area outline.
    for(unsigned quadrant=0;quadrant<4;++quadrant) {
        Aim::Point previous{}; bool havePrevious=false;
        for(unsigned segment=0;segment<=8;++segment) {
            const float angle=static_cast<float>(quadrant)*1.5707963f+0.20f+static_cast<float>(segment)*1.17f/8;
            Aim::Point point{};
            const bool valid=projection.Project({world.x+0.65f*(settings.reticleSizePercent/100.0f)*std::cos(angle),world.y+0.65f*(settings.reticleSizePercent/100.0f)*std::sin(angle)},point);
            point.x+=correction.x;point.y+=correction.y;
            if(valid && havePrevious)segments[count++]={previous,point};
            previous=point; havePrevious=valid;
        }
    }
    ReticleShape(canvas,segments.data(),count,color,scale,settings.reticleThickness);
}
void EnemyReticle(D2RL::Overlay::CanvasHandle canvas,Aim::Point point,float scale) noexcept {
    const auto settings=ReadMotionSettings();
    const auto& configured=settings.lockReticleColor;
    const D2RL::Overlay::Color color{configured.red,configured.green,configured.blue,configured.alpha};
    std::array<ReticleSegment,8> segments{};unsigned count=0;
    // Four open diamond corners around the enemy's ground position.
    for(unsigned corner=0;corner<4;++corner) {
        const float angle=static_cast<float>(corner)*1.5707963f;
        const Aim::Point tip{point.x+18*scale*(settings.reticleSizePercent/100.0f)*std::cos(angle),point.y+12*scale*(settings.reticleSizePercent/100.0f)*std::sin(angle)};
        const float previous=angle-1.5707963f,next=angle+1.5707963f;
        const Aim::Point a{point.x+18*scale*(settings.reticleSizePercent/100.0f)*std::cos(previous),point.y+12*scale*(settings.reticleSizePercent/100.0f)*std::sin(previous)};
        const Aim::Point b{point.x+18*scale*(settings.reticleSizePercent/100.0f)*std::cos(next),point.y+12*scale*(settings.reticleSizePercent/100.0f)*std::sin(next)};
        segments[count++]={{tip.x+(a.x-tip.x)*0.34f,tip.y+(a.y-tip.y)*0.34f},tip};
        segments[count++]={tip,{tip.x+(b.x-tip.x)*0.34f,tip.y+(b.y-tip.y)*0.34f}};
    }
    ReticleShape(canvas,segments.data(),count,color,scale,settings.reticleThickness);
}
void Label(D2RL::Overlay::CanvasHandle canvas,Aim::Point p,const char* text,D2RL::Overlay::Color color) noexcept {
    const D2RL::Overlay::TextRequest request{sizeof(request),0,canvas,{p.x,p.y},color,18,0,text,
        static_cast<unsigned>(std::strlen(text)),0};
    overlay->drawText(ctx,&request);
}
// The reviewed Core bridge passes pointers to native PushClipRect's by-value
// float2 arguments. Override that clip only during our SDK frame callback.
// Keep the bridge's own stack entry intact; balance our extra push directly.
void* BeginDrawingClip(float width,float height) noexcept {
    if(!clipCorrectionAdmitted.load() || !Aim::Finite({width,height}) || width<=0 || height<=0) return nullptr;
    __try {
        void* draw=NativeFunction<GetObjectFn>(Native::DrawListRva)();
        if(!draw) return nullptr;
        const Aim::Point extent{width,height};
        std::uint64_t packed{}; std::memcpy(&packed,&extent,sizeof(packed));
        NativeFunction<void(__fastcall*)(void*,std::uint64_t,std::uint64_t,bool)>(Native::PushClipRva)(draw,0,packed,false);
        return draw;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void EndDrawingClip(void* draw) noexcept {
    if(!draw) return;
    __try { NativeFunction<void(__fastcall*)(void*)>(Native::PopClipRva)(draw); }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
}
struct DrawingClip {
    void* draw{};
    ~DrawingClip() { EndDrawingClip(draw); }
};
struct ReticleDisplayState {
    Aim::DisplayPoint ground{},target{},landing{};
    Aim::Point offset{},player{},screenOrigin{};
    unsigned playerId{},targetId{};int skill{-1};float step{};bool valid{};
};
void __cdecl Frame(const D2RL::PluginContext*,const D2RL::Overlay::Frame* frame,void*) noexcept {
    const auto settings=ReadMotionSettings();
    static ReticleDisplayState display{};
    if(!frame || frame->structSize<D2RL::Overlay::FrameRequiredSize) {display={};return;}
    frameCallbacks.fetch_add(1,std::memory_order_relaxed);
    if(!installed.load() || !inSession.load()) {display={};return;}
    if(!queued.exchange(true) && threads->runOnUiThread(ctx,&UiTick,nullptr)!=D2RL::Threads::Result::Success) queued.store(false);
    View view{}; float actual{}; CastMarker castMarker{};TreeView tree{};
    AcquireSRWLockShared(&stateLock); view=published; actual=observedDisplacement; castMarker=lastCastMarker;tree=treePublished; ReleaseSRWLockShared(&stateLock);
    if(!Foreground() || !settings.overlay) {display={};return;}
    const DrawingClip clip{BeginDrawingClip(frame->screenWidth,frame->screenHeight)};
    const bool fresh=view.valid && Aim::Fresh(GetTickCount64(),view.tick);
    // Status must not depend on a successfully resolved aim or projection.
    // Keep OFF visible too, so a missing marker cannot be mistaken for OFF.
    const bool active=enabled.load() && manualAim.load();
    const int focused=treeSkill.load();
    if(tree.valid && Aim::Fresh(GetTickCount64(),tree.tick)) {
        display={};
        for(unsigned i=0;i<tree.count;++i) {
            const auto& icon=tree.icons[i];Aim::Point center{};float radius{};
            if(!skillSettings.Enabled(icon.skill) || !Aim::IconBadge(icon.rect,center,radius) ||
               icon.rect.x<0 || icon.rect.y<0 || icon.rect.x+icon.rect.width>frame->screenWidth || icon.rect.y+icon.rect.height>frame->screenHeight)continue;
            const D2RL::Overlay::Color brass{1.0f,0.82f,0.36f,1};
            for(unsigned j=0;j<16;++j) {
                const float a=static_cast<float>(j)*6.2831853f/16,b=static_cast<float>(j+1)*6.2831853f/16;
                ReticleStroke(frame->canvas,{center.x+radius*std::cos(a),center.y+radius*std::sin(a)},
                    {center.x+radius*std::cos(b),center.y+radius*std::sin(b)},brass,0.90f);
            }
            ReticleStroke(frame->canvas,{center.x-radius*1.3f,center.y},{center.x+radius*1.3f,center.y},brass,0.90f);
            ReticleStroke(frame->canvas,{center.x,center.y-radius*1.3f},{center.x,center.y+radius*1.3f},brass,0.90f);
        }
        const char* hint=GetTickCount64()<treeSaveFailureUntil.load()?"Auto-aim: save failed":
            (focused>0?(!skillSettings.CanToggle(focused)?"Auto-aim: DISABLED":skillSettings.Enabled(focused)?(settings.skillTreeToggle?"Auto-aim: ON | R3 to toggle":"Auto-aim: ON"):(settings.skillTreeToggle?"Auto-aim: OFF | R3 to toggle":"Auto-aim: OFF")):"Auto-aim: highlight a skill");
        float textX{}, textY{}, font{};
        if(tree.stripValid) {
            font=std::clamp(tree.strip.height*0.30f,12.0f,20.0f);
            textX=std::clamp(tree.strip.x+tree.strip.width*0.74f,16.0f,std::max(16.0f,frame->screenWidth-280.0f));
            textY=std::clamp(tree.strip.y+(tree.strip.height-font)*0.5f,8.0f,std::max(8.0f,frame->screenHeight-font-8.0f));
        } else {
            font=std::clamp(frame->screenHeight*0.018f,14.0f,20.0f);
            textX=std::clamp(frame->screenWidth*0.68f,16.0f,std::max(16.0f,frame->screenWidth-280.0f));
            textY=std::max(12.0f,frame->screenHeight*0.03f);
        }
        const D2RL::Overlay::TextRequest request{sizeof(request),0,frame->canvas,
            {textX,textY},{0.85f,0.77f,0.55f,1},font,0,hint,static_cast<unsigned>(std::strlen(hint)),0};
        const auto drawTextRes=overlay->drawText(ctx,&request);
        static std::atomic<bool> loggedTreeDraw{false};
        if(!loggedTreeDraw.exchange(true)) {
            char message[256];
            std::snprintf(message,sizeof(message),"[QOL/Aim] SkillTree UI: icons=%u stripValid=%u strip=(%.0f,%.0f,%.0fx%.0f) focused=%d drawTextRes=%u screen=%.0fx%.0f",
                tree.count,tree.stripValid?1U:0U,tree.strip.x,tree.strip.y,tree.strip.width,tree.strip.height,focused,
                static_cast<unsigned>(drawTextRes),frame->screenWidth,frame->screenHeight);
            ctx->LogInfo(message);
        }
        return; // Hide gameplay reticles/debug while configuring the tree.
    }
    if(settings.debugOverlay) {
    char status[144];
    std::snprintf(status,sizeof(status),"AIM TEST %s | %.1f tiles | F8 toggle | %s",active?"ON":"OFF",
        requestedDistance.load(),fresh?"controller preview":"cast a supported skill with controller");
    const D2RL::Overlay::TextRequest statusRequest{sizeof(statusRequest),0,frame->canvas,{24,70},
        {1,0.9f,0.3f,1},18,0,status,static_cast<unsigned>(std::strlen(status)),0};
    const auto textResult=overlay->drawText(ctx,&statusRequest);
    const float barStart=24,barEnd=294,barY=190;
    const float marker=barStart+(requestedDistance.load()-Aim::MinimumDistance)/(Aim::MaximumDistance-Aim::MinimumDistance)*(barEnd-barStart);
    const D2RL::Overlay::LineRequest bar{sizeof(bar),0,frame->canvas,{barStart,barY},{barEnd,barY},{1,1,1,1},3,0};
    const auto lineResult=overlay->drawLine(ctx,&bar);
    // One diagnostic per session plus explicit failures (capped) makes missing
    // presentation distinguishable from missing callbacks or invalid aim.
    if(settings.verbose && (overlayReports.load()==0 || ((textResult!=D2RL::Overlay::Result::Success || lineResult!=D2RL::Overlay::Result::Success) && overlayReports.load()<4))) {
        overlayReports.fetch_add(1);
        char message[224];
        std::snprintf(message,sizeof(message),"[QOL/Aim] overlay frame=%llu size=%.0fx%.0f textResult=%u lineResult=%u fresh=%u projection=%u rendererGuard=%u clipCorrection=%u (0=success).",
            static_cast<unsigned long long>(frame->frameNumber),frame->screenWidth,frame->screenHeight,
            static_cast<unsigned>(textResult),static_cast<unsigned>(lineResult),fresh,view.projectionValid,rendererAdmitted.load(),clip.draw!=nullptr);
        ctx->LogInfo(message);
    }
    Cross(frame->canvas,{marker,barY},{0.2f,0.8f,1,1});
    Label(frame->canvas,{barStart,barY+8},"0",{1,1,1,1});
    Label(frame->canvas,{barEnd-18,barY+8},"30",{1,1,1,1});
    }
    if(!active || !fresh) {display={};return;}
    if(settings.debugOverlay) {
    char text[320];
    const int length=std::snprintf(text,sizeof(text),"AIM CURSOR | %s | range %.1f / 30 | stick %+.2f,%+.2f%s\nSnap radius %.1f | %s | Teleport sample %.1f | F8 toggle  F9 recenter  F10 invert Y\nGround marker: %s",
        Aim::CatalogSkillName(view.skill),view.distance,view.stick.x,view.stick.y,reverseY.load()?" (inverted)":"",
        settings.snapRadius,view.target?"TARGET LOCK":"GROUND",actual,view.projectionValid?"native XY wrapper":"unavailable (see projection status in log)");
    D2RL::Overlay::TextRequest request{sizeof(request),0,frame->canvas,{24,100},{1,0.9f,0.3f,1},18,0,text,
        static_cast<unsigned>(std::min(length,static_cast<int>(sizeof(text)-1))),0};
    overlay->drawText(ctx,&request);
    }
    if(!view.projectionValid) {display={};return;}
    if(settings.debugOverlay && castMarker.valid && castMarker.playerId==view.playerId && Aim::Fresh(GetTickCount64(),castMarker.tick,2500)) {
        Aim::Point castScreen{};
        if(view.projection.Project(castMarker.position,castScreen)) {
            Cross(frame->canvas,castScreen,{1,0.3f,1,1});
            Label(frame->canvas,{castScreen.x+10,castScreen.y-40},"LAST CAST",{1,0.3f,1,1});
        }
    }
    if(!settings.debugOverlay) {
        const float scale=std::clamp(frame->screenHeight/1080.0f,0.75f,2.0f);
        const auto now=GetTickCount64();
        if(display.playerId!=view.playerId || display.skill!=view.skill ||
            display.step!=view.projection.step || Aim::DistanceSquared(display.screenOrigin,view.projection.screenOrigin)>1 ||
            Aim::DistanceSquared(display.player,view.player)>64)display={};
        Aim::Point center{};
        if(view.projection.Project(view.center,center)) {
            Aim::Point immediate{},oldOffsetScreen{};
            if(display.valid && view.projection.Project({view.player.x+display.offset.x,view.player.y+display.offset.y},oldOffsetScreen))
                immediate={center.x-oldOffsetScreen.x,center.y-oldOffsetScreen.y};
            const auto smooth=display.ground.Update(center,now,settings.overlaySmoothingMs,immediate,128*scale);
            GroundReticle(frame->canvas,view.projection,view.center,scale,1.0f,{smooth.x-center.x,smooth.y-center.y});
            lastGroundDraw.store(now,std::memory_order_relaxed);
        } else display.ground={};
        if(display.targetId!=view.targetId){display.target={};display.landing={};}
        if(view.target) {
            Aim::Point enemy{};
            if(view.projection.Project(view.targetPosition,enemy))
                EnemyReticle(frame->canvas,display.target.Update(enemy,now,settings.overlaySmoothingMs,{},128*scale),scale);
            else display.target={};
            // Whirlwind's landing point is separate from the enemy lock.
            Aim::Point landing{};
            if(view.skill==Aim::Whirlwind && Aim::DistanceSquared(view.destination,view.targetPosition)>0.01f && view.projection.Project(view.destination,landing)) {
                const auto smooth=display.landing.Update(landing,now,settings.overlaySmoothingMs,{},128*scale);
                GroundReticle(frame->canvas,view.projection,view.destination,scale,0.9f,{smooth.x-landing.x,smooth.y-landing.y});
            } else display.landing={};
        } else {display.target={};display.landing={};}
        display.offset={view.center.x-view.player.x,view.center.y-view.player.y};display.player=view.player;
        display.playerId=view.playerId;display.targetId=view.targetId;display.skill=view.skill;
        display.step=view.projection.step;display.screenOrigin=view.projection.screenOrigin;display.valid=true;
        return;
    }
    display={}; // Debug graphics deliberately show raw targeting/projection.
    const D2RL::Overlay::Color color{0.2f,0.8f,1,0.85f};
    Aim::Point playerScreen{},aimScreen{};
    if(view.projection.Project(view.player,playerScreen) && view.projection.Project(view.center,aimScreen)) {
        Line(frame->canvas,playerScreen,aimScreen,color);
        Cross(frame->canvas,aimScreen,color);
        char distanceLabel[48];
        std::snprintf(distanceLabel,sizeof(distanceLabel),"%.1f tiles",view.distance);
        Label(frame->canvas,{aimScreen.x+10,aimScreen.y-20},distanceLabel,color);
        for(float distance=5;settings.debugOverlay && distance<view.distance;distance+=5) {
            const float fraction=distance/view.distance;
            Cross(frame->canvas,{playerScreen.x+(aimScreen.x-playerScreen.x)*fraction,
                playerScreen.y+(aimScreen.y-playerScreen.y)*fraction},color);
        }
    }
    if(settings.debugOverlay) {
    Aim::Point previous{};
    bool havePrevious=false;
    for(unsigned i=0;i<=48;++i) {
        const float angle=static_cast<float>(i)*(6.28318530718f/48);
        const Aim::Point world{view.player.x+Aim::MaximumDistance*std::cos(angle),view.player.y+Aim::MaximumDistance*std::sin(angle)};
        Aim::Point screen{};
        if(!view.projection.Project(world,screen) || screen.x < -frame->screenWidth || screen.x > 2*frame->screenWidth ||
            screen.y < -frame->screenHeight || screen.y > 2*frame->screenHeight) { havePrevious=false; continue; }
        if(havePrevious) Line(frame->canvas,previous,screen,color);
        previous=screen; havePrevious=true;
    }
    }
    if(settings.snapping && skillSettings.Snaps(view.skill)) {
        Aim::Point prior{}; bool priorValid=false;
        for(unsigned i=0;i<=48;++i) {
            const float angle=static_cast<float>(i)*(6.28318530718f/48);
            Aim::Point point{};
            const bool valid=view.projection.Project({view.center.x+settings.snapRadius*std::cos(angle),view.center.y+settings.snapRadius*std::sin(angle)},point);
            if(valid && priorValid) Line(frame->canvas,prior,point,{1,0.8f,0.2f,0.8f});
            prior=point; priorValid=valid;
        }
        Aim::Point snapped{};
        if(view.target && view.projection.Project(view.center,aimScreen) && view.projection.Project(view.destination,snapped)) {
            Line(frame->canvas,aimScreen,snapped,{0.3f,1,0.3f,1});
            Label(frame->canvas,{snapped.x+10,snapped.y+10},view.skill==Aim::Whirlwind && settings.whirlwindPassThrough && settings.whirlwindPassThroughDistance>0?"PASS THROUGH":"SNAP",{0.3f,1,0.3f,1});
        }
    }
    Aim::Point center{};
    if(view.projection.Project(view.center,center)) Cross(frame->canvas,center,color);
    if(view.target && view.projection.Project(view.destination,center)) Cross(frame->canvas,center,{0.3f,1,0.3f,1});
}

D2RL::Input::ActionResult __cdecl Control(const D2RL::PluginContext*,const D2RL::Input::ActionEvent* event,void* user) noexcept {
    const auto settings=ReadMotionSettings();
    if(!ready.load() || !event || event->kind!=D2RL::Input::ActionEventKind::Pressed) return D2RL::Input::ActionResult::Ignored;
    switch(reinterpret_cast<std::uintptr_t>(user)) {
        case 1: enabled.store(!enabled.load()); manualAim.store(false); requireStickRelease.store(false);
            AcquireSRWLockExclusive(&stateLock); snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={}; ReleaseSRWLockExclusive(&stateLock); if(settings.verbose) ctx->LogInfo(enabled.load()?"[QOL/Aim] Enabled.":"[QOL/Aim] Disabled; native aim restored."); break;
        case 2:
            AcquireSRWLockExclusive(&stateLock); retainedOffsetValid=false; cursorMotion={}; snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={}; ReleaseSRWLockExclusive(&stateLock);
            requestedDistance.store(Aim::DefaultDistance); if(settings.verbose) ctx->LogInfo("[QOL/Aim] Recenter pending: 20 tiles along current facing."); break;
        case 3: reverseY.store(!reverseY.load()); if(settings.verbose) ctx->LogInfo(reverseY.load()?"[QOL/Aim] Y inverted.":"[QOL/Aim] Y normal."); break;
    }
    return D2RL::Input::ActionResult::Handled;
}

bool ReadBytes(std::uintptr_t address,void* data,std::size_t size) noexcept {
    SIZE_T read{};
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),data,size,&read) && read==size;
}
bool AdmitContact(std::uintptr_t callRva) noexcept {
    unsigned char call[5]{};
    if(!ReadBytes(ctx->exeBase+callRva,call,sizeof(call)) || call[0]!=0xe8) return false;
    std::int32_t displacement{};std::memcpy(&displacement,call+1,4);
    const auto target=static_cast<std::uintptr_t>(static_cast<std::int64_t>(ctx->exeBase+callRva+5)+displacement);
    if(target==ctx->exeBase+0x34bc90) return true;
    // Internal ownership is exact function identity, not a self-referential DLL hash.
    unsigned char relay[14]{};
    constexpr unsigned char prefix[]={0xff,0x25,0,0,0,0};
    if(!ReadBytes(target,relay,sizeof(relay)) || std::memcmp(relay,prefix,sizeof(prefix))) return false;
    std::uintptr_t destination{};std::memcpy(&destination,relay+6,8);
    return QolPortal::OwnsContactDestination(destination);
}
bool AdmitEnumeration(char* diagOut = nullptr, std::size_t diagSize = 0) noexcept {
    if(diagOut && diagSize) diagOut[0]='\0';
    std::array<unsigned char,sizeof(Native::UnitTestBytes)> actual{};
    if(!ReadBytes(ctx->exeBase+Native::UnitTestRva,actual.data(),actual.size())) {
        if(diagOut && diagSize) std::snprintf(diagOut,diagSize,"rva=0x%llX unreadable",static_cast<unsigned long long>(Native::UnitTestRva));
        return false;
    }
    if(!Aim::SameEnumeration(actual,Native::UnitTestBytes)) {
        auto normalized=actual;
        std::memcpy(normalized.data()+0x8de,Native::UnitTestBytes+0x8de,4);
        std::memcpy(normalized.data()+0x989,Native::UnitTestBytes+0x989,4);
        constexpr unsigned char strippedUnitTestPrefix[13]={0x45,0x33,0xC9,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
        if(!QolCore::MatchProfilerStrippedBuffer(
                Native::UnitTestRva,normalized.data(),Native::UnitTestBytes,sizeof(Native::UnitTestBytes),
                0x23,strippedUnitTestPrefix,sizeof(strippedUnitTestPrefix),0x33,0x9A,0x233,0x287,diagOut,diagSize)) {
            return false;
        }
    }
    if(!AdmitContact(0x1922cd) || !AdmitContact(0x192378)) {
        if(diagOut && diagSize) std::snprintf(diagOut,diagSize,"contact call admission failed");
        return false;
    }
    return true;
}

bool Install() noexcept {
    // SDK-owned hooks have no per-hook removal API. A failed set remains inert
    // until loader teardown; never mistake our partial prefix for a new owner,
    // overwrite it, or allocate another set on subsequent lifecycle events.
    if(installAttempted.exchange(true))return installed.load();
    constexpr unsigned char strippedTargetCategoryPrefix[12] = {
        0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90
    };
    constexpr unsigned char strippedLookupPrefix[12] = {
        0x33, 0xD2, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90
    };
    constexpr unsigned char strippedUnprojectPrefix[12] = {
        0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90
    };
    for(const auto& site:Native::Sites) {
        if(site.rva==Native::UnitTestRva || site.rva==Native::CastRva) continue; // enumeration special admission; Cast optional below
        if(site.rva==Native::TargetCategoryRva) {
            char diff[256]{};
            if(!QolCore::MatchProfilerStrippedBody(
                    ctx->exeBase,site.rva,site.bytes,site.size,
                    0x1B,strippedTargetCategoryPrefix,sizeof(strippedTargetCategoryPrefix),
                    0x29,0x86,0x202,0x254,diff,sizeof(diff))) {
                char message[384]{}; std::snprintf(message,sizeof(message),"[QOL/Aim] Guard mismatch: %s at +0x%llX (%s); aim module inert.",site.name,static_cast<unsigned long long>(site.rva),diff);
                ctx->LogWarn(message); return false;
            }
        } else if(site.rva==Native::LookupRva) {
            char diff[256]{};
            if(!QolCore::MatchProfilerStrippedBody(
                    ctx->exeBase,site.rva,site.bytes,site.size,
                    0x34,strippedLookupPrefix,sizeof(strippedLookupPrefix),
                    0x42,0xA5,0x493,0x4E6,diff,sizeof(diff))) {
                char message[384]{}; std::snprintf(message,sizeof(message),"[QOL/Aim] Guard mismatch: %s at +0x%llX (%s); aim module inert.",site.name,static_cast<unsigned long long>(site.rva),diff);
                ctx->LogWarn(message); return false;
            }
        } else if(!ctx->CheckExpectedBytes(site.rva,site.bytes,site.size)) {
            char diff[256]{};
            QolCore::FormatMismatchDiff(ctx->exeBase,site.rva,site.bytes,site.size,diff,sizeof(diff));
            char message[384]{}; std::snprintf(message,sizeof(message),"[QOL/Aim] Guard mismatch: %s at +0x%llX (%s); aim module inert.",site.name,static_cast<unsigned long long>(site.rva),diff);
            ctx->LogWarn(message); return false;
        }
    }
    char enumDiff[256]{};
    if(!AdmitEnumeration(enumDiff,sizeof(enumDiff))) {
        char message[384]{}; std::snprintf(message,sizeof(message),"[QOL/Aim] UnitTestSelect changed beyond reviewed QOL contact relays (%s); aim module inert.",enumDiff);
        ctx->LogWarn(message); return false;
    }
    char unprojDiff[256]{};
    const bool rendererOk=ctx->CheckExpectedBytes(Native::RendererRva,Native::RendererBytes,sizeof(Native::RendererBytes));
    const bool unprojectOk=QolCore::MatchProfilerStrippedBody(
        ctx->exeBase,Native::UnprojectRva,Native::UnprojectBytes,sizeof(Native::UnprojectBytes),
        0x3C,strippedUnprojectPrefix,sizeof(strippedUnprojectPrefix),0x4A,0xA7,0x1FC,0x24E,unprojDiff,sizeof(unprojDiff));
    const bool pickOk=ctx->CheckExpectedBytes(Native::PickWitnessRva,Native::PickWitnessBytes,sizeof(Native::PickWitnessBytes));
    rendererAdmitted.store(rendererOk && unprojectOk && pickOk);
    if(!rendererAdmitted.load()) {
        char message[384]{};
        std::snprintf(message,sizeof(message),"[QOL/Aim] Renderer guard mismatch (renderer=%u, unproject=%u[%s], pick=%u); reticle disabled.",
            rendererOk?1U:0U,unprojectOk?1U:0U,unprojDiff,pickOk?1U:0U);
        ctx->LogWarn(message);
    }
    clipCorrectionAdmitted.store(ctx->CheckExpectedBytes(Native::DrawListRva,Native::DrawListBytes,sizeof(Native::DrawListBytes)) &&
        ctx->CheckExpectedBytes(Native::PushClipRva,Native::PushClipBytes,sizeof(Native::PushClipBytes)) &&
        ctx->CheckExpectedBytes(Native::PopClipRva,Native::PopClipBytes,sizeof(Native::PopClipBytes)));
    uiModeAdmitted.store(ctx->CheckExpectedBytes(0xce500,QolMaterials::Signatures::UiMode,sizeof(QolMaterials::Signatures::UiMode)));
    // The stable QOL hooks own action handlers and ScoreUnit. The aim module owns
    // different entry points and never accepts somebody else's patched prefix.
    if(!ctx->InstallInlineHook(Native::LookupRva,Native::LookupBytes,15,&Lookup,&originalLookup) ||
        !ctx->InstallInlineHook(Native::UnitTestRva,Native::UnitTestBytes,14,&UnitTest,&originalUnitTest) ||
        !ctx->InstallInlineHook(Native::PointScoreRva,Native::PointScoreBytes,14,&PointScore,&originalPointScore) ||
        !ctx->InstallInlineHook(Native::SelectedRva,Native::SelectedBytes,14,&Selected,&originalSelected)) {
        ctx->LogWarn("[QOL/Aim] Hook admission failed; installed wrappers remain pass-through."); return false;
    }
    const auto observer=Aim::InstallCastObserver(motionSettings.castObserver,[]() noexcept {
        std::array<unsigned char,sizeof(Native::CastBytes)> actual{};
        return ReadBytes(ctx->exeBase+Native::CastRva,actual.data(),actual.size()) &&
            std::memcmp(actual.data(),Native::CastBytes,actual.size())==0;
    },[]() noexcept {
        return ctx->InstallInlineHook(Native::CastRva,Native::CastBytes,15,&Cast,&originalCast);
    });
    castObserverInstalled.store(observer==Aim::CastObserverState::Installed);
    if(observer==Aim::CastObserverState::Unavailable)
        ctx->LogWarn("[QOL/Aim] Optional cast observer unavailable at +0x4FDB40 (changed bytes or hook ownership); cursor/snapping/reticles retained. Cast diagnostics and Teleport measurements unavailable; target requests/UI retain skill isolation.");
    else if(motionSettings.verbose && observer==Aim::CastObserverState::Disabled)
        ctx->LogInfo("[QOL/Aim] Cast observer disabled by configuration; cursor/snapping/reticles retained.");
    else if(motionSettings.verbose)
        ctx->LogInfo("[QOL/Aim] Cast observer installed at +0x4FDB40; full cast diagnostics/reset observation retained.");
    installed.store(true);
    if(motionSettings.verbose) ctx->LogInfo("[QOL/Aim] Integrated aim installed: configured skill catalog; Teleport/Leap ground-only; Whirlwind snap/pass-through; projection sampled at configured rate.");
    return true;
}
void __cdecl Lifecycle(const D2RL::PluginContext*,const D2RL::Lifecycle::GameplayEvent* event,void*) noexcept {
    if(!event || !ready.load()) return;
    inSession.store(event->kind!=D2RL::Lifecycle::GameplayEventKind::GameLeft);
    treeReset.store(true);treeSkill.store(-1);treeTick.store(0);
    manualAim.store(false);
    requireStickRelease.store(false);
    controllerTick.store(0);
    requestedDistance.store(Aim::DefaultDistance); previewSkill.store(-1); lastUiTick.store(0); queued.store(false); overlayReports.store(0);
    projectionReports.store(0); previewCandidateReports.store(0); lastProjectionStatus.store(99);
    nativeUnitSelectionReports.store(0); nativeUnitCandidateReports.store(0);
    AcquireSRWLockExclusive(&stateLock); published={};treePublished={}; pending={}; observedDisplacement=-1; retainedOffsetValid=false; cursorMotion={}; snapBook={}; whirlLockActive=false; lastLookup={}; lastCastMarker={}; ReleaseSRWLockExclusive(&stateLock);
}
}

bool QolAim::Initialize(const D2RL::PluginContext* context,bool qolEnabled) noexcept {
    if(!context || !context->GetApi() || !context->exeBase) return false;
    ctx=context;
    if(!qolEnabled) return true;
    std::array<char,65536> config{}; bool configured=false;
    if(!ctx->ReadConfig(config.data(),static_cast<unsigned>(config.size()-1)) ||
        !Aim::ParseQolSettings(config.data(),motionSettings,configured,&skillSettings.baseline)) {
        ctx->LogWarn("[QOL/Aim] Invalid/unavailable aim configuration; aim disabled.");
        return false;
    }
    startupConfigured=configured;
    if(!configured) { ctx->LogInfo("[QOL/Aim] Disabled by configuration."); return true; }
    if(GetModuleHandleW(L"Controller Aim Test.dll")) {
        ctx->LogWarn("[QOL/Aim] Standalone aim module loaded; integrated aim disabled to avoid duplicate hooks.");
        return false;
    }
    if(motionSettings.verbose) {
        char configMessage[224];
        std::snprintf(configMessage,sizeof(configMessage),"[QOL/Aim] Cursor settings: deadzone=%.2f initial_speed=%.2f maximum_speed=%.2f acceleration_seconds=%.2f (automatic reload /qol reload).",
            motionSettings.deadzone,motionSettings.initialSpeed,motionSettings.maximumSpeed,motionSettings.accelerationSeconds);
        ctx->LogInfo(configMessage);
        char featureMessage[256];
        std::snprintf(featureMessage,sizeof(featureMessage),"[QOL/Aim] Features: snapping=%u radius=%.2f switch_advantage=%.2f overlay=%u debug=%u projection_hz=%.1f smoothing_ms=%.1f.",
            motionSettings.snapping,motionSettings.snapRadius,motionSettings.switchAdvantage,motionSettings.overlay,motionSettings.debugOverlay,motionSettings.projectionHz,motionSettings.overlaySmoothingMs);
        ctx->LogInfo(featureMessage);
    }
    const auto core=GetModuleHandleW(L"D2RCore.dll");
    if(!QolCore::VerifyFileHash(core,QolNativeProfile::CoreHash)) {ctx->LogWarn("[QOL/Aim] Unreviewed core; refusing aim module."); return false;}
    constexpr unsigned char skillRecordBytes[]={0x48,0x8b,0x83,0x68,0x06,0x00,0x00,0x48,0x85,0xc0,0x0f,0x84,0xc1,0x00,0x00,0x00,0x8b,0x18};
    treeAdmitted=ctx->CheckExpectedBytes(0x846020,QolFilterFocus::FocusGetter,sizeof(QolFilterFocus::FocusGetter)) &&
        ctx->CheckExpectedBytes(0x14c6d62,skillRecordBytes,sizeof(skillRecordBytes));
    if(treeAdmitted) {
        __try {treeAdmitted=*reinterpret_cast<uintptr_t*>(ctx->exeBase+0x1fd82b0+0x20)==ctx->exeBase+0x14c6810 &&
            *reinterpret_cast<uintptr_t*>(ctx->exeBase+0x1ce4148+0x58)==ctx->exeBase+0x86f0a0;}
        __except(EXCEPTION_EXECUTE_HANDLER){treeAdmitted=false;}
    }
    treeLayoutAdmitted=treeAdmitted;
    for(const auto& guard:TreeLayoutNative::Guards)treeLayoutAdmitted=treeLayoutAdmitted && ctx->CheckExpectedBytes(guard.rva,guard.bytes,guard.size);
    if(!treeLayoutAdmitted) ctx->LogWarn("[QOL/Aim] Skill-tree layout guard mismatch; icon indicators disabled, existing toggle retained.");
    else if(motionSettings.verbose) ctx->LogInfo("[QOL/Aim] Skill-tree icon corner indicators/layout admitted; no additional hooks.");
    if(!treeAdmitted) ctx->LogWarn("[QOL/Aim] Skill-tree focus guard mismatch; tree toggle disabled, gameplay aim retained.");
    else if(motionSettings.verbose) ctx->LogInfo("[QOL/Aim] Skill-tree R3 toggle admitted; numeric skill settings saved to the active mod profile.");
    generalTreeAdmitted=treeAdmitted && GeneralSkillNative::Admit(
        [](const auto& guard) noexcept {return ctx->CheckExpectedBytes(guard.rva,guard.bytes,guard.size);},
        [](uintptr_t rva) noexcept {uintptr_t value{};return ReadBytes(ctx->exeBase+rva,&value,sizeof(value))?value-ctx->exeBase:0;});
    if(treeAdmitted && !generalTreeAdmitted)ctx->LogWarn("[QOL/Aim] General Skills guard mismatch; class-tree controls retained.");
    inGame=reinterpret_cast<InGameFn>(GetProcAddress(core,"IsInGame"));
    const D2RL::LifecycleService* lifecycle{};
    const D2RL::InputService* input{};
    if(!inGame || ctx->QueryService(&overlay)!=D2RL::ServiceQueryResult::Success || !D2RL::HasOverlayServiceField(overlay,D2RL::OverlayServiceRequiredSize) ||
        ctx->QueryService(&threads)!=D2RL::ServiceQueryResult::Success || !D2RL::HasThreadServiceField(threads,D2RL::ThreadServiceRequiredSize) ||
        ctx->QueryService(&lifecycle)!=D2RL::ServiceQueryResult::Success || !D2RL::HasLifecycleServiceField(lifecycle,D2RL::LifecycleServiceRequiredSize) ||
        ctx->QueryService(&input)!=D2RL::ServiceQueryResult::Success || !D2RL::HasInputServiceField(input,D2RL::InputServiceRequiredSize) ||
        !overlay->registerFrameCallback || !overlay->getMetrics || !overlay->drawLine || !overlay->drawText || !threads->runOnUiThread || !lifecycle->registerGameplayEventListener || !input->registerAction) return false;
    if(!QolSkillDiscovery::Prepare(ctx,config.data(),skillSettings)) {
        ctx->LogWarn("[QOL/Skills] Profile validation/migration failed; aim disabled, existing files retained for recovery.");return false;
    }
    motionSettings.whirlwindPassThrough=skillSettings.baseline.whirlwindPassThrough;
    motionSettings.whirlwindPassThroughDistance=skillSettings.baseline.whirlwindPassThroughDistance;
    if(motionSettings.verbose) {
        char message[224];
        std::snprintf(message,sizeof(message),"[QOL/Aim] Whirlwind profile: pass_through_enabled=%u pass_through_distance=%.2f (automatic reload /qol reload).",motionSettings.whirlwindPassThrough,motionSettings.whirlwindPassThroughDistance);
        ctx->LogInfo(message);
    }
    QolSkillDiscovery::Register(ctx,lifecycle,threads);
    for(const auto kind:{D2RL::Lifecycle::GameplayEventKind::GameJoined,D2RL::Lifecycle::GameplayEventKind::LocalPlayerReady,D2RL::Lifecycle::GameplayEventKind::GameLeft}) {
        const D2RL::Lifecycle::GameplayEventListener listener{sizeof(listener),0,kind,0,&Lifecycle,nullptr};
        D2RL::Lifecycle::ListenerHandle handle{};
        if(lifecycle->registerGameplayEventListener(ctx,&listener,&handle)!=D2RL::Lifecycle::Result::Success || !handle) return false;
    }
    const D2RL::Overlay::CallbackRegistration registration{sizeof(registration),0,D2RL::Overlay::Phase::AfterGameUi,0,&Frame,nullptr};
    D2RL::Overlay::CallbackHandle frameHandle{};
    if(overlay->registerFrameCallback(ctx,&registration,&frameHandle)!=D2RL::Overlay::Result::Success || !frameHandle) return false;
    const D2RL::Input::Key keys[]={D2RL::Input::Key::F8,D2RL::Input::Key::F9,D2RL::Input::Key::F10};
    const char* ids[]={"aim-toggle","aim-recenter","aim-invert-y"};
    const char* names[]={"Toggle controller aim aim module","Recenter free aim at 20","Invert aim-distance stick Y"};
    for(unsigned i=0;i<3;++i) {
        const D2RL::Input::ActionRegistration action{sizeof(action),0,ids[i],names[i],"Controller QOL Aim",
            {keys[i],D2RL::Input::Modifier::None},{D2RL::Input::Key::None,D2RL::Input::Modifier::None},&Control,reinterpret_cast<void*>(static_cast<std::uintptr_t>(i+1))};
        D2RL::Input::ActionHandle handle{};
        if(input->registerAction(ctx,&action,&handle)!=D2RL::Input::Result::Success || !handle) return false;
    }
    // Reserve the SDK's near trampolines during plugin startup, before gameplay
    // allocations fragment its bounded address range. Wrappers remain native
    // pass-through until installed, enabled, and in an active game session.
    if(!Install()) {
        ctx->LogWarn("[QOL/Aim] Startup hook installation failed; aim/reticle/skill toggles unavailable until restart. Other QOL features remain available.");
        return false;
    }
    enabled.store(true); ready.store(true);
    inSession.store(inGame());
    ctx->LogInfo(motionSettings.verbose?"[QOL/Aim] Ready; verbose diagnostics enabled.":"[QOL/Aim] Ready; verbose diagnostics disabled (aim.verbose=false).");
    return true;
}
bool QolAim::PrepareReload(std::string_view main,Reload& output,std::string& error) noexcept {
    try {
        Reload next;
        Aim::MotionSettings parsed;bool configured{};
        if(!Aim::ParseQolSettings(main,parsed,configured)) {error="invalid or duplicate aim settings";return false;}
        auto restart=[&](const char* name){if(!next.restart.empty())next.restart+=", ";next.restart+=name;};
        if(configured!=startupConfigured)restart("aim.enabled");
        if(parsed.castObserver!=motionSettings.castObserver)restart("cast_observer_enabled");
        if(parsed.skillTreeToggle!=motionSettings.skillTreeToggle)restart("skill_tree_toggle_enabled");
        if(configured && !ready.load())restart("aim activation (not admitted at startup)");
        parsed.castObserver=motionSettings.castObserver;
        parsed.skillTreeToggle=motionSettings.skillTreeToggle;
        if(QolSkillDiscovery::Active()) {
            auto skills=std::make_shared<Aim::SkillSettings>();
            if(!QolSkillDiscovery::ReadReload(*skills,next.profileRevision,error))return false;
            parsed.whirlwindPassThrough=skills->whirlwindPassThrough;
            parsed.whirlwindPassThroughDistance=skills->whirlwindPassThroughDistance;
            next.skills=std::move(skills);
        }
        next.motion=std::make_shared<const Aim::MotionSettings>(parsed);
        output=std::move(next);return true;
    }catch(...){error="aim settings preparation failed";return false;}
}
bool QolAim::ApplyReload(const Reload& next) noexcept {
    if(!next.motion)return false;
    if(next.skills && !QolSkillDiscovery::CommitReload(next.skills,next.profileRevision))return false;
    reloadedMotion.store(next.motion,std::memory_order_release);
    return true;
}
void QolAim::Shutdown() noexcept {
    QolSkillDiscovery::Stop();
    ready.store(false);
    enabled.store(false); manualAim.store(false); installed.store(false); inSession.store(false); castObserverInstalled.store(false);
    uiModeAdmitted.store(false);
    // SDK removes owned callbacks/hooks. Keep context and original pointers
    // valid until that removal completes; every remaining wrapper passes through.
}

// Internal ownership query used by QOL's existing Guided Arrow correction.
// Atomic state only: safe from QOL's controller action thread, no native reads.
bool QolAim::OwnsGuidedArrow() noexcept {
    return installed.load() && enabled.load() && inSession.load() && manualAim.load() && skillSettings.Enabled(Aim::GuidedArrow);
}
void QolAim::ReportStatus(const D2RL::PluginContext* logger) noexcept {
    if(!logger)return;
    View view{};
    AcquireSRWLockShared(&stateLock);view=published;ReleaseSRWLockShared(&stateLock);
    const auto settings=ReadMotionSettings();
    const auto now=GetTickCount64(),draw=lastGroundDraw.load(),ui=lastUiTick.load();
    char message[640]{};
    std::snprintf(message,sizeof(message),
        "QOL_AIM_STATE ready=%u installed=%u enabled=%u session=%u overlay=%u manual=%u releaseRequired=%u frames=%llu uiAge_ms=%llu viewStage=%u viewValid=%u nativeSkill=%d previewSkill=%d stickX=%.3f stickY=%.3f projection=%u projectionStatus=%u renderer=%u drawSeen=%u drawAge_ms=%llu",
        ready.load(),installed.load(),enabled.load(),inSession.load(),settings.overlay,manualAim.load(),requireStickRelease.load(),
        static_cast<unsigned long long>(frameCallbacks.load()),static_cast<unsigned long long>(ui && now>=ui?now-ui:0),
        view.readStage,view.valid,view.activeSkill,view.skill,view.stick.x,view.stick.y,view.projectionValid,view.projectionStatus,
        rendererAdmitted.load(),draw!=0,static_cast<unsigned long long>(draw && now>=draw?now-draw:0));
    logger->LogInfo(message);logger->WriteConsoleMessage(message,D2RL::ConsoleMessageKind::Output);
}
#ifdef QOL_AIM_TEST_INSTALL
bool QolAim::TestInactiveWrappers() noexcept {
    const auto lookup=originalLookup;const auto unit=originalUnitTest;
    const auto point=originalPointScore;const auto selected=originalSelected;
    const bool wasInstalled=installed.load(),wasEnabled=enabled.load(),wasSession=inSession.load();
    static unsigned nativeCalls{};nativeCalls=0;
    originalLookup=+[](void*,void*,bool,float* x,float* y) noexcept {++nativeCalls;*x=12;*y=34;};
    originalUnitTest=+[](void*,void* player,void* candidate) noexcept {++nativeCalls;return player==candidate;};
    originalPointScore=+[](void*,void*,const float*,int,int) noexcept {++nativeCalls;return 0.75f;};
    originalSelected=+[](void* controller,int) noexcept {++nativeCalls;return controller;};
    bool ok=true;
    for(unsigned inactive=0;inactive<3;++inactive) {
        installed.store(inactive!=0);enabled.store(inactive!=1);inSession.store(inactive!=2);
        float x{},y{};void* token=&x;
        Lookup(token,token,true,&x,&y);
        ok=ok && x==12 && y==34 && UnitTest(token,token,token) &&
            PointScore(token,token,nullptr,1,5)==0.75f && Selected(token,47)==token;
    }
    originalLookup=lookup;originalUnitTest=unit;originalPointScore=point;originalSelected=selected;
    installed.store(wasInstalled);enabled.store(wasEnabled);inSession.store(wasSession);
    return ok && nativeCalls==12;
}
bool QolAim::TestScoreLogging(const D2RL::PluginContext* context,bool verbose) noexcept {
    ctx=context; reloadedMotion.store({}); motionSettings={}; motionSettings.verbose=verbose;
    installed.store(true); enabled.store(true); inSession.store(true); manualAim.store(true);
    scoringCount.store(0);
    float position[]{101,100};
    void* player=position;
    scoringWindow={true,true,player,{100,100},false};
    candidateTrace={true};
    originalPointScore=+[](void*,void*,const float*,int,int) noexcept -> float { return 0.75f; };
    bool ok=true;
    for(unsigned i=0;i<200;++i)
        ok=ok && PointScore(nullptr,player,position,1,5)==Aim::Score({100,100},{101,100},motionSettings.snapRadius);
    ok=ok && candidateTrace.categories.EnemyOnly() && scoringCount.load()==(verbose?200u:0u) &&
        candidateTrace.calls==(verbose?200u:0u);
    // NPC/native-category scores and cache exclusion must not depend on logging.
    ok=ok && PointScore(nullptr,player,position,5,5)==0.75f && !candidateTrace.categories.EnemyOnly();
    scoringWindow={}; candidateTrace={}; originalPointScore=nullptr;
    Shutdown();
    return ok;
}
bool QolAim::TestInstall(const D2RL::PluginContext* context,bool observer,bool fresh) noexcept {
    ctx=context;
    if(fresh){installAttempted.store(false);installed.store(false);castObserverInstalled.store(false);reloadedMotion.store({});startupConfigured=true;}
    motionSettings={}; motionSettings.castObserver=observer;
    return Install();
}
Aim::MotionSettings QolAim::TestMotionSettings() noexcept {return ReadMotionSettings();}
void QolAim::TestLifecycle(unsigned kind) noexcept {
    ready.store(true);
    D2RL::Lifecycle::GameplayEvent event{};event.kind=static_cast<D2RL::Lifecycle::GameplayEventKind>(kind);
    Lifecycle(ctx,&event,nullptr);
}
#endif
