# `d2rds` Universal-Host Compatibility & Native Contracts (`D2R-Mods`)

**Date:** 2026-11-01  
**Cross-Repo Master Document:** `I:\D2R-Mods-Research\docs\d2rds-multi-instance-and-plugin-audit.md`

---

## 1. Architectural Model: Dual-Path with `d2rds`-First Priority

When developing or auditing plugins in `I:\D2R-Mods` and `I:\d2rl-plugins`:
1. **Primary Production Path (`d2rds` Universal Host):** Every multiplayer/Ladder game is hosted on a headless `d2rds` instance (`-d2rds`, `-d2rds-instance 0..7` on ports `4000..4007` / `8080..8087`), and **every player is a remote joined TCP/IP client**.
2. **Offline / Single-Player Fallback Path:** Local Single-Player (and local player-hosted TCP/IP) paths using `ThreadService::runOnGameThread` remain supported as a clean fallback. Plugins that patch local `D2Game` combat/spawn mechanics without a server counterpart (`floating-damage`, `running-defense`, and `ultrawide`'s server monster pop-in/AI patches) are scoped to offline/single-player by design.

---

## 2. Key Native Contracts for `d2rds` & Remote Joined Clients

### 2.1 Server-Side Execution Scopes on `d2rds`

On a headless `d2rds` process (`PluginRole::Server`), `ThreadService::runOnGameThread` always returns `D2RL::Threads::Result::Unavailable` (`2`) because `D2RCore.dll`'s game-thread queue drain (`D2RCore.dll+0x493620`) requires a non-null local player game (`RDX != nullptr`).

Two distinct mechanisms exist for server-side plugin execution on `d2rds`:

| Mechanism | Location / RVA | `D2RCore.dll` TLS `+0x1c38` (`D2GameStrc*`) | SDK `getPeerPlayer` / `InventoryService` / `ItemService` | Multi-Plugin Ownership |
|---|---|---|---|---|
| **`D2RLServerThread::ServiceV1`** (`"d2rds"` / `"server-thread"`) | `D2R.exe+0x401FB0` (`RunServerLoop` `GetProcessTimes` hook in `d2rds`) | `0` (`nullptr`) — runs outside per-game ticks | **Unavailable** (`getPeerPlayer` at `D2RCore.dll+0x4578d0` checks `TLS +0x1c38 != 0`) | **Unlimited** (`PluginCommunicationService`; default standard pattern) |
| **`GemBag::ServerFrame`** (`plugins/gem-bag-ui/src/server_frame.cpp`) | `D2RCore.dll+0x4939c3` (`E8` call site inside `DispatchRva = 0x493800` -> `DrainRva = 0x493620`) | **Active `D2GameStrc*`** (`TlsIndexRva = 0x7df224`, `TlsGameOffset = 0x1c38`) | **Available** for players in the currently-ticking `D2GameStrc*` (returns `NotFound`/`NotConnected` while ticking other games on the same `d2rds` instance) | **Single-owner** (16-byte `InterlockedCompareExchange128` guard on `0x4939c0`) |

### 2.2 Multi-Game Invariants on a Single `d2rds` Instance

- A single `d2rds` instance hosts up to ~32+ games concurrently in `hGameArray` (`D2R.exe+0x2A9C020`, `1024` handles, resolved via `GetGameByHandle` at `0x4062F0`).
- **Unit IDs (`dwUnitId` at `D2UnitStrc+0x08`) and Item `runtimeId`s are allocated per-game, NOT per-process.** The first player in every hosted game on a `d2rds` instance typically has `playerId == 1`.
- When using `D2RLServerThread::forEachClient(visitor, userData)` (which walks `s_pClientList` at `D2R.exe+0x2A9BE58`), plugins **must**:
  1. Disambiguate players across games using `(playerId, characterName)` and the `void* game` (`D2GameStrc*`) pointer passed to the visitor.
  2. Never inspect or mutate units belonging to a `D2GameStrc*` other than the requester's `game`.
  3. Never broadcast `playerId`-keyed state to all connected peers on a `NetworkService` channel without filtering recipients by `D2GameStrc*`.
- When using `GemBag::ServerFrame` (`D2RCore.dll+0x4939c3`), if `network->getPeerPlayer` returns `NotFound` or `NotConnected` because `d2rds` is currently ticking a *different* hosted game, the job **must be re-queued/deferred** (for up to 7 seconds) rather than dropped (`1dcfff7`).

### 2.3 Object Pool Expansion (1 GiB in 64 MiB Chunks) & `VirtualQuery` Prohibition

- `d2rds` grows `s_gameObjectPool` (`D2R.exe+0x2A9C230`) by `object_pool_extra_mb = 1024` MiB via `TLSF_AddPool` (`D2R.exe+0x538410`) in sixteen separate **64 MiB `VirtualAlloc` chunks** (`b122d55`).
- Because Windows `VirtualQuery` walks page table entries to the end of a contiguous `VirtualAlloc` region to compute `RegionSize`, calling `VirtualQuery` per pointer inside a server-side inventory/unit walk or engine hook stalls the single `d2rds` server loop thread across all hosted games.
- **Rule:** Never call uncached `VirtualQuery` per pointer on server paths. Use zero-syscall SEH page probing (`Probe()` touching 1 byte per 4 KiB page under `__try / __except` and re-arming `PAGE_GUARD` on `STATUS_GUARD_PAGE_VIOLATION`) or direct `memcpy` on engine-supplied pointers.

### 2.4 Remote Joined Client Native Contracts

On every player client connected to `d2rds`:
- `ThreadService::runOnGameThread` returns `D2RL::Threads::Result::Unavailable` (`2`).
- `ItemService::editNativeItem` returns `D2RL::Items::Result::Busy` (`6`).
- `ItemService::getItemInfo` on the UI thread reports `itemSeed == 0`.
- `UNITS_GetGame` (`D2R.exe+0x48FF00`) and `GameGlobalRva` return `nullptr` (`0`).
- **Client-Side `D2UnitStrc*` Resolution (`D2CLIENT_FindClientSideUnit`):**
  - `D2R.exe+0x9A5D0` (`D2UnitStrc* __fastcall(uint32_t unitId, uint32_t unitType)`), imported by `D2RCore.dll` at slot `D2RCore.dll+0x7007A8` (witnessed at `D2RCore.dll+0x423048` inside `HandleSetWarpDestination16` `+0x08`: `48 8B 05 59 D7 2D 00`).
  - Alternatively, walk the client `UnitAny` hash table directly at `D2R.exe+0x2A23910` (`128` buckets × 8 bytes per unit type; type `0` = player, `1` = monster, `2` = object, `3` = missile, `4` = item).

---

## 3. `D2R-Mods` Plugin Classification Under Universal `d2rds` Hosting

| Plugin (`I:\D2R-Mods`) | Role | `d2rds` Multiplayer Status | Mechanism & Notes |
|---|---|---|---|
| `chain-hook` (`00-d2rl-chain-hook.dll`) | `Shared` | **Supported (`d2rds`-ready)** | Activates in `D2RLoaderGetPluginInfo()`, declares `PluginFlags::Shared`, temporarily restores pristine prologues across `InvokePluginLoad` (`0x4804D0`) so `d2rds::SymbolsBind` (`std::memcmp`) and `maps` (`ReadProcessMemory` whole-function hashes) pass over already-hooked RVAs, and reconciles private static MinHook (`BindAndSummon.dll`, `D2RLTooltipMinHook`) and raw `VirtualProtect` detours with `D2RCore.dll` inline hooks in either load order. |
| `controller-qol` | `Client` | **Supported (`d2rds`-ready)** | Uses `runOnGameThread` when local, and automatically switches to `Unavailable`-only remote client routes (`QolClientTransfer`, `0x15F660` belt placement, `0x159B30`/`0x2CF680` advanced-stash withdrawal, client placard ground-loot, and native identify) when connected to `d2rds`. |
| `inventory-deposit` | `Client` | **Supported (`d2rds`-ready)** | Uses `runOnGameThread` locally and falls back to `QolClientTransfer::BatchDeposit` on the UI thread when `runOnGameThread == Unavailable`. |
| `gem-bag-ui` | `Shared` | **Supported (`d2rds`-ready)** | Client sends RPC over `NetworkService`; host uses `runOnGameThread` locally or `GemBag::ServerFrame` (`D2RCore.dll+0x4939c3`) on `d2rds`, deferring cross-game jobs (`NotFound`/`NotConnected`) until the owning game's frame ticks. |
| `item-roll-ranges` | `Client` | **Supported (`d2rds`-ready)** | Operates on the UI thread via tooltip contribution callbacks, `ItemService::getItemInfo`, and client-side `D2UnitStrc*` stat lists. |
| `pyre-lootfilter` | `Client` | **Supported (`d2rds`-ready)** | Operates on client ground label / automap / sound hooks and reads client `UnitAny` structs (`D2R.exe+0x2A23910`) via SEH-guarded in-process reads. |
| `pyre-stashsearch` | `Client` | **Supported (`d2rds`-ready)** | Hooks client `BankPanel::Draw` and filters client stash UI widgets. |
| `always-show-sockets` | `Client` | **Supported (`d2rds`-ready)** | Hooks client `UI_BuildItemSocketOverlay` caller (`0x858990`). |
| `day-night-cycle` | `Client` | **Supported (`d2rds`-ready)** | Patches client lighting gate (`D2R.exe+0x833F9` / `D2RCore.dll+0x1CC970`) and schedules updates on `runOnUiThread`. |
| `map-assistance` | `Client` | **Supported (`d2rds`-ready)** | Uses `ItemService::getItemInfo` on hovered UI items. |
| `floating-damage` | `Client` | **Offline / Single-Player by design** | Reads `GameGlobalRva`, schedules `runOnGameThread`, and hooks server `SUnitDmg_Apply` (`0x44CE80`). No-ops cleanly on remote `d2rds` clients. |
| `running-defense` | `Client` | **Offline / Single-Player by design** | Server combat hooks (`0x44B7D7`, `0x44B9BB`, `0x347B10`, `0x347DA0`) only govern local single-player combat. |
| `ultrawide` | `Client` | **Client rendering `d2rds`-ready; pop-in/AI Offline by design** | Viewport pillarbox removal, HUD, and mouse/automap unclamp work in `d2rds` games; `monster_pop_in.h` (`0x4042A0`) and `monster_ai.h` (`0x366970`) are local-server patches for single-player only. |
