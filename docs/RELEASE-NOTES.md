# D2R Mods - 2026.12.02.1

Updates all 13 active PyreFly plugins to `1.4.0+rev.0` for D2RLoader `1.4.0` (plugin ABI 5) on D2R `3.4.95032`:

- **Still on D2RLoader `1.3.1`?** Keep using the last `1.3.1` release ([release-2026.11.16.2](https://github.com/Pyre-Flies/D2R-Mods/releases/tag/release-2026.11.16.2)), which stays up with all `1.3.1` builds including **Universal Chain Hook (`1.3.1+rev.8`)** and **Buff HUD (`1.3.1+rev.3`)**.
- **Full `1.4.0+rev.0` compatibility across the suite:** Updated **Always Show Sockets**, **Controller QOL Updates**, **Day Night Cycle**, **Floating Damage**, **Gem Bag UI**, **Inventory Deposit**, **Item Roll Ranges**, **Map Assistance**, **Pyre Loot Filter**, **Pyre Performance Optimizations**, **Pyre Stash Search**, **Running Defense**, and **Ultrawide** to D2RLoader `1.4.0` (plugin ABI 5) without touching protected core memory at runtime.
- **Ultrawide (`1.4.0+rev.0`) - 22x22 terrain & 7x7 pop-in fixes:** Updated terrain expansion, ground supply, and active-room guards for D2RLoader `1.4.0` so full `5120x1440` viewports render cleanly all the way to the corners alongside pillarbox removal, unclamped menus/automap, corner HUD, and extended AI range.
- **Pyre Performance Optimizations (`1.4.0+rev.0`) - Stealth build:** Retired Switches `4` (`spatial_collision`) and `9` (`freeze_shatter_fix`) since D2RLoader `1.4.0` handles both natively, while keeping Switches `1`–`3` and `5`–`8` active (`1` off by default). Legacy keys in existing `pyre-perf.toml` files are ignored cleanly.
- **Controller QOL, Stash Search & Inventory Deposit polish:** Added control bar hints (`LB+L3` bulk deposit, `R3` aim/search cues), hid the aim reticle while using the stash search menu, cleaned up controller/MKB dropdown alignment and button textures on `1.4.0`, and wired Controller QOL's hold-for-ranges toggle cleanly into Item Roll Ranges.
- **Complete checksum manifest:** Includes all 13 `1.4.0+rev.0` ZIPs and a full `SHA256SUMS` file.

Ran through the unit and packaging checks, plus tested all 13 updated plugins live in-game on D2RLoader `1.4.0-beta`.
