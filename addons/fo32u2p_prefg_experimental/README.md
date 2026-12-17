# FO32U2P HDR Brightness Boost (Experimental Standalone Pre-FG Add-on)

**Status: Experimental** — Standalone native ReShade `6.8.0` (`API v20`, `Dear ImGui 19250`) DX12 + DX11 add-on calibrated specifically for the **Gigabyte AORUS FO32U2P (`HDR Peak 1000`, Firmware `F06`)** running **Windows HDR Calibration (`0 / 1080 / 1080`)**.

> [!CAUTION]
> **Anti-Cheat & Online Game Warning:**
> ReShade add-on builds (`.addon64` DLLs) inject custom GPU hooks and native code into the game process. **Do NOT load ReShade add-ons in online multiplayer or kernel anti-cheat protected games** (including **Wuthering Waves `ACE / SGuard64.exe`**, **Easy Anti-Cheat (`EAC`)**, **BattlEye**, or **Riot Vanguard**) unless explicitly permitted by the game developer — doing so may trigger account bans or anti-cheat blocks.
> For Wuthering Waves + RenoDX users who also want eye-glare bloom & RenoDX sync, use `WuWa_GlareBloom_EOTF.addon64` instead of this standalone build.

---

## 1. Purpose, Compatibility & Experimental Caveat

- **Why This Add-on Exists:** Built to **increase performance by bypassing ReShade `.fx` bottlenecks with NVIDIA DLSS Frame Generation (`2x / 3x / 4x`)** — cutting GPU shader time by **`~73%–77%` (`3.7×–4.3×` faster)** under `3×` DLSS FG (and **`~20%–40%`** on GPU pass time even at `1×` native) in our 4K RTX 5070 Ti offline test bench by running once per real native frame via native D3D12 zero-copy output instead of repeating `.fx` passes on every generated frame.
- **Tested Only With DLSS Frame Generation in Wuthering Waves:** Live in-game testing in this project has **only** covered **Wuthering Waves (DX12) at 4K, DLSS Performance (Preset M), DLSS Frame Generation `3×` on the latest DLSS DLLs + WuWa Enhancer `v1.3.5` + RenoDX `v0.2026.1213.2309` (Passthrough Mode)**.
- **All Non-DLSS Frame Generation Setups Are Untested:** Any setup that is **not** NVIDIA DLSS Frame Generation — including **FSR Frame Generation, XeSS Frame Generation, Lossless Scaling, driver-level frame generation (AFMF / Smooth Motion), DX11 titles, and other games** — is **untested and strictly experimental** (treat this standalone build as a clean ReShade `6.8.0` reference implementation).
- **FO32U2P `F06` Curve Only:** If you want a proper EOTF curve for a different OLED monitor, you're on your own (edit `shared/fo32u2p_f06_eotf_core.hlsli` or have an AI generate one from RTINGS data).
- Written by AI (**Google Antigravity**) under a non-programmer's direction — please inspect `addon_main.cpp` before use.

## 2. Features & Controls (Shared Core with `.fx`)

Shares the canonical `shared/fo32u2p_f06_eotf_core.hlsli` + `shared/fo32u2p_eotf_cs.hlsl` + `shared/fo32u2p_eotf_runtime.hpp` core with `shaders/EOTF_Boost_FO32U2P_F06_v3.fx`:
- **Pre-Frame-Gen Proxy Ring Detection & Zero-Copy D3D12 Output:** `Automatic` runs **1× per native frame** before DLSS Frame Generation when a full-resolution HDR proxy backbuffer ring is detected (with automatic Standard Post-FG fallback if Frame Generation is off), outputting directly via D3D12 Typed-UAV in-place (`0.000 ms` copy when sharpening is off).
- **`Boost Quality Mode` & Optical Protection:** `Full` (edge-preserving `2×2` box pre-filtered half-res bilateral highlight pass with tile early-out) or `Fast` (skips highlight passes for max speed), **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (**On** by default at `100%`, toggleable with `0–100%` blend slider), and shadow-only `0.000`-nit-safe PQ dithering.
- **`Hide Boost in ReShade Screenshots` (Default On):** 2-slot GPU-fenced native capture ring plus on-demand inverse boost on generated frames (`0.000 ms` normal play) so Before/After ReShade screenshots stay un-boosted across `2×`, `3×`, and `4×` DLSS Frame Generation.
- **Auto Cross-Lock & Preset-First INI:** Automatically disables `EOTF_Boost_FO32U2P_F06_v3.fx` while active and saves `[FO32U2P_EOTF_PreFG]` atomically into your active ReShade preset.

## 3. Building from Source

Run `build.bat --no-pause` (or `build.bat --check --no-pause`) from the repository root with **Visual Studio + Windows 10/11 SDK** installed. Compiled output lands at `output\FO32U2P_EOTF_PreFG.addon64`.
