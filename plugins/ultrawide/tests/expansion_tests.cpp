#include "expansion.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {
using namespace D2RL;
using namespace D2RL::Mutations;
using namespace TerrainProbe;
using Bytes = std::vector<unsigned char>;
struct Staged {
    uintptr_t rva;
    Bytes expected, replacement;
};
std::vector<Staged> staged;
std::map<uintptr_t, Bytes> memory;
unsigned failStage{}, commitCalls{}, cancels{};
bool failBegin{}, failCommit{}, rollback{true};

void Check(bool value, const char* name) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        std::exit(1);
    }
}

Result Begin(const PluginContext*, TransactionHandle* handle) noexcept {
    if (failBegin) return Result::Unavailable;
    *handle = 1;
    return Result::Success;
}

Result Stage(const PluginContext*, TransactionHandle, const BytePatchRequest* request, OperationHandle* operation) noexcept {
    if (staged.size() + 1 == failStage) return Result::Conflict;
    const auto old = static_cast<const unsigned char*>(request->expected);
    const auto next = static_cast<const unsigned char*>(request->bytes);
    staged.push_back({request->rva, Bytes(old, old + request->expectedSize), Bytes(next, next + request->size)});
    *operation = staged.size();
    return Result::Success;
}

Result Commit(const PluginContext*, TransactionHandle, CommitResult* result) noexcept {
    ++commitCalls;
    for (const auto& patch : staged) {
        if (memory[patch.rva] != patch.expected) {
            result->result = Result::ExpectedBytesMismatch;
            result->flags = CommitFlags::OriginalStateRestored;
            return result->result;
        }
    }
    const auto before = memory;
    for (size_t i = 0; i < staged.size(); ++i) {
        const auto& patch = staged[i];
        memory[patch.rva] = patch.replacement;
        if (failCommit && i == 126) {
            if (rollback) memory = before;
            result->result = rollback ? Result::CommitFailed : Result::RollbackFailed;
            result->flags = rollback ? CommitFlags::OriginalStateRestored : CommitFlags::None;
            return result->result;
        }
    }
    result->result = Result::Success;
    return Result::Success;
}

Result Cancel(const PluginContext*, TransactionHandle) noexcept {
    ++cancels;
    return Result::Success;
}

void Reset() {
    staged.clear();
    memory.clear();
    failStage = commitCalls = cancels = 0;
    failBegin = failCommit = false;
    rollback = true;
    for (const auto& patch : ExpansionProfile::Patches) {
        memory[patch.rva] = Bytes(patch.expected, patch.expected + patch.size);
    }
}

struct VirtualExeMock {
    uintptr_t base{};
    size_t reserveSize{0x2000000};
    unsigned checkExpectedCalls{};
    unsigned checkExpectedMismatchCount{};
    std::vector<std::string> warnLogs;
    D2RL::PluginApi api{};
    D2RL::PluginContext ctx{};

    static VirtualExeMock*& ActiveMock() noexcept {
        static VirtualExeMock* instance{};
        return instance;
    }

    static bool __cdecl MockCheckExpectedBytes(
        const D2RL::PluginContext* context,
        uint64_t rva,
        const void* expected,
        uint32_t expectedSize) noexcept
    {
        auto* self = ActiveMock();
        if (!self || !context || !context->exeBase || !expected || expectedSize == 0) {
            if (self) ++self->checkExpectedMismatchCount;
            return false;
        }
        ++self->checkExpectedCalls;
        std::vector<unsigned char> live(expectedSize);
        if (!TerrainProbe::NativeGuard::TryReadBytes(
                context->exeBase + static_cast<uintptr_t>(rva),
                live.data(),
                expectedSize) ||
            std::memcmp(live.data(), expected, expectedSize) != 0) {
            ++self->checkExpectedMismatchCount;
            return false;
        }
        return true;
    }

    static void __cdecl MockLogWarn(const D2RL::PluginContext*, const char* message) noexcept {
        auto* self = ActiveMock();
        if (self && message) {
            self->warnLogs.emplace_back(message);
        }
    }

    VirtualExeMock() {
        base = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, reserveSize, MEM_RESERVE, PAGE_NOACCESS));
        Check(base != 0, "VirtualAlloc reserve mock exe");
        api.apiSize = D2RL::PluginApiSize;
        api.checkExpectedBytes = &MockCheckExpectedBytes;
        api.logWarn = &MockLogWarn;
        ctx.contextSize = D2RL::PluginContextSize;
        ctx.abiVersion = D2RL_PLUGIN_ABI_VERSION;
        ctx.api = &api;
        ctx.exeBase = base;
        ActiveMock() = this;
    }

    ~VirtualExeMock() {
        if (ActiveMock() == this) ActiveMock() = nullptr;
        if (base) VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE);
    }

    VirtualExeMock(const VirtualExeMock&) = delete;
    VirtualExeMock& operator=(const VirtualExeMock&) = delete;

    void WriteBytes(uintptr_t rva, const void* data, size_t len) {
        Check(rva + len <= reserveSize, "mock exe rva in range");
        const uintptr_t pageStart = (base + rva) & ~uintptr_t{0xFFF};
        const uintptr_t pageEnd = (base + rva + len + 0xFFF) & ~uintptr_t{0xFFF};
        Check(VirtualAlloc(reinterpret_cast<void*>(pageStart), pageEnd - pageStart, MEM_COMMIT, PAGE_READWRITE) != nullptr,
              "VirtualAlloc commit mock exe pages");
        std::memcpy(reinterpret_cast<void*>(base + rva), data, len);
    }

    void PatchRel32ToTarget(uintptr_t siteRva, uintptr_t targetRva) {
        const int64_t rel = static_cast<int64_t>(targetRva) - static_cast<int64_t>(siteRva + 5);
        Check(rel >= INT32_MIN && rel <= INT32_MAX, "rel32 in range");
        const int32_t rel32 = static_cast<int32_t>(rel);
        WriteBytes(siteRva + 1, &rel32, 4);
    }
};

void TestNativeGuardsAndMahoPatches() {
    using namespace TerrainProbe::ExpansionProfile;
    using namespace TerrainProbe::Expansion;

    // 1. Guard43 (0xD963B0) live 1.4.0-beta pattern + negative cases
    {
        VirtualExeMock mock;
        const auto& g43 = Guards[43];
        Check(g43.rva == 0xD963B0, "Guards[43] is 0xD963B0");
        mock.WriteBytes(g43.rva, g43.bytes, g43.size);

        const unsigned char stripped12[12]{0x33, 0xC0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        mock.WriteBytes(g43.rva + 0x43, stripped12, sizeof(stripped12));
        const unsigned char jmpB3[6]{0xE9, 0xB3, 0x00, 0x00, 0x00, 0x90};
        mock.WriteBytes(g43.rva + 0x51, jmpB3, sizeof(jmpB3));
        mock.PatchRel32ToTarget(g43.rva + 0x7D, 0x3E29300);

        size_t failOff = 999;
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff), "Guard43 stripped profiler + jmp + maho passes");
        Check(mock.checkExpectedMismatchCount == 0, "Guard43 pass triggers zero CheckExpectedBytes mismatches");

        // Wrong jmp displacement (E9 B4 ...)
        const unsigned char jmpB4[6]{0xE9, 0xB4, 0x00, 0x00, 0x00, 0x90};
        mock.WriteBytes(g43.rva + 0x51, jmpB4, sizeof(jmpB4));
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff) && failOff == 0x51,
              "Guard43 wrong jmp disp rejected at +0x51");
        Check(mock.checkExpectedMismatchCount == 0, "Guard43 mismatch avoids CheckExpectedBytes ERROR spam");

        // Restore valid +0x51, then corrupt unrelated 0F 84 -> E9 .. 90 at +0x16B
        mock.WriteBytes(g43.rva + 0x51, jmpB3, sizeof(jmpB3));
        Check(g43.bytes[0x16B] == 0x0F && g43.bytes[0x16C] == 0x84, "Guard43 +0x16B is 0F 84");
        int32_t origDisp{};
        std::memcpy(&origDisp, g43.bytes + 0x16D, 4);
        unsigned char badJmp[6]{0xE9, 0, 0, 0, 0, 0x90};
        const int32_t plus1 = origDisp + 1;
        std::memcpy(badJmp + 1, &plus1, 4);
        mock.WriteBytes(g43.rva + 0x16B, badJmp, sizeof(badJmp));
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff) && failOff == 0x16B,
              "Guard43 unrelated 0F 84 -> E9 .. 90 rejected at +0x16B");
        Check(mock.checkExpectedMismatchCount == 0, "Guard43 unrelated jmp rejection has zero CheckExpectedBytes mismatches");
    }

    // 2. Guard48 (0xE7B870) profiler + short-jump patterns + negative cases
    {
        VirtualExeMock mock;
        const auto& g48 = Guards[48];
        Check(g48.rva == 0xE7B870, "Guards[48] is 0xE7B870");
        mock.WriteBytes(g48.rva, g48.bytes, g48.size);

        const unsigned char stripped12[12]{0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        mock.WriteBytes(g48.rva + 0x11, stripped12, sizeof(stripped12));
        const unsigned char eb65[2]{0xEB, 0x65};
        mock.WriteBytes(g48.rva + 0x1F, eb65, sizeof(eb65));
        const unsigned char eb55[2]{0xEB, 0x55};
        mock.WriteBytes(g48.rva + 0x299, eb55, sizeof(eb55));

        size_t failOff = 999;
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g48, failOff),
              "Guard48 stripped profiler + both short je->jmp rewrites pass");
        Check(mock.checkExpectedMismatchCount == 0, "Guard48 pass triggers zero CheckExpectedBytes mismatches");

        // Wrong disp8 (EB 66) at +0x1F
        const unsigned char eb66[2]{0xEB, 0x66};
        mock.WriteBytes(g48.rva + 0x1F, eb66, sizeof(eb66));
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g48, failOff) && failOff == 0x1F,
              "Guard48 wrong disp8 rejected at +0x1F");
        Check(mock.checkExpectedMismatchCount == 0, "Guard48 mismatch avoids CheckExpectedBytes ERROR spam");

        // Restore +0x1F, then corrupt unrelated 74 2C -> EB 2C at +0x238
        mock.WriteBytes(g48.rva + 0x1F, eb65, sizeof(eb65));
        Check(g48.bytes[0x238] == 0x74 && g48.bytes[0x239] == 0x2C, "Guard48 +0x238 is 74 2C");
        const unsigned char eb2c[2]{0xEB, 0x2C};
        mock.WriteBytes(g48.rva + 0x238, eb2c, sizeof(eb2c));
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g48, failOff) && failOff == 0x238,
              "Guard48 unrelated 74 -> EB rejected at +0x238");
        Check(mock.checkExpectedMismatchCount == 0, "Guard48 unrelated short jmp has zero CheckExpectedBytes mismatches");
    }

    // 3. Guard50..53 code guards vs Guard46/Guard47 data guards
    {
        VirtualExeMock mock;
        const auto& g50 = Guards[50];
        const auto& g53 = Guards[53];
        const auto& g46 = Guards[46];
        Check(g50.rva == 0xE34330 && g53.rva == 0xE3B590 && g46.rva == 0x1DF3760, "Guard indices match");
        mock.WriteBytes(g50.rva, g50.bytes, g50.size);
        mock.WriteBytes(g53.rva, g53.bytes, g53.size);
        mock.WriteBytes(g46.rva, g46.bytes, g46.size);

        mock.PatchRel32ToTarget(g50.rva + 0x2E, 0x3E2E100);
        mock.PatchRel32ToTarget(g53.rva + 0x7B, 0x3E30400);

        size_t failOff = 999;
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g50, failOff), "Guard50 maho call tolerated");
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g53, failOff), "Guard53 maho call tolerated");
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g46, failOff), "Guard46 exact match passes");

        const unsigned char badByte = static_cast<unsigned char>(g46.bytes[4] ^ 0x01);
        mock.WriteBytes(g46.rva + 4, &badByte, 1);
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g46, failOff) && failOff == 4,
              "Guard46 data diff rejected at +4");
        Check(mock.checkExpectedMismatchCount == 0,
              "Guard46 pre-check prevents CheckExpectedBytes ERROR spam");
    }

    // 4. Standalone stripped profiler calls (0x12A5A20 / 0x12A5D30)
    {
        VirtualExeMock mock;
        const auto& g43 = Guards[43];
        mock.WriteBytes(g43.rva, g43.bytes, g43.size);

        const unsigned char xorEax[5]{0x33, 0xC0, 0x90, 0x90, 0x90};
        const unsigned char nops5[5]{0x90, 0x90, 0x90, 0x90, 0x90};
        const unsigned char xorRax[5]{0x48, 0x31, 0xC0, 0x90, 0x90};
        const unsigned char movZero[5]{0xB8, 0x00, 0x00, 0x00, 0x00};

        mock.WriteBytes(g43.rva + 0x57, xorEax, sizeof(xorEax));
        mock.WriteBytes(g43.rva + 0x63, nops5, sizeof(nops5));
        mock.WriteBytes(g43.rva + 0xB7, xorRax, sizeof(xorRax));
        mock.WriteBytes(g43.rva + 0xC8, movZero, sizeof(movZero));

        size_t failOff = 999;
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff),
              "Standalone stripped profiler calls (all 4 encodings) accepted");
        Check(mock.checkExpectedMismatchCount == 0, "Standalone profiler strip has zero CheckExpectedBytes mismatches");

        // Non-profiler E8 call at +0x158 (call 0xCE510) stripped with 90*5 must be rejected
        mock.WriteBytes(g43.rva + 0x158, nops5, sizeof(nops5));
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff) && failOff == 0x158,
              "Stripping non-profiler E8 call at +0x158 rejected");
        Check(mock.checkExpectedMismatchCount == 0, "Non-profiler strip rejection has zero CheckExpectedBytes mismatches");
    }

    // 4b. Full 1.4.0-beta profiler-emit NOP blocks + TLS mov [rax+0x120] strips in Guard43 & Guard48
    {
        VirtualExeMock mock;
        const auto& g43 = Guards[43];
        mock.WriteBytes(g43.rva, g43.bytes, g43.size);

        const unsigned char stripped12[12]{0x33, 0xC0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        const unsigned char jmpB3[6]{0xE9, 0xB3, 0x00, 0x00, 0x00, 0x90};
        const unsigned char xorR15[12]{0x45, 0x33, 0xFF, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        mock.WriteBytes(g43.rva + 0x43, stripped12, sizeof(stripped12));
        mock.WriteBytes(g43.rva + 0x51, jmpB3, sizeof(jmpB3));
        mock.WriteBytes(g43.rva + 0x57, xorR15, sizeof(xorR15));
        // NOP +0x63..+0xB1 except interleaved real instruction at +0xA9..+0xAD
        std::vector<unsigned char> nops1(0xA9 - 0x63, 0x90);
        std::vector<unsigned char> nops2(0xB2 - 0xAE, 0x90);
        mock.WriteBytes(g43.rva + 0x63, nops1.data(), nops1.size());
        mock.WriteBytes(g43.rva + 0xAE, nops2.data(), nops2.size());
        mock.WriteBytes(g43.rva + 0xB7, stripped12, sizeof(stripped12));
        std::vector<unsigned char> nops3(0x107 - 0xC8, 0x90);
        mock.WriteBytes(g43.rva + 0xC8, nops3.data(), nops3.size());

        size_t failOff = 999;
        Check(CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff),
              "Guard43 full 1.4.0-beta profiler block NOP + TLS strip passes");

        // Negative: corrupt interleaved real instruction at +0xAA inside profiler block
        const unsigned char badByte = static_cast<unsigned char>(g43.bytes[0xAA] ^ 0x01);
        mock.WriteBytes(g43.rva + 0xAA, &badByte, 1);
        Check(!CheckGuardAllowingMahoCalls(&mock.ctx, g43, failOff) && failOff == 0xAA,
              "Corrupted interleaved instruction inside NOP profiler block rejected");

        // Guard48 full 1.4.0-beta TLS strip (45 33 ED 90*9) + both emit blocks NOP'd
        VirtualExeMock mock48;
        const auto& g48 = Guards[48];
        mock48.WriteBytes(g48.rva, g48.bytes, g48.size);
        const unsigned char xorEcx12[12]{0x33, 0xC9, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        const unsigned char xorR13[12]{0x45, 0x33, 0xED, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        const unsigned char eb65[2]{0xEB, 0x65};
        const unsigned char eb55[2]{0xEB, 0x55};
        const unsigned char eb3f[2]{0xEB, 0x3F};
        std::vector<unsigned char> nops48a(0x84 - 0x3A, 0x90);
        std::vector<unsigned char> nops48b(0x2F0 - 0x2B1, 0x90);
        mock48.WriteBytes(g48.rva + 0x11, xorEcx12, sizeof(xorEcx12));
        mock48.WriteBytes(g48.rva + 0x1F, eb65, sizeof(eb65));
        mock48.WriteBytes(g48.rva + 0x26, xorR13, sizeof(xorR13));
        mock48.WriteBytes(g48.rva + 0x3A, nops48a.data(), nops48a.size());
        mock48.WriteBytes(g48.rva + 0x299, eb55, sizeof(eb55));
        mock48.WriteBytes(g48.rva + 0x29B, stripped12, sizeof(stripped12));
        mock48.WriteBytes(g48.rva + 0x2AF, eb3f, sizeof(eb3f));
        mock48.WriteBytes(g48.rva + 0x2B1, nops48b.data(), nops48b.size());

        Check(CheckGuardAllowingMahoCalls(&mock48.ctx, g48, failOff),
              "Guard48 full 1.4.0-beta TLS strips + profiler emit NOP blocks pass");
    }

    // 5. .maho-aware VerifyAndResolvePatchExpected & Publish
    {
        VirtualExeMock mock;
        Reset();
        for (const auto& patch : Patches) {
            mock.WriteBytes(patch.rva, patch.expected, patch.size);
        }

        // Redirect Patch[6] (0xE3B7A6), Patch[39] (0xE767CF), Patch[57] (0xE774CA) into [0x3E29300, 0x3E30500]
        Check(Patches[6].rva == 0xE3B7A6 && Patches[39].rva == 0xE767CF && Patches[57].rva == 0xE774CA,
              "Patch[6], Patch[39], Patch[57] RVAs match");
        mock.PatchRel32ToTarget(Patches[6].rva + 0, 0x3E29300);
        mock.PatchRel32ToTarget(Patches[39].rva + 3, 0x3E2E200);
        mock.PatchRel32ToTarget(Patches[57].rva + 3, 0x3E30500);

        // Sync mock `memory` map used by fake MutationService::Commit to match live mock exe bytes
        for (const auto& patch : Patches) {
            Bytes live(patch.size);
            Check(TryReadBytes(mock.base + patch.rva, live.data(), patch.size), "read mock patch bytes");
            memory[patch.rva] = live;

            std::array<unsigned char, 32> resolved{};
            size_t diffOff = 0;
            unsigned char got[8]{};
            size_t dumpLen = 0;
            Check(VerifyAndResolvePatchExpected(&mock.ctx, patch, resolved, diffOff, got, dumpLen, true),
                  "VerifyAndResolvePatchExpected passes for all 274 patches including maho-redirected E8");
        }
        Check(mock.checkExpectedMismatchCount == 0, "Patch verification triggers zero CheckExpectedBytes mismatches");

        MutationService service{
            .serviceSize = MutationServiceSize,
            .serviceVersion = 1,
            .beginTransaction = Begin,
            .stageBytePatch = Stage,
            .commit = Commit,
            .cancelTransaction = Cancel
        };
        Check(Publish(&mock.ctx, &service, 65536, []() { return true; }) == Publication::Active,
              "Publish with live maho-redirected patches succeeds strict Commit memcmp");
        Check(staged.size() == std::size(Patches) && commitCalls == 1 && !cancels,
              "Publish committed all 274 patches without cancel");

        // Out-of-range E8 target (0x4000000) must be refused
        staged.clear();
        commitCalls = 0;
        mock.PatchRel32ToTarget(Patches[6].rva + 0, 0x4000000);
        std::array<unsigned char, 32> badResolved{};
        size_t diffOff = 0;
        unsigned char got[8]{};
        size_t dumpLen = 0;
        Check(!VerifyAndResolvePatchExpected(&mock.ctx, Patches[6], badResolved, diffOff, got, dumpLen, true),
              "Out-of-range E8 target (0x4000000) refused");
        Check(Publish(&mock.ctx, &service, 65536, []() { return true; }) == Publication::Refused,
              "Publish refuses out-of-range E8 target");
        Check(cancels == 1 && commitCalls == 0, "Refused Publish cancels transaction without committing");

        // Prefix byte corruption on Patch[39] (corrupt 0x8D at +0) must be refused
        mock.PatchRel32ToTarget(Patches[6].rva + 0, 0x3E29300);
        const unsigned char badPrefix = 0x90;
        mock.WriteBytes(Patches[39].rva, &badPrefix, 1);
        Check(!VerifyAndResolvePatchExpected(&mock.ctx, Patches[39], badResolved, diffOff, got, dumpLen, true) &&
              diffOff == 0,
              "Prefix byte corruption on Patch[39] refused at +0");
        Check(Publish(&mock.ctx, &service, 65536, []() { return true; }) == Publication::Refused,
              "Publish refuses prefix corruption on Patch[39]");
        Check(mock.checkExpectedMismatchCount == 0, "Refused patches trigger zero CheckExpectedBytes mismatches");
    }
}
} // namespace

int main() {
    using Expansion::Publication;
    MutationService service{
        .serviceSize = MutationServiceSize,
        .serviceVersion = 1,
        .beginTransaction = Begin,
        .stageBytePatch = Stage,
        .commit = Commit,
        .cancelTransaction = Cancel
    };
    const PluginContext ctx{};
    const auto privateArena = reinterpret_cast<uintptr_t>(
        VirtualAlloc(nullptr, ExpansionProfile::ArenaBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Check(privateArena != 0 && Expansion::RegisterUnwind(privateArena), "private selector unwind registration");
    Check(Expansion::CopyBridges(privateArena, 65536), "private leaf bridges relocate external tails");
    for (const auto& blob : ExpansionProfile::Blobs) {
        const auto copied = reinterpret_cast<const unsigned char*>(privateArena + blob.offset);
        for (size_t at = 0; at < blob.size; ++at) {
            if (blob.externalDisplacement && at >= blob.externalDisplacement && at < blob.externalDisplacement + 4) continue;
            Check(copied[at] == blob.bytes[at], "bridge internal bytes retained");
        }
        if (blob.externalDisplacement) {
            int32_t prior{}, actual{};
            std::memcpy(&prior, blob.bytes + blob.externalDisplacement, 4);
            std::memcpy(&actual, copied + blob.externalDisplacement, 4);
            Check(static_cast<int64_t>(actual) == static_cast<int64_t>(prior) - 65536, "external tail stays in original image");
        }
        DWORD64 base{};
        Check(!RtlLookupFunctionEntry(privateArena + blob.offset, &base, nullptr), "stack-neutral bridge uses leaf unwinding");
    }
    if constexpr (ExpansionProfile::Side == 22) {
        Check(!Expansion::CopyBridges(privateArena, INT64_C(1) << 40), "out-of-range external tail refused");
    }
    std::memcpy(reinterpret_cast<void*>(privateArena + ExpansionProfile::CodeOffset), ExpansionProfile::Selector, sizeof(ExpansionProfile::Selector));
    for (const auto& point : ExpansionProfile::ControlPoints) {
        DWORD64 base{};
        const auto pc = privateArena + ExpansionProfile::CodeOffset + point.offset;
        const auto function = RtlLookupFunctionEntry(pc, &base, nullptr);
        if (ExpansionProfile::Selector[point.offset] == 0xc3) {
            Check(!function, "RET uses leaf unwind after POPFQ");
            continue;
        }
        Check(function && base == privateArena, "selector instruction has registered unwind metadata");
        DWORD64 stack[]{0x202, 0x12345678};
        CONTEXT context{};
        context.Rip = pc;
        context.Rsp = reinterpret_cast<DWORD64>(point.flagsPushed ? stack : stack + 1);
        context.R13 = 0x1357;
        context.R14 = 0x2468;
        PVOID handler{};
        DWORD64 frame{};
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, function, &context, &handler, &frame, nullptr);
        Check(context.Rip == 0x12345678 && context.Rsp == reinterpret_cast<DWORD64>(stack + 2) &&
              context.R13 == 0x1357 && context.R14 == 0x2468,
              "Windows unwinds every selector instruction to caller with registers intact");
    }
    Expansion::arena = privateArena;
    Expansion::ReleaseUncommitted();

    // Verify cross-mod / Vanilla shader candidate path discovery
    PluginContext modCtx{};
    modCtx.activeMod = "Reimagined";
    modCtx.pluginConfigPath = L"F:\\game\\mods\\Reimagined\\d2rloader\\config\\ultrawide.toml";
    const auto modCandidates = Expansion::BuildShaderCandidates(&modCtx, L"F:\\game\\");
    Check(modCandidates.size() >= 4, "active mod produces mod + fallback shader candidates");
    Check(modCandidates[0].path == L"F:\\game\\mods\\Reimagined\\Reimagined.mpq\\data\\hd\\tc22sh\\" &&
          modCandidates[0].useRelativeMpqPrefix, "first candidate is activeMod MPQ directory");

    PluginContext vanillaCtx{};
    vanillaCtx.activeMod = nullptr;
    vanillaCtx.pluginConfigPath = L"F:\\game\\d2rloader\\config\\ultrawide.toml";
    const auto vanillaCandidates = Expansion::BuildShaderCandidates(&vanillaCtx, L"F:\\game\\");
    Check(!vanillaCandidates.empty() && !vanillaCandidates[0].useRelativeMpqPrefix, "vanilla candidate uses direct OS path prefix");
    std::string formattedPrefix{};
    Check(Expansion::FormatUtf8PathPrefix(L"F:\\game\\d2rloader\\data\\hd\\tc22sh\\", formattedPrefix) &&
          formattedPrefix == "F:/game/d2rloader/data/hd/tc22sh/", "UTF-8 forward-slash prefix formatting");

    Startup::Summary empty{};
    Check(Expansion::Empty(empty), "initial zero state");
    for (size_t i = 0; i < 5; ++i) {
        auto used = empty;
        used.nonzeroBytes[i] = 1;
        Check(!Expansion::Empty(used), "occupied relocated array refused");
    }
    auto used = empty;
    used.maskPointer = 1;
    Check(!Expansion::Empty(used), "retained leave-game resources refused");

    for (unsigned failure : {1U, 127U, static_cast<unsigned>(std::size(ExpansionProfile::Patches))}) {
        Reset();
        const auto original = memory;
        failStage = failure;
        Check(Expansion::Publish(&ctx, &service, 65536, []() { return true; }) == Publication::Refused, "stage failure refused");
        Check(memory == original && !commitCalls && cancels == 1, "stage failure changes no native or shader path bytes");
    }
    Reset();
    Check(Expansion::Publish(&ctx, &service, 65536, []() { return true; }) == Publication::Active, "complete paired publication");
    Check(staged.size() == std::size(ExpansionProfile::Patches) && commitCalls == 1 && !cancels && memory.at(0xd967a8)[0] == 0xe8,
          "selector and all cache edits share one commit");

    TestNativeGuardsAndMahoPatches();

    std::puts("Expansion startup, cross-mod shader resolution, relocation, native guard, and paired transaction tests passed.");
}
