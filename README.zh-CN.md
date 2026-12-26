# 高性能 EOTF 亮度增强套件（插件 + .fx 着色器）

> **English Version:** [Read the English README (README.md)](README.md) — 两款插件顶部均内置 **English / 中文** 语言切换按钮（默认英文；简体中文界面翻译由 **chain_wAw (with DeepSeek)** 贡献）。

在 **NVIDIA DLSS 帧生成之前** 运行的高性能 HDR 亮度增强插件与 ReShade `.fx` 着色器 —— 专为搭配 NVIDIA DLSS 帧生成追求极致 GPU 效率而打造，目前**仅针对技嘉 AORUS FO32U2P（固件 F06）调校与实测**，同时打包了本项目最初目标所开发的 **《鸣潮》（Wuthering Waves）眼部眩光（GlareBloom）** 插件与着色器。

> [!CAUTION]
> **反作弊与封号风险提示（库洛游戏 / 腾讯 ACE）**
>
> 《鸣潮》使用内核级反作弊系统 **Anti-Cheat Expert (ACE)**（`SGuard64.exe`）。
> - 加载带插件支持的 ReShade（`d3d12.dll` / `dxgi.dll`）或 `.addon64` 插件**并未获得库洛游戏或 ACE 白名单认可**，违反用户协议，存在启动被拦截、掉线甚至永久封号的真实风险。
> - **切勿**在未明确允许的其他内核反作弊联机游戏（`EAC`、`BattlEye`、`Riot Vanguard` 等）中使用 `.addon64` 插件。
> - 本项目**不包含任何反作弊绕过代码**，也不会自动修改游戏目录。使用风险请自行承担。

> [!NOTE]
> **透明说明 — 作者并非程序员**
>
> 我**并不是程序员**。本仓库中的着色器、插件与构建脚本均是在我的方向把控、实机游戏测试与技嘉 AORUS FO32U2P 4K HDR 调校下，由 AI（**Google Antigravity**）编写完成。欢迎开发者审查源码、提交 Issue 或 PR —— 使用风险自负。

---

## 为什么优先用插件而不是 `.fx`？（实测性能收益）

`.addon64` 插件的核心目的就是**绕开 ReShade `.fx` 的性能瓶颈，尤其在开启 NVIDIA DLSS 帧生成时显著降耗**：

- **为什么 `.fx` 在开帧生成时更耗 GPU：** 普通 ReShade `.fx` 着色器运行在帧生成**之后**，GPU 必须对**每一个生成帧（`2× / 3× / 4×`）**重复计算一遍完整的 EOTF 亮度增强，并附带额外的全屏纹理复制。插件则挂接在 DLSS 帧生成**之前**，每个真实原生帧只需计算 **1 次**，并采用原生 D3D12 零拷贝 Typed-UAV 原地计算（拷贝 `0.000 ms`）与纯黑/暗区图块早退优化。
- **实测性能对比（4K `3840×2160`，RTX 5070 Ti 镜像双轮离线测试台 — 着色器通道耗时，非游戏总帧率）：**
  - **开启 `3×` DLSS 帧生成（核心使用场景）：**
    - 默认 `完整（Full）` 模式下 **GPU 着色器耗时降低约 `77%–80%`**（比 `EOTF_Boost_FO32U2P_F06_v3.fx` **快 `4.4×–5.1×`** — PQ `0.195 ms` / scRGB `0.199 ms` vs. `0.863 / 1.013 ms`）；`快速（Fast）` 模式下 **降低约 `80%–83%`**（**快 `5.0×–5.9×`** — PQ `0.134 ms` / scRGB `0.130 ms` vs. `0.673 / 0.774 ms`）。
    - 《鸣潮》眼部眩光方面，插件内置的 `Stage 1`（CIE 146:2002）眼部眩光原地升级耗时仅 `0.0369 ms`（相比游戏原生仅 `+0.0183 ms`），比在 `3×` 生成帧上运行 `GlareBloom.fx`（`1.160 ms`）**减少约 `97%` GPU 耗时**。
    - 在 `WuWa_GlareBloom_EOTF.addon64` 中**同时开启**额外 HDR 辉光（`Stage 2`）与帧生成前 EOTF `快速`（`Stage 3`）合计仅需 **`0.420 ms` PQ / `0.409 ms` scRGB**（零拷贝 `0.000 ms`），比在 `3×` 帧生成后运行两款 `.fx`（`1.833–1.959 ms`）**快 `4.3×` 以上**。
  - **即使不开帧生成（`1×` 原生帧通道耗时对比 `.fx`）：**
    - 依托零拷贝 D3D12 原地计算、2D `32×4` 对称双边高光滤波、纯黑像素跳过与 `18×18` 共享内存 HDR-CAS 锐化，`完整`模式**降低约 `36%–42%`** GPU 通道耗时，`快速`模式**降低约 `41%–50%`**。*（实机帧率提升取决于是否 GPU 受限；在重度 CPU 受限且未开帧生成的游戏中，插件的绘制挂接开销大致会抵消这部分 GPU 节省。）*
  - **近乎零开销的光学保护：**
    - 默认开启 BT.2100 `ICtCp` 恒定色相高光色彩保护（PQ 平均色相误差 `0.11°` / 最大 `0.19°`，色度保留 `0.999+`）、Vlachos 单 IGN TPDF 暗部安全抖动（`0.000` 尼特 QD-OLED 纯黑位）以及精确线性解码 `2×2` 整数采样 HUD APL 测量。
- **非 DLSS 帧生成环境未实测：** **作者仅直接实测过 NVIDIA DLSS 帧生成环境。** 任何非 NVIDIA DLSS 帧生成的配置（AMD FSR 帧生成、Intel XeSS 帧生成、Lossless Scaling、驱动级补帧、不开帧生成或其他游戏）均**未经作者直接实测**。

---

## 作者的实测环境与适用范围

- **作者实机测试配置：** **RTX 5070 Ti** + **技嘉 AORUS FO32U2P（`F06`，4K 240 Hz HDR10）**，运行 **《鸣潮》（4.0）** **4K**、**DLSS 性能档（Preset M）** / **DLSS-RR（Preset F Transformer Gen 2）**、**DLSS 帧生成 `3×`**（最新 DLSS DLL），搭配 **WuWa Enhancer（`v4.0.3.0`）** + **RenoDX `v0.2026.1224.406`**（**Passthrough 直通模式**；同样完成 **`v0.2026.1225.0438`**、`v0.2026.1218.935` 与 `v0.2026.1213.2309` 着色器哈希验证）。
- **社区反馈兼容性（未经作者直接实测）：** 有社区用户反馈，**RTX 5090 的 `sm86` DLSS-to-XeSS 帧插值插件**可以与本插件并行运行，目前未发现 Bug。除此之外的所有非 DLSS 帧生成方案、其他游戏或未验证的 RenoDX 版本均**未经测试**（`FO32U2P_EOTF_PreFG.addon64` 标注为 **实验性 / Experimental**）。
- **必须使用的 ReShade 版本：** 仅限 **ReShade `6.8.0`**（`API v20` / `Dear ImGui v1.92.5-docking` `19250`）。**切勿**升级到 ReShade `6.9.0+` —— 上游 RenoDX 依赖 `6.8.0`，升级到 `6.9.0+` 会导致 RenoDX 菜单消失。
- **显示器调校范围（仅限 FO32U2P `F06`）：** 本套件仅针对 **技嘉 AORUS FO32U2P（`F06`）** 调校与实测，显示器 OSD 设置为 `HDR Peak 1000`、`对比度 = 50`、`暗部 / 亮部 / 色彩增强 = 关闭`（默认峰值亮度上限与面板参考白点均为 `1000` 尼特，滑块最高可调至 `4000` 尼特）。
  - **其他 OLED 显示器：** 如果你使用其他型号的显示器并想要专属的正确 EOTF 曲线，**需要自行调整** —— 所有显示器专属参数均已集中到 `shared/fo32u2p_f06_eotf_core.hlsli` 顶部的单一 **Monitor Profile 区块**（以及 `shared/fo32u2p_eotf_runtime.hpp` 顶部对应默认值）中，可直接编辑曲线表，或让 AI 根据你手头的实测数据为你生成一份曲线表。
- **关于 GlareBloom 的说明：** 套件附带的 GlareBloom 插件和 `GlareBloom.fx` 着色器是**专门为《鸣潮》打造的**，保留在本套件中只是因为《鸣潮》泛光正是本项目最初的出发点，后来才扩展成为完整的高性能 EOTF 亮度增强套件。

---

## 我应该选哪个文件？（快速选择）

前往 **Releases** 下载 **`High-Performance-EOTF-Boost-Suite_Release.zip`**（所有文件平铺在根目录，无嵌套文件夹），然后按需求选择**一种**方案：

| 你的需求 | 复制的文件 | 放置位置 |
| :--- | :--- | :--- |
| **FO32U2P EOTF 增强 + 鸣潮眼部眩光（鸣潮 + DLSS 帧生成推荐）** | `WuWa_GlareBloom_EOTF.addon64` | 放在 `Client\Binaries\Win64\` 下，与 `d3d12.dll` / `dxgi.dll` 同目录 |
| **独立 FO32U2P EOTF 增强插件（实验性）** | `FO32U2P_EOTF_PreFG.addon64` | 放在无反作弊游戏的 ReShade 同目录*（鸣潮 + DLSS 帧生成之外未实测）* |
| **标准 ReShade `.fx` 着色器（不用插件）** | `EOTF_Boost_FO32U2P_F06_v3.fx` *（鸣潮可选配 `GlareBloom.fx`）* | `reshade-shaders\Shaders\` *（同时启用时请确保 `GlareBloom` 排在 `EOTF_Boost` **之前**）* |
| **仅鸣潮眼部眩光（不含 EOTF 增强 — 原始项目范围）** | `WuWa_GlareBloom.addon64` | 放在 `Client\Binaries\Win64\` 下，与 `d3d12.dll` / `dxgi.dll` 同目录 |

**快速安装与使用提示：**
1. 安装 **ReShade `6.8.0`**（仅当使用 `.addon64` 时才安装插件支持版，并留意 ACE 反作弊风险）。
2. **只放一个** `.addon64` 文件（如果同时存在两个 `.addon64`，它们会自动避让避免重复叠加）。配套的 `.fx` 着色器**不会**再自动禁用 —— 改用插件时请自己在 ReShade 列表里取消勾选对应 `.fx`，防止叠加两次。
3. **内置中英文一键切换（仅限插件）：** 两款插件默认使用 **英文** 界面，顶部均带有 **`中文` / `Chinese (ZH)` / `English`** 切换按钮（配置保存在 `ReShade.ini` 的 `[FO32U2P_UI] UILanguage` 中）。中文 Windows 或中文 ReShade 环境会自动加载微软雅黑（`msyh.ttc`）正常显示中文；如果你在英文系统下看到问号，只需在 ReShade 的 **Settings（设置）-> User Interface（用户界面）-> Font** 中选择 `C:\Windows\Fonts\msyh.ttc` 即可，无需安装 Windows 中文语言包。*（独立 `.fx` 着色器保持英文：ReShade `.fx` 界面标签为静态编译文本，且独立 `.fx` 的汉化超出作者维护范围；如果你更习惯单独使用 `.fx` 文件，欢迎自行翻译使用。）*
4. **挂接时机模式 — 从最快到最慢（鸣潮一体化插件）：** 直接在第 2 节（`挂接时机`）按需求选择：
   - **`HUD 之前（仅 3D 画面 — 最快）`** *（最快）*：增强 3D 游戏画面并**保持游戏 HUD 不被增强**（为 3D 世界留出更多屏幕亮度空间，同时依然会自动考虑 HUD 亮度保持画面平衡），并自动增强全屏 2D 菜单、预渲染过场动画与叠加在 3D 画面上的 UMG 视频（无频闪）。
   - **`自动（帧生成前）`** *（默认推荐）*：在 DLSS 帧生成前同时增强 3D 画面、HUD 和菜单 —— 在 `3× / 4×` 帧生成下明显快于帧生成后模式，未开帧生成时自动回退。
   - **`强制标准模式（帧生成后）`** *（最慢回退）*：在帧生成后对每一个显示帧都运行一次（仅建议作为备用方案）。
   *（下拉菜单默认第一项为`自动（帧生成前）`，其次为`HUD 之前（仅 3D 画面 — 最快）`，最后为`强制标准模式（帧生成后）`。）*
5. **统一亮度设置与清爽 RenoDX 同步：** 第 1 节（`1. 显示器亮度与 RenoDX 同步`，默认展开）集中管理单一 `从 RenoDX 同步亮度等级` 开关、EOTF 增强与额外辉光共用的单一 **`峰值亮度上限（尼特）`**、`游戏亮度 / 纸白亮度（尼特）`、仅用于校准的 `UI 前校准基准（尼特）`，以及关闭同步时显示的手动 `UI 前伽马曲线`（`sRGB` / `2.2` / `2.4`）。取消勾选同步后，会立即将上次同步的 RenoDX 数值复制到手动滑块中（不会发生亮度跳变）并完全停止后台检查。
6. **高光色彩保护开关：** `保护高光中的鲜艳色彩` 默认开启且为 `100%`，可防止红色、火焰、霓虹特效在 Peak 1000 附近偏色发黄。若你偏好更亮的高光，可随时调低 `0–100%` 滑块或取消勾选。

---

<details>
<summary><strong>详细功能列表（所有插件与着色器）</strong></summary>

### 1. FO32U2P (F06) 高性能 EOTF 亮度增强套件（核心功能）
- **`FO32U2P_EOTF_PreFG.addon64`** *（DX12 + DX11 — **实验性** 独立帧生成前插件）*
  - 独立版帧生成前 FO32U2P `F06` EOTF 亮度增强（`SM 6.0` DXIL + `SM 5.0` DXBC），不含鸣潮泛光与 RenoDX 同步；内置 **English / 简体中文** 语言切换按钮与 **切换亮度增强的快捷键**。详见 [addons/fo32u2p_prefg_experimental/README.md](addons/fo32u2p_prefg_experimental/README.md)。
- **`WuWa_GlareBloom_EOTF.addon64`** *（DX12 — 鸣潮眼部眩光 + 帧生成前 FO32U2P EOTF 一体化插件）*
  - `Stage 3` EOTF 增强支持三种挂接时机（下拉顺序：默认**自动（帧生成前）**、最快**`HUD 之前（仅 3D 画面 — 最快）`**、回退**强制标准模式（帧生成后）**）：**HUD 之前**最快（每原生帧仅 1 次原地通道，在 HDR10 与 scRGB 下均保持游戏 HUD 不被增强，配合精确线性 `2×2` `64×64` UI 后 HUD 亮度增量采样与比例切镜保护，自动增强全屏 2D 菜单、预渲染视频与 3D 上叠 UMG 视频，无帧生成闪烁）；**自动（帧生成前）**为默认推荐（裁剪 UE4 UI 中途临时副本后，每原生帧仅 2 次零拷贝原地 UAV 通道，增强 3D + HUD + 菜单，未开帧生成时自动回退）；**强制标准模式**在帧生成后对每个显示帧运行。
  - **帧生成前引擎与计算全面加固：** 共享 `shared/fo32u2p_prefg_engine.hpp` 状态机，免疫 UE4 帧末 `COMMON -> RTV` 重置导致的 5 Hz 频闪，支持 Split-CL / 3-CL 分拆帧与多帧生成下的部分槽位保护、单交接视频自动去闪、活跃 `M < N` 环子集轮转、D3D12 多队列围栏安全、同态屏障消除与 `Glare -> EOTF` 零拷贝统一顺序；内置 2D `32×4` 对称双边高光滤波、纯黑像素跳过与 `18×18` 共享内存 HDR-CAS 锐化；平滑无突变主控倍率（`0.00–2.00`）；实时同口径 GPU 耗时监控（`ms/call`、`ms/pres` 与 `%`），并在 `记录 2 秒帧生成前诊断日志` 中附带零开销 **32 条回溯飞行记录器**，内置 **English / 简体中文** 切换、预设保存延迟落盘同步保护，以及支持 `HUD 之前` / `自动` / `强制标准`、`2× / 3× / 4×` DLSS 帧生成、外挂 `.fx` 链、`SaveBeforeShot` 与 `SaveOverlayShot` 的**零闪烁延迟干净帧 ReShade 截图**。
- **`shaders/EOTF_Boost_FO32U2P_F06_v3.fx`** *（独立 ReShade `.fx` 着色器）*
  - **单一显示器配置区块：** 20 锚点（`3%–100%` APL）单调 PCHIP 曲线与 `1000` 尼特默认上限（滑块最高 `4000` 尼特）集中于 `shared/fo32u2p_f06_eotf_core.hlsli` 顶部。
  - **平滑主控倍率 & 临界阻尼时间追踪：** 闭环反馈严格限定在 `<= 1.0` 物理平衡区，超过 `1.0` 时在闭环外线性放大增益（消除正反馈跳变与快速亮度抽动）；基于真实时钟的跨帧率滚动全屏直方图扫描（默认 `120` 次/秒）与硬切场景速度归零重置，在 `45–240 FPS` 下表现一致。
  - **快速 vs 完整模式：** `完整`模式通过对称 H+V 半分辨率双边滤波恢复高亮局部细节（消除细线闪烁）；`快速`模式跳过高光通道以获得极致性能。
  - **纯黑位与 BT.2100 `ICtCp` 恒定色相高光保护：** 精确保色深暗部保护（默认 `1.50` 尼特）与 Vlachos 单 IGN TPDF 暗部安全 PQ 抖动，确保 QD-OLED 纯黑始终为 `0.000` 尼特；默认开启 `100%` BT.2100 `ICtCp` 恒定色相高光保护（PQ 最大色相误差 `0.19°` / scRGB `0.03°`，色度保留 `0.999+`）。

### 2. 《鸣潮》GlareBloom 眼部眩光（原始项目范围）
*（专为《鸣潮》制作，因《鸣潮》泛光是本项目最初目标而保留在套件中。）*
- **`WuWa_GlareBloom.addon64`** *（DX12 — 仅含 GlareBloom，不编译任何 EOTF 代码）*
  - **Stage 1（色调映射前，零额外渲染通道）：** 原地将 UE4 `BloomCombinePS`（`0xA46C7647` + 旧版 `0x49CAEB7B` 回退）升级为校准的 **CIE 146:2002 / Stiles–Holladay** 双瓣眼部眩光曲线（`关闭 / 25% / 50% / 75% / 100%`，默认 `100%`，仅 `0.0369 ms` / `+0.0183 ms`）。
  - **Stage 2（色调映射后 / HUD 前 `FP16`，默认关闭）：** 可选预编译签名 SM6.0 5 级辉光计算金字塔（关闭时占 `0` 显存），采用 `18×18` 共享内存线性解码 `2×2` 提取与恒亮度 CIE-`xy` Rec.2020 辉光色彩饱和度，严格注入在游戏 HUD 之前；**`跳过视频与过场动画（仅 3D 场景）` 默认开启**；默认峰值 `1000` 尼特、游戏纸白 `203` 尼特、手动阈值 `173` 尼特，支持快捷键开关。
  - **可选 RenoDX 预设同步：** 自动读取 `[renodx-preset1..3]` 并逐键回退至 `[renodx]`，支持 `ToneMapPeakNits`、`ToneMapGameNits`、`ToneMapUINits`、`SwapChainGammaCorrection` 与 `GammaCorrection`。
- **`shaders/GlareBloom.fx`** *（《鸣潮》独立 `.fx` 版本；加载顺序请在 `EOTF_Boost_FO32U2P_F06_v3.fx` **之前**）*
  - 5 级 CIE 146:2002 眼部眩光金字塔（`1/2` 至 `1/32`），支持线性 `2×2` 提取、恒亮度 CIE-`xy` 辉光色彩饱和度、自然眼部眩光衰减、战斗霓虹色彩漫溢、光追单像素闪烁过滤与高光过曝保护（默认 `0.92`，SDR BT.709 模式下自动锚定纸白亮度）。

</details>

<details>
<summary><strong>技术参数、RTX 5070 Ti 4K 实测耗时（ms）与源码编译</strong></summary>

### 4K (`3840×2160`) 离线 D3D12 测试台 GPU 耗时（RTX 5070 Ti，镜像双轮硬件 `ID3D12QueryHeap` 平均 & `1%` 最差耗时 `ms`）
*（以无效果对照组 `Raw_NoEffect_1x = 0.000 ms` 为基准，`ShotDiff = 0.000000`，`Blk0 = 0.000000` 尼特；实际游戏内表现取决于场景负载与驱动设置。）*

| 通道 / 模式 | 格式 | 平均 GPU (`ms`) | `1%` 最差 (`ms`) | 拷贝 (`ms`) | 对比 `.fx` / 对照组 |
| :--- | :---: | ---: | ---: | ---: | :--- |
| **Stage 3 帧生成前 EOTF `快速`** | PQ / scRGB | **`0.134 / 0.130`** | `0.240 / 0.249` | **`0.000`** | 比 `3×` `.fx` **降耗约 `80%–83%`**（快 `5.0×–5.9×`）；`1×` 降耗约 `41%–50%` |
| **Stage 3 帧生成前 EOTF `完整`** *（默认）* | PQ / scRGB | **`0.195 / 0.199`** | `0.364 / 0.314` | **`0.000`** | 比 `3×` `.fx` **降耗约 `77%–80%`**（快 `4.4×–5.1×`）；`1×` 降耗约 `36%–42%` |
| **Stage 3 帧生成前 EOTF `完整 + 锐化`** | PQ / scRGB | **`0.314 / 0.355`** | `0.435 / 0.525` | `0.050 / 0.081` | 即使对比 `1×` `.fx`（`0.507 / 0.536 ms`）也**降耗 `34%–38%`** |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`1×` 原生)** | PQ (`快 / 完`) | `0.228 / 0.303` | `0.317 / 0.493` | `0.034` | ReShade `.fx` 基准（无帧生成） |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` 帧生成后)** | PQ (`快 / 完`) | `0.673 / 0.863` | `0.865 / 0.959` | `0.103 / 0.099` | 对全部 `3×` 生成帧重复运行 |
| **`EOTF_Boost_FO32U2P_F06_v3.fx` (`3×` 帧生成后)** | scRGB (`快 / 完`) | `0.774 / 1.013` | `0.943 / 1.193` | `0.215 / 0.217` | 对全部 `3×` 生成帧重复运行 |
| **Stage 1 `BloomCombinePS`（游戏原生 UE4）** | FP16 1080p | `0.0186` | `0.0190` | `0.000` | 游戏原始着色器 |
| **Stage 1 `BloomCombinePS` CIE 146:2002 `100%`** | FP16 1080p | **`0.0369`** | `0.0375` | `0.000` | **`+0.0183 ms`**（比 `3×` `.fx` **降耗约 `97%`**） |
| **Stage 2 额外辉光关闭** *（默认）* | PQ / scRGB | **`0.000`** | `0.000` | `0.000` | 分配 `0` 显存 |
| **Stage 2 额外辉光开启** *（HUD 前）* | PQ / scRGB | **`0.358 / 0.407`** | `0.543 / 0.490` | `0.079 / 0.138` | 比 `3×` 帧生成后 `GlareBloom.fx` **快 `2.9×–3.2×`** |
| **一体化 `Stage 2 辉光 + Stage 3 快速`** | PQ / scRGB | **`0.420 / 0.409`** | `0.535 / 0.607` | **`0.000`** | 比 `3×` 帧生成后同时运行两款 `.fx` **快 `4.4×–4.8×`** |
| **一体化 `Stage 2 辉光 + Stage 3 完整+锐化`** | PQ / scRGB | **`0.599 / 0.661`** | `0.800 / 0.860` | `0.043 / 0.083` | 帧生成前单通道完成全部三级与锐化 |

### 从源码编译（Visual Studio + Windows SDK）
仅需 **Visual Studio 2022 / Build Tools**（C++ 桌面开发，x64 `cl.exe`）与 **Windows 10/11 SDK**（`dxc.exe`、`dxil.dll`、`fxc.exe`），无需 CMake 或 Python：
- 一键同步所有 `.fx` 着色器、编译签名 DXIL/DXBC 头文件并构建全部 3 个 `.addon64`：
  ```bat
  build.bat
  ```
- 检查源码、模板与编译产物是否零漂移：
  ```bat
  build.bat --check
  ```

</details>

---

## 致谢与上游来源

- **简体中文界面翻译：** **chain_wAw (with DeepSeek)**
- **FO32U2P EOTF / QD-OLED ABL 补偿算法源流（MIT）：**
  - 原始着色器：[DespairArdor/QD-OLED-APL-FIXER](https://github.com/DespairArdor/QD-OLED-APL-FIXER)
  - 参考上游分支：[mspeedo/QD-OLED-APL-FIXER](https://github.com/mspeedo/QD-OLED-APL-FIXER) 与 [shansolox/QD-OLED-APL-FIXER](https://github.com/shansolox/QD-OLED-APL-FIXER)
- **光学测量参考数据：** [RTINGS](https://www.rtings.com/)（Test Bench 2.1.2 技嘉 AORUS FO32U2P `HDR Peak 1000` 亮度数据）
- **RenoDX 与鸣潮 HDR 模组：** `shortfuse`（[clshortfuse/renodx](https://github.com/clshortfuse/renodx)）、`wuwano` 与 `spiwar`
- **ReShade SDK 与 Dear ImGui：** `crosire`（[crosire/reshade](https://github.com/crosire/reshade)）、Omar Cornut（[ocornut/imgui](https://github.com/ocornut/imgui)）
- **开发与调校：** 由非程序员作者主导方向与实机 HDR 测试，借助 **Google Antigravity** 协助开发。
