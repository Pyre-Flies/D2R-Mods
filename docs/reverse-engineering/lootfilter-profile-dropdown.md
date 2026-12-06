# Native Loot Filter Profile Dropdown & Controller Contracts

- **Date:** 2026-11-03
- **Consumer:** `pyre-lootfilter` (in-game filter profile selection candidate)
- **Modules:**
  - `D2R.exe` (`3.3.94995`, on-disk packed SHA-256 `93021DAD48533BCFCA8A95C69A0CC00CDB9008A3CE6CEBA1D04C7ACA71985A10`; unpacked `.text` snapshot SHA-256 `02C32A05F182C3F1F1B29D58B2B8DA735EADC080B5E13ACF8EA721A0648CE60D`)
  - `D2RCore.dll` (D2RLoader `1.3.1`, SHA-256 `2A868D013D2E0830BD2D9E04B918B19E46A73CF726C833E70D089B948FDEB5A2`)

---

## 1. Overview

D2R 3.x provides an in-game Loot Filter management panel (`LootFilterProfilePanel`, layout `data/global/ui/layouts/lootfilterprofilepanelhd.json`) containing a profile selector `DropdownListWidget` (`+0x178`) and an embedded `LootFilterProfileController` (`+0x168`) backed by the global `LootFilterConfig` singleton (`0x2358E20`, returned by `0x1BF9D0`).

While `D2RCore.dll` (`0x2C0400`) wraps `LootFilterItemPanel`, `LootFilterRuleDetailsRecyclingList`, `LootFilterRuleDetailsPanel`, and `LootFilterOptionsPanel` via `LookupWidgetFactory` (`0x853090`), **`D2RCore.dll` does not hook `LootFilterProfilePanel` or `LootFilterProfileController`**, leaving the profile dropdown and controller functions unhooked and available for plugin integration.

---

## 2. RVA Ledger (`D2R.exe` `3.3.94995` & `D2RCore.dll` `1.3.1`)

### 2.1 Widget Factory & `DropdownListWidget` Primitives (`D2R.exe`)

| RVA | Symbol / Role | Signature / Notes |
|---:|---|---|
| `0x80D70` | `FNV1a64` | `uint64_t(const uint8_t* str, uint64_t seed)` (prime `0x100000001B3`, basis `0xCBF29CE484222325`) |
| `0x8514E0` | `RegisterWidgetFactory` | Registers a UI widget factory callback by widget type name |
| `0x853090` | `LookupWidgetFactory` | `WidgetFactoryEntry*(const char* widgetTypeName)` (`D2RCore.dll` `.data` slot `0x700AD8`) |
| `0x89F760` | `Widget::FindChild` | `Widget*(Widget* parent, const char* childName)` (`D2RCore.dll` `.data` slot `0x7034D8`) |
| `0x8EFDD0` | `DropdownListWidget::SetOptions` | `void(DropdownListWidget* self, const blz::vector<blz::string>* options)` (each `blz::string` is `0x28` = 40 bytes) |
| `0x8EFBB0` | `DropdownListWidget::SetSelectedIndex` | `void(DropdownListWidget* self, uint8_t selectedIndex)` |

### 2.2 `LootFilterProfilePanel` (`0x14A0400..0x14A76C0`)

| RVA | Symbol / Role | Contract / Behavior |
|---:|---|---|
| `0x14A0489` | `RegisterWidget_LootFilterProfilePanel` | Registers `"LootFilterProfilePanel"` (`0x1FD4770`) factory |
| `0x14A0D30` | `LootFilterProfilePanel::LootFilterProfilePanel` | Initializes base panel (`0x8567F0`), embedded `LootFilterProfileController` at `this + 0x168` (`0x150F100`), child widgets (`0x14A0570`, `0x14A17C0`), and message dispatch table at `this + 0x1C0` |
| `0x14A17C0` | `LootFilterProfilePanel::BindChildWidgets` | Binds profile `DropdownListWidget*` at `this + 0x178`, empty-state text widget at `this + 0x188`, rule summary list (`RecyclingList`) at `this + 0x190`, and action buttons at `this + 0x180`, `this + 0x1A8`, `this + 0x1B0`, `this + 0x1B8` |
| `0x14A2400` | `LootFilterProfilePanel::RefreshAll` | Calls `0x14A6E80(this)` (`RefreshProfileDropdown`) followed by `0x14A70B0(this)` (`RefreshRulesList`) |
| `0x14A6E80` | `LootFilterProfilePanel::RefreshProfileDropdown` | Calls `0x150F630(this + 0x168, &optionsVec, &selectedIdx)`, then `0x8EFDD0(*(this + 0x178), &optionsVec)` (`SetOptions`) and `0x8EFBB0(*(this + 0x178), selectedIdx)` (`SetSelectedIndex`), **synchronously calls `0x14A7330(this, &dummyMsg)` (`OnProfileDropdownChanged`) while the vanilla dropdown is at index `0` (`"None"`)**, then updates button enable states and frees `optionsVec`. A plugin detouring `0x14A6E80` must not call original `0x14A6E80` (and should guard `0x14A7330` during refresh) so reopening the panel does not reset the active profile to `"None"`. |
| `0x14A70B0` | `LootFilterProfilePanel::RefreshRulesList` | Queries active profile rule count via `0x150EF50(this + 0x168)`. When rule count is `0`, displays the built-in localized empty-state text on `*(this + 0x188)` (`0x1FD4C08` when no profile is active, or `0x1FD4BF8` when the active profile has 0 rules) |
| `0x14A7330` | `LootFilterProfilePanel::OnProfileDropdownChanged` | Registered for `"DropdownListWidgetMessage"` (`0x1D7D9F0`). Reads the selected option string from `DropdownListWidget*` `*(this + 0x178)` (`+0xA18` when `+0xA0E != 0 && +0xA0F != 0`, else `+0x8A0`), calls `0x150FD80(this + 0x168, &selectedStr)`, then refreshes the rules list (`0x14A70B0`) and button state (`+0x180`) |

### 2.3 `LootFilterProfileController` (`0x150E520..0x1510570`) & `LootFilterConfig` (`0x1BF500..0x1C1000`)

| RVA | Symbol / Role | Contract / Behavior |
|---:|---|---|
| `0x1BF9D0` | `GetLootFilterConfig` | Returns global `LootFilterConfig*` singleton at `D2R+0x2358E20` (active profile name `blz::string` at `+0x20`, length at `+0x28`) |
| `0x1BF520` | `LootFilterConfig::ClearActiveProfile` | Empties active profile name at `config + 0x20` (`length = 0`) |
| `0x1BFA40` | `LootFilterConfig::FindProfileByName` | Case-insensitive hash lookup in `config` profile hash table |
| `0x1C0F10` | `LootFilterConfig::ActivateProfileByName` | Calls `0x1BFA40(config, name)`; if found, copies `name` into `config + 0x20` and returns `LootFilterProfile*` |
| `0x150EF50` | `LootFilterProfileController::GetActiveRuleCount` | Returns rule count (`uint8_t`) from `*(ctrl + 0x08)` (`activeProfile->rules.size`), or `0` if no profile is active |
| `0x150F100` | `LootFilterProfileController::Init` | Stores `GetLootFilterConfig()` (`0x1BF9D0`) into `*ctrl` (`panel + 0x168`) |
| `0x150F150` | `LootFilterProfileController::SelectRuleByIndex` | Opens `LootFilterRuleDetailsPanel` for rule `index` in `*(ctrl + 0x08)` |
| `0x150F630` | `LootFilterProfileController::BuildProfileDropdownList` | `void(LootFilterProfileController* ctrl, blz::vector<blz::string>* outOptions, uint8_t* outSelectedIndex)` — clears `outOptions`, pushes index `0` = localized `"@LootFilterNone"` (`0x1CD9DF8`), calls `0x150FA90` to gather sorted profiles from `*ctrl`, appends each profile name (`profile + 0x18`), and sets `*outSelectedIndex` |
| `0x150FA90` | `LootFilterProfileController::GatherSortedProfiles` | Iterates the profile hash table in `LootFilterConfig` and sorts entries via `0x150D4A0` (comparator `0x150ED80`) |
| `0x150FD80` | `LootFilterProfileController::SelectProfileByName` | `void(LootFilterProfileController* ctrl, const blz::string* selectedName)` — compares `*selectedName` against localized `"@LootFilterNone"`; calls `0x1BF520` (if `"None"`) or `0x1C0F10` (`ActivateProfileByName`), updates `ctrl[1]` (`panel + 0x170`), and persists the active profile name to player settings (`0xE98E0`) |

### 2.4 `D2RCore.dll` Native Loot Filter Widget Hooks (`D2RCore+0x2C0400`) & Coexistence Notes

- `D2RCore.dll` RVA `0x2C0400` (`InstallLootFilterWidgetHooks`) calls `LookupWidgetFactory` (`D2R+0x853090` via `D2RCore+0x700AD8`) to wrap:
  - `"LootFilterItemPanel"` (`0x61D348`) -> `0x2C08E0`
  - `"LootFilterRuleDetailsRecyclingList"` (`0x61D3A8`) -> `0x2C0A90`
  - `"LootFilterRuleDetailsPanel"` (`0x61D3D0`) -> `0x2C0B30`
  - `"LootFilterOptionsPanel"` (`0x61D3F0`) -> `0x2C0BB0`
- `D2RCore.dll` also rewrites two button messages in `data/global/ui/layouts/lootfilterprofilepanelhd.json` (`0x638050` / `0x6382C0`) from `PanelManager:OpenPanel:LootFilterNewProfileModal` / `LootFilterImportProfileModal` to `LootFilterProfilePanelMessage:OpenAddProfileDialog` / `OpenImportProfileDialog`.
- **Coexistence with `lobby-bridge.dll` (`0x86DD50` `TextBoxWidget::SetText`):**
  - `lobby-bridge.dll` installs an inline hook at `D2R+0x86DD50`, overwriting the first 14 bytes of `0x86DD50` with a jump stub (`FF 25 ...`).
  - Therefore, plugins calling `0x86DD50`, `0x8EFDD0`, `0x8EFBB0`, or `0x14A6DC0` must validate the 5-byte `E8` callsite instructions inside `0x14A6E80` / `0x14A70B0` (`0x14A6F35` -> `0x8EFDD0`, `0x14A6F46` -> `0x8EFBB0`, `0x14A7168` -> `0x14A6DC0`, `0x14A72DB` -> `0x86DD50`) rather than entry bytes of `0x86DD50`.
- **`NoRulesText` (`panel + 0x188`) Single-Line Layout Constraint:**
  - `0x86DD50` copies the input string into `widget + 0x88` and jumps (`E9`) to `0x86E570` (`TextBoxWidget::OnTextChanged`), which only runs `0x86DD80` (ellipsis truncation into `widget + 0x200`) when `*(uint8_t*)(widget + 0x1F6) != 0`.
  - In `lootfilterprofilepanelhd.json`, `NoRulesText` uses `$XLargeFontSize` inside a `1671 × 600` rect without multi-line wrapping enabled (`+0x1F6 == 0`), so raw `\n` (`0x0A`) bytes render as `*` glyphs and strings over ~48 characters overflow horizontally past the panel border. Keep `NoRulesText` strings single-line and `<= 46` ASCII characters.

### 2.5 Ground Item Label Placard State ("Show Items", `0x1FA780..0x1FAF80` & `0xCE450`)

- **State Array (`D2R+0x235D360` / `0x235D368`):**
  - `D2R+0x235D360` holds a `uint8_t*` to a 2-element boolean array (`count == 2` at `D2R+0x235D368`):
    - `states[0]` (channel `0`): **Filtered ground item placards** ("Show Items", queried by `0x1FAE30`).
    - `states[1]` (channel `1`): **Unfiltered ground item placards** ("Show All Items" / loot filter bypass, queried by `0x1FAE60`).
- **Key Functions:**
  - `0x1FAE90` (`SetShowItemsState(uint8_t channel, bool enabled)`): sets `states[channel] = enabled`.
  - `0x1FAF00` (`ToggleShowItemsState(uint8_t channel)`): toggles `states[channel] ^= 1`.
  - `0xCE450` (`RefreshShowItemsUi()`): syncs active UI state with `0x1FAEF0()` (`states[0] || states[1]`):
    - When `0x1FAEF0() != 0`: on KB/M (`0x77E10() == 0`), calls `0xCD7C0(0xC)` (`OpenPanel(0xC)` = `ItemLabelPanel`, setting `D2R+0x2A2ADA0 + 0xC = 1` once the local player unit is present) and sets `D2R+0x2A23764 = 1`; on Controller (`0x77E10() != 0`), sets `render[0x1F60] = 1` (`0x144640()`) and `D2R+0x2A23764 = 1`.
    - When `0x1FAEF0() == 0`: on KB/M, calls `0xC7D30(0xC)` (`ClosePanel(0xC)`), which invokes `0x14FE370` (`ItemLabelPanel::OnClose`) -> `0x1FA780` (zeros `states[0]` and `states[1]`).
  - **Game-Join Auto-Enable Note:** Never hook `0x14FE370` to re-enable placards, because `0x14FE370` also runs whenever the player presses `Alt` to toggle placards off (`0xCE450` -> `0xC7D30(0xC)` -> `0x14FE370`). Instead, arm a one-shot game-join flag when `!IsInGame()` or when `PanelManager` opens/closes `"HUDPanel"`, and on the UI thread call `0x1FAE90(0, true)` + `0xCE450()` until `states[0] == 1` and (on KB/M) `*(uint8_t*)(D2R+0x2A2ADA0 + 0xC) != 0`.

### 2.6 Native Audio Mixer, Channel Bus Hierarchy & Drop Sound Gain Pipeline (`0x19EB00..0x2007D0` & `0x83391E..0x83E947`)

| RVA | Symbol / Role | Contract / Behavior |
|---:|---|---|
| `0x1C8130` | `PlayUnitItemDropSound` | Resolves `sounds.txt` ID via `0x1C3420`, calls `0x1A0780(soundId, unit, delayFrames, 0, 0)`, and immediately attenuates the returned handle via `0x19F900(handle, 0xB4)` (`180/255 = 70.6%`) |
| `0x1A0C00` | `PlayNamedSound` | Looks up `soundName` in the `sounds.txt` name hash table (`s_gptDataTables+0x1208`) and forwards to `0x1A0780(soundId, unit, delayFrames, isLooping, 0)` without calling `0x19F900` (leaves `[slot+0x24] = 0xFF`) |
| `0x1A0780` | `AllocateActiveSoundSlot` | Allocates a `0x90`-byte active sound slot in `D2R+0x2A960A0` (`128` slots, index counter `0x2A90790`) with default instance volume `[slot+0x24] = 0xFF` (`255`) |
| `0x19F900` | `SetSoundHandleVolume` | `void(uint32_t handle, uint8_t volume)` — writes `volume` into `[slot+0x24]`; if the FMOD handle `[slot+0x00]` is already playing, calls `0x1FEAC0` -> `0x835D10` |
| `0x19EB00` / `0x1A1970` | `UpdateActiveSoundSlots` / `StartSoundSlot` | Per-frame audio tick: resolves 3D coordinates via `0x1A2030` (or `(0,0,0)` when `unit == nullptr`) and calls `0x1FE590(soundId, isLooping, pos, vel, slot+0x24, ...)` |
| `0x1FE590` | `DispatchSoundRow` | Reads `sounds.txt` row (`0x210`-byte stride in `D2R+0x2357A20`). Checks flags in `*(uint8_t*)(row + 0xB0)`: `IsMusic` (`0x1D996C8`), `Is2D` (`0x1D996D0`), `IsUI` (`0x1D996D8`). When `IsUI == 0`, multiplies `Volume Min..Max` (`row+0x08..0x09`) by the SFX volume byte (`0x2357A4C`). Calls `0x1FEB90` |
| `0x1FEB90` | `CreateSoundVoiceInstance` | Multiplies row volume by `instanceVolume` (`[slot+0x24] / 255`). When `IsUI == 0` and VO/UI ducking (`0x2357A54`) is active, scales volume by `70 / 100` (`0x46`, `-3.1 dB`); when `IsUI != 0`, skips ducking and sets `0x2357A58 = 1` (ducking non-UI sounds to `70%`). Calls `0x835060` with `is3D = (Is2D == 0)` |
| `0x835060` / `0x835D10` | `FMODVoice_Create` / `FMODVoice_SetVolume` | Converts `0..255` integer volume to `0.0..1.0f` (`vol * 0.003921569f`) at `voice + 0x898` and sets `voice + 0x8C5 = is3D` |
| `0x83391E` / `0x83D6B0` | `FMODVoice_UpdateMixerGain` / `GetSoundChannelBusGain` | Walks the `data/hd/global/excel/soundchannels.json` parent hierarchy (`0x98`-byte nodes in `D2R+0x246CA30`, count at `0x246CA38`), multiplying `*(float*)(node + 0x90) * *(float*)(node + 0x94)` at each level (`sfx/items_hd` `0.62996` -> `sfx/eax` `1.0` -> `sfx` `0.44545` -> `master` `0.944` = **`0.2649`**, `-11.5 dB`), then calls `0x83E464` -> `FMOD::ChannelControl::setVolume` (`0x83E947`) |
| `0x83D710` / `0x172370` / `0x38C03` | `SetSoundChannelSliderVolume` / `ApplyAudioSubcategorySlider` | When the user moves an Audio Options volume slider (`0x38600..0x39180`), `0x172370` calls `0x83D710(channelName, slider / 100.0f)`, updating `*(float*)(node + 0x94)` (`0.0f..1.0f`) in `D2R+0x246CA30` (32-bit FNV-1a hash at `node + 0x80`: `"sfx"` = `0xD01EC7FC`, `"sfx/items_hd"` = `0x86ED69F0`). `pyre-lootfilter` reads `sfx` and `sfx/items_hd` `+0x94` sliders (`ReadItemsSliderVolumeByte`) and applies `round(255 * sfxSlider * itemsSlider)` via `0x19F900` so `Filter01..16` on `Channel = master` honor both the **Items** and **Sound Effects** sliders without the static `-11.5 dB` bus cut |
| `0x2007D0` | `LoadSoundRowFileBuffer` | Resolves `FileName` (`row+0x12`) via `0x200CD0` under `data/hd/global/sfx/` (`0x1CE3BF8`) when `HDOptOut == 0` |

