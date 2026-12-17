# EOTF Boost Suite (Add-on + .fx)

Pre-Frame-Generation HDR brightness boost add-ons and ReShade `.fx` shader — currently **tuned and tested only for the Gigabyte AORUS FO32U2P (Firmware F06)** — plus the bundled **Wuthering Waves GlareBloom** add-on/shader from this project's original scope.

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
> I am **not a programmer**. The shaders, add-ons, and build scripts here were written by AI (**Google Antigravity**) under my direction, live gameplay testing, and 4K HDR tuning on a Gigabyte AORUS FO32U2P. Developers are welcome to inspect the source, report issues, or open pull requests — use at your own risk.

---

## Why Use the Add-on Instead of `.fx`? (Measured Performance Gains)

The main point of the `.addon64` add-ons is to **increase performance by bypassing ReShade `.fx` bottlenecks — specifically with NVIDIA DLSS Frame Generation**:

- **Why `.fx` Shaders Cost More with Frame Gen:** Standard ReShade `.fx` shaders run *after* Frame Generation, so your GPU repeats the same EOTF brightness boost work on **every generated frame (`2x / 3x / 4x`)**, plus extra full-screen copies. The add-ons hook **before** DLSS Frame Generation so the boost runs only **once per real frame**.
- **Measured Gains in Our Own Testing (4K HDR10, RTX 5070 Ti offline test bench — shader pass time, not total game FPS):**
  - **With `3×` DLSS Frame Generation (main use case):**
    - **`~73%` less GPU shader time** in default `Full` mode (**`3.7×` faster** than `EOTF_Boost_FO32U2P_F06_v3.fx`), and **`~77%` less** in `Fast` mode (**`4.3×` faster**).
    - For *Wuthering Waves* glare, the add-on's built-in eye-glare upgrade (`Stage 1`) uses **`~97%` less GPU time** than running `GlareBloom.fx` on `3×` generated frames.
  - **Even Without Frame Generation (`1×` native GPU pass time vs. `.fx`):**
    - **`~20%`–`22%` less GPU pass time** in `Full` mode and **`~33%`–`40%` less** in `Fast` mode by cutting out ReShade's extra full-screen copy. *(Real in-game FPS gain depends on how GPU-bound your scene is; on heavily CPU-bound games without Frame Gen, the add-on's draw hook roughly offsets that GPU savings.)*
  - **Latest Add-on vs. Our Previous Add-on Build:**
    - **`43.6%` lower worst-case (`1%`) GPU frame-time spikes** in default `Full` HDR10 mode (`-8.0%` avg / `-23.3%` `1%` low in `Fast` HDR10; `-27.4%` avg in `Fast` Windows HDR) while adding improved highlight color protection and anti-shimmer filtering.
- **Untested Outside DLSS Frame Generation:** **Only NVIDIA DLSS Frame Generation has been live-tested.** Any setup that is **not** DLSS Frame Generation (AMD FSR Frame Gen, Intel XeSS Frame Gen, Lossless Scaling, driver Frame Gen, no Frame Gen, or other games) is **untested**.

---

## My Exact Tested Setup & Scope

- **Exact Live-Tested Settings:** **RTX 5070 Ti** + **Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10)** running **Wuthering Waves** at **4K**, **DLSS Performance (Preset M)**, **DLSS Frame Generation `3×`** on the **latest DLSS DLLs**, with **WuWa Enhancer (`v1.3.5`)** + **RenoDX `v0.2026.1213.2309`** (`2026-12-15` build, **Passthrough Mode**).
- **Untested Setups:** Anything other than NVIDIA DLSS Frame Generation (AMD FSR, Intel XeSS, Lossless Scaling, driver Frame Gen, or no Frame Gen), other games, and unverified RenoDX builds have **not** been live-tested (`FO32U2P_EOTF_PreFG.addon64` is marked **Experimental**).
- **Required ReShade Version:** **ReShade `6.8.0`** only. Do **not** upgrade to ReShade `6.9.0+` — RenoDX `v0.2026.1213.2309` requires `6.8.0`, and `6.9.0+` makes RenoDX's menu disappear.
- **Display Tuning (FO32U2P `F06` Only):** This suite is **only tuned and tested for the Gigabyte AORUS FO32U2P (`F06`)** on `HDR Peak 1000`, `Contrast = 50`, `Dark / Light / Color Enhance = Off`, Windows HDR Calibration `0 / 1080 / 1080`.
  - **Other OLED Monitors:** If you use a different monitor and want a proper EOTF curve for it, **you're on your own** (edit the curve table in the source or ask an AI to fit one from RTINGS data).
- **Note on GlareBloom:** The included GlareBloom add-on and `GlareBloom.fx` shader were built **specifically for *Wuthering Waves*** and simply exist in this suite because *Wuthering Waves* bloom was the original scope of this project before it expanded into the EOTF Boost Suite.

---

## Which File Should I Use? (Quick Pick)

Download **`WuWa_HDR_FO32U2P_Suite_Release.zip`** from **Releases** (all files sit right at the root with no nested folders), then pick **one** setup:

| What You Want | File(s) to Copy | Where They Go |
| :--- | :--- | :--- |
| **FO32U2P EOTF Boost + WuWa Glare (Recommended for WuWa + DLSS FG)** | `WuWa_GlareBloom_EOTF.addon64` | Next to `d3d12.dll` / `dxgi.dll` in `Client\Binaries\Win64\` |
| **Standalone FO32U2P EOTF Boost Add-on (Experimental)** | `FO32U2P_EOTF_PreFG.addon64` | Next to ReShade in non-anti-cheat games *(untested outside WuWa + DLSS FG)* |
| **Standard ReShade `.fx` Shader (No Add-ons)** | `EOTF_Boost_FO32U2P_F06_v3.fx` *(+ optional `GlareBloom.fx` for WuWa)* | `reshade-shaders\Shaders\` *(if using both, load `GlareBloom` **before** `EOTF_Boost`)* |
| **WuWa Glare Only (No EOTF Boost — Original Project Scope)** | `WuWa_GlareBloom.addon64` | Next to `d3d12.dll` / `dxgi.dll` in `Client\Binaries\Win64\` |

**Quick Install Tips:**
1. Install **ReShade `6.8.0`** (with add-on support only if using `.addon64` files; keep ACE anti-cheat risk in mind).
2. Copy **only one** `.addon64` file (if two are present, they automatically yield so nothing double-applies, and matching `.fx` shaders auto-disable cleanly).
3. **RenoDX Sync Tip:** Once your RenoDX brightness levels are dialed in, you can uncheck **Sync Brightness Levels from RenoDX** and **Match Peak Limit to RenoDX Peak Brightness** and leave your manual values locked in without polling RenoDX presets.
4. **Highlight Color Protection Toggle:** `Protect Rich Colors in Highlights` is **On** by default at `100%` to keep bright reds, fire, and neon from shifting color when clipped on Peak 1000. If you prefer brighter highlights running all the way up to clip, you can dial down the `0–100%` slider or uncheck it anytime (your existing saved settings stay untouched).

---

<details>
<summary><strong>Detailed Feature Breakdown (All Shaders & Add-ons)</strong></summary>

### 1. FO32U2P (F06) EOTF Boost Suite (Primary Focus)
- **`FO32U2P_EOTF_PreFG.addon64`** *(DX12 + DX11 — **Experimental** Standalone Pre-FG Add-on)*
  - Standalone Pre-Frame-Gen FO32U2P `F06` EOTF Boost (`SM 6.0` DXIL + `SM 5.0` DXBC) without WuWa bloom or RenoDX sync. Untested outside Wuthering Waves + RenoDX + DLSS Frame Generation. See [addons/fo32u2p_prefg_experimental/README.md](addons/fo32u2p_prefg_experimental/README.md).
- **`WuWa_GlareBloom_EOTF.addon64`** *(DX12 — Unified Pre-FG FO32U2P EOTF Boost + WuWa GlareBloom)*
  - Runs the full FO32U2P `F06` EOTF Boost (`Stage 3`) **after** game HUD rendering and **before** `2× / 3× / 4×` DLSS Frame Generation so panel-wide ABL boost applies uniformly across scene + UI once per real native frame (with automatic Standard Post-FG fallback if FG is off), combined with WuWa GlareBloom (`Stages 1 & 2`) on one lock-free D3D12 command tracker.
  - Direct D3D12 zero-copy Typed-UAV in-place output (`0.000 ms` copy when sharpening is off), live `Pre-FG 1x` / `Post-FG` status with `Boosts/s`, `Presents/s`, and hardware D3D12 `GPU ms` telemetry, `Log 2s Pre-FG Diagnostics`, and clean ReShade screenshots across `2×`, `3×`, and `4×` DLSS Frame Generation (native capture ring + on-demand inverse boost on generated frames).
- **`shaders/EOTF_Boost_FO32U2P_F06_v3.fx`** *(Standalone ReShade `.fx` Shader)*
  - **FO32U2P `F06` Calibration:** 20-anchor (`3%–100%` APL) monotone PCHIP curve modeled on RTINGS Test Bench 2.1.2 `HDR Peak 1000` measurements to counter QD-OLED ABL dimming.
  - **Critically-Damped Temporal APL Tracker:** Wall-clock, FPS-independent rolling full-screen histogram (`120` updates/sec default) with velocity-zeroing hard scene-cut reset — zero cut lag/overshoot across `45–240 FPS`.
  - **Fast vs. Full Quality Modes:** `Full` recovers local highlight contrast via edge-preserving `2×2` box pre-filtered half-res bilateral passes with tile early-out (eliminating bright-edge shimmer); `Fast` skips highlight passes for max speed.
  - **Black Floor & BT.2100 `ICtCp` Highlight Color Safety:** True `0.000`-nit QD-OLED black floor via chromaticity-exact Shadow Protection (`1.50` nits default), shadow-only `0.000`-nit-safe PQ dithering, optional Near-Black Lift (Off by default), and **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (On by default at `100%`, `0–100%` blend slider; keeps vivid highlights within `0.19°` PQ / `0.03°` scRGB max hue error and `0.999+` chroma retention without clipping into the 1,019-nit Peak 1000 ceiling).
  - **Auto Format & Clean Screenshots:** Automatic HDR10 / scRGB detection (`10-bit -> PQ` / `16-bit -> scRGB` fallback under RenoDX + FG), `Hide Boost in ReShade Screenshots`, 12-band Per-Brightness-Level Fine Tuning, optional hue-preserving linear HDR-CAS Sharpening (Off by default), Split-Screen Before/After, clipping view, and live stats OSD.

### 2. Wuthering Waves GlareBloom (Bundled Original Project Scope)
*(Built specifically for Wuthering Waves; included here because WuWa eye-glare bloom was this project's original starting scope.)*
- **`WuWa_GlareBloom.addon64`** *(DX12 — GlareBloom Only, zero EOTF code compiled in)*
  - **Stage 1 (Pre-Tonemap, No Extra Render Passes):** Upgrades UE4 `BloomCombinePS` (`0xA46C7647` + legacy `0x49CAEB7B` fallback) in-place with an energy-preserving Stiles–Holladay eye-glare curve (`Off / 25% / 50% / 75% / 100%`, default `100%`), scaling with RenoDX's Bloom slider.
  - **Stage 2 (Post-Tonemap / Pre-UI `FP16`, Default Off):** Optional precompiled signed SM6.0 compute pyramid sharing the exact `GlareBloom.fx` core (`0` VRAM when Off), injected strictly before the game HUD, with a main-panel **`Toggle Extra Glow Hotkey`** right under `Enable Extra HDR Glow Overlay` plus `Skip Videos & Cutscenes (3D Scenes Only)`.
  - **Optional RenoDX Preset Sync:** Reads Peak, Paper White, UI Nits, and Gamma from `[renodx-preset1..3]` (`Auto` tracks whichever preset you edited last).
- **`shaders/GlareBloom.fx`** *(Standalone `.fx` fallback for WuWa; load **before** `EOTF_Boost_FO32U2P_F06_v3.fx`)*
  - **5-Mip Ocular Glare Pyramid (`1/2` to `1/32`):** 4-tap Karis extract, 13-tap Jimenez downsample, and 9-tap tent upsample shaped by a Stiles–Holladay / CIE ocular PSF (`Natural Eye-Glare Falloff`), `Tight Halo vs. Wide Glow`, `Glow Spread Width`, `Glow Color Richness`, and `Combat & Neon Color Spill`, with `Ray-Tracing Sparkle Filter`, Rec.2020 negative-channel preservation, and `Highlight Clipping Protection` (`0.92` default).

*(All three add-ons share lock-free tracking, plain-English UI, atomic preset-first INI persistence, RenoDX-style per-section + per-slider `[R]` resets preserving hotkeys, and automatic cross-locking so `.fx` shaders never double-apply.)*

</details>

<details>
<summary><strong>Technical Specs, Exact 4K RTX 5070 Ti GPU Timings (ms) & RenoDX Verification</strong></summary>

### Control-First 4K (`3840×2160`) Offline D3D12 Arena Measurements (`RTX 5070 Ti`, hardware `ID3D12QueryHeap` avg + `1%` worst `ms`)
*(Measured against an effect-off Control `Raw_NoEffect_1x = 0.000 ms`; live in-game timings depend on scene load and driver settings.)*

| Pass / Mode | Format | Avg GPU (`ms`) | `1%` Worst (`ms`) | Copy (`ms`) | Comparison vs. `.fx` / Control |
| :--- | :---: | ---: | ---: | ---: | :--- |
| **Stage 3 Pre-FG EOTF `Fast`** | PQ / scRGB | **`0.199 / 0.211`** | `0.382 / 0.547` | **`0.000`** | **`~77%` less** (`4.3×` faster) vs. `3×` `.fx`; `~33%–40%` less at `1×` |
| **Stage 3 Pre-FG EOTF `Full`** *(default)* | PQ / scRGB | **`0.301 / 0.355`** | `0.503 / 0.563` | **`0.000`** | **`~73%` less** (`3.7×–3.8×` faster) vs. `3×` `.fx`; `~20%–22%` less at `1×` |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`1×` Native)** | PQ (`Fast / Full`) | `0.297 / 0.377` | `0.312 / 0.660` | `0.042` | ReShade `.fx` baseline (no FG) |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` Post-FG)** | PQ (`Fast / Full`) | `0.862 / 1.121` | `1.311 / 1.416` | `0.131 / 0.118` | Repeats across all `3×` generated frames |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` Post-FG)** | scRGB (`Fast / Full`) | `1.039 / 1.349` | `1.414 / 1.672` | `0.267 / 0.265` | Repeats across all `3×` generated frames |
| **Stage 1 `BloomCombinePS` Control (Stock UE4)** | FP16 1080p | `0.0223` | `0.0215` | `0.000` | Stock game shader |
| **Stage 1 `BloomCombinePS` Stiles–Holladay `100%`** | FP16 1080p | **`0.0428`** | `0.0436` | `0.000` | **`+0.0205 ms`** (`~97%` less / `67×` lighter than `3×` `.fx`) |
| **Stage 2 `WuWaAddon_Stage2_Off_1x`** *(default)* | PQ / scRGB | **`0.000`** | `0.000` | `0.000` | `0` VRAM allocated |
| **Stage 2 `WuWaAddon_Stage2_Glow_1x`** *(Pre-UI)* | PQ / scRGB | **`0.541 / 0.587`** | `0.718 / 0.827` | `0.082 / 0.163` | **`2.5×` faster** than `3×` Post-FG `GlareBloom.fx` |
| **`GlareBloom.fx` (`1×` / `3×` Post-FG)** | PQ | `0.502 / 1.369` | `1.198 / 1.729` | `0.048 / 0.118` | Post-FG scales `~3×` under `3×` FG |
| **`GlareBloom.fx` (`1×` / `3×` Post-FG)** | scRGB | `0.468 / 1.433` | `0.773 / 2.296` | `0.081 / 0.254` | Post-FG scales `~3×` under `3×` FG |

### RenoDX `v0.2026.1213.2309` & ReShade `6.8.0` Technical Compatibility
- **ReShade ABI Pin:** ReShade `6.8.0` (`API v20`, `Dear ImGui v1.92.5-docking` / `19250`).
- **DXIL Hash Sync:** All `26/26` mapped UI shaders and `108/108` Output/Tonemapper shaders (game hashes + RenoDX replacement DXILs) match `addons/wuwa_glarebloom/addon_main.cpp`; UE4 `BloomCombinePS` (`0xA46C7647`) has zero replacement conflicts.
- **INI & Load Order:** `[renodx-preset1..3]` sync (`ToneMapPeakNits`, `ToneMapGameNits`, `ToneMapUINits`, `SwapChainGammaCorrection`) is verified intact. RenoDX automatically adds itself to `[ADDON] LoadFromDllMain` in `ReShade.ini` (expect a one-time game restart prompt on first launch for early DLSS-FG hooks); our add-ons do **not** require `LoadFromDllMain` and coexist cleanly with **WuWa Enhancer `v1.3.5`**.

</details>

<details>
<summary><strong>Building from Source (Visual Studio + Windows SDK)</strong></summary>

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

- **FO32U2P EOTF / QD-OLED ABL Compensation Lineage (MIT):**
  - Original shader: [DespairArdor/QD-OLED-APL-FIXER](https://github.com/DespairArdor/QD-OLED-APL-FIXER)
  - Upstream forks referenced: [mspeedo/QD-OLED-APL-FIXER](https://github.com/mspeedo/QD-OLED-APL-FIXER) & [shansolox/QD-OLED-APL-FIXER](https://github.com/shansolox/QD-OLED-APL-FIXER)
- **Optical Calibration Data:** [RTINGS](https://www.rtings.com/) (Test Bench 2.1.2 Gigabyte AORUS FO32U2P `HDR Peak 1000` luminance measurements)
- **RenoDX & WuWa PT/HDR Mod:** `shortfuse` ([clshortfuse/renodx](https://github.com/clshortfuse/renodx)), `wuwano` & `spiwar` (Wuthering Waves RenoDX add-on)
- **ReShade SDK & Dear ImGui:** `crosire` ([crosire/reshade](https://github.com/crosire/reshade)), Omar Cornut ([ocornut/imgui](https://github.com/ocornut/imgui))
- **Authoring & Engineering:** Built with AI assistance via **Google Antigravity** under direction and live HDR testing by a non-programmer.
