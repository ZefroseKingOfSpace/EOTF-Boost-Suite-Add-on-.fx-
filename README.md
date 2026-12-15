# Wuthering Waves HDR GlareBloom & FO32U2P (F06) EOTF Boost Suite

Unified single-source collection of ReShade `.fx` HDR shaders and native DirectX 12/11 ReShade `6.8.0` add-ons (`.addon64`) built for **Wuthering Waves + RenoDX** and **Gigabyte AORUS FO32U2P (Firmware F06)** HDR10 / scRGB displays.

> [!CAUTION]
> **Anti-Cheat & Account Ban Risk (Kuro Games / Tencent ACE)**
>
> *Wuthering Waves* uses **Anti-Cheat Expert (ACE)** (`AntiCheatExpert` / `SGuard64.exe`), a kernel-level (Ring-0) anti-cheat system that monitors loaded modules, D3D12 command lists, and hooked shaders.
> - Injecting ReShade builds with add-on support (`d3d12.dll` / `dxgi.dll`), loading `.addon64` binaries, or swapping `BloomCombinePS` DXIL shaders is **not whitelisted by Kuro Games or ACE**, violates Terms of Service, and carries real risk of startup blocks, disconnects, or permanent account bans.
> - Do **not** load `.addon64` files in other kernel anti-cheat games (`EAC`, `BattlEye`, `Riot Vanguard`, etc.) unless explicitly permitted.
> - This repository includes **zero** anti-cheat bypasses and never touches game directories. Use strictly at your own risk.

> [!NOTE]
> **Transparency Note — Author & AI Development**
>
> I am **not a programmer**. The HLSL compute/pixel math, C++/Direct3D ReShade add-ons, and build scripts in this repository were written and engineered by AI (**Google Antigravity**) under my direction, live testing, and 4K HDR tuning on a Gigabyte AORUS FO32U2P. Experienced developers are warmly invited to audit the source, report issues, or submit pull requests — please inspect the code and use at your own risk.

---

## Currently Tested Compatibility

- **Tested Only On:** **RTX 5070 Ti** + **Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10)** running **Wuthering Waves (DX12)** + **WuWa Enhancer (`v0.2026.1123.2022`)** + **RenoDX `v0.2026.1213.2309`** (`2026-12-15` build, **Passthrough Mode**, HDR10 PQ + built-in `streamline_v2` DLSS Frame Generation). Other games, DX11 titles, and unverified RenoDX builds have **not** been live-tested yet (`FO32U2P_EOTF_PreFG.addon64` is therefore marked **Experimental**).
- **Required ReShade Version:** **ReShade `6.8.0`** (`API v20`, `Dear ImGui v1.92.5-docking` / `19250`). Do **not** upgrade to ReShade `6.9.0+` — RenoDX `v0.2026.1213.2309` still requests ImGui `19250`, which causes RenoDX's menu overlay to disappear on `6.9.0+`.
- **RenoDX Compatibility Verified (`v0.2026.1213.2309`):**
  - All `26/26` mapped UI shaders and `108/108` Output/Tonemapper shaders (both game hashes and RenoDX replacement DXILs) match `addons/wuwa_glarebloom/addon_main.cpp`, and UE4 `BloomCombinePS` (`0xA46C7647`) has zero bytecode replacement conflicts.
  - `[renodx-preset1..3]` INI sync (`ToneMapPeakNits`, `ToneMapGameNits`, `ToneMapUINits`, `SwapChainGammaCorrection`) is intact.
  - RenoDX `v0.2026.1213.2309` automatically adds itself to `[ADDON] LoadFromDllMain` in `ReShade.ini` (expect a one-time game restart prompt on first launch for early DLSS-FG hooks). Our add-ons do **not** require `LoadFromDllMain` and coexist cleanly.
- **Display Target & Custom EOTF Curves:** Calibrated strictly for the **Gigabyte AORUS FO32U2P** on firmware **`F06`** (`HDR Peak 1000`, `Contrast = 50`, `Dark / Light / Color Enhance = Off`, Windows HDR Calibration `0 / 1080 / 1080`).
  - **Custom Monitor Curves:** If you use a different OLED monitor and want a proper EOTF curve for it, **you're on your own** (edit the anchor table in `shared/fo32u2p_f06_eotf_core.hlsli` or have an AI build one from your display's RTINGS measurements).
  - **`GlareBloom.fx` Note:** Unlike the Wuthering Waves add-ons and FO32U2P-specific EOTF booster, **`GlareBloom.fx` is game-agnostic** and works in any ReShade 6.x HDR10, Windows Linear HDR (`scRGB`), or SDR game (with RenoDX Pre-UI as an optional mode).

---

## Synchronized Deliverables

Running `build.bat` (or downloading the prebuilt `.zip` from **Releases**) provides five deliverables compiled from shared single-source HLSL cores in `shared/`:

| Component | Target File | Status | Role & Summary |
| :--- | :--- | :--- | :--- |
| **FO32U2P EOTF `.fx` Shader** | `shaders/EOTF_Boost_FO32U2P_F06_v3.fx` | Standard ReShade 6.x | Self-contained (`0` `#include`s) FO32U2P `F06` HDR brightness compensator countering QD-OLED ABL dimming. |
| **Universal GlareBloom `.fx` Shader** | `shaders/GlareBloom.fx` | Any Game (HDR10 / scRGB / SDR) | Self-contained (`0` `#include`s), game-agnostic 5-mip HDR ocular glare bloom (`1/2`–`1/32`) with RT firefly suppression & Peak safety shoulder. |
| **WuWa GlareBloom Add-on** | `output/WuWa_GlareBloom.addon64` | Wuthering Waves DX12 | Native Pre-Tonemap eye-glare (`BloomCombinePS` swap, no extra render passes) + optional Pre-UI Extra HDR Glow (`0` VRAM when Off) + RenoDX sync. |
| **Unified WuWa Glare + EOTF Add-on** | `output/WuWa_GlareBloom_EOTF.addon64` | Wuthering Waves DX12 | Everything in `WuWa_GlareBloom.addon64` **plus** Pre-FG FO32U2P `F06` EOTF Boost (`1x` per native frame before DLSS-FG, avoiding Post-FG performance loss). |
| **Universal Pre-FG EOTF Add-on** | `output/FO32U2P_EOTF_PreFG.addon64` | **Experimental** | Standalone Pre-FG FO32U2P `F06` EOTF Boost for DX12/DX11 without WuWa bloom (avoids Post-FG `.fx` performance loss). Strictly experimental outside WuWa + RenoDX. |

---

## Feature Breakdown

### 1. Standalone `.fx` Shaders
- **`shaders/EOTF_Boost_FO32U2P_F06_v3.fx`**
  - **FO32U2P `F06` Calibration:** 20-anchor (`3%–100%` APL) monotone PCHIP curve modeled on RTINGS Test Bench 2.1.2 `HDR Peak 1000` measurements.
  - **Critically-Damped Temporal APL Tracker:** Wall-clock, FPS-independent rolling full-screen histogram (`120` updates/sec default) with velocity-zeroing hard scene-cut reset — zero cut overshoot/lag and uniform response across `45–240 FPS`.
  - **Fast vs. Full Quality Modes:** `Full` recovers local highlight contrast via half-res bilateral filtering with tile early-out; `Fast` skips those passes for maximum FPS.
  - **Black Floor & Color Safety:** `0.000`-nit QD-OLED black floor via chromaticity-exact Shadow Protection (`1.50` nits default), optional `0.000`-nit-safe Near-Black Lift (Off by default), Highlight Color Protection, and 1024-entry per-frame PQ & scRGB 1D LUTs.
  - **Auto Format & Clean Screenshots:** Automatic HDR10 / scRGB detection (including `10-bit -> PQ` / `16-bit -> scRGB` bit-depth fallback under RenoDX + FG), `Hide Boost in ReShade Screenshots`, 12-band Per-Brightness-Level Fine Tuning, optional motion-aware HDR Sharpening (Off by default), Split-Screen Before/After, purple clipping view, live stats OSD, and plain-English categorized menus.
- **`shaders/GlareBloom.fx`** *(game-agnostic; load **before** `EOTF_Boost_FO32U2P_F06_v3.fx`)*
  - **5-Mip Ocular Glare Pyramid (`1/2` to `1/32`):** 4-tap Karis extract, 13-tap Jimenez downsample, and 9-tap tent upsample shaped by a Stiles–Holladay / CIE ocular PSF (`Natural Eye-Glare Falloff`), `Tight Halo vs. Wide Glow`, `Glow Spread Width`, `Glow Color Richness`, and `Combat & Neon Color Spill`.
  - **Path-Tracing & Wide-Gamut Safe:** Threshold-anchored `Ray-Tracing Sparkle Filter`, Rec.2020 negative-channel preservation, IEEE-754 NaN/Inf sanitization, and non-destructive `Highlight Clipping Protection` (`0.92` default).
  - **Flexible Signal Formats:** Supports `Automatic`, `HDR10`, `Windows Linear HDR (scRGB)`, `Standard Display (SDR)`, and `Before Game HUD (RenoDX Pre-UI)` (`Gamma sRGB / 2.2 / 2.4`), plus optional screen-edge HUD protection and `85%` Paper White auto-threshold scaling.

### 2. Native DX12 / DX11 Add-ons
*(All three share lock-free tracking, plain-English UI, atomic preset-first INI persistence, RenoDX-style per-section + per-slider `[R]` resets, and automatic mutual cross-locking so `.fx` shaders never double-apply.)*

- **`WuWa_GlareBloom.addon64`** *(DX12 — GlareBloom Only, zero EOTF code compiled in)*
  - **Stage 1 (Pre-Tonemap, No Extra Render Passes):** Upgrades UE4 `BloomCombinePS` (`0xA46C7647` + legacy `0x49CAEB7B` fallback) in-place with an energy-preserving Stiles–Holladay eye-glare curve (`Off / 25% / 50% / 75% / 100%`, default `100%`), scaling cleanly with RenoDX's Bloom slider.
  - **Stage 2 (Post-Tonemap / Pre-UI `FP16`, Default Off):** Optional precompiled signed SM6.0 compute pyramid sharing the exact `GlareBloom.fx` core, allocating **`0` VRAM when Off**. Uses mapped WuWa/RenoDX UI & Tonemapper hashes to inject strictly **before the game HUD** so menus/text stay halo-free, plus a `Skip Videos & Cutscenes (3D Scenes Only)` toggle and hotkey.
  - **Live RenoDX Sync (Optional After Setup):** Auto-reads Peak, Paper White, UI Nits, and Gamma from `[renodx-preset1..3]` (`Auto` follows whichever preset you edited last) without overwriting manual fallback sliders.
    - **Tip:** Once your RenoDX brightness levels are dialed in, you can turn off the RenoDX sync toggles (**Sync Brightness Levels from RenoDX** and **Match Peak Limit to RenoDX Peak Brightness**) and enter those manual values directly—useful if you want to lock in your values without polling RenoDX presets.
- **`WuWa_GlareBloom_EOTF.addon64`** *(DX12 — Unified GlareBloom + Pre-FG FO32U2P EOTF Boost)*
  - **Purpose (Why an Add-on Instead of Only `.fx`):** Exists specifically to eliminate the GPU **performance loss of Post-Frame-Generation EOTF calculations**. Standard ReShade `.fx` shaders run after Frame Generation on every generated frame (`2x / 3x / 4x`), wasting GPU time; this add-on hooks **before** Frame Generation so the full EOTF calculation runs **1x per real native frame**.
  - Includes **Stages 1 & 2** plus **Stage 3 (Post-UI / Pre-Frame-Gen `R10G10B10A2` Proxy Backbuffer)** sharing one lock-free D3D12 command tracker.
  - **1x Per Native Frame Before DLSS-FG:** Hooks the composited proxy backbuffer **after** game HUD rendering and **before** `2x / 3x / 4x` Frame Generation, countering panel-wide QD-OLED ABL dimming uniformly across scene + UI, with automatic Standard Post-FG fallback if FG is off.
  - **Zero-Copy Normal Frames + Clean ReShade Screenshots:** Direct target SRV reads on normal frames, `Match Peak Limit to RenoDX Peak Brightness`, live `Pre-FG 1x` / `Post-FG` status with `Boosts/s`, `Presents/s`, and hardware D3D12 `GPU ms` telemetry, `Log 2s Pre-FG Diagnostics`, and a 2-slot GPU-fenced native capture ring so screenshots keep RenoDX + WuWa glare while stripping monitor EOTF boost.
- **`FO32U2P_EOTF_PreFG.addon64`** *(DX12 + DX11 — **Experimental** Standalone Universal Add-on)*
  - Standalone Stage 3 Pre-FG FO32U2P `F06` EOTF Boost (`SM 6.0` DXIL + `SM 5.0` DXBC) created for the same reason — avoiding Post-Frame-Gen `.fx` performance loss without WuWa bloom or RenoDX preset sync. See [addons/fo32u2p_prefg_experimental/README.md](addons/fo32u2p_prefg_experimental/README.md).

---

## Why the EOTF Add-on Exists & Estimated Performance vs. `.fx`

- **Why the EOTF Add-on Was Built:** Standard ReShade `.fx` shaders run **after** DLSS/FSR Frame Generation, recalculating full-frame HDR histograms and highlight passes across every synthetic generated frame (`2x`, `3x`, `4x`). Running EOTF Boost as a **Pre-FG add-on** eliminates that Post-Frame-Gen performance loss by computing the curve only **1x per real native frame**.
- **Eye-Glare Patch (Stage 1):** **No extra rendering passes** (replaces UE4's existing `BloomCombinePS` math in-place instead of adding a multi-pass full-screen `.fx` pyramid).
- **Pre-FG EOTF Boost (Stage 3):** Runs **`1x` per native rendered frame** rather than `2x–4x` on every Frame-Generated frame — roughly **~3x lower GPU pass cost under 3x Frame Generation** (`~0.260–0.311 ms` Pre-FG `1x` vs. `~0.76–1.04 ms` Post-FG `3x` in 4K RTX 5070 Ti offline DX12 test-arena measurements).
  *(Note: GPU timings above were measured in our offline 4K D3D12 synthetic arena; live in-game timings depend on scene load and driver settings.)*

---

## Prebuilt Download & Manual Installation

1. Download **`WuWa_HDR_FO32U2P_Suite_Release.zip`** (or any individual `.fx` / `.addon64` file) directly from the repository's **Releases** page — every file sits right at the archive root with zero subfolders.
2. Install **ReShade `6.8.0`** (with add-on support only if using `.addon64` files; keep ACE anti-cheat risk in mind).
3. Copy **either** the `.fx` shaders **or** **one** `.addon64` build:
   - **Standalone `.fx` Shaders:** Copy `GlareBloom.fx` and `EOTF_Boost_FO32U2P_F06_v3.fx` into `reshade-shaders/Shaders/` (enable `GlareBloom` **before** `EOTF_Boost_FO32U2P_F06_v3`).
   - **WuWa Add-on:** Copy **either** `WuWa_GlareBloom.addon64` **or** `WuWa_GlareBloom_EOTF.addon64` next to ReShade (`d3d12.dll` / `dxgi.dll`) in `Client\Binaries\Win64\`.
   - *(Optional Experimental Standalone)*: `FO32U2P_EOTF_PreFG.addon64` goes next to ReShade in non-anti-cheat DX12/DX11 titles. Do not run alongside `WuWa_GlareBloom_EOTF.addon64` (it automatically yields if both are present).

---

## Building from Source

Only **Visual Studio 2022 / Build Tools** (Desktop development with C++, x64 `cl.exe`) and the **Windows 10 or Windows 11 SDK** (`dxc.exe`, `dxil.dll`, `fxc.exe`) are required. No CMake or Python setup is needed.

- Build all `.fx` shaders, signed SM6.0 DXIL / SM5.0 DXBC headers, and all 3 `.addon64` binaries (`third_party/` headers for ReShade `v6.8.0` and Dear ImGui `v1.92.5-docking` are downloaded automatically if absent):
  ```bat
  build.bat
  ```
- Verify zero drift between `shared/`, `.fx` templates/outputs, and compiled DXIL/DXBC headers:
  ```bat
  build.bat --check
  ```

---

## Credits & Upstream Sources

- **FO32U2P EOTF / QD-OLED ABL Compensation Lineage (MIT):**
  - Original shader: [DespairArdor/QD-OLED-APL-FIXER](https://github.com/DespairArdor/QD-OLED-APL-FIXER)
  - Upstream forks referenced: [mspeedo/QD-OLED-APL-FIXER](https://github.com/mspeedo/QD-OLED-APL-FIXER) & [shansolox/QD-OLED-APL-FIXER](https://github.com/shansolox/QD-OLED-APL-FIXER)
- **Optical Calibration Data:** [RTINGS](https://www.rtings.com/) (Test Bench 2.1.2 Gigabyte AORUS FO32U2P `HDR Peak 1000` luminance measurements)
- **RenoDX & WuWa PT/HDR Mod:** `shortfuse` ([clshortfuse/renodx](https://github.com/clshortfuse/renodx)), `wuwano` & `spiwar` (Wuthering Waves RenoDX add-on)
- **ReShade SDK & Dear ImGui:** `crosire` ([crosire/reshade](https://github.com/crosire/reshade)), Omar Cornut ([ocornut/imgui](https://github.com/ocornut/imgui))
- **Code Authoring & Engineering Assistance:** Built with AI assistance via **Google Antigravity** under direction and live HDR testing by a non-programmer.
