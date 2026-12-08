# KaiVesper

**Native Switch 2 hbmenu application (`kaivesper.nro`) for `kaiHEN 20261201.1+` Built-in LayeredFS & legacy patched `kaiHEN`** — by **sank-kab** *(v0.7.0-beta)*

> [!TIP]
> ### New to KaiVesper? Start Here — Complete Step-by-Step Beginner's Guide!
> First time setting up `kaiHEN`, **KaiVesper-Prep**, Hosts (`SW1` / `SW2` / `S2E`), **SD Direct Saves**, Mods, or USB MTP?
> 👉 **[Read GUIDE.md — Complete Beginner's Tutorial](GUIDE.md)**

---

> [!CAUTION]
> ### Anti-Piracy & Legal Disclaimer
> **KaiVesper does NOT support, facilitate, or condone software piracy.**
> - This project contains **zero** Nintendo proprietary code, keys, firmware, signed binaries, or copyrighted game assets.
> - KaiVesper **cannot** decrypt encrypted `.nsp`, `.xci`, `.nca`, or DRM-protected packages and includes **no** DRM-bypass, key-derivation, or signature-patching functionality.
> - This software is intended strictly for **homebrew development, modding, and loading unencrypted files dumped legally from software you personally own** on your own console.
> - "Nintendo" and "Nintendo Switch" are registered trademarks of Nintendo Co., Ltd. This project is an independent open-source effort and is not affiliated with or endorsed by Nintendo.

> [!WARNING]
> ### Console Safety, Save Data & No-Warranty Disclaimer
> **USE ENTIRELY AT YOUR OWN RISK.**
> - KaiVesper operates in RAM on a live homebrew environment (`kaiHEN`) and interacts with Switch 2 filesystem redirection and save-data mounting (`save:/`).
> - While KaiVesper does **not** write to NAND system partitions, **beta homebrew software can crash, freeze, corrupt save data, trigger unexpected system errors, or potentially render your console unstable or unusable ("brick")** if misused or combined with incompatible firmware/homebrew.
> - Always maintain independent backups of your important save data and microSD card. Never use your primary Nintendo Account online while running homebrew modifications.
> - This software is provided **"AS IS"**, without warranty of any kind, express or implied, as detailed in the GPL-2.0 license. The author (`sank-kab`) assumes **zero liability** for any console damage, bricking, ban, or data loss.


> [!IMPORTANT]
> ### Upgrading to `v0.7.0-beta` (Weak-Host Compatibility Overhaul + Bidirectional `meta.bin` Merge)
> Coming from **`v0.6.x`**, `v0.5.x`, `v0.4.x`, or `v0.3.x`? Your existing games and saves are preserved — follow the steps in **[How to Upgrade from Older Versions](#how-to-upgrade-from-older-versions-v06x--v05x--v04x--v03x)** below. **Important:** to unlock bidirectional `RemoteMemorySize` / `SystemResourceSize` merging and XOM/ShadowStack cleanup on mismatched Hosts, **rebuild patched `kaiHEN 20261201.1`** in **KaiVesper-Prep `v0.7.0-beta`**, **reboot your Switch 2 once**, and **re-activate your active game** in KaiVesper so the new BTI-safe Stand-in module is injected.

---

## Overview

**KaiVesper** is a standalone native Switch 2 homebrew application (`1280×720` anti-aliased GUI with D-Pad, Analog Stick, and Touchscreen support) that manages unencrypted **Switch 2 (`SW2`)**, **Switch 2 Edition (`S2E`)**, and **Switch 1 (`SW1`)** `ExeFS` + `RomFS` + `AOC` profiles directly from the console — with **zero-reboot Hot-Swapping**, an embedded **Service Stand-in** (`SD Direct Saves` + virtual `AOC` + `SAC` stubbing), a 3-slot **Console Host scanner (`SW1` / `SW2` / `S2E`)**, built-in **on-console `romfs.bin` packing**, and automatic **Save Isolation & Legacy Save Migration**.

Pairs seamlessly with **[KaiVesper-Prep](https://github.com/Sank-kab/KaiVesper-Prep)** (native Windows preparation tool).

---

## Features

- **4-Tab Native Console UI (1280×720, Touch + Controller):**
  - **Games:**
    - **3 Dedicated Game Sections (`SW2` · `S2E` · `SW1`):** automatically separates native **Switch 2 (`SW2`)**, **Switch 2 Edition (`S2E`)**, and **Switch 1 (`SW1`)** profiles into dedicated header pills (switch via **`[ZR]`** or Touchscreen) with **real cover art (`icon.jpg`)** and **clean display titles / versions (`vesper.info`)**.
    - **Embedded Service Stand-in v2 + Host Virtualization (`NX2STANDIN-HST1`) + SD Direct Saves + Virtual AOC:** automatically injects KaiVesper's ARMv8.5 BTI-safe (`-mbranch-protection=bti`, `bti c`) userland stand-in into the first free `subsdk` slot on 64-bit titles (no `[modules] attach = 1` required!), bringing full weak-Host compatibility:
      - **Safe 3-Tier Service Resolution:** dynamically probes lower-privilege Host alternatives (`:u1`, `:su`, `:sc`, `:c`, `:aa`), bridges Switch 2 `aud:u` (`cmd 0/1/2`) for legacy `audin/audout/audren:u`, escalates strictly offline/hardware services via `henGetServiceManager()` *(online & telemetry services such as `bsd:u`, `ssl`, `nifm:u`, `nsd:u`, `sfdnsres`, `prepo:u`, `erpt:c`, `friend:u`, `olsc:u`, `npns:u`, `nim:*`, `bcat:u`, `ldn:u`, `aoc:u`, and `fsp-srv` are always excluded for ban safety)*, and returns smart stateful offline stubs for the rest.
      - **`appletOE` & NACP Virtualization:** automatically dismisses startup logos on `Manual Logo` Hosts via weak-linked `nn::oe::FinishStartupLogo()`, synthesizes `PreselectedUser` (`AccountLaunchParameter`, Domain + Plain + `Control` + `HipcAutoSelect` + `rtld` `nn::account` fallback) so titles boot even on `StartupUserAccount = 0` Hosts, spoofs `GetDesiredLanguage` to your console language on single-language Hosts, virtualizes `EnsureSaveData` / `ExtendSaveData` / `CreateCacheStorage` / `GetSaveDataSize` on 0 MB save Hosts, and stubs `GamePlayRecording` on `VideoCapture = 0` Hosts.
      - **SD Direct Saves + Always-On AOC Isolation + Thread/XOM Resilience:** routes Account, Device, Temp, Cache, and `BCAT` saves straight to `sdmc:/vesper/sd_saves/<game>/<uid>/` with prequel save filtering and 256 MiB free-space clamping, keeps virtual `aoc:u` active even at `count = 0` so Host DLCs/Upgrade Packs never leak into target games, supports FW 23 `cmd 212` (`ForBatchRead`), clamps thread core/priority masks deterministically via `svcGetInfo` (`0x08`/`0x0D`/`0x0F`), adds `ro:dmnt` XOM (`Perm_X`) read fallback + chunked `kaihenWriteCode()` writes (`<= 64` ranges), and includes safe ELF64 `rtld` interposition fallback for zero-`ldr:ro` Hosts.
    - **Host Compatibility Traffic Light (Green / Amber / Red):** compares each game's `vesper.info` (`SW1`/`SW2`/`S2E` class, `SAC` services, save/cache quota, `meta.bin`, IPS patches, AOC count) against the matching Host's real `NACP` capabilities.
    - One-press cold install into `FS` on first load, followed by **instant zero-reboot Hot-Swapping** between games within the same `kaiHEN` session — and press **`[A]`** a second time on an `ACTIVE` game to **Quick Launch** your Host directly (including `app_tid` resolution for Switch 2 Edition Hosts)!
    - **Built-in Mod & IPS Patch Manager (`>`):** toggle individual `.ips` / `.ips32` mods **ON / OFF** right on Switch 2 (`.ips32` ↔ `.ips32.disabled`), plus an **automatic on-console `.pchtxt → .ips32` compiler** (just drop IPSwitch `.pchtxt` mods inside `exefs_patches/`!).
    - Supports packed `exefs.nsp` + `romfs.bin`, loose unencrypted `exefs/` (preserving the Host's signed `main.npdm` while dynamically merging unsigned `META` `RemoteMemorySize`, `SystemResourceSize`, `MainThreadStackSize`, `EnableAliasRegionExtraSize`, and 32-bit flags from `exefs/meta.bin` in RAM and stubbing unused Host `subsdk*` modules), automatic **`romfs.replace`** for instant `< 1 ms` full-game mounting on `kaiHEN 20261201.1+`, loose `romfs/` (auto-packed once into `romfs.bin` directly on-console with live progress!), **FAT32 split `romfs.bin/` (`00`, `01`, …)** *(experimental — not yet tested on physical FAT32 microSD hardware)*, and `exefs_patches/` (`.ips`, `.ips32`, `.pchtxt`).
  - **Hosts:**
    - Automatically enumerates installed **Switch 1 (`01...`)**, native **Switch 2 (`04...`)**, and **Switch 2 Edition (`S2E`)** applications via `ns` + `ncm` (requiring actual Switch 2 base or patch + Upgrade Pack content, avoiding false positives on SW1 games with SW2 compatibility patches) with their **real console icons** (including FW 20/21+ compressed NACP titles and large Switch 2 control data).
    - **3 Independent Host Slots (`SW1` | `SW2` | `S2E`):** shown in a 3-column summary bar and persisted in `sdmc:/vesper/hosts.cfg`, with a 4-state **`[X]`** filter (`All / SW1 / SW2 / S2E`). Native `SW2` games automatically route to your `SW2` Host while `S2E` games automatically route to your `S2E` Host — zero manual Host switching!
    - **Host Quality Traffic Light (Green / Amber / Red):** grades every installed title (`Best Host` / `Manual Logo (Prep OK)` / `Limited`) and displays its real `NACP` capabilities (`Switch 2 Ed.`, `Auto Logo`, `Save MB`, `Cache`, `LDN`, `BCAT`).
  - **Saves & System:**
    - **Service Stand-in (`ON` / `ON + Log` / `OFF`) & SD Direct Saves Toggles + Auto Legacy Migration:** cycle **`Service Stand-in (SAC+AOC)`** through **`ON`** (default, zero overhead), **`ON + Log`** (writes flush-immediate runtime diagnostics to `sdmc:/vesper/standin.log` including live `svcGetInfo` memory/resource snapshots and `svcMapPhysicalMemory` errors, plus a read-only Host NACP & `erpt:r` diagnostic audit in `sdmc:/vesper/host_npdm_audit.txt`), or **`OFF`**, and toggle **`SD Direct Saves (No Swap)`** directly from the console. When SD Direct Saves is ON, any pre-existing saves under `sdmc:/vesper/saves/` are automatically migrated to `sdmc:/vesper/sd_saves/` on first launch, and any previously swapped NAND save is safely restored to `_stock`.
    - **Same-Account Save Isolation & Direct Restore UI:** when SD Direct Saves is OFF, automatically backs up and swaps `save:/` per profile on the same Switch 2 account, with 1-click **`Restore _stock NAND Save`** and **`Restore Factory Backup`** (`_stock_initial_backup`). Press **`[ZR]`** right inside Saves & System to switch Host sections!
    - **Built-in `kaihen.ini` Manager (`sdmc:/kaihen/config/kaihen.ini`):** toggle **`[layeredfs] enabled`**, cycle **`[hbloader] override_key`** (`R` / `ZR` / `L` / `ZL` / `PLUS` / `MINUS`), and toggle **`[modules] attach`** (cheat plugins) directly from Switch 2 while preserving any custom `[game.*]` / `[log]` sections.
    - **System Health & Diagnostics:** displays KaiVesper version, `kaiHEN` (`Patched MetaMerge + DirectRomfs` vs `Stock`) & `FS Engine` status, **MicroSD free / total space**, library health counts (`SW2 | S2E | SW1 | meta | IPS | icons`), Host/account switching (`[ZR]` / `[ZL]`), and a safe **read-only FS & Save check (`[B]`)**.
  - **Guide:** Built-in quick-start guide directly inside the app.

---

## Requirements

1. **Nintendo Switch 2** running **FW 23.0.1** with **`kaiHEN 20261201.1+`** (our patched `20261201.1` build is recommended — works with both **SmileBASIC** and **Civ VII Semi-Untethered**; stock `20261201.1` and legacy patched `20261117.1` are also supported) and **hbmenu**.
2. **exFAT-formatted microSD card** *(recommended; FAT32 split `romfs.bin/` `00..63` support for `kaiHEN 20261201+` is included as an **experimental** feature and has not yet been tested on physical FAT32 microSD hardware)*.
3. At least one legally installed **Switch 2 (`04...`)** and/or **Switch 1 (`01...`)** title on your console to act as a Host container *(prefer titles marked **`Auto Logo (Best)`** in the Hosts tab)*.

---

## How to Upgrade from Older Versions (`v0.6.x` / `v0.5.x` / `v0.4.x` / `v0.3.x`)

Follow these steps in order for a smooth upgrade (your existing games and saves are preserved):

1. **(Optional safety step) Back up your saves:**
   - In **[KaiVesper-Prep](https://github.com/Sank-kab/KaiVesper-Prep)**, click **`Backup Saves`** in the top bar (works over MicroSD reader or USB MTP) to keep a copy of `sdmc:/vesper/sd_saves/` and `sdmc:/vesper/saves/` on your PC.
2. **Update KaiVesper-Prep (Windows) & `kaivesper.nro`:**
   - Download the latest **[KaiVesper-Prep](https://github.com/Sank-kab/KaiVesper-Prep/releases)** (`v0.7.0-beta`).
   - Copy **`kaivesper.nro`** from the [Releases](../../releases) page to `SD:/switch/kaivesper.nro` (or click 1-click **`Update kaivesper.nro`** in KaiVesper-Prep's top bar).
3. **Rebuild patched `kaiHEN 20261201.1` *(strongly recommended even if coming from `v0.6.x`!)*:**
   - Open KaiVesper-Prep → **`kaiHEN (Patch & Launch)`** tab and click **`Patch & Build kaiHEN 20261201.1 (LFS + meta.bin + Civ)`** so you get the new **bidirectional `RemoteMemorySize` (`0x10`) & `SystemResourceSize` (`0x14`)** auto-merge, **XOM (`0x80`) & FW 23 `EnableShadowStack` (`0x01`)** cleanup, decoupled `0x20`, and unified SW1 address-space merging.
   - If you use **Civ VII (Semi-Untethered)**, click **`Install kaiHEN to SD`** to update `/kaihen/bin/hen/main` and `/kaihen/hen/main` on your microSD.
   - **Reboot your Switch 2 completely once** before launching the new `kaiHEN` (an older `kaiHEN` resident stays in RAM until reboot!).
4. **(Recommended) Re-patch existing SD games & re-activate active titles:**
   - In KaiVesper-Prep `v0.7.0-beta`, select your **MicroSD drive** (or Switch 2 over USB **OunceMTP / `kai-mtp`**) and click **`Patch Existing SD Games`** (takes seconds, never touches `romfs.bin`). This fixes Switch 2 `paciasp` BTI stubs, scans `subsdk0..9` (Unity/`il2cpp` games), fixes leaf `retab`/`retaa` hooks, and stops baking unnecessary `MountCacheStorage -> RamDisk` patches.
   - *(Note for `v0.6.0-beta` upgraders: if a Switch 2 game already had an older `ProfanityFilter` patch pre-baked into `exefs/sdk` or in `exefs_patches/` and still closes on launch, either disable that `.ips32` in KaiVesper's `[>]` Patch Manager — `v0.7.0-beta`'s Stand-in handles `ngc:u` automatically — or restore a clean `exefs/sdk` and re-patch.)*
   - In **KaiVesper** on Switch 2, **re-select your active game** (toggle Stock `[X]` and press `[A]` again, or swap games) so the new `v0.7.0-beta` Stand-in `subsdk` is injected into `exefs/`.
5. **Check your Hosts in KaiVesper (`SW1` / `SW2` / `S2E`):**
   - Open **KaiVesper** on Switch 2 → **`Hosts`** tab (`[R]`).
   - Make sure you have a **native `SW2` Host** selected for standard Switch 2 games, an **`S2E` Host** selected if you run Switch 2 Edition profiles, and an **`SW1` Host** for Switch 1 games. *(Titles marked `Host requires NSO/Online Auth` (`startAcc=2`) require an online license check and cannot boot offline; titles with `Manual Logo`, `StartupUserAccount=0`, `VideoCapture=0`, or mismatched `RemoteMemorySize`/`SystemResourceSize` are now handled automatically by `v0.7.0-beta` + patched `kaiHEN`!)*
6. **Launch your games — legacy saves migrate automatically:**
   - With **SD Direct Saves** enabled (default), the first time you load an existing game KaiVesper automatically copies your old save from `sdmc:/vesper/saves/` into `sdmc:/vesper/sd_saves/<game>/<uid>/` and safely restores `_stock` on your Host's NAND if an older swap was active.
   - If you prefer the old NAND save-swap behavior, you can toggle **SD Direct Saves** OFF anytime in **Saves & System**.

---

## Installation & Quick Start

1. Download **`kaivesper.nro`** from the [Releases](../../releases) page and copy it to:
   ```text
   SD:/switch/kaivesper.nro
   ```
2. Launch **hbmenu** under patched **kaiHEN** and open **KaiVesper**.
3. Open the **Hosts** tab (`[R]`), highlight an installed Switch 2 (`SW2`), Switch 2 Edition (`S2E`), and/or Switch 1 (`SW1`) title marked **`Best Host`** / **`Auto Logo`**, and press **`[A]`** to set each active Host.
4. Prepare and copy your unencrypted game profiles onto your microSD card (using **[KaiVesper-Prep](https://github.com/Sank-kab/KaiVesper-Prep)** on Windows, or manually):
   ```text
   SD:/ns2jb-modloader/sw2/<game_name>/
     ├── exefs/           (unencrypted NSO0 executables; main.npdm is ignored safely)
     ├── romfs.bin        (or loose romfs/ folder — auto-packed once on console)
     └── exefs_patches/   (optional .ips / .ips32 patches)

   SD:/ns2jb-modloader/sw1/<game_name>/
     ├── exefs/
     ├── romfs.bin        (or loose romfs/ folder)
     └── exefs_patches/
   ```
   *(Per-host paths `SD:/ns2jb-modloader/contents/<HOST_TITLE_ID>/games/<game_name>/` and `exefs.nsp` are also supported.)*
5. In the **Games** tab, press **`[Y]`** to refresh, highlight a game, and press **`[A]`**.
6. Press **`[+]`** to exit KaiVesper and launch your selected Host title from the Home Menu!
7. **To switch games without rebooting:** close the running Host game completely (`X → Close`), reopen **KaiVesper**, highlight the next game, and press **`[A]`** (Hot-Swap!).

---

## Controls

| Button | Action |
| :--- | :--- |
| **`L` / `R`** (or Touch sidebar) | Switch tabs (**Games**, **Hosts**, **Saves & System**, **Guide**) |
| **D-Pad / Left Stick / Touch** | Navigate game or host rows |
| **`A`** | Load / Move to Host / Hot-Swap — press again when `ACTIVE` to **Quick Launch** *(Games)* · Set active `SW1` / `SW2` / `S2E` Host *(Hosts)* · Toggle / Execute highlighted tile (`Service Stand-in`, `SD Direct Saves`, `Auto Save-Swap`, `Restore _stock`, `Factory Backup`, `kaihen.ini`) *(Saves & System)* |
| **Right (`>`)** | Open **Mod & IPS Patch Manager** for the highlighted game (`A` toggles ON/OFF, `B` closes) *(Games)* |
| **`X`** | Return to Stock Mode without reboot *(Games)* · Filter `All / SW1 / SW2 / S2E` *(Hosts)* · Restore `_stock` save *(Saves & System)* |
| **`ZR`** (or Touch section pills) | Switch between **`SW2` / `S2E` / `SW1`** sections *(Games & Saves)* |
| **`ZL`** | Switch user account |
| **`B`** | Safe read-only FS & Save diagnostic check |
| **`Y`** | Refresh microSD catalog & console title list |
| **`-`** | Toggle Auto Save-Swap ON / OFF |
| **`+`** | Exit back to hbmenu |

---

## Troubleshooting

- **"The software was closed because an error occurred" immediately on launch:**
  Because KaiVesper preserves the Host title's signed `main.npdm`, the loaded game inherits the Host's signed `KAC`/`ACID` kernel capabilities. With **`v0.7.0-beta` + rebuilt patched `kaiHEN 20261201.1`**, `Manual Logo`, `StartupUserAccount=0`, `VideoCapture=0`, single-language Hosts, and mismatched `RemoteMemorySize`/`SystemResourceSize` are now handled automatically! If a game still fails to boot:
  1. Make sure you rebuilt patched `kaiHEN 20261201.1` with KaiVesper-Prep `v0.7.0-beta` and **rebooted Switch 2 once**.
  2. Avoid NSO online-auth Hosts (`startAcc=2`) and titles requiring special hardware/CUDA/TensorRT kernel capabilities not granted by your Host's signed `KAC`.
  3. Set **`Service Stand-in`** to **`ON + Log`** in **Saves & System**, re-activate the game, launch once, and inspect `SD:/vesper/standin.log` and `SD:/vesper/host_npdm_audit.txt`.
- **Nintendo / Switch logos remain overlaid while the game plays:**
  Keep **`Service Stand-in`** set to **`ON`** in **Saves & System** (`v0.7.0-beta` automatically calls `nn::oe::FinishStartupLogo()` on `Manual Logo` Hosts), or pick a Host marked **`Auto Logo (Best)`** in the **Hosts** tab.
- **Switch 1 game freezes on the boot logo:**
  Make sure you selected a **64-bit Switch 1 Host** (`01...`) for 64-bit Switch 1 games (or a 32-bit Host for 32-bit titles), and use **KaiVesper-Prep** so any required `MountTemporaryStorage` `.ips32` patch is generated automatically.
- **`Write failed: >4GB romfs.bin requires an exFAT microSD!`:**
  FAT32 cannot store files larger than 4 GiB. Use an exFAT-formatted microSD card for large games.
- **`Save swap aborted: ... ([-] to bypass)` on secondary user accounts:**
  Auto Save-Swap requires the selected Host title's save partition (`save:/`) to already exist for that user account. Launch the **Host title once normally** under that account so the console creates its initial save data, then close it — Auto Save-Swap will work on that account from then on (or press **`[-]`** to turn Auto Save-Swap OFF if you don't need save isolation).
- **Stock `kaiHEN` detected:**
  On-console FS installation and zero-reboot Hot-Swapping require a patched `kaiHEN` build with the `ro:dmnt` FS helper primitives.
- **Diagnostic Logs:**
  KaiVesper writes readable diagnostic logs to the microSD root (`vesper-install.log`, `vesper-discover.log`, `vesper-save.log`, `vesper-hosts.log`), plus `SD:/vesper/standin.log` (live `SM` / `MEM` / `SVC` trace) and `SD:/vesper/host_npdm_audit.txt` (Host NACP & read-only `erpt:r` summary) whenever **`Service Stand-in`** is set to **`ON + Log`**.

---

## `kaiHEN 20261201.1+` Built-in LayeredFS Setup (Recommended)

Starting with **`v0.5.0-beta`**, KaiVesper natively supports **`kaiHEN 20261201.1+`** (automatic `romfs.replace`, `kaihen.ini` editor, and experimental FAT32 split `romfs.bin/`), performs **instant zero-copy atomic `rename()` Hot-Swapping** into `sdmc:/kaihen/contents/<HOST_ID>/`, and works seamlessly with both **SmileBASIC** and **Civ VII Semi-Untethered** (`CivSwitchFS-kaiHEN` & `Civ-Autoloader`), while keeping backward compatibility with `kaiHEN 20261128.1` and legacy patched `kaiHEN 20261117.1` (`NS2LFS02`).

### Option A — 1-Click on Windows via KaiVesper-Prep (Recommended)

Open **[KaiVesper-Prep](https://github.com/Sank-kab/KaiVesper-Prep)** → **`kaiHEN (Patch & Launch)`** tab:
1. Click **`Patch & Build kaiHEN 20261201.1 (LFS + meta.bin + Civ)`** *(recommended, requires Docker)* — compiles official `ouncebrew/kaihen` (`20261201.1`) with KaiVesper's compatibility patch:
   - **`exefs/meta.bin` bidirectional dynamic `main.npdm` auto-merge** (`RemoteMemorySize`, `SystemResourceSize`, `MainThreadStackSize`, `EnableAliasRegionExtraSize`, XOM/ShadowStack cleanup, and SW1 address-space flags),
   - **PR #47 Switch 1 / Switch 2 Edition R-launch fix** (recommended for Civ VII Semi-Untethered),
   - **Loose-`exefs/` IPS patch support** for `.ips` / `.ips32` / `.pchtxt` mods,
   - Plus `20261201.1`'s native **`romfs.replace`**, **`kaihen.ini`**, and **FAT32 split `romfs.bin/`**!
   *(Or click **`Download Stock kaiHEN 20261201.1 (No Docker)`** if you don't have Docker — stock `20261201.1` already supports `romfs.replace` for large games, just without `meta.bin` auto-merge / loose IPS / PR #47.)*
2. Pick your exploit mode right below:
   - **`SmileBASIC (PC / WSL2)`**: click **`Launch kaiHEN (SmileBASIC)`** (auto-updates `ns2jb` and displays the live `V=START(...)` command banner).
   - **`Civilization VII (Semi-Untethered / SD)`**: select your MicroSD drive and click **`Install kaiHEN to SD (Civ VII / Semi-Untethered)`** — installs `/kaihen/bootstrap.bin`, `/kaihen/bin/bootstrap.bin`, `/kaihen/bin/*`, `/kaihen/lib/*`, `system.json`, `/hbmenu.nro`, and `/kaihen/civswitchfs-skipcheck` (compatible with both `CivSwitchFS-kaiHEN` v1.1/v4/v5/v6 and `Civ-Autoloader`!).
3. If upgrading from `v0.6.x` / `v0.5.x` / `v0.3.x`, run 1-click **`Patch Existing SD Games`** in KaiVesper-Prep `v0.7.0-beta` so `FinishStartupLogo` (including dynamic NRO & `retab`/`retaa` titles), `MountTemporaryStorage -> RamDisk`, and BTI-safe `ProfanityFilter` bypass are cleanly applied (while leaving Cache storage persistent on microSD via SD Direct Saves).

### Option B — Manual CLI Build (Linux / macOS / WSL)

```bash
# 1. Clone kaiHEN (20261117.1) and switch2-modbridge
git clone https://github.com/ouncebrew/kaihen.git
git clone https://github.com/nicholasyoannou/switch2-modbridge.git

# 2. Apply the 3 kaiHEN patches from switch2-modbridge
cd kaihen
git checkout 20261117.1
git apply ../switch2-modbridge/kaihen/patches/*.patch

# 3. Build using the ounce-devkit Docker image (follow ouncebrew/kaihen build steps),
#    replace ro/main, hen/main, and bootstrap.bin in your kaiHEN-20261117.1 release folder,
#    and launch normally (e.g. via ns2jb hen.cjs)
```

Once running on Switch 2, open **KaiVesper → Saves & System** and confirm:
- **`kaiHEN: Patched kaiHEN Active (Ready)`**
- Press **`[B]`** to run a safe read-only FS & Save check.

*(Note: Running KaiVesper on stock unpatched `kaiHEN` still works safely in SD-staging mode, but will not perform on-console FS install or zero-reboot Hot-Swap.)*

---

## Building from Source

Requires Docker with the `ounce-devkit:latest` image (with `libounce` and `libkaihen`):

```bash
./build.sh
```

Output binary: `kaivesper.nro` (with NACP metadata `KaiVesper` / author `sank-kab` and embedded `icon.jpg`).

To regenerate the anti-aliased Segoe UI bitmap font header (`source/font_aa.h`) and `icon.jpg` on Windows:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\gen_assets.ps1
```

---

## Credits & Third-Party Software

- Built with **devkitPro / `libounce` / `libnx`** and **`ouncebrew/kaihen` (`libkaihen`)**.

## License

Licensed under the **GNU General Public License v2.0 only (`GPL-2.0-only`)**. See [LICENSE](LICENSE) for full terms.
