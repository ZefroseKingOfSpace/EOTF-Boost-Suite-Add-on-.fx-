# FO32U2P High-Performance EOTF Boost + WuWa Glare Unified Add-on

Source for the primary **unified Pre-Frame-Generation FO32U2P (`F06`) HDR EOTF Brightness Boost** add-on (plus the bundled *Wuthering Waves* GlareBloom bonus from this project's original scope), targeting **ReShade `6.8.0`** (`API v20`, `Dear ImGui 19250`) on DirectX 12.

> [!CAUTION]
> **Anti-Cheat & Account Ban Risk (Kuro Games / Tencent ACE)**
>
> *Wuthering Waves* uses **Anti-Cheat Expert (ACE)** (`SGuard64.exe`), a kernel-level anti-cheat.
> - Loading ReShade with add-on support (`d3d12.dll` / `dxgi.dll`) or `.addon64` files is **not whitelisted by Kuro Games or ACE**, violates Terms of Service, and carries real risk of startup blocks, disconnects, or permanent account bans.
> - Do **not** load `.addon64` files in other kernel anti-cheat games (`EAC`, `BattlEye`, `Riot Vanguard`, etc.) unless explicitly allowed.
> - This project includes **zero** anti-cheat bypasses. Use strictly at your own risk.

---

## What This Folder Builds

Running `build.bat` from the repository root compiles `addon_main.cpp` in this folder into two `.addon64` builds:

1. **`output\WuWa_GlareBloom_EOTF.addon64`** (`/DWUWA_INCLUDE_EOTF=1` — **Primary Recommended Build**):
   - Runs the **FO32U2P (`F06`) HDR EOTF Brightness Boost** **once per real native frame before NVIDIA DLSS Multi Frame Generation (`2× / 3× / 4× / 5× / 6×`)** — supporting `Automatic (Before Frame Gen)`, `Before HUD (3D World Only - Fastest)`, and `Force Standard (After Frame Gen)` — alongside RenoDX preset sync, zero-flicker Deferred Clean-Frame ReShade Screenshots, built-in **English / Simplified Chinese** UI switch, and the bundled *Wuthering Waves* GlareBloom bonus.
   - *(Keeps the `WuWa_GlareBloom_EOTF.addon64` filename so existing users upgrading don't end up with duplicate add-on files.)*
2. **`output\WuWa_GlareBloom.addon64`** (`/DWUWA_INCLUDE_EOTF=0` — **GlareBloom-Only Bonus**):
   - Builds only the *Wuthering Waves* eye-glare upgrade and optional Extra HDR Glow overlay (zero EOTF boost code compiled in), preserved from this project's original starting scope.

## Tested Setup & Monitor Note

- **Tested Setup:** Live-tested on **RTX 5070 Ti + Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10)** in *Wuthering Waves* 4.0 with **NVIDIA DLSS Frame Generation `3×`**, **[WuWa Enhancer](https://github.com/ItsTheSewerRat/rats-enhancer)** (`ItsTheSewerRat`), and **RenoDX** on **ReShade `6.8.0`**.
- **Other OLED Monitors:** Tuned only for the **Gigabyte AORUS FO32U2P (`F06`)** (`HDR Peak 1000`). If you use a different OLED monitor, adjust the Monitor Profile table in `shared/fo32u2p_f06_eotf_core.hlsli` (and matching defaults in `shared/fo32u2p_eotf_runtime.hpp`) yourself or ask an AI to generate a curve for your monitor.

## Building from Source

Run `build.bat --no-pause` (or `build.bat --check --no-pause`) from the repository root with **Visual Studio + Windows 10/11 SDK** installed.
