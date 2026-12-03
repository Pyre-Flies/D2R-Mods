#include "ground_supply.h"
#include "ground_supply_model.h"
#include "ground_supply_budget.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace TerrainProbe::GroundSupply;
namespace {
void Check(bool ok,const char* message) {if(!ok){std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}}
struct Memory {
    std::map<uintptr_t,std::vector<unsigned char>> fields;
    unsigned viewReads{};bool moving{};
    template<class T> void Put(uintptr_t address,const T& value) {
        const auto begin=reinterpret_cast<const unsigned char*>(&value);
        fields[address]={begin,begin+sizeof(T)};
    }
    bool Read(uintptr_t address,void* output,size_t size) noexcept {
        if(address==0x10000 && ++viewReads==2 && moving) Put(0x30000+0x1060,Rect{912,1113,8,8});
        const auto it=fields.find(address);if(it==fields.end() || it->second.size()!=size) return false;
        std::memcpy(output,it->second.data(),size);return true;
    }
    void Node(uintptr_t wrapper,Rect rect,uint32_t level=2,uintptr_t gate=0x90000) {
        Put(wrapper,uintptr_t{0});Put(wrapper+0x40,uint32_t{0});
        Put(wrapper+0x18,wrapper+0x1000);Put(wrapper+0x1060,rect);
        Put(wrapper+0x1088,gate);Put(wrapper+0x1090,wrapper+0x2000);Put(wrapper+0x21f8,level);
    }
    Memory() {
        Put(0x10000,View{0x11000,1});Put(0x11000,uintptr_t{0x20000});
        Put(0x140000000ULL+0x34ff608,std::array<int32_t,2>{907,1119});
        Node(0x20000,{912,1120,8,8});Node(0x30000,{912,1112,8,8});
        Node(0x40000,{920,1112,8,8});Node(0x50000,{896,1112,8,8},1);
        Node(0x60000,{912,1104,8,8});Node(0x70000,{928,1120,8,8},2,0);
        Put(0x20000,uintptr_t{0x22000});Put(0x20040,uint32_t{7});
        Put(0x22000,std::array<uintptr_t,7>{0x20000,0x30000,0x40000,0x30000,0x50000,0x60000,0x70000});
    }
};
void Run(Memory& memory,bool permitted,unsigned expectedAdded,Status expectedStatus) {
    unsigned calls{},added{};Status status{};
    const auto original=[&](uintptr_t owner,uintptr_t view,uintptr_t third,uintptr_t fourth) noexcept -> uintptr_t {
        ++calls;Check(owner==0x123456789abcdef0ULL && third==0xfedcba9876543210ULL && fourth==0x8877665544332211ULL,"integer arguments");
        if(expectedAdded) {
            Check(view!=0x10000,"private view used");
            const auto& v=*reinterpret_cast<const View*>(view);
            Check(v.count==1+expectedAdded,"expanded count");
            const auto entries=reinterpret_cast<const uintptr_t*>(v.data);
            Check(entries[0]==0x20000 && entries[1]==0x30000 && entries[2]==0x40000,"original order plus unique same-level overlaps");
        } else Check(view==0x10000,"original view forwarded exactly");
        return 0xf1e2d3c4b5a69788ULL;
    };
    const auto result=Forward(permitted,0x140000000ULL,0x123456789abcdef0ULL,0x10000,
        0xfedcba9876543210ULL,0x8877665544332211ULL,
        [&](uintptr_t address,void* data,size_t size) noexcept {return memory.Read(address,data,size);},original,added,status);
    Check(calls==1 && result==0xf1e2d3c4b5a69788ULL,"one original call and complete return");
    Check(added==expectedAdded && status==expectedStatus,"selection status");
    Check(memory.fields[0x10000].size()==sizeof(View),"source view retained");
    View source{};std::memcpy(&source,memory.fields[0x10000].data(),sizeof(source));
    Check(source==View{0x11000,1},"source view not modified");
}
void TimedForward(bool expireSecondSnapshot) {
    Memory memory;int64_t now=15900;unsigned calls{};
    const auto clock=[&](int64_t& value) noexcept {value=now;return true;};
    const auto raw=[&](uintptr_t address,void* data,size_t size) noexcept {
        const bool ok=memory.Read(address,data,size);
        // Crossing a coarse 16ms boundary in 200us must not expire an 8ms budget.
        // A genuinely slow read in the second snapshot must still refuse.
        if(address==0x10000) now=expireSecondSnapshot && memory.viewReads==2 ? 23901 : 16100;
        return ok;
    };
    BudgetReader read{clock,raw,int64_t{15900},int64_t{8000},int64_t{15900}};
    unsigned added{};Status status{};
    const auto result=Forward(true,0x140000000ULL,0,0x10000,0,0,read,
        [&](uintptr_t,uintptr_t view,uintptr_t,uintptr_t) noexcept -> uintptr_t {
            ++calls;Check(expireSecondSnapshot ? view==0x10000 : view!=0x10000,"timed forwarding view");return 0xfeed;
        },added,status);
    Check(calls==1 && result==0xfeed,"timed forwarding exactly once");
    Check(added==(expireSecondSnapshot ? 0u : 2u),"timed selection");
    Check(status==(expireSecondSnapshot ? Status::Refused : Status::Complete),"timed status");
    Check(read.failure==(expireSecondSnapshot ? ReadFailure::Budget : ReadFailure::None),"timed refusal reason");
}
void BudgetChecks() {
    int64_t now=100;bool available=true,readable=true;unsigned reads{};
    const auto clock=[&](int64_t& value) noexcept {value=now;return available;};
    const auto raw=[&](uintptr_t,void*,size_t) noexcept {++reads;return readable;};
    BudgetReader reader{clock,raw,int64_t{100},int64_t{80},int64_t{100}};
    now=180;Check(reader(0,nullptr,1),"exact budget boundary admitted");
    now=181;Check(!reader(0,nullptr,1) && reads==1 && reader.failure==ReadFailure::Budget,"expiry prevents read");
    now=100;Check(!reader(0,nullptr,1) && reads==1,"failure remains sticky");
    BudgetReader backwards{clock,raw,int64_t{100},int64_t{80},int64_t{100}};
    now=99;Check(!backwards(0,nullptr,1) && backwards.failure==ReadFailure::Clock,"backward counter refused");
    BudgetReader missing{clock,raw,int64_t{100},int64_t{80},int64_t{100}};
    available=false;Check(!missing(0,nullptr,1) && missing.failure==ReadFailure::Clock,"failed counter refused");
    BudgetReader memory{clock,raw,int64_t{100},int64_t{80},int64_t{100}};
    available=true;now=100;readable=false;
    Check(!memory(0,nullptr,1) && memory.failure==ReadFailure::Memory,"failed OS read classified");
}
void MixedLevels() {
    Memory memory;
    const std::array<uintptr_t,3> input{0x20000,0x80000,0x20000};
    memory.Put(0x10000,View{0x11000,input.size()});memory.Put(0x11000,input);
    memory.Put(0x221f8,uint32_t{8});memory.Put(0x321f8,uint32_t{40});memory.Put(0x421f8,uint32_t{8});
    memory.Node(0x80000,{912,1120,8,8},40);
    memory.Node(0x90000,{912,1112,8,8},109);
    memory.Put(0x80000,uintptr_t{0x82000});memory.Put(0x80040,uint32_t{2});
    memory.Put(0x82000,std::array<uintptr_t,2>{0x40000,0x90000});
    unsigned calls{},added{};Status status{};
    Forward(true,0x140000000ULL,0,0x10000,0,0,
        [&](uintptr_t address,void* data,size_t size) noexcept {return memory.Read(address,data,size);},
        [&](uintptr_t,uintptr_t view,uintptr_t,uintptr_t) noexcept -> uintptr_t {
            ++calls;Check(view!=0x10000,"mixed view extended");
            const auto& v=*reinterpret_cast<const View*>(view);Check(v.count==5,"mixed count");
            const auto entries=reinterpret_cast<const uintptr_t*>(v.data);
            Check(std::equal(input.begin(),input.end(),entries),"original mixed order and duplicates preserved");
            Check(entries[3]==0x30000 && entries[4]==0x40000,"only already represented levels admitted");
            return 0;
        },added,status);
    Check(calls==1 && added==2 && status==Status::Complete,"mixed-level forwarding");
}
void SecondHopExpansion() {
    Memory memory;
    // 0xA0000 is a 2-hop neighbor (connected via 0x40000) that still intersects the 22x22 cache box
    memory.Node(0xa0000,{920,1120,8,8},2);
    memory.Put(0x40000,uintptr_t{0x42000});memory.Put(0x40040,uint32_t{2});
    memory.Put(0x42000,std::array<uintptr_t,2>{0x40000,0xa0000});
    unsigned calls{},added{};Status status{};
    Forward(true,0x140000000ULL,0,0x10000,0,0,
        [&](uintptr_t address,void* data,size_t size) noexcept {return memory.Read(address,data,size);},
        [&](uintptr_t,uintptr_t view,uintptr_t,uintptr_t) noexcept -> uintptr_t {
            ++calls;
            const auto& v=*reinterpret_cast<const View*>(view);Check(v.count==4,"2-hop count");
            const auto entries=reinterpret_cast<const uintptr_t*>(v.data);
            Check(entries[0]==0x20000 && entries[1]==0x30000 && entries[2]==0x40000 && entries[3]==0xa0000,"2-hop neighbor added");
            return 0;
        },added,status);
    Check(calls==1 && added==3 && status==Status::Complete,"2-hop expansion inside 22x22 box");
}
struct GuardFixture {
    std::vector<unsigned char> image;
    std::vector<std::string> warnings;
    unsigned checkExpectedCalls{};
    unsigned checkExpectedMismatches{};
    D2RL::PluginApi api{};
    D2RL::PluginContext ctx{};

    static GuardFixture*& Active() noexcept {
        static GuardFixture* current{};
        return current;
    }

    static bool __cdecl MockCheckExpectedBytes(
        const D2RL::PluginContext* context,
        uint64_t rva,
        const void* expected,
        uint32_t expectedSize) noexcept
    {
        auto* self = Active();
        if (!self || !context || !context->exeBase || !expected || expectedSize == 0 ||
            rva + expectedSize > self->image.size()) {
            if (self) ++self->checkExpectedMismatches;
            return false;
        }
        ++self->checkExpectedCalls;
        if (std::memcmp(self->image.data() + static_cast<size_t>(rva), expected, expectedSize) != 0) {
            ++self->checkExpectedMismatches;
            return false;
        }
        return true;
    }

    static void __cdecl MockLogWarn(const D2RL::PluginContext*, const char* message) noexcept {
        auto* self = Active();
        if (self && message) {
            self->warnings.emplace_back(message);
        }
    }

    GuardFixture() : image(0x700000, 0xCC) {
        for (const auto& body : Native::Bodies) {
            Check(body.rva + body.size <= image.size(), "body fits inside fake image");
            std::memcpy(image.data() + body.rva, body.bytes, body.size);
        }
        api.apiSize = D2RL::PluginApiSize;
        api.checkExpectedBytes = &MockCheckExpectedBytes;
        api.logWarn = &MockLogWarn;
        ctx.contextSize = D2RL::PluginContextSize;
        ctx.abiVersion = D2RL_PLUGIN_ABI_VERSION;
        ctx.api = &api;
        ctx.exeBase = reinterpret_cast<uintptr_t>(image.data());
        Active() = this;
    }

    ~GuardFixture() {
        if (Active() == this) Active() = nullptr;
    }

    void PatchRel32(uintptr_t siteRva, uintptr_t targetRva) {
        const int64_t rel = static_cast<int64_t>(targetRva) - static_cast<int64_t>(siteRva + 5);
        Check(rel >= INT32_MIN && rel <= INT32_MAX, "rel32 in range");
        const int32_t rel32 = static_cast<int32_t>(rel);
        std::memcpy(image.data() + siteRva + 1, &rel32, 4);
    }
};

void GuardChecks() {
    // 1. Baseline exact bytes
    {
        GuardFixture f;
        Check(Guards(&f.ctx), "baseline exact bodies pass");
        Check(f.warnings.empty(), "baseline produces 0 warnings");
        Check(f.checkExpectedMismatches == 0, "baseline produces 0 CheckExpectedBytes mismatches");
    }

    // 2. Body[4] stripped profiler check (+0x1D..+0x28), 74 6B unchanged (33 C9 and 31 C9)
    for (const unsigned char op : {static_cast<unsigned char>(0x33), static_cast<unsigned char>(0x31)}) {
        GuardFixture f;
        const auto rva4 = Native::Bodies[4].rva;
        Check(rva4 == 0x6A8F60, "Bodies[4] is 0x6A8F60");
        const unsigned char stripped12[12]{op, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        std::memcpy(f.image.data() + rva4 + 0x1D, stripped12, sizeof(stripped12));
        Check(Guards(&f.ctx), "Body[4] stripped profiler check with 74 6B unchanged passes");
        Check(f.warnings.empty() && f.checkExpectedMismatches == 0, "no warnings or CheckExpectedBytes mismatches");
    }

    // 3. Body[4] stripped profiler check + 74 6B -> EB 6B (+0x2B)
    {
        GuardFixture f;
        const auto rva4 = Native::Bodies[4].rva;
        const unsigned char stripped12[12]{0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        std::memcpy(f.image.data() + rva4 + 0x1D, stripped12, sizeof(stripped12));
        const unsigned char eb6b[2]{0xEB, 0x6B};
        std::memcpy(f.image.data() + rva4 + 0x2B, eb6b, sizeof(eb6b));
        Check(Guards(&f.ctx), "Body[4] stripped profiler + 74 6B -> EB 6B passes");
        Check(f.warnings.empty() && f.checkExpectedMismatches == 0, "no warnings or mismatches");
    }

    // 4. Synthetic 6-byte 0F 84 disp32 -> E9 (disp32+1) 90 after stripped call 0x12A5A20; movzx eax, [rax+0x118] + 84 C0
    {
        GuardFixture f;
        const uintptr_t synthRva = 0x100000;
        const int64_t callRel = static_cast<int64_t>(0x12A5A20) - static_cast<int64_t>(synthRva + 5);
        unsigned char expBuf[20]{
            0xE8, 0, 0, 0, 0,
            0x0F, 0xB6, 0x80, 0x18, 0x01, 0x00, 0x00,
            0x84, 0xC0,
            0x0F, 0x84, 0x40, 0x00, 0x00, 0x00
        };
        const int32_t callRel32 = static_cast<int32_t>(callRel);
        std::memcpy(expBuf + 1, &callRel32, 4);

        const unsigned char liveGood[20]{
            0x33, 0xC0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
            0x84, 0xC0,
            0xE9, 0x41, 0x00, 0x00, 0x00, 0x90
        };
        std::memcpy(f.image.data() + synthRva, liveGood, sizeof(liveGood));
        size_t failOff = 999;
        Check(TerrainProbe::NativeGuard::CheckGuardAllowingMahoCalls(&f.ctx, synthRva, expBuf, sizeof(expBuf), failOff, true),
              "synthetic E9 (disp32+1) 90 accepted");

        // Wrong disp32 (unincremented 0x40) rejected
        f.image[synthRva + 15] = 0x40;
        Check(!TerrainProbe::NativeGuard::CheckGuardAllowingMahoCalls(&f.ctx, synthRva, expBuf, sizeof(expBuf), failOff, true) &&
              failOff == 14,
              "synthetic E9 disp32 90 rejected at +14");

        // Wrong trailing byte (0x91 instead of 0x90) rejected
        f.image[synthRva + 15] = 0x41;
        f.image[synthRva + 19] = 0x91;
        Check(!TerrainProbe::NativeGuard::CheckGuardAllowingMahoCalls(&f.ctx, synthRva, expBuf, sizeof(expBuf), failOff, true) &&
              failOff == 14,
              "synthetic E9 (disp32+1) 91 rejected at +14");
    }

    // 5. .maho/.koishi/.satori E8 redirects + back >= 2 coverage
    {
        GuardFixture f;
        // Body[0]+0x43 with back >= 2 (keep first rel32 byte identical to Body0[0x44])
        const uintptr_t site0 = Native::Bodies[0].rva + 0x43;
        const int64_t baseRel0 = static_cast<int64_t>(0x3E2B100) - static_cast<int64_t>(site0 + 5);
        const int32_t adjRel0 = (static_cast<int32_t>(baseRel0) & ~0xFF) | static_cast<int32_t>(Native::Body0[0x44]);
        const int64_t adjTarget0 = static_cast<int64_t>(site0 + 5) + static_cast<int64_t>(adjRel0);
        Check(adjTarget0 >= 0x3E00000 && adjTarget0 < 0x4000000, "adjusted target still in maho range");
        std::memcpy(f.image.data() + site0 + 1, &adjRel0, 4);

        f.PatchRel32(Native::Bodies[4].rva + 0x38, 0x3E2B100);
        f.PatchRel32(Native::Bodies[4].rva + 0x216, 0x3E2B100);
        f.PatchRel32(Native::Bodies[4].rva + 0x227, 0x3E2B100);
        f.PatchRel32(Native::Bodies[7].rva + 0xBA, 0x3E2B100);

        Check(Guards(&f.ctx), "maho E8 redirects across Bodies[0], Bodies[4], Bodies[7] pass");
        Check(f.warnings.empty() && f.checkExpectedMismatches == 0, "maho E8 redirects produce 0 warnings/mismatches");
    }

    // 6. Negative / strictness cases
    {
        // E8 outside [0x3E00000, 0x4000000)
        for (const uintptr_t badTarget : {uintptr_t{0x1000000}, uintptr_t{0x4000000}}) {
            GuardFixture f;
            f.PatchRel32(Native::Bodies[0].rva + 0x43, badTarget);
            Check(!Guards(&f.ctx), "out-of-range E8 redirect refused");
            Check(!f.warnings.empty() && f.checkExpectedMismatches == 0, "logs warning without CheckExpectedBytes mismatch");
        }

        // Arbitrary 74 -> EB not preceded by stripped profiler check (Body[4]+0xB2: 74 19 -> EB 19)
        {
            GuardFixture f;
            const auto rva4 = Native::Bodies[4].rva;
            Check(Native::Body4[0xB2] == 0x74 && Native::Body4[0xB3] == 0x19, "Body4+0xB2 is 74 19");
            f.image[rva4 + 0xB2] = 0xEB;
            Check(!Guards(&f.ctx), "arbitrary 74 -> EB refused");
            Check(f.warnings.size() == 1 && f.warnings[0].find("first_diff=+0xb2") != std::string::npos,
                  "arbitrary 74 -> EB logs first_diff=+0xb2");
            Check(f.checkExpectedMismatches == 0, "zero CheckExpectedBytes mismatches");
        }

        // Corrupted profiler strip: wrong register (33 C0 for movzx ecx)
        {
            GuardFixture f;
            const auto rva4 = Native::Bodies[4].rva;
            const unsigned char badReg[12]{0x33, 0xC0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
            std::memcpy(f.image.data() + rva4 + 0x1D, badReg, sizeof(badReg));
            Check(!Guards(&f.ctx), "wrong zeroed register in stripped profiler refused");
        }

        // Corrupted profiler strip: non-0x90 tail byte
        {
            GuardFixture f;
            const auto rva4 = Native::Bodies[4].rva;
            const unsigned char badTail[12]{0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xCC};
            std::memcpy(f.image.data() + rva4 + 0x1D, badTail, sizeof(badTail));
            Check(!Guards(&f.ctx), "non-NOP tail byte in stripped profiler refused");
        }

        // Wrong EB disp8 (EB 6C) after valid stripped profiler check
        {
            GuardFixture f;
            const auto rva4 = Native::Bodies[4].rva;
            const unsigned char stripped12[12]{0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
            std::memcpy(f.image.data() + rva4 + 0x1D, stripped12, sizeof(stripped12));
            const unsigned char eb6c[2]{0xEB, 0x6C};
            std::memcpy(f.image.data() + rva4 + 0x2B, eb6c, sizeof(eb6c));
            Check(!Guards(&f.ctx), "wrong EB disp8 after stripped profiler refused");
        }

        // Multi-body non-early-out logging: corrupt Body[1] (+0x10) and Body[6] (+0x05)
        {
            GuardFixture f;
            f.image[Native::Bodies[1].rva + 0x10] ^= 0xFF;
            f.image[Native::Bodies[6].rva + 0x05] ^= 0xFF;
            Check(!Guards(&f.ctx), "corrupted Body[1] and Body[6] refused");
            Check(f.warnings.size() == 2, "both body mismatches logged without early-out");
            Check(f.warnings[0].find("body[1]") != std::string::npos &&
                  f.warnings[0].find("0x69e120") != std::string::npos &&
                  f.warnings[0].find("+0x10") != std::string::npos,
                  "body[1] diagnostic contains rva and +0x10");
            Check(f.warnings[1].find("body[6]") != std::string::npos &&
                  f.warnings[1].find("0x2effa0") != std::string::npos &&
                  f.warnings[1].find("+0x5") != std::string::npos,
                  "body[6] diagnostic contains rva and +0x5");
            Check(f.checkExpectedMismatches == 0, "multi-body mismatch triggers zero CheckExpectedBytes mismatches");
        }

        // Null / exeBase == 0 PluginContext
        {
            Check(!Guards(nullptr), "nullptr PluginContext refused");
            GuardFixture f;
            f.ctx.exeBase = 0;
            Check(!Guards(&f.ctx), "exeBase == 0 PluginContext refused");
        }
    }
}
}
int main() {
    Memory normal;Run(normal,true,2,Status::Complete);
    Memory inactive;Run(inactive,false,0,Status::Refused);Check(inactive.viewReads==0,"inactive makes no reads");
    Memory changed;changed.moving=true;Run(changed,true,0,Status::Unstable);
    Memory other;other.Put(0x221f8,uint32_t{1});Run(other,true,0,Status::Complete);
    for(const uint32_t level:{1u,3u,8u,40u,74u,109u,264u}) {
        Memory area;area.Put(0x221f8,level);area.Put(0x321f8,level);area.Put(0x421f8,level);
        Run(area,true,2,Status::Complete);
    }
    Memory badLevel;badLevel.Put(0x221f8,uint32_t{0});Run(badLevel,true,0,Status::Refused);
    Memory hugeLevel;hugeLevel.Put(0x221f8,uint32_t{4097});Run(hugeLevel,true,0,Status::Refused);
    Memory oversized;oversized.Put(0x20040,uint32_t{65});Run(oversized,true,0,Status::Refused);
    Memory invalid;invalid.Put(0x31060,Rect{912,1112,-8,8});Run(invalid,true,0,Status::Refused);
    Memory unreadable;unreadable.fields.erase(0x31018);unreadable.fields.erase(0x30018);Run(unreadable,true,0,Status::Refused);
    Check(!Intersects({929,1119,8,8},{907,1119}),"half-open far edge excluded");
    Check(Intersects({928,1119,8,8},{907,1119}),"partial overlap included");
    Check(!Address(UINTPTR_MAX-4,8),"overflow refused");
    TimedForward(false);TimedForward(true);BudgetChecks();MixedLevels();SecondHopExpansion();GuardChecks();
    std::puts("Ground supply: selection, stability, failure forwarding, native guards and ABI fixtures passed.");
}
