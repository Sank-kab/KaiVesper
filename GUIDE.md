# KaiVesper & KaiVesper-Prep — Complete Beginner's Guide (`v0.7.0-beta`)

Welcome! This step-by-step tutorial walks you through setting up **KaiVesper** (Switch 2 app) and **KaiVesper-Prep** (Windows companion app) from scratch, even if it is your very first time using Switch 2 homebrew.

> [!NOTE]
> **Legal & Safety Reminder:** KaiVesper and KaiVesper-Prep are strictly for homebrew, mods, and **unencrypted backups legally dumped from software you personally own**. They contain zero Nintendo proprietary code or keys and cannot decrypt encrypted packages. Always keep backups of your important saves and never go online with your primary Nintendo Account while running homebrew.

---

## Quick Map of the Setup

1. [What You Need Before Starting](#1-what-you-need-before-starting)
2. [How It Works (In Plain English)](#2-how-it-works-in-plain-english)
3. [Step 1 — Download & Open KaiVesper-Prep on Windows](#step-1--download--open-kaivesper-prep-on-windows)
4. [Step 2 — Set Up `kaiHEN 20261201.1` & Install `kaivesper.nro`](#step-2--set-up-kaihen-202612011--install-kaivespernro)
5. [Step 3 — Prepare Your Games onto the MicroSD](#step-3--prepare-your-games-onto-the-microsd)
6. [Step 4 — Pick Your Hosts on Switch 2 (First Time Only)](#step-4--pick-your-hosts-on-switch-2-first-time-only)
7. [Step 5 — Launch & Hot-Swap Games (Zero Reboots!)](#step-5--launch--hot-swap-games-zero-reboots)
8. [Step 6 — Saves, Mods/IPS, Icons & USB MTP Tips](#step-6--saves-modsips-icons--usb-mtp-tips)
9. [Upgrading from Older Versions (`v0.6.x` / `v0.5.x` / `v0.4.x` / `v0.3.x`)](#upgrading-from-older-versions-v06x--v05x--v04x--v03x)
10. [Troubleshooting & FAQ](#troubleshooting--faq)

---

## 1. What You Need Before Starting

### On your Nintendo Switch 2
- **Firmware 23.0.1** with a working **kaiHEN** entrypoint:
  - **Civilization VII (Semi-Untethered / SD)** *(easiest: no PC needed to boot kaiHEN once installed on SD)*, **OR**
  - **SmileBASIC** *(launches kaiHEN over your local Wi-Fi from your Windows PC)*.
- An **exFAT-formatted microSD card** *(strongly recommended so large `romfs.bin` files >4 GB fit cleanly as single files)*.
- At least one legally installed **Host title** on your console:
  - A **Switch 2 (`SW2`)** title for native Switch 2 profiles,
  - A **Switch 2 Edition (`S2E`)** title if you want to run Switch 2 Edition profiles,
  - A **Switch 1 (`SW1`)** title if you want to run Switch 1 profiles.

### On your Windows 10 / 11 PC
1. **Node.js 18+ (LTS)** — https://nodejs.org *(required to run KaiVesper-Prep)*.
2. **Python 3.9+** — https://www.python.org/downloads/ *(required for `.nup` extraction and PC-side `romfs.bin` packing)*.
   - **Important during Python setup:** check the box **"Add python.exe to PATH"** on the first installer screen!
3. **Docker Desktop** — https://www.docker.com/products/docker-desktop/ *(recommended so KaiVesper-Prep can build our enhanced `kaiHEN 20261201.1` with `meta.bin` auto-merge. If you prefer not to install Docker, you can still use **Download Stock kaiHEN 20261201.1 (No Docker)**).*
4. **WSL2 + Node.js inside WSL** *(ONLY needed if you boot kaiHEN via **SmileBASIC**; NOT needed for Civ VII Semi-Untethered or preparing games)*.

---

## 2. How It Works (In Plain English)

Instead of modifying installed console titles, **kaiHEN LayeredFS** temporarily redirects a legally installed title — called your **Host** — to load your prepared unencrypted `exefs/` + `romfs.bin` files from your microSD card.

- **What is a Host?** Think of a Host as an empty shell you open from the Home Menu. When KaiVesper activates a profile, opening that Host launches your chosen profile instead.
- **Why are there 3 Host types (`SW1`, `SW2`, `S2E`)?** Switch 1 titles (`SW1`), native Switch 2 titles (`SW2`), and Switch 2 Editions (`S2E`) use different system execution policies. KaiVesper lets you pick **one Host per type** once, then automatically routes every profile to the right Host!
- **Are my Host's real saves safe?** **Yes!** With **SD Direct Saves** enabled (ON by default), your profiles save straight to `SD:/vesper/sd_saves/<game>/<uid>/` on your microSD card — your Host's real NAND save data is never touched.

---

## Step 1 — Download & Open KaiVesper-Prep on Windows

1. Go to **[KaiVesper-Prep Releases](https://github.com/Sank-kab/KaiVesper-Prep/releases)** and download **`KaiVesper-Prep-v0.7.0-beta-win.zip`**.
2. Extract the ZIP to a clean folder on your PC (for example `C:\KaiVesper-Prep\`).
3. Double-click **`Launch KaiVesper Prep.vbs`** (if Windows shows a SmartScreen prompt, click *More info → Run anyway*; alternatively double-click `launch.bat`).
4. The KaiVesper-Prep window will open automatically. Look at the status pills in the top bar:
   - **Language selector:** switch between English, Italiano, Español, Français, Deutsch, or 日本語 at any time.
   - **Python status:** should be green. If it says missing, install Python 3.9+ with *Add to PATH* and reopen KaiVesper-Prep.
   - **First time only (for `.nup` files):** click **`1-Click Install nup`** in the top bar and wait ~30 seconds until it turns green.

---

## Step 2 — Set Up `kaiHEN 20261201.1` & Install `kaivesper.nro`

Open **Tab 3 — `kaiHEN (Patch & Launch)`** inside KaiVesper-Prep.

### 2A. Build or Download `kaiHEN 20261201.1`
- **Recommended (if Docker Desktop is running):** click **`Patch & Build kaiHEN 20261201.1 (LFS + meta.bin + Civ)`**.
  - On the very first run, Docker downloads the toolchain (~1–2 minutes) and builds our enhanced `kaiHEN 20261201.1` with automatic **`meta.bin` memory/flag merging** (`RemoteMemorySize`, `SystemResourceSize`, `MainThreadStackSize`, `EnableAliasRegionExtraSize`, 32-bit SW1), loose-`exefs/` IPS mods, and the PR #47 R-launch fix.
- **Alternative (No Docker):** click **`Download Stock kaiHEN 20261201.1 (No Docker)`**. Large `romfs.bin` games still load fast via `romfs.replace`, though some games that require larger memory budgets than your Host may need the patched build.

### 2B. Install `kaivesper.nro` onto your MicroSD
1. Insert your Switch 2 microSD card into your PC (or connect Switch 2 via USB running OunceMTP / `kai-mtp`).
2. In **Tab 1 — `Extract .nup`** (or under **Civ VII** in Tab 3), select your card in the **MicroSD Drive** dropdown (click **`↻`** if you just plugged it in).
3. Click **`Update kaivesper.nro`** in the top bar.
   - This downloads the latest official `kaivesper.nro` directly into `SD:/switch/kaivesper.nro`.

### 2C. Choose Your Exploit Mode (bottom half of Tab 3)

#### Option A — Civilization VII (Semi-Untethered / SD) *(Easiest)*
1. Select **`Civilization VII (Semi-Untethered / SD)`**.
2. Choose your MicroSD drive and click **`Install kaiHEN to SD (Civ VII / Semi-Untethered)`**.
   - This safely installs `/kaihen/bootstrap.bin`, `/kaihen/bin/*`, `/kaihen/lib/*`, `system.json`, `/hbmenu.nro`, and `/kaihen/civswitchfs-skipcheck` without overwriting your existing `kaihen.ini`, `plugins/`, or `contents/`.
3. Make sure the `Civ-Autoloader` / `CivSwitchFS-kaiHEN` exploit save is installed in Civilization VII on your console, then eject your microSD, **reboot Switch 2 once**, and launch **Civilization VII** — no PC needed at boot!

#### Option B — SmileBASIC (PC / WSL2)
1. Select **`SmileBASIC (PC / WSL2)`**.
2. Pick your real **PC LAN IP** (e.g. `192.168.x.x` — avoid virtual VPN/WSL adapters).
3. Click **`Launch kaiHEN (SmileBASIC)`**.
4. On your Switch 2 (same Wi-Fi network), open **SmileBASIC** in **Direct Mode** and type the `V=START(...)` command shown in the highlighted banner.
5. Wait until the indicator turns green (**`kaiHEN Active!`**), then close SmileBASIC and launch a Switch 2 game while holding **`R`** *(2nd launch opens **hbmenu → KaiVesper**)*.

> [!TIP]
> If you previously ran an older version of `kaiHEN` since your last reboot, **restart your Switch 2 once** before launching the new `kaiHEN 20261201.1`.

---

## Step 3 — Prepare Your Games onto the MicroSD

Insert your microSD card into your PC's card reader (recommended for fast multi-GB transfers; USB MTP is best for quick patching/updates, not multi-GB `romfs.bin` copies).

### Option A — From an unencrypted `.nup` package (Tab 1)
1. Open **Tab 1 — `Extract .nup`**.
2. Click **`Browse...`** and pick your `.nup` file.
3. Confirm the **Profile folder name** (letters, numbers, dots, hyphens, underscores only — auto-filled for you).
4. Pick your **MicroSD Drive** (or a local PC folder if you want to copy later).
5. Leave **`Auto-patch SDK compatibility`** checked (recommended!).
6. Click **`Extract & Place on SD`**.
   - KaiVesper-Prep automatically detects `SW1` / `SW2` / `S2E`, copies clean `exefs/` (skipping `main.npdm` while exporting `meta.bin`), pre-bakes universal SDK patches (`FinishStartupLogo`, `MountTemporaryStorage -> RamDisk`, BTI-safe `ProfanityFilter` — leaving Cache storage persistent on microSD via SD Direct Saves), exports `icon.jpg` + `vesper.info`, extracts any bundled Upgrade Pack / DLC into `aoc_XXX.romfs.bin`, and packs `romfs.bin` directly onto your microSD!

### Option B — From unencrypted `exefs/` + `romfs/` folders (Tab 2)
1. Open **Tab 2 — `ExeFS + RomFS (SW1 / SW2)`**.
2. Click **`Pick Folder...`** and select the game's parent folder.
   - KaiVesper-Prep automatically detects:
     - Standard layout (`exefs/` + `romfs/` or `romfs.bin`),
     - Base + Updates layout (`base/` + `updates/<ver>/`),
     - Switch 2 Edition dual-folder layout (`game_switch1/` + `game_switch2/` + `dlc/`).
3. Verify the detected generation (**Switch 2** or **Switch 1**) and **Profile Name**.
4. Keep **"Pack loose `romfs/` into `romfs.bin` on PC"** checked (much faster than packing on Switch 2!).
5. Click **`Install ExeFS + RomFS to SD`**.

### What Your MicroSD Card Should Look Like
```text
SD:/
├── switch/
│   └── kaivesper.nro                        ← KaiVesper homebrew app
├── ns2jb-modloader/
│   ├── sw2/
│   │   └── <your_sw2_or_s2e_game>/
│   │       ├── exefs/                       ← unencrypted NSOs + meta.bin (NO main.npdm)
│   │       ├── romfs.bin                    ← packed game data
│   │       ├── aoc_001.romfs.bin            ← optional DLC / S2E Upgrade Pack
│   │       ├── exefs_patches/               ← optional .ips / .ips32 / .pchtxt mods
│   │       ├── icon.jpg                     ← optional 256x256 baseline JPEG cover art
│   │       └── vesper.info                  ← title, version & compatibility metadata
│   └── sw1/
│       └── <your_sw1_game>/
│           ├── exefs/
│           ├── romfs.bin
│           └── ...
└── vesper/
    ├── hosts.cfg                            ← your saved SW1 / SW2 / S2E Host choices
    ├── options.cfg                          ← Stand-in & SD Direct Saves toggles
    └── sd_saves/
        └── <game_name>/<user_id>/           ← isolated SD Direct Saves (Host NAND untouched!)
```

Safely eject the microSD card and put it back into your Switch 2.

---

## Step 4 — Pick Your Hosts on Switch 2 (First Time Only)

1. Boot **kaiHEN**, open **hbmenu**, and launch **KaiVesper**.
2. Press **`[R]`** (or tap **Hosts** in the left sidebar).
3. At the top you will see the **3 Active Host Slots**:
   - Purple dot **`SW1`** — Host for Switch 1 games
   - Cyan dot **`SW2`** — Host for native Switch 2 games
   - Green dot **`S2E`** — Host for Switch 2 Edition games
4. Press **`[X]`** to filter the list (`All` / `SW1` / `SW2` / `S2E`).
5. Look at the colored dot under each installed title:
   - **Green (`Best Host` / `Auto Logo`)** — ideal choice!
   - **Amber (`Manual Logo (Prep OK)` / `Good Host`)** — works fine as long as your games were prepared/patched with KaiVesper-Prep.
   - **Red (`Limited (No Save)`)** — avoid if possible.
6. Highlight your preferred Host for each type you use and press **`[A]`** to set it.
   - You only need to do this **once** — KaiVesper saves your choices in `SD:/vesper/hosts.cfg`.

---

## Step 5 — Launch & Hot-Swap Games (Zero Reboots!)

1. Press **`[L]`** (or tap **Games** in the left sidebar).
2. At the top next to **Games**, you will see pills for your available sections: **`SW2`** · **`S2E`** · **`SW1`**.
   - Press **`[ZR]`** (or tap a pill on the touchscreen) to switch between sections.
   - Look at the colored compatibility dot next to each game: **Green** means ready to go!
3. Highlight the game you want to play and press **`[A]`**.
   - KaiVesper instantaneously hot-swaps it onto the matching Host (`SW2` → `SW2 Host`, `S2E` → `S2E Host`, `SW1` → `SW1 Host`) with zero copying!
   - The card border turns green and shows **`ACTIVE | A Launch`**.
4. Press **`[A]`** a second time for **Quick Launch** — or press **`[+]`** to exit to Home Menu and open your Host title normally.
5. **Switching to another game (Zero Reboot):**
   - Close the running game completely from the Home Menu (**`X → Close`**).
   - Reopen **KaiVesper** from hbmenu, highlight the next game, and press **`[A]`**.
6. **Returning your Host to Stock (unmodded):**
   - In KaiVesper → **Games**, press **`[X]`** (`Stock`). Your Host will now launch normally again.

---

## Step 6 — Saves, Mods/IPS, Icons & USB MTP Tips

### SD Direct Saves (Default ON)
- Open **`Saves & System`** (`[R]` twice) to see two key toggles:
  - **`Service Stand-in (SAC+AOC)`** — cycles **`ON`** (green, recommended default with zero overhead) → **`ON + Log`** (cyan, writes flush-immediate diagnostics to `SD:/vesper/standin.log` for troubleshooting) → **`OFF`** (amber). Keep **ON** for maximum compatibility and virtual AOC/DLC mounting.
  - **`SD Direct Saves (No Swap)`** — keep **ON** so all saves stay isolated in `SD:/vesper/sd_saves/<game>/<uid>/` without ever touching your Host's NAND save.
- Want to back up your saves to PC? Click **`Backup Saves`** in KaiVesper-Prep's top bar (copies both `SD:/vesper/sd_saves/` and legacy `SD:/vesper/saves/` over MicroSD reader or USB MTP).

### Enabling / Disabling Mods & Cheats (`.ips`, `.ips32`, `.pchtxt`)
- Drop any `.ips`, `.ips32`, or IPSwitch `.pchtxt` mod files into `SD:/ns2jb-modloader/<sw2|sw1>/<game>/exefs_patches/`.
  - `.pchtxt` files are automatically compiled to `.ips32` on-console!
- In KaiVesper → **Games**, highlight the game and press **Right (`>`)** to open the **Mod & IPS Patch Manager**, then press **`[A]`** to toggle any patch **ON / OFF** and **`[B]`** to close. Press **`[A]`** on the game to apply.

### Adding Custom Game Cover Icons (`icon.jpg`)
- Profiles extracted from `.nup` files or folders with `control/` get `icon.jpg` automatically.
- If a game shows a 2-letter monogram instead of artwork, drop any **`256×256` baseline (non-progressive) RGB JPEG** named `icon.jpg` into that game's folder (`SD:/ns2jb-modloader/<sw2|sw1>/<game>/icon.jpg`).

### Updating Without Removing Your MicroSD (OunceMTP / `kai-mtp`)
- Run **OunceMTP** or **`kai-mtp`** on your Switch 2 and connect a USB-C cable to your Windows PC.
- In KaiVesper-Prep, click **`↻`** next to **MicroSD Drive** and pick **`MTP: Nintendo Switch 2 (SD Card)`**.
- You can now run **`Patch Existing SD Games`**, **`Update kaivesper.nro`**, and **`Backup Saves`** straight over USB! *(Use a physical MicroSD reader for multi-GB `romfs.bin` transfers.)*

---

## Upgrading from Older Versions (`v0.6.x` / `v0.5.x` / `v0.4.x` / `v0.3.x`)

1. **(Optional) Back up saves:** click **`Backup Saves`** in KaiVesper-Prep.
2. **Update both apps:** download **`KaiVesper-Prep v0.7.0-beta`** and update **`kaivesper.nro`** (`SD:/switch/kaivesper.nro` or 1-click **`Update kaivesper.nro`**).
3. **Rebuild patched `kaiHEN 20261201.1` *(recommended even coming from `v0.6.x`!)*:** click **`Patch & Build kaiHEN 20261201.1`** in Tab 3 (and **`Install kaiHEN to SD`** if using Civ VII), then **reboot your Switch 2 once** so the new bidirectional `RemoteMemorySize` / `SystemResourceSize` & XOM/ShadowStack merge loads cleanly.
4. **Re-patch existing SD games & re-activate active titles:** select your MicroSD (or USB MTP) and click **`Patch Existing SD Games`** (takes seconds — never touches `romfs.bin`). Then in **KaiVesper** on Switch 2, re-select your active game so the new `v0.7.0-beta` Stand-in module is injected. *(If a Switch 2 game pre-baked by `v0.6.0-beta` still closes on launch due to an older non-BTI `ProfanityFilter` patch, either disable its `.ips32` in KaiVesper's `[>]` Patch Manager or restore a clean `exefs/sdk` and re-patch.)*
5. **Check your 3 Host slots:** open KaiVesper → **Hosts** (`[R]`) and confirm your `SW1`, native `SW2`, and `S2E` Hosts *(avoid `Host requires NSO/Online Auth` titles; `Manual Logo`, `StartupUserAccount=0`, `VideoCapture=0`, and mismatched memory budgets are now handled automatically!)*.
6. **Launch:** your old saves in `/vesper/saves/` automatically migrate to `/vesper/sd_saves/` on first launch!

---

## Troubleshooting & FAQ

- **"The software was closed because an error occurred" right on launch:**
  1. Check you matched the right Host class: **native SW2 games need a native `SW2` Host**, **Switch 2 Editions need an `S2E` Host**, and **SW1 games need an `SW1` Host**.
  2. Run **`Patch Existing SD Games`** in KaiVesper-Prep `v0.7.0-beta` (scans `main` + `subsdk0..9`, fixes Switch 2 `paciasp` BTI stubs, and refreshes `meta.bin` / `vesper.info`).
  3. Make sure you are running our **patched `kaiHEN 20261201.1`** rebuilt with KaiVesper-Prep `v0.7.0-beta` (check **Saves & System** in KaiVesper — it should say **`Patched (MetaMerge + DirectRomfs)`**).
  4. Try switching to a full-sized offline retail **`Best Host`** in the **Hosts** tab (avoid NSO online-auth apps; titles requiring special hardware/CUDA/TensorRT kernel capabilities may still require a Host whose signed `KAC` grants them).
- **Nintendo / Switch boot logo stays stuck over the game:**
  - Make sure **Service Stand-in** is **`ON`** in **Saves & System** (`v0.7.0-beta` automatically invokes `FinishStartupLogo` on `Manual Logo` Hosts), or run **`Patch Existing SD Games`** in KaiVesper-Prep `v0.7.0-beta`.
- **"Old stock kaiHEN detected" or "Stock LFS (Limited)":**
  - Rebuild patched `kaiHEN 20261201.1` in KaiVesper-Prep Tab 3, install/launch it, and reboot your Switch 2 once before launching it.
- **Game has no cover icon (only 2 letters):**
  - Place a `256×256` **baseline (non-progressive)** JPEG named `icon.jpg` inside the game's folder. Progressive JPEGs are not supported by the lightweight NRO decoder.
- **SmileBASIC `Launch kaiHEN` won't connect from Switch 2:**
  - Confirm Switch 2 and PC are on the same Wi-Fi/LAN, pick your real `192.168.x.x` IP in KaiVesper-Prep, allow Node.js through Windows Firewall on Private networks, and if using WSL2 add `networkingMode=mirrored` under `[wsl2]` in `%USERPROFILE%\.wslconfig` (then run `wsl --shutdown`).
- **Where are diagnostic logs saved?**
  - MicroSD root: `vesper-install.log`, `vesper-hosts.log`, `vesper-save.log`, and `SD:/kaihen/layeredfs/status.txt` (plus `SD:/vesper/standin.log` and `SD:/vesper/host_npdm_audit.txt` when **`Service Stand-in`** is set to **`ON + Log`** in **Saves & System**).
