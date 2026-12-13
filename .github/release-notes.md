## What's New in v1.2.1

Cleaned up the catalog and added full offline launcher support based on StarkillerVv and GBATemp feedback!

### Highlights
- **Seamless Offline Mode:** Auto-detects when your Switch is offline (Airplane Mode / no Wi-Fi via `nifm`) or lets you force Offline/Online anytime by pressing **R-Stick** or tapping the **`OFFLINE MODE` / `ONLINE`** pill (`saved in config.json`). When offline, RecompNX skips update checks and network poster/GitHub calls, disables error popups, and opens straight to your **Installed** tab if you already have ports on your SD card.
- **SD Port Auto-Discovery:** Automatically scans `sdmc:/switch/` (and subdirectories) on startup and on `ZR` (`Scan SD + ROMs`) to detect `.nro` ports you already copied manually over USB/PC so you can organize ROMs/ISOs/RVZs and launch them offline right away.
- **One Best Port Per Game (762 titles, A-Z):** Rebuilt `catalog.json` directly from [Switch Ports Daily](https://starkillervv.github.io/switch-ports-daily/catalogue.html)'s structured game cards using the recommended primary repo (`data-repo`) for each game instead of pulling in duplicate/dead secondary ports (e.g., *MW2* keeps only `kyokoxdev/mw2nx` and drops `COD6-NX`, *MW3* keeps `mw3-nx`, *Dark Souls II* keeps `ds2-nx`, etc.).
- **Accurate Labels (`NO OC`, `WIP`, Asset Checks):** Fixed false `NO OC` / `RUNS AT STOCK CLOCKS` tags on unverified ports (`CLOCKS: CHECK README`), added `WIP` / `WIP / EARLY PORT` badges, stripped secondary-port notes out of main-port descriptions, and replaced false green `Game Assets Found` banners with a neutral `Game Files & Setup Info` box when no specific ROM check is configured.
- **Updated Cover Art (`614 / 762`) & Downloader UA:** Expanded verified box art coverage and added a Wikimedia-compliant User-Agent for smoother poster downloads.
