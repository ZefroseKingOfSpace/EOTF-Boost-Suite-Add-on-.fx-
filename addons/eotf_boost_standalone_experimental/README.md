# FO32U2P High-Performance HDR Brightness Boost (Experimental Standalone Pre-FG Add-on)

**Status: Experimental** — Standalone native ReShade `6.8.0` (`API v20`, `Dear ImGui 19250`) DX12 + DX11 add-on calibrated specifically for the **Gigabyte AORUS FO32U2P (`HDR Peak 1000`, Firmware `F06`)** with default `1000`-nit Peak Brightness Limit and Panel Reference White (adjustable up to `4000` nits).

> [!CAUTION]
> **Anti-Cheat & Online Game Warning:**
> ReShade add-on builds (`.addon64` DLLs) inject custom GPU hooks and native code into the game process. **Do NOT load ReShade add-ons in online multiplayer or kernel anti-cheat protected games** (including **Wuthering Waves `ACE / SGuard64.exe`**, **Easy Anti-Cheat (`EAC`)**, **BattlEye**, or **Riot Vanguard**) unless explicitly permitted by the game developer — doing so may trigger account bans or anti-cheat blocks.
> For Wuthering Waves + RenoDX users who also want eye-glare bloom, `Before HUD (3D World Only)` timing, & RenoDX sync, use `WuWa_GlareBloom_EOTF.addon64` instead of this standalone build.

---

## 1. Purpose, Compatibility & Experimental Caveat

- **Why This Add-on Exists:** Built to **increase performance by bypassing ReShade `.fx` bottlenecks with NVIDIA DLSS Multi Frame Generation (`2× / 3× / 4× / 5× / 6×`)** — cutting GPU shader time by **`~77%–83%` (`4.4×–5.9×` faster)** under `3×` DLSS FG (`0.134 ms` `Fast` / `0.195 ms` `Full` at 4K HDR10; **`~36%–50%`** less GPU pass time even at `1×` native) in our 4K RTX 5070 Ti mirrored offline test bench by running once per real native frame via native D3D12 zero-copy output, 2D `32×4` symmetric bilateral highlight filtering, tile/zero-black skips, and `18×18` groupshared HDR-CAS sharpening instead of repeating `.fx` passes on every generated frame.
- **Tested Only With DLSS Frame Generation in Wuthering Waves:** Live in-game testing by the author has **only** covered **Wuthering Waves (4.0, DX12) at 4K, DLSS Performance (Preset M) / DLSS-RR (Preset F), DLSS Frame Generation `3×` on the latest DLSS DLLs + [WuWa Enhancer](https://github.com/ItsTheSewerRat/rats-enhancer) (`v4.0.3.0`, by `ItsTheSewerRat`) + RenoDX `v0.2026.1224.406` (Passthrough Mode)** via the shared Pre-FG core in `WuWa_GlareBloom_EOTF.addon64`.
- **Community-Reported (Not Directly Tested by Author):** A community user reported that the **RTX 5090 `sm86` DLSS-to-XeSS frame interpolation plugin** can run alongside this add-on with no bugs found so far. All other non-DLSS Frame Generation setups — including **FSR Frame Generation, XeSS Frame Generation, Lossless Scaling, driver-level frame generation (AFMF / Smooth Motion), DX11 titles, and other games** — are **untested and strictly experimental**.
- **FO32U2P `F06` Curve Only (Other Monitors):** If you use a different OLED monitor, you'll need to **adjust the brightness curve/settings yourself or ask an AI to build one for your monitor** — all monitor-specific constants live in one top-of-file **Monitor Profile block** in `shared/fo32u2p_f06_eotf_core.hlsli` (and matching defaults at the top of `shared/fo32u2p_eotf_runtime.hpp`).
- Written by AI (**Google Antigravity**) under a non-programmer's direction — please inspect `addon_main.cpp` before use.

## 2. Features & Controls (Shared Core with `.fx`)

Shares the canonical `shared/fo32u2p_f06_eotf_core.hlsli` + `shared/fo32u2p_eotf_cs.hlsl` + `shared/fo32u2p_eotf_runtime.hpp` + `shared/fo32u2p_prefg_engine.hpp` + `shared/fo32u2p_ui_i18n.hpp` core with `shaders/EOTF_Boost_FO32U2P_F06_v3.fx`:
- **Hardened Pre-Frame-Gen Proxy Ring Detection & Zero-Copy D3D12 Output:** `Automatic` runs **1× per native frame** before DLSS Frame Generation when a full-resolution HDR proxy backbuffer ring is detected (with UE4 `COMMON -> RTV` reset immunity, Split-CL / 3-CL split / MFG partial-slot protection, D3D12 multi-queue fence safety, same-state barrier elision, and automatic Standard Post-FG fallback if Frame Generation is off), outputting directly via D3D12 Typed-UAV in-place (`0.000 ms` copy when sharpening is off).
- **`Boost Quality Mode`, Smooth Master Scaling & Optical Protection:** `Full` (2D `32×4` symmetric half-res bilateral highlight pass with tile early-out) or `Fast` (skips highlight passes for max speed), bounded `<= 1.0` closed-loop `Overall Boost Strength (Master)` (`0.00–2.00` without light-switch jumps or rapid pumping), **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (**On** by default at `100%`, toggleable with `0–100%` blend slider), Vlachos single-IGN TPDF shadow-only `0.000`-nit-safe PQ dithering, and `18×18` groupshared linear Rec.2020 HDR-CAS sharpening.
- **`Hide Boost in ReShade Screenshots` (Default On):** Zero-flicker **Deferred Clean-Frame ReShade Screenshots** using official ReShade `6.8.0` / ImGui `19250` deferral, a 2-slot GPU-fenced native capture ring, dedicated screenshot backup buffer, and on-demand inverse boost fallback (`0.000 ms` normal play) so `Before`, `After`, and `SaveOverlayShot` screenshots stay cleanly un-boosted across `1×–6×` NVIDIA DLSS Frame Generation and active `.fx` chains.
- **Built-In English / Simplified Chinese Toggle & Hotkey:** Defaults to English with a top-row language toggle (`Chinese translation by chain_wAw (with DeepSeek)`), includes a **Toggle Brightness Boost Hotkey** in `Main Brightness Boost`, leaves `.fx` shaders under your manual control (never auto-disables `.fx` files), and saves `[FO32U2P_EOTF_PreFG]` atomically into your active ReShade preset.

## 3. Building from Source

Run `build.bat --no-pause` (or `build.bat --check --no-pause`) from the repository root with **Visual Studio + Windows 10/11 SDK** installed. Compiled output lands at `output\FO32U2P_EOTF_PreFG.addon64`.
