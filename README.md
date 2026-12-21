# EOTF Boost Suite (Add-on + .fx)

> **简体中文说明：** [阅读中文文档 (README.zh-CN.md)](README.zh-CN.md) — 两款插件顶部已内置 **English / 中文** 语言切换按钮（默认英文；简体中文界面翻译由 **chain_wAw (with DeepSeek)** 贡献）。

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
  - **Zero-Copy DX12 Output & Optical Protection:**
    - **`43.6%` lower worst-case (`1%`) GPU frame-time spikes** in default `Full` HDR10 mode (`-8.0%` avg / `-23.3%` `1%` low in `Fast` HDR10; `-27.4%` avg in `Fast` Windows HDR) while adding BT.2100 `ICtCp` constant-hue highlight color protection and anti-shimmer filtering.
- **Untested Outside DLSS Frame Generation:** **Only NVIDIA DLSS Frame Generation has been live-tested by the author.** Any setup that is **not** DLSS Frame Generation (AMD FSR Frame Gen, Intel XeSS Frame Gen, Lossless Scaling, driver Frame Gen, no Frame Gen, or other games) is **not directly tested by the author**.

---

## My Exact Tested Setup & Scope

- **Author's Directly Tested Setup:** **RTX 5070 Ti** + **Gigabyte AORUS FO32U2P (`F06`, 4K 240 Hz HDR10)** running **Wuthering Waves** at **4K**, **DLSS Performance (Preset M)**, **DLSS Frame Generation `3×`** on the **latest DLSS DLLs**, with **WuWa Enhancer (`v1.3.5`)** + **RenoDX `v0.2026.1218.935`** (`2026-12-18` build, **Passthrough Mode**; also verified with `v0.2026.1213.2309`).
- **Community-Reported Compatibility (Not Directly Tested by Author):** A community user reported that the **RTX 5090 `sm86` DLSS-to-XeSS frame interpolation plugin** can run alongside this add-on with no bugs found so far. All other non-DLSS-FG setups (AMD FSR, Intel XeSS, Lossless Scaling, driver Frame Gen, no Frame Gen, other games, or other RenoDX builds) remain **untested** (`FO32U2P_EOTF_PreFG.addon64` is marked **Experimental**).
- **Required ReShade Version:** **ReShade `6.8.0`** only. Do **not** upgrade to ReShade `6.9.0+` — RenoDX `v0.2026.1218.935` requires `6.8.0`, and `6.9.0+` makes RenoDX's menu disappear.
- **Display Tuning (FO32U2P `F06` Only):** Tuned and tested only for the **Gigabyte AORUS FO32U2P (`F06`)** on `HDR Peak 1000`, `Contrast = 50`, `Dark / Light / Color Enhance = Off` (default `1000`-nit Peak Brightness Limit and Panel Reference White, adjustable up to `4000` nits).
  - **Other OLED Monitors:** If you use a different OLED panel and want a proper EOTF curve for it, **you're on your own** — all monitor-specific constants are consolidated into a single top-of-file **Monitor Profile block** in `shared/fo32u2p_f06_eotf_core.hlsli` (plus matching defaults at the top of `shared/fo32u2p_eotf_runtime.hpp`), so you can edit the table directly or have an AI build one from whatever measurements you have.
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
2. Copy **only one** `.addon64` file (if two `.addon64` builds are loaded together, they automatically yield so nothing double-applies). Matching `.fx` shaders are **not** auto-disabled — uncheck them manually in ReShade if you switch to the add-on so you don't boost twice.
3. **Built-In English / Simplified Chinese Toggle (Add-ons Only):** Both add-ons default to **English** and include a top-row **`Chinese (ZH)` / `中文` / `English`** button (`ReShade.ini` -> `[FO32U2P_UI] UILanguage`). Chinese Windows / Chinese ReShade setups load `msyh.ttc` automatically; on English Windows, pick `C:\Windows\Fonts\msyh.ttc` (Microsoft YaHei) in ReShade's **Settings -> User Interface -> Font** if Chinese text appears as question marks. *(Standalone `.fx` shaders are English-only because ReShade `.fx` labels are static; translating standalone `.fx` files is out of scope here, so Chinese users who prefer standalone `.fx` shaders are welcome to make their own translation.)*
4. **Hook Timing Options — Fastest to Slowest (WuWa Unified Add-on):** Right inside Section 2 (`Hook Timing`), pick whichever mode fits you best:
   - **`Before HUD (3D World Only - Fastest)`** *(Fastest)*: Boosts the 3D game world while **leaving the gameplay HUD unboosted** (giving the 3D world more screen brightness headroom while keeping overall brightness balanced across bright HUD elements), and automatically boosts full-screen 2D menus and pre-rendered videos.
   - **`Automatic (Before Frame Gen)`** *(Default — recommended)*: Boosts the 3D world, HUD, and menus before DLSS Frame Gen — much faster than After Frame Gen at `3× / 4×` FG, and automatically falls back if Frame Gen is off.
   - **`Force Standard (After Frame Gen)`** *(Slowest fallback)*: Runs after Frame Gen on every displayed frame (keep as a fallback only).
   *(The menu dropdown shows `Automatic` first as the default, then `Before HUD`, then `Force Standard`.)*
5. **Unified Brightness & Clean RenoDX Sync:** Section 1 (`1. Display Brightness & RenoDX Sync`, open by default) puts `Sync Brightness Levels from RenoDX`, your single shared **`Peak Brightness Limit (Nits)`** (used by both EOTF Boost and Extra Glow), `Game Brightness / Paper White (Nits)`, and calibration-only `Pre-UI Calibration Scale (Nits)` in one place. Unchecking Sync immediately copies your last synced RenoDX values into the manual sliders (no brightness jump) and stops background checks completely.
6. **Highlight Color Protection Toggle:** `Protect Rich Colors in Highlights` is **On** by default at `100%` to keep bright reds, fire, and neon from shifting color near Peak 1000. Dial down the `0–100%` slider or uncheck it anytime if you prefer brighter highlights up to clip.

---

<details>
<summary><strong>Detailed Feature Breakdown (All Shaders & Add-ons)</strong></summary>

### 1. FO32U2P (F06) EOTF Boost Suite (Primary Focus)
- **`FO32U2P_EOTF_PreFG.addon64`** *(DX12 + DX11 — **Experimental** Standalone Pre-FG Add-on)*
  - Standalone Pre-Frame-Gen FO32U2P `F06` EOTF Boost (`SM 6.0` DXIL + `SM 5.0` DXBC) without WuWa bloom or RenoDX sync, including a built-in **English / Simplified Chinese** UI toggle and **Toggle Brightness Boost Hotkey**. Untested outside Wuthering Waves + RenoDX + DLSS Frame Generation. See [addons/fo32u2p_prefg_experimental/README.md](addons/fo32u2p_prefg_experimental/README.md).
- **`WuWa_GlareBloom_EOTF.addon64`** *(DX12 — Unified Pre-FG FO32U2P EOTF Boost + WuWa GlareBloom)*
  - Runs the full FO32U2P `F06` EOTF Boost (`Stage 3`) in **Automatic (Before Frame Gen)** *(default — boosts 3D + HUD + menus once per native frame before `2× / 3× / 4×` DLSS FG using 2 zero-copy in-place UAV passes after pruning UE4's mid-UI backdrop scratch copy, with automatic Standard fallback when FG is off)*, **`Before HUD (3D World Only - Fastest)`** *(fastest — 1 in-place pass per native frame; boosts the 3D scene while leaving the gameplay HUD unboosted, feeds a `64×64` Post-UI HUD delta into the closed-loop ABL solver with zero 3D cut lag, and automatically boosts full-screen 2D menus and pre-rendered videos with Streamline `HUDLess` replay for zero Frame Gen flicker)*, or **Force Standard (After Frame Gen)** *(slowest fallback — runs after Frame Gen on every displayed frame)*, combined with WuWa GlareBloom (`Stages 1 & 2`) on one lock-free D3D12 command tracker.
  - Direct D3D12 zero-copy Typed-UAV in-place output (`0.000 ms` copy when sharpening is off), zero-flicker Streamline `HUDLess` replay with mid-pass UI scratch pruning and jump-dash proxy-ring protection, smooth bifurcation-free `Overall Boost Strength (Master)` (`0.00–2.00` without light-switch jumps), live apples-to-apples stage telemetry (`Before HUD 3D` / `Pre-FG 1x` / `Post-FG`, `Boosts/s`, `Presents/s`, hardware D3D12 `ms/call`, `ms/pres`, and `%` GPU load), `Log 2s Pre-FG Diagnostics`, built-in **English / Simplified Chinese** UI switch, and clean ReShade screenshots across `2×`, `3×`, and `4×` DLSS Frame Generation.
- **`shaders/EOTF_Boost_FO32U2P_F06_v3.fx`** *(Standalone ReShade `.fx` Shader)*
  - **Single Monitor Profile Block:** 20-anchor (`3%–100%` APL) monotone PCHIP FO32U2P `F06` Peak 1000 curve and `1000`-nit defaults (sliders up to `4000` nits) consolidated at the top of `shared/fo32u2p_f06_eotf_core.hlsli`.
  - **Smooth Master Scaling & Critically-Damped Temporal APL Tracker:** Stable `1.0×` physical closed-loop equilibrium with smooth linear boost scaling above `1.0` (no light-switch cliff when `Master > 1.0`), wall-clock FPS-independent rolling histogram (`120` updates/sec default), and velocity-zeroing hard scene-cut reset across `45–240 FPS`.
  - **Fast vs. Full Quality Modes:** `Full` recovers local highlight contrast via edge-preserving `2×2` box pre-filtered half-res bilateral passes with tile early-out; `Fast` skips highlight passes for max speed.
  - **Black Floor & BT.2100 `ICtCp` Highlight Color Safety:** True `0.000`-nit QD-OLED black floor via chromaticity-exact Shadow Protection (`1.50` nits default), shadow-only `0.000`-nit-safe PQ dithering, optional Near-Black Lift (Off by default), and **BT.2100 `ICtCp` Constant-Hue Highlight Color Protection** (On by default at `100%`, `0–100%` blend slider; keeps vivid highlights within `0.19°` PQ / `0.03°` scRGB max hue error and `0.999+` chroma retention).
  - **Auto Format & Compare Tools:** Automatic HDR10 / scRGB detection (plus manual `.fx` overrides), `Hide Boost in ReShade Screenshots`, 12-band Per-Brightness-Level Fine Tuning, optional hue-preserving linear HDR-CAS Sharpening (Off by default), Split-Screen Before/After, and live stats OSD.

### 2. Wuthering Waves GlareBloom (Bundled Original Project Scope)
*(Built specifically for Wuthering Waves; included here because WuWa eye-glare bloom was this project's original starting scope.)*
- **`WuWa_GlareBloom.addon64`** *(DX12 — GlareBloom Only, zero EOTF code compiled in)*
  - **Stage 1 (Pre-Tonemap, No Extra Render Passes):** Upgrades UE4 `BloomCombinePS` (`0xA46C7647` + legacy `0x49CAEB7B` fallback) in-place with an energy-preserving Stiles–Holladay eye-glare curve (`Off / 25% / 50% / 75% / 100%`, default `100%`).
  - **Stage 2 (Post-Tonemap / Pre-UI `FP16`, Default Off):** Optional precompiled signed SM6.0 compute pyramid sharing the exact `GlareBloom.fx` core (`0` VRAM when Off), injected strictly before the game HUD, with **`Toggle Extra Glow Hotkey`** right under `Enable Extra HDR Glow Overlay`, `Skip Videos & Cutscenes (3D Scenes Only)`, and standard `1000`-nit Peak / `203`-nit Paper White / `173`-nit manual cutoff defaults.
  - **Optional RenoDX Preset Sync:** Reads Peak, Paper White, Pre-UI reference scale, and Gamma (`SwapChainGammaCorrection` / `GammaCorrection`) from `[renodx-preset1..3]` with `[renodx]` per-key fallback (`Auto` tracks whichever preset you edited last; pick `Preset #1/#2/#3` to lock one slot).
- **`shaders/GlareBloom.fx`** *(Standalone `.fx` fallback for WuWa; load **before** `EOTF_Boost_FO32U2P_F06_v3.fx`)*
  - **5-Mip Ocular Glare Pyramid (`1/2` to `1/32`):** 4-tap Karis extract, 13-tap Jimenez downsample, and 9-tap tent upsample shaped by a Stiles–Holladay / CIE ocular PSF (`Natural Eye-Glare Falloff`), `Tight Halo vs. Wide Glow`, `Glow Spread Width`, `Glow Color Richness`, and `Combat & Neon Color Spill`, with `Ray-Tracing Sparkle Filter`, Rec.2020 negative-channel preservation, and `Highlight Clipping Protection` (`0.92` default).

*(All three add-ons share lock-free tracking, bilingual English / Simplified Chinese UI, atomic preset-first INI persistence, RenoDX-style per-section + per-slider `[R]` resets preserving hotkeys, and automatic `.addon64`-to-`.addon64` yielding.)*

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

### RenoDX `v0.2026.1218.935` & ReShade `6.8.0` Technical Compatibility
- **ReShade ABI Pin:** ReShade `6.8.0` (`API v20`, `Dear ImGui v1.92.5-docking` / `19250`).
- **DXIL Hash Sync:** All `26/26` mapped UI shaders and `101/101` Output/Tonemapper replacement DXIL shaders (`108/108` including `v0.2026.1213.2309`) match `addons/wuwa_glarebloom/addon_main.cpp`; UE4 `BloomCombinePS` (`0xA46C7647`) has zero replacement conflicts.
- **INI & Load Order:** `[renodx-preset1..3]` + `[renodx]` per-key sync (`ToneMapPeakNits`, `ToneMapGameNits`, `ToneMapUINits`, `SwapChainGammaCorrection`, `GammaCorrection`) is verified intact. RenoDX automatically adds itself to `[ADDON] LoadFromDllMain` in `ReShade.ini` (expect a one-time game restart prompt on first launch for early DLSS-FG hooks); our add-ons do **not** require `LoadFromDllMain` and coexist cleanly with **WuWa Enhancer `v1.3.5`**.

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

- **Simplified Chinese UI Translation:** Chinese translation by **chain_wAw (with DeepSeek)**
- **FO32U2P EOTF / QD-OLED ABL Compensation Lineage (MIT):**
  - Original shader: [DespairArdor/QD-OLED-APL-FIXER](https://github.com/DespairArdor/QD-OLED-APL-FIXER)
  - Upstream forks referenced: [mspeedo/QD-OLED-APL-FIXER](https://github.com/mspeedo/QD-OLED-APL-FIXER) & [shansolox/QD-OLED-APL-FIXER](https://github.com/shansolox/QD-OLED-APL-FIXER)
- **Optical Calibration Data:** [RTINGS](https://www.rtings.com/) (Test Bench 2.1.2 Gigabyte AORUS FO32U2P `HDR Peak 1000` luminance measurements)
- **RenoDX & WuWa PT/HDR Mod:** `shortfuse` ([clshortfuse/renodx](https://github.com/clshortfuse/renodx)), `wuwano` & `spiwar` (Wuthering Waves RenoDX add-on)
- **ReShade SDK & Dear ImGui:** `crosire` ([crosire/reshade](https://github.com/crosire/reshade)), Omar Cornut ([ocornut/imgui](https://github.com/ocornut/imgui))
- **Authoring & Engineering:** Built with AI assistance via **Google Antigravity** under direction and live HDR testing by a non-programmer.
