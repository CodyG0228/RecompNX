## What's New in v1.1.0

Huge update based on feedback from GBATemp and Reddit! Thanks to everyone who tried out v1.0.0 and let me know what was missing.

### Highlights
- **300+ Switch Ports Catalog (A-Z):** Pulled in releases from [Switch Ports Daily](https://starkillervv.github.io/switch-ports-daily/catalogue.html) (big shoutout to StarkillerVv!) alongside AllRecomps, and sorted the whole catalog alphabetically.
- **Cover Art Thumbnails:** Added box art across the catalog (`279/300` titles covered), prioritizing whatever is currently on your screen and caching images to `sdmc:/switch/RecompNX/posters/`.
- **Multi-Asset GitHub Downloads + Missing File Prompt:** RecompNX no longer grabs just the `.nro` or `.zip` - it now pulls companion release files too (precompiled `.bin` shader packs like Star Fox Adventures, `.json`/asset folders like NSMBW, `.o2r`, `.toml`, etc.). If you already have a standalone `.nro` on your SD card without its extra release assets, opening it will prompt to download the missing files.
- **No OC Tab & Badges:** Added a `No OC` filter tab plus `OC` / `NO OC` badges so you can quickly tell which ports run fine at stock Switch clocks.
- **Search & Hold-to-Scroll:** Press `X` on the grid to search by game title, system, project, or repo with the Switch keyboard (`B` to clear), and hold D-Pad/stick to scroll smoothly through all 300+ entries.
- **In-App Self-Updater:** RecompNX checks this repo on startup and prompts to download, update, and relaunch itself right on your Switch.
- **Networking & Stability Fixes:** Better handling on 90DNS (IPv4 forcing, reusable curl handles, `CURLOPT_NOSIGNAL`) and proper locking between background poster downloads and active installs/checks.
