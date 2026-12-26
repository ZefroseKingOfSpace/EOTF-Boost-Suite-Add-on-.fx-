# High-Performance EOTF Boost Suite (Add-on + .fx)

> **简体中文说明：** [阅读中文文档 (README.zh-CN.md)](README.zh-CN.md) — Built-in **English / 中文** button at the top of the add-ons (Simplified Chinese translation by **chain_wAw (with DeepSeek)**).

A high-performance HDR brightness boost add-on (plus standalone `.fx` shader) built to **avoid the FPS drop of normal ReShade `.fx` shaders when using NVIDIA DLSS Frame Generation** — currently **tuned and tested only for the Gigabyte AORUS FO32U2P (`F06`)**.

As a bonus, it also bundles **GlareBloom** (an eye-glare upgrade for *Wuthering Waves*), which was the original goal of this project before it evolved into this brightness boost add-on.

> [!CAUTION]
> **Anti-Cheat & Account Ban Risk (Kuro Games / Tencent ACE)**
>
> *Wuthering Waves* uses **Anti-Cheat Expert (ACE)** (`SGuard64.exe`), a kernel-level anti-cheat.
> - Loading ReShade with add-on support (`d3d12.dll` / `dxgi.dll`) or `.addon64` files is **not whitelisted by Kuro Games or ACE**, violates Terms of Service, and carries real risk of startup blocks, disconnects, or permanent account bans.
> - Do **not** use `.addon64` files in other kernel anti-cheat games (`EAC`, `BattlEye`, `Riot Vanguard`, etc.) unless explicitly allowed.
> - This project includes **zero** anti-cheat bypasses and never touches game folders automatically. Use strictly at your own risk.

> [!NOTE]
> **Transparency Note — Not a Programmer**
>
> I am **not a programmer**. The shaders, add-ons, and build scripts here were written by AI (**Google Antigravity**) under my direction and live 4K HDR testing on a Gigabyte AORUS FO32U2P. Developers are welcome to inspect the source, report issues, or open pull requests — use at your own risk.

---

## Why Use the Add-on Instead of `.fx`? (Performance Gains)

The main reason this add-on exists is **better FPS than running a normal ReShade `.fx` shader — especially with NVIDIA DLSS Frame Generation**:

- **Why `.fx` Shaders Lose More FPS:** Normal ReShade `.fx` shaders run *after* Frame Generation, so your GPU repeats the brightness boost on **every generated frame (`2× / 3× / 4× / 5× / 6×`)**. This add-on runs **before** Frame Generation so the boost only runs **once per real frame**.
- **Measured GPU Savings (4K, RTX 5070 Ti offline test bench — shader pass time, not total game FPS):**
  - **With `3×` DLSS Frame Generation (main use case):**
    - **`~77%–80%` less GPU time** in default `Full` mode (**`4.4×–5.1×` faster** than `EOTF_Boost_FO32U2P_F06_v3.fx`).
    - **`~80%–83%` less GPU time** in `Fast` mode (**`5.0×–5.9×` faster** than `EOTF_Boost_FO32U2P_F06_v3.fx`).
    - **Bonus *Wuthering Waves* GlareBloom:** Built-in eye-glare uses **`~97%` less GPU time** than running `GlareBloom.fx` with `3×` Frame Gen. Running **both** optional Extra HDR Glow and `Fast` Brightness Boost together in the add-on is still **over `4.3×` faster** than running both `.fx` shaders.
  - **Without Frame Generation (`1×` native):** **`~36%–42%` less GPU time** in `Full` mode and **`~41%–50%` less** in `Fast` mode. *(Real in-game FPS gain depends on how GPU-limited your game is; in heavily CPU-limited games without Frame Gen, the savings are smaller.)*
- **Untested Outside NVIDIA DLSS Frame Generation:** Only **NVIDIA DLSS Frame Generation** has been live-tested by the author. Other Frame Gen tools (AMD FSR, Intel XeSS, Lossless Scaling, driver Frame Gen), no Frame Gen, and other games are **untested**.

---

## Tested Setup & Requirements

- **Author's Setup:** **RTX 5070 Ti** + **Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10)** in ***Wuthering Waves* (4.0)** at **4K** with **NVIDIA DLSS Frame Generation `3×`**, **[WuWa Enhancer](https://github.com/ItsTheSewerRat/rats-enhancer)** (by `ItsTheSewerRat`), and **RenoDX (Passthrough Mode)**. *(Exact versions and OSD settings are in the Technical Specs section below.)*
- **Community Compatibility Report (Untested by Author):** A user reported the **RTX 5090 `sm86` DLSS-to-XeSS frame interpolation plugin** runs alongside this add-on with no bugs found so far. Everything else outside the setup above is untested (`FO32U2P_EOTF_PreFG.addon64` is marked **Experimental**).
- **Required ReShade Version:** **ReShade `6.8.0` only.** Do **not** upgrade to ReShade `6.9.0+` — upstream RenoDX requires `6.8.0`, and `6.9.0+` makes RenoDX's menu disappear.
- **FO32U2P (`F06`) Only (Other Monitors):** Tuned and tested only for the **Gigabyte AORUS FO32U2P (`F06`)** on `HDR Peak 1000`. If you have a different OLED monitor, you'll need to **adjust the brightness curve/settings yourself or ask an AI to build one for your specific monitor** (see the Technical Specs section below for where the monitor profile lives).

---

## Which File Should I Use? (Quick Pick)

Download **`High-Performance-EOTF-Boost-Suite_Release.zip`** from **Releases** (all files sit right at the root with no nested folders), then pick **one** setup:

| What You Want | File(s) to Copy | Where They Go |
| :--- | :--- | :--- |
| **FO32U2P Brightness Boost + WuWa Glare Bonus (Recommended for WuWa + DLSS FG)** | `WuWa_GlareBloom_EOTF.addon64` | Next to `d3d12.dll` / `dxgi.dll` in `Client\Binaries\Win64\` |
| **Standalone FO32U2P Brightness Boost Add-on (Experimental)** | `FO32U2P_EOTF_PreFG.addon64` | Next to ReShade in non-anti-cheat games *(untested outside WuWa + DLSS FG)* |
| **Standard ReShade `.fx` Shader (No Add-ons)** | `EOTF_Boost_FO32U2P_F06_v3.fx` *(+ optional `GlareBloom.fx` for WuWa)* | `reshade-shaders\Shaders\` *(if using both, put `GlareBloom` **before** `EOTF_Boost`)* |
| **WuWa Glare Only (No Brightness Boost — Original Project Scope)** | `WuWa_GlareBloom.addon64` | Next to `d3d12.dll` / `dxgi.dll` in `Client\Binaries\Win64\` |

*(Note: `WuWa_GlareBloom_EOTF.addon64` keeps its original release filename so existing users upgrading don't accidentally end up with two conflicting add-on files.)*

**Quick Install Tips:**
1. Install **ReShade `6.8.0`** (with add-on support only if using `.addon64` files; keep the anti-cheat warning above in mind).
2. Copy **only one** `.addon64` file. If you switch from `.fx` shaders to an add-on, manually uncheck the `.fx` shaders in ReShade so you don't boost brightness twice.
3. **English / Chinese Switch:** Both add-ons default to **English** and include a language switch button right at the top of the menu.
4. **Speed vs. HUD Choice (WuWa Add-on):** Under **Hook Timing**, **`Automatic (Before Frame Gen)`** *(default)* boosts the game, HUD, and menus before Frame Gen; **`Before HUD (3D World Only - Fastest)`** is the fastest option and leaves the gameplay HUD unboosted while still boosting menus and cutscenes; **`Force Standard (After Frame Gen)`** is a slower fallback.

---

<details>
<summary><strong>Detailed Feature Breakdown & Settings Notes</strong></summary>

### UI, Settings & Language Notes
- **Unified Brightness & RenoDX Sync (WuWa Add-on):** Section `1. Display Brightness & RenoDX Sync` combines `Sync Brightness Levels from RenoDX`, your single shared **`Peak Brightness Limit (Nits)`** (used by both EOTF Boost and Extra Glow), `Game Brightness / Paper White (Nits)`, calibration-only `Pre-UI Calibration Scale (Nits)`, and manual `Pre-UI Gamma Curve` (`sRGB` / `2.2` / `2.4`, shown when Sync is off). Unchecking Sync immediately copies your last synced RenoDX values into the manual sliders (no brightness jump) and stops background checks completely.
- **Highlight Color Protection Toggle:** `Protect Rich Colors in Highlights` is **On** by default at `100%` to keep bright reds, fire, and neon from shifting color near Peak 1000. Dial down the `0–100%` slider or uncheck it anytime if you prefer brighter highlights up to clip.
- **Built-In English / Simplified Chinese Toggle (Add-ons Only):** Saves to `ReShade.ini` -> `[FO32U2P_UI] UILanguage`. Chinese Windows / Chinese ReShade setups load `msyh.ttc` automatically; on English Windows, pick `C:\Windows\Fonts\msyh.ttc` (Microsoft YaHei) in ReShade's **Settings -> User Interface -> Font** if Chinese text appears as question marks. *(Standalone `.fx` shaders are English-only because ReShade `.fx` labels are static; Chinese users who prefer standalone `.fx` shaders are welcome to translate them.)*
- **Duplicate Add-on Safety:** If two `.addon64` files from this suite are loaded together, they automatically yield so nothing double-applies.

### 1. FO32U2P (F06) High-Performance EOTF Boost Suite (Primary Focus)
- **`FO32U2P_EOTF_PreFG.addon64`** *(DX12 + DX11 — **Experimental** Standalone Pre-FG Add-on)*
  - Standalone Pre-Frame-Gen FO32U2P `F06` EOTF Boost (`SM 6.0` DXIL + `SM 5.0` DXBC) without WuWa bloom or RenoDX sync, including a built-in **English / Simplified Chinese** UI toggle and **Toggle Brightness Boost Hotkey**. Untested outside Wuthering Waves + RenoDX + DLSS Frame Generation. See [addons/eotf_boost_standalone_experimental/README.md](addons/eotf_boost_standalone_experimental/README.md).
- **`WuWa_GlareBloom_EOTF.addon64`** *(DX12 — Unified Pre-FG FO32U2P EOTF Boost + WuWa GlareBloom)*
  - Source lives in [addons/eotf_boost_wuwa_unified/](addons/eotf_boost_wuwa_unified/README.md). Runs the full FO32U2P `F06` EOTF Boost (`Stage 3`) in **Automatic (Before Frame Gen)** *(default — boosts 3D + HUD + menus once per native frame before `2×–6×` NVIDIA DLSS Frame Gen using 2 zero-copy in-place UAV passes after pruning UE4's mid-UI backdrop scratch copy, with automatic Standard fallback when FG is off)*, **`Before HUD (3D World Only - Fastest)`** *(fastest — 1 in-place pass per native frame; boosts the 3D scene while leaving the gameplay HUD unboosted in both HDR10 and scRGB, feeds an exact linear-decoded `2×2` `64×64` Post-UI HUD delta into the closed-loop ABL solver with proportional scene-cut guard, and automatically boosts full-screen 2D menus, pre-rendered videos, and UMG videos over 3D with framerate-independent hysteresis and Streamline `HUDLess` replay)*, or **Force Standard (After Frame Gen)** *(slowest fallback — runs after Frame Gen on every displayed frame)*, combined with WuWa GlareBloom (`Stages 1 & 2`) on one lock-free D3D12 command tracker.
  - **Pre-FG Engine & Compute Hardening:** Shared `shared/fo32u2p_prefg_engine.hpp` state machine with UE4 post-EOF `COMMON -> RTV` reset immunity, Split-CL / 3-CL split / MFG partial-slot rollover & 1-handoff video MFG strobe immunity, active `M < N` ring-subset rollover, D3D12 multi-queue fence safety, same-state barrier elision, unified Pre-FG Glare -> EOTF ordering (`0.000 ms` copy), 2D `32×4` symmetric bilateral highlight contrast, tile/zero-black UAV skip, `18×18` groupshared HDR-CAS sharpening, smooth bifurcation-free `Overall Boost Strength (Master)` (`0.00–2.00`), live apples-to-apples GPU telemetry (`ms/call`, `ms/pres`, `%`), `Log 2s Pre-FG Diagnostics` with a zero-overhead **32-entry Retroactive Flight Recorder**, built-in **English / Simplified Chinese** UI switch, preset-save flush reconciliation, and **zero-flicker Deferred Clean-Frame ReShade Screenshots** across `Before HUD`, `Automatic`, `Force Standard`, `2×–6×` NVIDIA DLSS Multi Frame Generation, active `.fx` chains, `SaveBeforeShot`, and `SaveOverlayShot`.
- **`shaders/EOTF_Boost_FO32U2P_F06_v3.fx`** *(Standalone ReShade `.fx` Shader)*
  - **Single Monitor Profile Block:** 20-anchor (`3%–100%` APL) monotone PCHIP FO32U2P `F06` Peak 1000 curve and `1000`-nit defaults (sliders up to `4000` nits) consolidated at the top of `shared/fo32u2p_f06_eotf_core.hlsli` (plus matching defaults at the top of `shared/fo32u2p_eotf_runtime.hpp`) so other OLED owners can edit the table directly or have an AI generate one from measurements.
  - **Smooth Master Scaling & Critically-Damped Temporal APL Tracker:** Bounded `<= 1.0` physical closed-loop equilibrium with smooth linear boost scaling above `1.0` (no light-switch cliff or rapid pumping when `Master > 1.0`), wall-clock FPS-independent rolling histogram (`120` updates/sec default), and velocity-zeroing hard scene-cut reset across `45–240 FPS`.
  - **Fast vs. Full Quality Modes:** `Full` recovers local highlight contrast via symmetric H+V edge-preserving half-res bilateral passes with tile early-out; `Fast` skips highlight passes for max speed.
  - **Black Floor & BT.2100 `ICtCp` Highlight Color Safety:** True `0.000`-nit QD-OLED black floor via chromaticity-exact Shadow Protection (`1.50` nits default), Vlachos single-IGN TPDF shadow-only PQ dithering, optional Near-Black Lift (Off by default), and **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (On by default at `100%`, `0–100%` blend slider; keeps vivid highlights within `0.11°` avg / `0.19°` max PQ hue error, `0.03°` max scRGB, and `0.999+` chroma retention).
  - **Auto Format & Compare Tools:** Automatic HDR10 / scRGB detection (plus manual `.fx` overrides), `Hide Boost in ReShade Screenshots`, 12-band Per-Brightness-Level Fine Tuning, optional hue-preserving linear Rec.2020 HDR-CAS Sharpening (Off by default, symmetric near-black guard), Split-Screen Before/After, and calibrated physical-nit live stats OSD.

### 2. Wuthering Waves GlareBloom (Bundled Original Project Scope)
*(Built specifically for Wuthering Waves; included here as an optional bonus because WuWa eye-glare bloom was this project's original starting scope.)*
- **`WuWa_GlareBloom.addon64`** *(DX12 — GlareBloom Only, zero EOTF code compiled in)*
  - **Stage 1 (Pre-Tonemap, No Extra Render Passes):** Upgrades UE4 `BloomCombinePS` (`0xA46C7647` + legacy `0x49CAEB7B` fallback) in-place with a calibrated **CIE 146:2002 / Stiles–Holladay** dual-lobe ocular glare curve (`Off / 25% / 50% / 75% / 100%`, default `100%`; `0.0369 ms` / `+0.0183 ms` over stock UE4).
  - **Stage 2 (Post-Tonemap / Pre-UI `FP16`, Default Off):** Optional precompiled signed SM6.0 compute pyramid sharing the exact `GlareBloom.fx` core (`0` VRAM when Off) with `18×18` groupshared linear-decoded `2×2` quad extraction, constant-luminance CIE-`xy` Rec.2020 `Glow Color Richness`, bounded complementary-chroma guard, **`Toggle Extra Glow Hotkey`** right under `Enable Extra HDR Glow Overlay`, **`Skip Videos & Cutscenes (3D Scenes Only)` enabled by default**, and standard `1000`-nit Peak / `203`-nit Paper White / `173`-nit manual cutoff defaults.
  - **Optional RenoDX Preset Sync:** Reads Peak, Paper White, Pre-UI reference scale, and Gamma (`SwapChainGammaCorrection` / `GammaCorrection`) from `[renodx-preset1..3]` with `[renodx]` per-key fallback (`Auto` tracks whichever preset you edited last; pick `Preset #1/#2/#3` to lock one slot).
- **`shaders/GlareBloom.fx`** *(Standalone `.fx` fallback for WuWa; load **before** `EOTF_Boost_FO32U2P_F06_v3.fx`)*
  - **5-Mip Ocular Glare Pyramid (`1/2` to `1/32`):** Exact linear-decoded `2×2` quad Karis extract, 13-tap Jimenez downsample, and 9-tap tent upsample shaped by a CIE 146:2002 / Stiles–Holladay ocular PSF (`Natural Eye-Glare Falloff`), `Tight Halo vs. Wide Glow`, `Glow Spread Width`, constant-luminance CIE-`xy` `Glow Color Richness`, and `Combat & Neon Color Spill`, with `Ray-Tracing Sparkle Filter`, Rec.2020 negative-channel preservation, and `Highlight Clipping Protection` (`0.92` default, anchored to `Paper White` in SDR BT.709 mode).

*(All three add-ons share lock-free tracking, bilingual English / Simplified Chinese UI, atomic preset-first INI persistence, RenoDX-style per-section + per-slider `[R]` resets preserving hotkeys, and automatic `.addon64`-to-`.addon64` yielding.)*

</details>

<details>
<summary><strong>Technical Specs, Exact 4K RTX 5070 Ti GPU Timings (ms) & RenoDX Verification</strong></summary>

### Exact Tested Configuration & FO32U2P Monitor Baseline
- **Test Bench / Live Stack:** RTX 5070 Ti + Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10), *Wuthering Waves* 4.0 at 4K, DLSS Performance (Preset M) / DLSS-RR (Preset F Transformer Gen 2), DLSS Frame Generation `3×` on latest DLSS DLLs, **WuWa Enhancer `v4.0.3.0`**, **RenoDX `v0.2026.1224.406`** (Passthrough Mode; also hash-verified with **`v0.2026.1225.0438`**, `v0.2026.1218.935`, and `v0.2026.1213.2309`), and **ReShade `6.8.0`** (`API v20`, `Dear ImGui v1.92.5-docking` / `19250`).
- **FO32U2P (`F06`) OSD Baseline:** `HDR Peak 1000`, `Contrast = 50`, `Dark / Light / Color Enhance = Off` (default `1000`-nit Peak Brightness Limit and Panel Reference White, adjustable up to `4000` nits).
- **Customizing for Other OLED Panels:** All monitor-specific constants live in one top-of-file **Monitor Profile block** in `shared/fo32u2p_f06_eotf_core.hlsli` (with matching defaults at the top of `shared/fo32u2p_eotf_runtime.hpp`).

### Control-First 4K (`3840×2160`) Offline D3D12 Arena Measurements (`RTX 5070 Ti`, mirrored 2-pass hardware `ID3D12QueryHeap` avg + `1%` worst `ms`)
*(Measured against an effect-off Control `Raw_NoEffect_1x = 0.000 ms`, `ShotDiff = 0.000000`, `Blk0 = 0.000000 nits`; live in-game timings depend on scene load and driver settings.)*

| Pass / Mode | Format | Avg GPU (`ms`) | `1%` Worst (`ms`) | Copy (`ms`) | Comparison vs. `.fx` / Control |
| :--- | :---: | ---: | ---: | ---: | :--- |
| **Stage 3 Pre-FG EOTF `Fast`** | PQ / scRGB | **`0.134 / 0.130`** | `0.240 / 0.249` | **`0.000`** | **`~80%–83%` less** (`5.0×–5.9×` faster) vs. `3×` `.fx`; `~41%–50%` less at `1×` |
| **Stage 3 Pre-FG EOTF `Full`** *(default)* | PQ / scRGB | **`0.195 / 0.199`** | `0.364 / 0.314` | **`0.000`** | **`~77%–80%` less** (`4.4×–5.1×` faster) vs. `3×` `.fx`; `~36%–42%` less at `1×` |
| **Stage 3 Pre-FG EOTF `Full + Sharpen`** | PQ / scRGB | **`0.314 / 0.355`** | `0.435 / 0.525` | `0.050 / 0.081` | **`~34%–38%` less** even vs. `1×` `.fx` (`0.507 / 0.536 ms`) |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`1×` Native)** | PQ (`Fast / Full`) | `0.228 / 0.303` | `0.317 / 0.493` | `0.034` | ReShade `.fx` baseline (no FG) |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` Post-FG)** | PQ (`Fast / Full`) | `0.673 / 0.863` | `0.865 / 0.959` | `0.103 / 0.099` | Repeats across all `3×` generated frames |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` Post-FG)** | scRGB (`Fast / Full`) | `0.774 / 1.013` | `0.943 / 1.193` | `0.215 / 0.217` | Repeats across all `3×` generated frames |
| **Stage 1 `BloomCombinePS` Control (Stock UE4)** | FP16 1080p | `0.0186` | `0.0190` | `0.000` | Stock game shader |
| **Stage 1 `BloomCombinePS` CIE 146:2002 `100%`** | FP16 1080p | **`0.0369`** | `0.0375` | `0.000` | **`+0.0183 ms`** (`~97%` less / `31×` lighter than `3×` `.fx`) |
| **Stage 2 `WuWaAddon_Stage2_Off_1x`** *(default)* | PQ / scRGB | **`0.000`** | `0.000` | `0.000` | `0` VRAM allocated |
| **Stage 2 `WuWaAddon_Stage2_Glow_1x`** *(Pre-UI)* | PQ / scRGB | **`0.358 / 0.407`** | `0.543 / 0.490` | `0.079 / 0.138` | **`2.9×–3.2×` faster** than `3×` Post-FG `GlareBloom.fx` |
| **Unified `Stage 2 Glow + Stage 3 Pre-FG Fast`** | PQ / scRGB | **`0.420 / 0.409`** | `0.535 / 0.607` | **`0.000`** | **`4.4×–4.8×` faster** than running both `.fx` shaders under `3×` FG |
| **Unified `Stage 2 Glow + Stage 3 Full+Shp`** | PQ / scRGB | **`0.599 / 0.661`** | `0.800 / 0.860` | `0.043 / 0.083` | All 3 stages + sharpening in a single Pre-FG pass |
| **`GlareBloom.fx` (`1×` / `3×` Post-FG)** | PQ | `0.398 / 1.160` | `0.499 / 1.356` | `0.032 / 0.097` | Post-FG scales `~3×` under `3×` FG |
| **`GlareBloom.fx` (`1×` / `3×` Post-FG)** | scRGB | `0.392 / 1.184` | `0.484 / 1.274` | `0.065 / 0.196` | Post-FG scales `~3×` under `3×` FG |

### RenoDX (WuWa 4.0) & ReShade `6.8.0` Technical Compatibility
- **ReShade ABI Pin:** ReShade `6.8.0` (`API v20`, `Dear ImGui v1.92.5-docking` / `19250`).
- **DXIL Hash Sync:** Includes WuWa 4.0 UI and Output/Tonemapper replacement DXIL hashes verified against **`RenoDX v0.2026.1225.0438`** (and live-verified on **`v0.2026.1224.406`** + **`WuWa Enhancer v4.0.3.0`**) alongside legacy 3.x hashes; UE4 `BloomCombinePS` (`0xA46C7647`) has zero replacement conflicts.
- **INI & Load Order:** `[renodx-preset1..3]` + `[renodx]` per-key sync (`ToneMapPeakNits`, `ToneMapGameNits`, `ToneMapUINits`, `SwapChainGammaCorrection`, `GammaCorrection`) is verified intact. RenoDX automatically adds itself to `[ADDON] LoadFromDllMain` in `ReShade.ini` (expect a one-time game restart prompt on first launch for early DLSS-FG hooks); our add-ons do **not** require `LoadFromDllMain` and coexist cleanly with **WuWa Enhancer `v4.0.3.0`**.

</details>

<details>
<summary><strong>Repository Layout & Building from Source (Visual Studio + Windows SDK)</strong></summary>

### Repository Layout
- `addons/eotf_boost_wuwa_unified/` — Main unified **FO32U2P EOTF Boost + WuWa GlareBloom** add-on source (builds `WuWa_GlareBloom_EOTF.addon64` and the optional `WuWa_GlareBloom.addon64` glare-only bonus).
- `addons/eotf_boost_standalone_experimental/` — Standalone universal **FO32U2P EOTF Boost** add-on source (DX12 + DX11, builds `FO32U2P_EOTF_PreFG.addon64`).
- `shared/` — Single-source FO32U2P EOTF HLSL/compute core, monitor profile table, Pre-FG engine, runtime, bilingual UI strings, and GlareBloom HLSL core.
- `shaders/` — Generated zero-`#include` standalone ReShade `.fx` shaders (`EOTF_Boost_FO32U2P_F06_v3.fx`, `GlareBloom.fx`) and their templates in `shaders/src/`.

### Building from Source
Only **Visual Studio 2022 / Build Tools** (Desktop development with C++, x64 `cl.exe`) and the **Windows 10 or Windows 11 SDK** (`dxc.exe`, `dxil.dll`, `fxc.exe`) are required. No CMake or Python setup is needed.

- Build all `.fx` shaders, signed SM6.0 DXIL / SM5.0 DXBC headers, and all 3 `.addon64` binaries (`third_party/` headers for ReShade `v6.8.0` and Dear ImGui `v1.92.5-docking` download automatically if absent):
  ```bat
  build.bat
  ```
- Verify zero drift between `shared/`, `.fx` templates/outputs, and compiled DXIL/DXBC headers:
  ```bat
  build.bat --check
  ```

</details>

---

## Credits & Upstream Sources

- **Simplified Chinese UI Translation:** Chinese translation by **chain_wAw (with DeepSeek)**
- **FO32U2P EOTF / QD-OLED ABL Compensation Lineage (MIT):**
  - Original shader: [DespairArdor/QD-OLED-APL-FIXER](https://github.com/DespairArdor/QD-OLED-APL-FIXER)
  - Upstream forks referenced: [mspeedo/QD-OLED-APL-FIXER](https://github.com/mspeedo/QD-OLED-APL-FIXER) & [shansolox/QD-OLED-APL-FIXER](https://github.com/shansolox/QD-OLED-APL-FIXER)
- **Optical Calibration Data:** [RTINGS](https://www.rtings.com/) (Test Bench 2.1.2 Gigabyte AORUS FO32U2P `HDR Peak 1000` luminance measurements)
- **RenoDX & WuWa PT/HDR Mod:** `shortfuse` ([clshortfuse/renodx](https://github.com/clshortfuse/renodx)), `wuwano` & `spiwar` (Wuthering Waves RenoDX add-on)
- **WuWa Enhancer:** `ItsTheSewerRat` ([ItsTheSewerRat/rats-enhancer](https://github.com/ItsTheSewerRat/rats-enhancer))
- **ReShade SDK & Dear ImGui:** `crosire` ([crosire/reshade](https://github.com/crosire/reshade)), Omar Cornut ([ocornut/imgui](https://github.com/ocornut/imgui))
- **Authoring & Engineering:** Built with AI assistance via **Google Antigravity** under direction and live HDR testing by a non-programmer.
