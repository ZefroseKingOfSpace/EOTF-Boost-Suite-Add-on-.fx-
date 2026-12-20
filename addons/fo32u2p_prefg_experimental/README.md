# FO32U2P HDR Brightness Boost (Experimental Standalone Pre-FG Add-on)

**Status: Experimental** — Standalone native ReShade `6.8.0` (`API v20`, `Dear ImGui 19250`) DX12 + DX11 add-on calibrated specifically for the **Gigabyte AORUS FO32U2P (`HDR Peak 1000`, Firmware `F06`)** with default `1000`-nit Peak Brightness Limit and Panel Reference White (adjustable up to `4000` nits).

> [!CAUTION]
> **Anti-Cheat & Online Game Warning:**
> ReShade add-on builds (`.addon64` DLLs) inject custom GPU hooks and native code into the game process. **Do NOT load ReShade add-ons in online multiplayer or kernel anti-cheat protected games** (including **Wuthering Waves `ACE / SGuard64.exe`**, **Easy Anti-Cheat (`EAC`)**, **BattlEye**, or **Riot Vanguard**) unless explicitly permitted by the game developer — doing so may trigger account bans or anti-cheat blocks.
> For Wuthering Waves + RenoDX users who also want eye-glare bloom, `Before HUD (3D World Only)` timing, & RenoDX sync, use `WuWa_GlareBloom_EOTF.addon64` instead of this standalone build.

---

## 1. Purpose, Compatibility & Experimental Caveat

- **Why This Add-on Exists:** Built to **increase performance by bypassing ReShade `.fx` bottlenecks with NVIDIA DLSS Frame Generation (`2x / 3x / 4x`)** — cutting GPU shader time by **`~73%–77%` (`3.7×–4.3×` faster)** under `3×` DLSS FG (and **`~20%–40%`** on GPU pass time even at `1×` native) in our 4K RTX 5070 Ti offline test bench by running once per real native frame via native D3D12 zero-copy output instead of repeating `.fx` passes on every generated frame.
- **Tested Only With DLSS Frame Generation in Wuthering Waves:** Live in-game testing by the author has **only** covered **Wuthering Waves (DX12) at 4K, DLSS Performance (Preset M), DLSS Frame Generation `3×` on the latest DLSS DLLs + WuWa Enhancer `v1.3.5` + RenoDX `v0.2026.1213.2309` (Passthrough Mode)**.
- **Community-Reported (Not Directly Tested by Author):** A community user reported that the **RTX 5090 `sm86` DLSS-to-XeSS frame interpolation plugin** can run alongside this add-on with no bugs found so far. All other non-DLSS Frame Generation setups — including **FSR Frame Generation, XeSS Frame Generation, Lossless Scaling, driver-level frame generation (AFMF / Smooth Motion), DX11 titles, and other games** — are **untested and strictly experimental**.
- **FO32U2P `F06` Curve Only:** If you want a proper EOTF curve for a different OLED monitor, you're on your own — all monitor-specific constants live in one top-of-file **Monitor Profile block** in `shared/fo32u2p_f06_eotf_core.hlsli` (and matching defaults at the top of `shared/fo32u2p_eotf_runtime.hpp`), so you can edit the table directly or have an AI generate one from whatever measurements you have.
- Written by AI (**Google Antigravity**) under a non-programmer's direction — please inspect `addon_main.cpp` before use.

## 2. Features & Controls (Shared Core with `.fx`)

Shares the canonical `shared/fo32u2p_f06_eotf_core.hlsli` + `shared/fo32u2p_eotf_cs.hlsl` + `shared/fo32u2p_eotf_runtime.hpp` + `shared/fo32u2p_ui_i18n.hpp` core with `shaders/EOTF_Boost_FO32U2P_F06_v3.fx`:
- **Pre-Frame-Gen Proxy Ring Detection & Zero-Copy D3D12 Output:** `Automatic` runs **1× per native frame** before DLSS Frame Generation when a full-resolution HDR proxy backbuffer ring is detected (with automatic Standard Post-FG fallback if Frame Generation is off), outputting directly via D3D12 Typed-UAV in-place (`0.000 ms` copy when sharpening is off).
- **`Boost Quality Mode`, Smooth Master Scaling & Optical Protection:** `Full` (edge-preserving `2×2` box pre-filtered half-res bilateral highlight pass with tile early-out) or `Fast` (skips highlight passes for max speed), bifurcation-free `Overall Boost Strength (Master)` (`0.00–2.00` without light-switch cliff jumps), **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (**On** by default at `100%`, toggleable with `0–100%` blend slider), and shadow-only `0.000`-nit-safe PQ dithering.
- **`Hide Boost in ReShade Screenshots` (Default On):** 2-slot GPU-fenced native capture ring plus on-demand inverse boost on generated frames (`0.000 ms` normal play) so Before/After ReShade screenshots stay un-boosted across `2×`, `3×`, and `4×` DLSS Frame Generation.
- **Built-In English / Simplified Chinese Toggle & Hotkey:** Defaults to English with a top-row language toggle (`Chinese translation by chain_wAw (with DeepSeek)`), includes a **Toggle Brightness Boost Hotkey** in `Main Brightness Boost`, leaves `.fx` shaders under your manual control (never auto-disables `.fx` files), and saves `[FO32U2P_EOTF_PreFG]` atomically into your active ReShade preset.

## 3. Building from Source

Run `build.bat --no-pause` (or `build.bat --check --no-pause`) from the repository root with **Visual Studio + Windows 10/11 SDK** installed. Compiled output lands at `output\FO32U2P_EOTF_PreFG.addon64`.
