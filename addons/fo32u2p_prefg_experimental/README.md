# FO32U2P HDR Brightness Boost (Experimental Standalone Pre-FG Add-on)

**Status: Experimental** — Standalone native ReShade `6.8.0` (`API v20`, `Dear ImGui 19250`) DX12 + DX11 add-on calibrated specifically for the **Gigabyte AORUS FO32U2P (`HDR Peak 1000`, Firmware `F06`)** running **Windows HDR Calibration (`0 / 1080 / 1080`)**.

> [!CAUTION]
> **Anti-Cheat & Online Game Warning:**
> ReShade add-on builds (`.addon64` DLLs) inject custom GPU hooks and native code into the game process. **Do NOT load ReShade add-ons in online multiplayer or kernel anti-cheat protected games** (including **Wuthering Waves `ACE / SGuard64.exe`**, **Easy Anti-Cheat (`EAC`)**, **BattlEye**, or **Riot Vanguard**) unless explicitly permitted by the game developer — doing so may trigger account bans or anti-cheat blocks.
> For Wuthering Waves + RenoDX users who also want eye-glare bloom & RenoDX sync, use `WuWa_GlareBloom_EOTF.addon64` instead of this standalone build.

---

## 1. Purpose, Compatibility & Experimental Caveat

- **Why This Add-on Exists:** Standard ReShade `.fx` shaders run **after** DLSS/FSR Frame Generation, losing performance by repeating EOTF boost calculations on every generated frame (`2x / 3x / 4x`). This add-on moves the boost **before** Frame Generation (`1x` per real native frame) to avoid that Post-FG performance loss.
- Live in-game verification in this project has **only** covered **Wuthering Waves (DX12) + RenoDX `v0.2026.1213.2309`**.
- Using this standalone universal build across other DX12/DX11 games or DLSS/FSR Frame Generation wrappers is **untested and experimental** (treat it as a clean reference implementation built against ReShade `6.8.0`).
- **FO32U2P `F06` Curve Only:** If you want a proper EOTF curve for a different OLED monitor, you're on your own (edit `shared/fo32u2p_f06_eotf_core.hlsli` or have an AI generate one from RTINGS data).
- Written by AI (**Google Antigravity**) under a non-programmer's direction — please inspect `addon_main.cpp` before use.

## 2. Features & Controls (Shared Core with `.fx`)

Shares the canonical `shared/fo32u2p_f06_eotf_core.hlsli` + `shared/fo32u2p_eotf_cs.hlsl` math core with `shaders/EOTF_Boost_FO32U2P_F06_v3.fx`:
- **Pre-Frame-Gen Proxy Ring Detection:** `Automatic` runs **1x per native frame** before DLSS/FSR FG when a full-resolution HDR proxy backbuffer ring is detected (with automatic Standard Post-FG fallback if Frame Generation is off).
- **`Boost Quality Mode`:** `Full` (half-res bilateral highlight detail pass with tile early-out) or `Fast` (skips highlight passes for max FPS).
- **`Hide Boost in ReShade Screenshots` (Default On):** 2-slot `io.src` GPU-fenced capture ring so Before/After ReShade screenshots stay un-boosted even under `3x`/`4x` MFG & `SaveBeforeShot=1`.
- **Auto Cross-Lock & Preset-First INI:** Automatically disables `EOTF_Boost_FO32U2P_F06_v3.fx` while active and saves `[FO32U2P_EOTF_PreFG]` atomically into your active ReShade preset.

## 3. Building from Source

Run `build.bat --no-pause` (or `build.bat --check --no-pause`) from the repository root with **Visual Studio + Windows 10/11 SDK** installed. Compiled output lands at `output\FO32U2P_EOTF_PreFG.addon64`.
