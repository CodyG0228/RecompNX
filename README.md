# RecompNX

AI ASSISTED PROJECT + STILL A WORK IN PROGRESS

A native Nintendo Switch homebrew launcher, installer, and ROM manager for Switch-available static recompilations, decompilations, and native ports.

<img width="1280" height="720" alt="2026021219411900-BD0EB87287646F662EB9875856FE05AB" src="https://github.com/user-attachments/assets/4829c0bc-502c-4bc2-99e7-1c7dc5ee4fd3" />
<img width="1280" height="720" alt="2026021219410900-BD0EB87287646F662EB9875856FE05AB" src="https://github.com/user-attachments/assets/f3be6a98-c71c-4da4-8ed8-7c790f15d283" />

> **No game data or copyrighted assets are included.** RecompNX downloads open-source homebrew releases directly from their developers' GitHub repositories. You must supply your own legally dumped ROMs, disc images, or game files.

---

## Features

- **Switch-Only Port Catalog (760+ titles, A–Z):** Browse Switch-native **Recomps**, **Decomps**, and **Wrappers** sorted alphabetically with box-art poster thumbnails, overclock badges (`NO OC` / `OC`), `WIP` tags, filter tabs (`All`, `Recomps`, `Decomps`, `Wrappers`, `No OC`, `Installed`), Switch on-screen keyboard search, and controller + touchscreen navigation.
- **Multi-Asset GitHub Install & Update:** Fetches the latest GitHub release (falling back from GitHub API to release HTML if rate-limited), downloads `.nro` or `.zip` packages **plus** companion release files (such as precompiled `.bin` shader packs like `sfa-shaderdb.bin`, `.json`, `.o2r`, `.toml`), verifies `NRO0` binary headers, and extracts smartly (`switch/`-rooted archives unpack cleanly to `sdmc:/`).
- **Universal Drop-In ROM & Asset Manager (`sdmc:/switch/RecompNX/roms/`):**
  Drop your ROMs, disc images, or game folders into `sdmc:/switch/RecompNX/roms/` with any filename—RecompNX detects, verifies, converts if needed, and places them where each port expects:
  - **N64 (`.z64`, `.v64`, `.n64`):** Auto-detects byte order, converts `.v64`/`.n64` to big-endian `.z64`, verifies MD5 checksums, and renames/places into the port's target directory.
  - **GameCube (`.iso`, `.gcm`, `.ciso`, `.rvz`):** Reads the 6-character Game ID directly from the disc/RVZ header (e.g., `GM4E01`, `GZLE01`, `G4QE01`, `GALE01`) and provisions it into the port's folder.
  - **Other Platforms (Xbox, X360, PS1/PS2, PC, Android, Arcade):** Matches required asset files (`.o2r`, `.otr`, `.mpq`, etc.), disc images, or named game asset subfolders in `sdmc:/switch/RecompNX/roms/` and copies them into the port's install folder.
- **Seamless Offline Mode & SD Port Auto-Discovery:** Works 100% offline in Airplane Mode or with no Wi-Fi (`nifm` auto-detection or toggle with **`R-Stick` / `OFFLINE MODE` pill**). Automatically scans `sdmc:/switch/` for `.nro` ports you already copied manually over USB, opens straight to your **Installed** tab when offline, skips network checks/update prompts, and still sorts your ROMs/ISOs/RVZs and launches `.nro` games cleanly.
- **Direct `.nro` Launching:** Launches installed games directly via `envSetNextLoad` using a lightweight `libnx` framebuffer UI so no Mesa/EGL state is left behind across handoffs.
- **Live Remote Catalog Sync (`-`):** Syncs new Switch ports from `allrecomps.com/switch-ports/` into `sdmc:/switch/RecompNX/catalog.json`, or fetches a custom JSON catalog URL configured in `sdmc:/switch/RecompNX/config.json`.

---

## Installation

1. Copy `RecompNX.nro` to your Switch SD card:
   ```text
   sdmc:/switch/RecompNX/RecompNX.nro
   ```
2. *(Optional)* Place your legally dumped ROMs, `.iso`/`.rvz` disc images, or game asset folders inside:
   ```text
   sdmc:/switch/RecompNX/roms/
   ```
3. Launch the **Homebrew Menu** in **Full Application Mode** (hold **`R`** while starting any installed title on Horizon OS—Applet Mode does not have enough RAM for most ports).
4. Open **RecompNX**.

---

## Controls

### Main Grid
| Button | Action |
|---|---|
| `D-Pad` / `Touch` | Navigate ports or tap tabs/cards |
| `A` | Open game details |
| `X` | Search ports (title, console, project, repo) |
| `B` | Clear active search filter |
| `L` / `R` | Switch filter tab (`All` / `Recomps` / `Decomps` / `Wrappers` / `No OC` / `Installed`) |
| `Y` | Check latest GitHub release for selected game |
| `ZR` | Auto-discover ports in `sdmc:/switch/` and scan `sdmc:/switch/RecompNX/roms/` |
| `R-Stick` / Tap pill | Toggle Offline / Online mode (saved to `config.json`) |
| `-` (Minus) | Sync catalog remotely |
| `+` (Plus) | Exit |

### Game Detail View
| Button | Action |
|---|---|
| `A` | Trigger selected action (`Install` / `Play` / `Update` / `Uninstall` / `Back`) |
| `X` | Scan & verify ROM/disc/assets for this game |
| `Y` | Refresh GitHub release info |
| `B` | Return to grid |

---

## Custom Catalog & Logs

- **Custom Catalog URL & Offline Mode:** Edit `sdmc:/switch/RecompNX/config.json`:
  ```json
  {
    "catalog_url": "https://raw.githubusercontent.com/your-user/your-repo/main/catalog.json",
    "offline_mode": "auto"
  }
  ```
  *(Set `"offline_mode"` to `"offline"`, `"online"`, or `"auto"`.)*
- **Local Catalog Override:** You can also place a `catalog.json` directly at `sdmc:/switch/RecompNX/catalog.json` (used whenever its `catalog_version` is greater than or equal to the bundled catalog).
- **Logs:** Runtime logs are written to `sdmc:/switch/RecompNX/recompnx.log` (with previous session rotated to `recompnx.prev.log`), and exception dumps to `sdmc:/switch/RecompNX/crash.log`.

---

## Building from Source

### Requirements
- [devkitPro](https://devkitpro.org/) with `devkitA64` and `libnx`
- `dkp-pacman` packages:
  ```bash
  dkp-pacman -S switch-sdl2 switch-sdl2_image switch-sdl2_ttf switch-curl switch-mbedtls switch-zlib
  ```
  *(Uses [nlohmann/json](https://github.com/nlohmann/json) single-header in `include/json.hpp` and `libminizip` from Switch portlibs.)*

### Compile
```bash
export DEVKITPRO=/opt/devkitpro
export DEVKITARM=/opt/devkitpro/devkitARM
export DEVKITA64=/opt/devkitpro/devkitA64
make -j4
```
This outputs `RecompNX.nro` in the repository root.

---

## Credits & Acknowledgments

- Inspired by [RecompLauncher](https://github.com/elripalda/RecompLauncher) by `elripalda`.
- Switch port directory & community discovery powered by [AllRecomps](https://allrecomps.com/switch-ports/) and [Switch Ports Daily](https://starkillervv.github.io/switch-ports-daily/catalogue.html) by `StarkillerVv`.
- All credits for individual ports, recompilations, and decompilations belong to their respective developers and contributors.
