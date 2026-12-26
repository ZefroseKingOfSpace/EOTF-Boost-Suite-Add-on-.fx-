#pragma once

// ============================================================================
// Shared Bilingual UI Localization (English default / Simplified Chinese)
// Used by FO32U2P_EOTF_PreFG.addon64 and WuWa_GlareBloom_EOTF.addon64.
//
// License: MIT
// Chinese translation by chain_wAw (with DeepSeek).
// Compiled with MSVC /utf-8; saved as UTF-8 without BOM (LF).
// ============================================================================

#include <atomic>
#include <cstring>

#ifndef FO32_I18N_NO_RESHADE
#include <reshade.hpp>
#endif

namespace fo32_i18n {

inline constexpr const char *kConfigSection = "FO32U2P_UI";
inline constexpr const char *kConfigKey     = "UILanguage";

struct Translation {
    const char *en;
    const char *zh;
};

inline constexpr Translation kTranslations[] = {
    // Language switch bar
    { "Language: English", "界面语言：简体中文" },
    { "Click to switch the add-on interface language.", "点击切换插件界面语言。" },

    // Shared widget helpers & reset tooltips
    { "Reset to default (%s)", "恢复默认值（%s）" },
    { "Reset to default (%d)", "恢复默认值（%d）" },
    { "Reset this setting back to FO32U2P default", "将此设置恢复为 FO32U2P 默认值" },
    { "Already at default", "已是默认值" },
    { "Click & press key...", "点击后按下按键…" },
    { "Clear this shortcut key.", "清除此快捷键。" },
    { "Checked", "已勾选" },
    { "Unchecked", "未勾选" },
    { "Reset all in '%s' to default", "将“%s”中的所有设置恢复为默认值" },
    { "Reset '%s' to Defaults", "将“%s”恢复为默认值" },
    { "Right-click section header or click here to restore this section to defaults.",
      "右键单击分区标题或点击此处，将该分区恢复为默认值。" },
    { "Right-click section header or click here to restore this section to FO32U2P defaults.",
      "右键单击分区标题或点击此处，将该分区恢复为 FO32U2P 默认值。" },

    // Keyboard & mouse key names for HotkeyPicker
    { "Left Mouse", "鼠标左键" },
    { "Right Mouse", "鼠标右键" },
    { "Cancel", "取消键" },
    { "Middle Mouse", "鼠标中键" },
    { "X1 Mouse", "鼠标侧键 X1" },
    { "X2 Mouse", "鼠标侧键 X2" },
    { "Backspace", "退格键" },
    { "Tab", "Tab 键" },
    { "Clear", "清除键" },
    { "Enter", "回车键" },
    { "Shift", "Shift 键" },
    { "Control", "Ctrl 键" },
    { "Alt", "Alt 键" },
    { "Pause", "暂停键" },
    { "Caps Lock", "大写锁定键" },
    { "Escape", "Esc 键" },
    { "Space", "空格键" },
    { "Page Up", "上翻页键" },
    { "Page Down", "下翻页键" },
    { "End", "End 键" },
    { "Home", "Home 键" },
    { "Left Arrow", "左方向键" },
    { "Up Arrow", "上方向键" },
    { "Right Arrow", "右方向键" },
    { "Down Arrow", "下方向键" },
    { "Select", "选择键" },
    { "Print Screen", "打印屏幕键" },
    { "Insert", "插入键" },
    { "Delete", "Delete 键" },
    { "Help", "帮助键" },
    { "Left Win", "左 Win 键" },
    { "Right Win", "右 Win 键" },
    { "Apps", "菜单键" },
    { "Sleep", "睡眠键" },
    { "Numpad 0", "小键盘 0" },
    { "Numpad 1", "小键盘 1" },
    { "Numpad 2", "小键盘 2" },
    { "Numpad 3", "小键盘 3" },
    { "Numpad 4", "小键盘 4" },
    { "Numpad 5", "小键盘 5" },
    { "Numpad 6", "小键盘 6" },
    { "Numpad 7", "小键盘 7" },
    { "Numpad 8", "小键盘 8" },
    { "Numpad 9", "小键盘 9" },
    { "Numpad *", "小键盘 *" },
    { "Numpad +", "小键盘 +" },
    { "Numpad -", "小键盘 -" },
    { "Numpad .", "小键盘 ." },
    { "Numpad /", "小键盘 /" },
    { "Num Lock", "数字锁定键" },
    { "Scroll Lock", "滚动锁定键" },
    { "Left Shift", "左 Shift 键" },
    { "Right Shift", "右 Shift 键" },
    { "Left Ctrl", "左 Ctrl 键" },
    { "Right Ctrl", "右 Ctrl 键" },
    { "Left Alt", "左 Alt 键" },
    { "Right Alt", "右 Alt 键" },

    // Standalone FO32U2P_EOTF_PreFG top status & unique section labels
    { "Status: HDR Brightness Boost Off", "状态：HDR 亮度增强已关闭" },
    { "Status: Running Before Frame Generation (1x per Native Frame)", "状态：在帧生成前运行（每个原生帧 1 次）" },
    { "Status: Running After Frame Generation (Standard)", "状态：在帧生成后运行（标准模式）" },
    { "Main Brightness Boost", "主要亮度增强" },
    { "Turns automatic HDR scene-brightness recovery on or off.", "开启或关闭自动 HDR 场景亮度恢复。" },
    { "Full keeps extra local contrast inside bright clouds, fire, and reflections. Fast skips those extra passes for maximum frame rate.",
      "完整模式会在明亮云层、火焰和倒影中保留更多局部对比度；快速模式跳过这些额外通道以获得最高帧率。" },
    { "Leaves brightness boost, sharpening, and overlays out of ReShade screenshots so After captures show clean un-boosted game output.",
      "在 ReShade 截图中排除亮度增强、锐化和叠加显示，使截图保留干净、未增强的游戏画面。" },
    { "Master brightness boost multiplier (1.00 = recommended balance). Scales the curve below when Fine Tuning is enabled, or acts as a single flat level when Fine Tuning is off.",
      "主亮度增强倍率（1.00 = 推荐平衡值）。启用逐级微调时会缩放下方曲线；关闭逐级微调时作为单一固定倍率生效。" },
    { "Sets the top brightness (in nits) where added boost gently fades out so bright highlights keep their detail (1000 default).",
      "设置新增亮度增强开始平缓淡出的上限亮度（单位：尼特），以保留明亮高光的细节（默认 1000）。" },
    { "Controls how much fine detail is brought back inside bright highlights when Boost Quality Mode is set to Full.",
      "当增强质量模式设为“完整”时，控制明亮高光中恢复的细微细节量。" },
    { "Leaves near-black details untouched so pure black stays at 0.000 nits and dark scenes do not look washed out.",
      "不改动接近纯黑的细节，确保纯黑保持在 0.000 尼特，暗部场景不会发灰。" },
    { "Shadows darker than this brightness level skip brightness boosting and smoothly blend into boost up to 4x this level.",
      "暗于该亮度的阴影不进行亮度增强，并在其 4 倍亮度范围内平滑过渡到增强效果。" },
    { "Gently brightens barely-visible shadow detail in overly dark games without raising pure 0.000-nit black.",
      "在不抬高 0.000 尼特纯黑的前提下，轻柔提亮偏暗游戏中几乎不可见的暗部细节。" },
    { "How much gentle brightness lift to add to very faint shadows just above pure black.",
      "对仅略高于纯黑的微弱阴影施加多大的轻柔提亮。" },
    { "Holds back boost on deeply saturated colors near maximum brightness so reds, oranges, and blues stay vivid instead of washing out.",
      "在接近最大亮度时对高饱和度色彩放缓增强，使红色、橙色和蓝色保持鲜艳而不发白。" },
    { "Highlight Color Protection Strength (%)", "高光色彩保护强度（%）" },
    { "Uses custom boost multipliers for each scene brightness level instead of a single flat multiplier.",
      "为每个场景亮度级别使用自定义增强倍率，而不是单一固定倍率。" },
    { "Multiplies overall boost when about 3% of the screen is bright.", "画面约有 3% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 5% of the screen is bright.", "画面约有 5% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 7% of the screen is bright.", "画面约有 7% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 10% of the screen is bright.", "画面约有 10% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 14% of the screen is bright.", "画面约有 14% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 18% of the screen is bright.", "画面约有 18% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 22% of the screen is bright.", "画面约有 22% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 25% of the screen is bright.", "画面约有 25% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 35% of the screen is bright.", "画面约有 35% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 50% of the screen is bright.", "画面约有 50% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when about 75% of the screen is bright.", "画面约有 75% 区域为明亮时缩放整体增强倍率。" },
    { "Multiplies overall boost when the screen is bright full-field.", "画面为全屏明亮（100%）时缩放整体增强倍率。" },
    { "Adds subtle HDR texture crispness before brightness boosting. Turning this off disables both stationary and camera-motion sharpening.",
      "在亮度增强之前为 HDR 画面纹理增加细微清晰度。关闭此项将同时关闭静止与镜头移动锐化。" },
    { "Sharpening strength when the camera is still. Set to 0 with Extra Sharpening During Camera Pans above 0 to sharpen only while panning.",
      "镜头静止时的锐化强度。设为 0 且“镜头平移时额外锐化”大于 0 时，仅在平移镜头时锐化。" },
    { "Adds extra crispness during fast camera movement at a steady real-time rate across all framerates. Set to 0 to disable motion tracking.",
      "在快速移动镜头时以跨帧率一致的实时速率增加额外清晰度。设为 0 可关闭运动追踪。" },
    { "Compare & Stats Tools", "对比与统计工具" },
    { "Shows the original unboosted image on the left and the boosted image on the right.",
      "左侧显示未增强的原始画面，右侧显示增强后的画面。" },
    { "Displays live input brightness, boosted brightness, peak nits, and HDR signal mode.",
      "实时显示输入亮度、增强后亮度、峰值尼特数和 HDR 信号模式。" },
    { "Advanced", "高级设置" },
    { "Automatic runs 1x per native frame before DLSS/FSR Frame Generation when supported, falling back to Standard if no proxy backbuffer is detected.",
      "自动模式在支持时会在 DLSS/FSR 帧生成之前，每个原生帧运行 1 次；若未检测到代理后缓冲区则回退至标准模式。" },
    { "Controls how close to maximum brightness color protection starts holding back boost (0.85 recommended).",
      "控制当亮度接近最大值的何种程度时，色彩保护开始抑制增强（推荐 0.85）。" },
    { "Speeds up fade-out when entering a dark scene so bright boost does not linger.",
      "进入暗场景时加快淡出速度，避免明亮增强效果残留。" },
    { "Sets how many screen bands are measured per real-world second regardless of FPS (120 = full screen refresh every 50 ms).",
      "设置每秒按真实时间测量的屏幕亮度分带数量，不受 FPS 影响（120 = 每 50 毫秒完整刷新一次）。" },
    { "Freezes the monitor dimming boost curve above this overall screen brightness percentage (0 = off, uses full 3% to 100% curve).",
      "当整体屏幕亮度高于该百分比时，冻结显示器亮度补偿曲线（0 = 关闭，使用完整的 3% 至 100% 曲线）。" },
    { "Panel Reference White for APL Meter (Nits)", "APL 亮度计参考白点（尼特）" },
    { "Brightness level (in nits) treated as 100% APL by the panel dimming table and saturated-highlight ceiling (1000 default for Peak 1000 OLEDs).",
      "面板亮度衰减表与高饱和高光上限视为 100% APL 的亮度基准（Peak 1000 OLED 默认 1000 尼特）。" },
    { "Reset All to FO32U2P Defaults", "全部恢复为 FO32U2P 默认值" },
    { "Resets all add-on settings to FO32U2P defaults while preserving your keyboard hotkey.",
      "将所有插件设置恢复为 FO32U2P 默认值，同时保留你的键盘快捷键。" },

    // WuWa top-level status & GPU messages
    { "WuWa Ocular Glare Bloom: Inactive (Requires DirectX 12).", "鸣潮眼部眩光：未启用（需要 DirectX 12）。" },
    { "Paused: WuWa_GlareBloom_EOTF.addon64 is loaded and handling Eye-Glare + HDR Boost.",
      "已暂停：WuWa_GlareBloom_EOTF.addon64 已加载，正在处理眼部眩光与 HDR 亮度增强。" },
    { "Eye-Glare Patch: Off (Using Original Game Bloom)", "眼部眩光修正：关闭（使用游戏原始泛光）" },
    { "Eye-Glare Patch: %s (%d%% Strength)", "眼部眩光修正：%s（强度 %d%%）" },
    { "Active", "运行中" },
    { "Ready (Waiting for Bright Scene)", "就绪（等待明亮场景）" },
    { "Extra HDR Glow: %s  |  RenoDX Sync: %s", "额外 HDR 辉光：%s  |  RenoDX 同步：%s" },
    { "Extra HDR Glow: Off  |  RenoDX Sync: %s", "额外 HDR 辉光：关闭  |  RenoDX 同步：%s" },
    { "On", "已开启" },
    { "Manual", "手动" },
    { "RenoDX", "RenoDX" },
    { "HDR Brightness Boost Paused: standalone FO32U2P_EOTF_PreFG.addon64 is also loaded.",
      "HDR 亮度增强已暂停：检测到独立插件 FO32U2P_EOTF_PreFG.addon64 同时加载。" },
    { "FO32U2P Boost Status: Running Before HUD (3D World Only)",
      "FO32U2P 增强状态：在 HUD 前运行（仅 3D 画面）" },
    { "FO32U2P Boost Status: Standby (Before HUD - 2D Menu / Waiting for 3D)",
      "FO32U2P 增强状态：待机（HUD 前模式 — 2D 菜单 / 等待 3D 画面）" },
    { "FO32U2P Boost Status: Running Before Frame Generation (1x per Native Frame)",
      "FO32U2P 增强状态：在帧生成前运行（每个原生帧 1 次）" },
    { "FO32U2P Boost Status: Running After Frame Generation (Standard)",
      "FO32U2P 增强状态：在帧生成后运行（标准模式）" },
    { "FO32U2P Boost Status: Off", "FO32U2P 增强状态：关闭" },

    { "Standby (Off by default)", "待机（默认关闭）" },
    { "Failed to create glow pipeline layout", "创建辉光管线布局失败" },
    { "Failed to create glow sampler", "创建辉光采样器失败" },
    { "Glow shader init failed", "辉光着色器初始化失败" },
    { "Failed to allocate glow textures", "分配辉光纹理失败" },
    { "Failed to allocate glow I/O textures", "分配辉光输入/输出纹理失败" },

    // WuWa Section 1: Display Brightness & RenoDX Sync
    { "1. Display Brightness & RenoDX Sync", "1. 显示器亮度与 RenoDX 同步" },
    { "Reads Peak Brightness, Game Brightness, and Pre-UI calibration scale from RenoDX.\n"
      "Unchecking copies your last synced values into the manual sliders below and stops background polling completely.",
      "从 RenoDX 读取峰值亮度、游戏亮度与 UI 前校准基准。\n"
      "取消勾选后会立即将上次同步的数值复制到下方手动滑块中，并完全停止后台轮询。" },
    { "Shared display peak limit (in nits) for both HDR Brightness Boost roll-off and Extra HDR Glow highlight protection (1000 default).",
      "HDR 亮度增强滚降与额外 HDR 辉光高光保护共用的显示器峰值上限（单位：尼特，默认 1000）。" },
    { "Manual display peak brightness limit in nits (1000 default).", "手动设置显示器峰值亮度上限（单位：尼特，默认 1000）。" },
    { "Pre-UI Calibration Scale (Nits)", "UI 前校准基准（尼特）" },
    { "Calibration value only (does NOT adjust HUD brightness).\n"
      "Matches your HDR UI white level so Before HUD 3D Boost and Pre-UI Glow decode to accurate nits when RenoDX sync is off (203 nits default).",
      "仅用于内部校准（不会调节 HUD 实际亮度）。\n"
      "关闭 RenoDX 同步时，用于匹配 HDR 界面白点，使 HUD 前 3D 增强和 UI 前辉光准确解码亮度（默认 203 尼特）。" },

    // WuWa Section 3 (or 2 in Glare-Only): Built-in Eye-Glare & Extra Glow
    { "3. Wuthering Waves Eye-Glare & Extra Glow", "3. 鸣潮眼部眩光与额外辉光" },
    { "2. Wuthering Waves Eye-Glare & Extra Glow", "2. 鸣潮眼部眩光与额外辉光" },
    { "Extra HDR Glow Overlay (Optional)", "额外 HDR 辉光叠加层（可选）" },
    { "Diagnostics", "诊断信息" },

    // WuWa Section 1 (Legacy keys kept for completeness)
    { "1. Game's Built-In Eye-Glare (No Extra Passes)", "1. 游戏内置眼部眩光（无需额外渲染通道）" },
    { "Off (Original Game Bloom)", "关闭（使用游戏原始泛光）" },
    { "25% Eye-Glare", "25% 眼部眩光" },
    { "50% Eye-Glare", "50% 眼部眩光" },
    { "75% Eye-Glare", "75% 眼部眩光" },
    { "100% Eye-Glare (Recommended)", "100% 眼部眩光（推荐）" },
    { "Eye-Glare Strength", "眼部眩光强度" },
    { "Upgrades the game's built-in bloom to a smoother, more natural eye-glare halo in-place with no extra render passes.\n"
      "Use the game's or HDR mod's Bloom slider to adjust overall intensity.",
      "原地将游戏内置泛光升级为更平滑、更自然的眼部眩光光晕，无需额外渲染通道。\n"
      "使用游戏或 HDR 模组的泛光（Bloom）滑块调节整体强度。" },

    // WuWa Section 2: Optional Extra HDR Glow
    { "2. Extra HDR Glow Overlay (Optional)", "2. 额外 HDR 辉光叠加层（可选）" },
    { "Enable Extra HDR Glow Overlay", "启用额外 HDR 辉光叠加层" },
    { "Adds an optional wide HDR glow on top of the game's bloom.\n"
      "Off by default (allocates zero extra GPU memory when unchecked).",
      "在游戏内置泛光之上叠加一层可选的宽范围 HDR 辉光。\n"
      "默认关闭（未勾选时不额外占用 GPU 显存）。" },
    { "Toggle Extra Glow Hotkey", "切换额外辉光的快捷键" },
    { "Click this box and press any key to toggle Extra HDR Glow in-game (Backspace/Delete clears).",
      "点击此框后按任意键，即可在游戏内切换额外 HDR 辉光（按退格键或 Delete 清除）。" },
    { "Extra Glow Strength", "额外辉光强度" },
    { "Controls how strong the added glow appears around bright lights and glowing effects.",
      "控制叠加在明亮灯光和发光特效周围的辉光强度。" },
    { "Glow Color Richness", "辉光色彩浓郁度" },
    { "Lower values make glow cleaner and whiter; higher values create richer neon color.",
      "数值越低，辉光越干净偏白；数值越高，霓虹色彩越浓郁。" },
    { "Tight Halo vs. Wide Glow", "紧凑光晕与宽广辉光" },
    { "0.00 keeps glow tight around bright sources; 1.00 spreads a wider atmospheric haze.",
      "0.00 让辉光紧贴明亮光源；1.00 扩散为更宽广的环境光雾。" },
    { "Glow Spread Width", "辉光扩散宽度" },
    { "Controls how far out the glow halo reaches across the screen.",
      "控制辉光光晕在屏幕上的扩散距离。" },
    { "Combat & Neon Color Spill", "战斗与霓虹色彩漫溢" },
    { "Lets bright combat effects and glowing accents cast soft colored light onto nearby surfaces without raising pure blacks.",
      "让明亮的战斗特效和霓虹光点在不抬高纯黑位的前提下，向邻近表面洒出柔和的彩色光。" },
    { "Advanced Glow Controls", "高级辉光控制" },
    { "Skip Videos & Cutscenes (3D Scenes Only)", "跳过视频与过场动画（仅限 3D 场景）" },
    { "When checked, extra glow runs only during 3D gameplay and skips pre-rendered videos and 2D screens.",
      "勾选后，额外辉光只在 3D 实机画面中生效，跳过预渲染视频和 2D 画面。" },
    { "Match Glow Cutoff to Game Brightness (85%)", "将辉光阈值与游戏亮度匹配（85%）" },
    { "Automatically sets the glow cutoff to 85% of your Game Brightness / Paper White.\n"
      "Uncheck to use your saved manual cutoff below.",
      "自动将辉光阈值设为游戏亮度 / 纸白亮度的 85%。\n"
      "取消勾选后，使用下方保存的手动阈值。" },
    { "Active Glow Cutoff (Auto): %.0f nits", "当前辉光阈值（自动）：%.0f 尼特" },
    { "Glow Brightness Cutoff (Nits)", "辉光亮度阈值（尼特）" },
    { "Minimum pixel brightness (in nits) needed before it starts glowing.",
      "开始产生辉光所需的最低像素亮度（单位：尼特）。" },
    { "Glow Fade-In Smoothness", "辉光渐入平滑度" },
    { "Softens the transition where bright areas begin to glow so edges stay smooth.",
      "柔化明亮区域开始发光时的过渡，让边缘保持平滑。" },
    { "Natural Eye-Glare Falloff", "自然眼部眩光衰减" },
    { "0.00 = uniform fade; 1.00 = mimics how human eyes naturally scatter bright light.",
      "0.00 = 均匀衰减；1.00 = 模拟人眼对强光的自然散射。" },
    { "Ray-Tracing Sparkle Filter", "光线追踪闪烁过滤" },
    { "Smooths out single-pixel ray-tracing sparkles so they do not flicker while keeping stars and tiny point lights intact.",
      "平滑单像素光追闪烁点，避免其闪烁，同时保留星星和细小点光源。" },
    { "Highlight Clipping Protection", "高光过曝保护" },
    { "Gently softens added glow near your Peak Brightness so bright highlights keep detail (1.00 turns protection off).",
      "在接近峰值亮度时柔和地抑制新增辉光，让明亮高光保留细节（1.00 表示关闭保护）。" },
    { "Pre-UI Reference Scale / HUD Brightness (Nits)", "UI 前参考基准 / HUD 亮度校准（尼特）" },
    { "Calibration value only (does NOT adjust HUD brightness).\n"
      "Matches your HDR UI white level so the pre-HUD 3D buffer decodes to accurate nits when RenoDX sync is off (203 nits default).",
      "仅用于内部校准（不会调节 HUD 实际亮度）。\n"
      "当关闭 RenoDX 同步时，用于匹配 HDR 界面白点以准确解码 HUD 前 3D 缓冲区亮度（默认 203 尼特）。" },
    { "Pre-UI Gamma Curve", "UI 前伽马曲线" },
    { "sRGB", "sRGB" },
    { "Gamma 2.2", "伽马 2.2" },
    { "Gamma 2.4", "伽马 2.4" },
    { "Gamma transfer curve used when decoding WuWa's Pre-UI FP16 buffer while RenoDX Sync is turned off (match RenoDX SwapChainGammaCorrection).",
      "关闭 RenoDX 同步时用于解码鸣潮 UI 前 FP16 缓冲区的伽马传递曲线（请与 RenoDX 的 SwapChainGammaCorrection 保持一致）。" },

    // Shared EOTF Boost section (WuWa Section 2 & Standalone)
    { "2. FO32U2P HDR Brightness Boost", "2. FO32U2P HDR 亮度增强" },
    { "3. FO32U2P HDR Brightness Boost (Before Frame Gen)", "3. FO32U2P HDR 亮度增强（帧生成前）" },
    { "Remove FO32U2P_EOTF_PreFG.addon64 from the game folder if you want this unified add-on to control HDR Brightness Boost.",
      "若希望由本一体化插件控制 HDR 亮度增强，请从游戏目录移除 FO32U2P_EOTF_PreFG.addon64。" },
    { "Enable HDR Brightness Boost", "启用 HDR 亮度增强" },
    { "Compensates for the FO32U2P (F06) monitor dimming curve in medium and bright HDR scenes.",
      "补偿 FO32U2P（固件 F06）显示器在中等及明亮 HDR 场景下的亮度衰减曲线。" },
    { "Boost Quality Mode", "增强质量模式" },
    { "Fast - Best FPS (Skips Highlight Contrast)", "快速 — 帧率优先（跳过高光对比度处理）" },
    { "Full - Extra Highlight Contrast", "完整 — 额外高光对比度处理" },
    { "Full preserves extra local detail inside bright clouds, fire, and reflections. Fast skips those passes for maximum frame rate.",
      "完整模式会保留明亮云层、火焰和倒影中的更多局部细节；快速模式跳过这些处理以获得最高帧率。" },
    { "Hide Boost in ReShade Screenshots", "在 ReShade 截图中隐藏亮度增强" },
    { "Keeps RenoDX and eye-glare in your ReShade screenshots while leaving out monitor brightness boost so Before/After shots look natural on other displays.",
      "ReShade 截图仍保留 RenoDX 和眼部眩光，但会排除显示器亮度增强，让增强前后的对比图在其他显示器上看起来更自然。" },
    { "Overall Boost Strength (Master)", "总体增强强度（主控）" },
    { "Overall brightness boost multiplier (1.00 = recommended FO32U2P F06 calibration).",
      "整体亮度增强倍率（1.00 = 推荐的 FO32U2P F06 校准值）。" },
    { "Match Peak Limit to RenoDX Peak Brightness", "将峰值上限与 RenoDX 峰值亮度同步" },
    { "Follows RenoDX Peak Brightness automatically while keeping your manual Peak Brightness Limit saved when unchecked.",
      "勾选时自动跟随 RenoDX 的峰值亮度；取消勾选后仍会保留手动保存的峰值亮度上限。" },
    { "Active Peak Brightness Limit (Synced): %.0f nits", "当前峰值亮度上限（已同步）：%.0f 尼特" },
    { "Peak Brightness Limit (Nits)", "峰值亮度上限（尼特）" },
    { "Sets the top brightness (in nits) where added boost gently tapers off so highlights keep detail (1000 default).",
      "设置新增亮度增强开始平缓衰减的上限亮度（单位：尼特），以保留高光细节（默认 1000）。" },
    { "Highlight Contrast Strength (%)", "高光对比度强度（%）" },
    { "Controls how much fine detail is brought back inside bright highlights when Boost Quality Mode is Full.",
      "当增强质量模式为“完整”时，控制明亮高光中恢复的细微细节量。" },
    { "Protect Deep Shadows", "保护深暗部" },
    { "Leaves near-black details untouched so pure black stays at 0.000 nits on QD-OLED.",
      "不改动接近纯黑的细节，确保 QD-OLED 上的纯黑仍保持 0.000 尼特。" },
    { "Shadow Protection Cutoff (Nits)", "暗部保护阈值（尼特）" },
    { "Shadows darker than this level skip brightness boosting and smoothly blend into boost above it.",
      "暗于该阈值的阴影不进行亮度增强，超过阈值后则平滑过渡到增强效果。" },
    { "Lift Very Dark Shadows", "提亮极暗部" },
    { "Gently raises barely-visible shadow detail just above pure black without raising 0.000-nit black.",
      "轻柔地提亮仅略高于纯黑、几乎不可见的暗部细节，不会抬高 0.000 尼特的纯黑。" },
    { "Dark Shadow Lift Amount", "暗部提亮幅度" },
    { "How much gentle lift to add to faint shadows just above pure black.",
      "对仅略高于纯黑的微弱暗部施加多大的轻柔提亮。" },
    { "Protect Rich Colors in Highlights", "保护高光中的鲜艳色彩" },
    { "Holds back boost on deeply saturated bright colors so reds, oranges, and blues do not wash out.",
      "对高饱和度的明亮色彩放缓增强，避免红色、橙色和蓝色发白失真。" },
    { "Highlight Color Protection (%)", "高光色彩保护强度（%）" },
    { "How strongly vivid highlight colors are protected from washing out (100% = full protection).",
      "控制对鲜艳高光色彩的防发白保护力度（100% = 完全保护）。" },
    { "Per-Brightness-Level Fine Tuning", "按亮度级别微调" },
    { "Use Per-Level Brightness Curve", "启用逐级亮度曲线" },
    { "Uses custom boost multipliers tuned for each overall scene brightness level.",
      "针对不同的整体场景亮度级别，使用分别调校的增强倍率。" },
    { "Boost at 3% Brightness", "3% 亮度增强倍率" },
    { "Boost at 5% Brightness", "5% 亮度增强倍率" },
    { "Boost at 7% Brightness", "7% 亮度增强倍率" },
    { "Boost at 10% Brightness", "10% 亮度增强倍率" },
    { "Boost at 14% Brightness", "14% 亮度增强倍率" },
    { "Boost at 18% Brightness", "18% 亮度增强倍率" },
    { "Boost at 22% Brightness", "22% 亮度增强倍率" },
    { "Boost at 25% Brightness", "25% 亮度增强倍率" },
    { "Boost at 35% Brightness", "35% 亮度增强倍率" },
    { "Boost at 50% Brightness", "50% 亮度增强倍率" },
    { "Boost at 75% Brightness", "75% 亮度增强倍率" },
    { "Boost at 100% Brightness", "100% 亮度增强倍率" },
    { "Boost multiplier when about 3% of the screen is bright.", "画面约有 3% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 5% of the screen is bright.", "画面约有 5% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 7% of the screen is bright.", "画面约有 7% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 10% of the screen is bright.", "画面约有 10% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 14% of the screen is bright.", "画面约有 14% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 18% of the screen is bright.", "画面约有 18% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 22% of the screen is bright.", "画面约有 22% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 25% of the screen is bright.", "画面约有 25% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 35% of the screen is bright.", "画面约有 35% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 50% of the screen is bright.", "画面约有 50% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when about 75% of the screen is bright.", "画面约有 75% 区域为明亮时的增强倍率。" },
    { "Boost multiplier when the screen is bright full-field.", "画面为全屏明亮（100%）时的增强倍率。" },
    { "Optional HDR Sharpening", "可选 HDR 锐化" },
    { "Enable HDR Image Sharpening", "启用 HDR 图像锐化" },
    { "Adds subtle HDR texture crispness before brightness boosting.",
      "在亮度增强之前，为 HDR 画面纹理增加细微的清晰度。" },
    { "Stationary Sharpening Amount", "静止画面锐化强度" },
    { "Sharpening strength when the camera is still.", "镜头静止时的锐化强度。" },
    { "Extra Sharpening During Camera Pans", "镜头平移时额外锐化" },
    { "Adds extra crispness during fast camera movement at a steady real-time rate across all framerates.",
      "在快速移动镜头时增加额外清晰度，并在所有帧率下保持一致的实时速率。" },
    { "Split-Screen Before / After", "分屏增强前后对比" },
    { "Shows the unboosted image on the left and the boosted image on the right.",
      "左侧显示未增强的画面，右侧显示增强后的画面。" },
    { "Split-Screen Divider Position", "分屏分割线位置" },
    { "Moves the vertical Before / After line across the screen.",
      "在屏幕上左右移动增强前 / 后的垂直分割线。" },
    { "Show On-Screen Brightness Stats", "显示屏幕亮度统计信息" },
    { "Displays live scene brightness, boosted brightness, peak nits, and HDR signal mode.",
      "实时显示场景亮度、增强后亮度、峰值尼特数和 HDR 信号模式。" },
    { "Stats Text Brightness", "统计文字亮度" },
    { "Adjusts how bright the on-screen stats text appears.", "调节屏幕上统计文字显示的明亮程度。" },
    { "Advanced Boost Settings", "高级增强设置" },
    { "Stage: %s | Boosts/s: %.1f | Presents/s: %.1f | GPU: %s",
      "阶段：%s | 每秒增强：%.1f | 每秒呈现：%.1f | GPU：%s" },
    { "Before HUD 3D", "HUD 前 3D" },
    { "Standby (Before HUD)", "待机（HUD 前）" },
    { "Pre-FG 1x", "帧生成前 1×" },
    { "Post-FG", "帧生成后" },
    { "Log 2s Pre-FG Diagnostics", "记录 2 秒帧生成前诊断" },
    { "Writes 2 seconds of Pre-FG barrier, copy, and ring-lock events to ReShade.log for troubleshooting Frame Generation.",
      "将 2 秒内的帧生成前屏障、复制和环形锁定事件写入 ReShade.log，用于排查帧生成问题。" },
    { "Toggle Brightness Boost Hotkey", "切换亮度增强的快捷键" },
    { "Click this box and press any key to toggle HDR Brightness Boost in-game (Backspace/Delete clears).",
      "点击此框后按任意键，即可在游戏内切换 HDR 亮度增强（按退格键或 Delete 清除）。" },
    { "Hook Timing", "挂接时机" },
    { "Automatic (Before Frame Gen)", "自动（帧生成前）" },
    { "Force Standard (After Frame Gen)", "强制标准模式（帧生成后）" },
    { "Before HUD (3D World Only - Unboosted HUD)", "HUD 之前（仅 3D 画面 — 不增强 HUD）" },
    { "Before HUD (3D World Only - Fastest)", "HUD 之前（仅 3D 画面 — 最快）" },
    { "Performance order (fastest to slowest):\n"
      "1. Before HUD (3D World Only) - Fastest (1 pass per native frame). Boosts the 3D world while keeping the gameplay HUD unboosted (gives 3D more panel ABL headroom with full ABL awareness), and automatically boosts full-screen 2D menus and pre-rendered videos.\n"
      "2. Automatic (Before Frame Gen) - Default. Boosts 3D + HUD + menus once per native frame before DLSS Frame Gen (2 in-place passes; much faster than After Frame Gen at 3x/4x FG, with automatic Standard fallback when FG is off).\n"
      "3. Force Standard (After Frame Gen) - Slowest fallback. Runs after Frame Gen on every displayed frame (3-4 passes per native frame at 3x/4x FG).",
      "性能排序（从最快到最慢）：\n"
      "1. HUD 之前（仅 3D 画面）— 最快（每个原生帧仅 1 次通道）。增强 3D 场景的同时保持游戏 HUD 不被增强（为 3D 画面留出更多面板 ABL 余量并保持完整 ABL 感知），同时自动增强全屏 2D 菜单和预渲染视频。\n"
      "2. 自动（帧生成前）— 默认推荐。在 DLSS 帧生成前每个原生帧增强 3D + HUD + 菜单（2 次原地计算通道；在 3×/4× 帧生成下明显快于帧生成后模式，未开帧生成时自动回退至标准模式）。\n"
      "3. 强制标准模式（帧生成后）— 最慢回退方案。在帧生成后对每个显示帧都运行一次（3×/4× 帧生成下每原生帧需 3–4 次通道）。" },
    { "Automatic runs 1x per native frame before DLSS Frame Generation (falls back to Standard if needed).\n"
      "Before HUD (3D World Only) boosts only the 3D scene while keeping the HUD unboosted, measures Post-UI HUD APL for full ABL awareness with zero 3D cut lag, and leaves 2D menus and pre-rendered videos untouched.",
      "自动模式会在 DLSS 帧生成之前，每个原生帧运行 1 次（必要时回退到标准模式）。\n"
      "HUD 之前（仅 3D 画面）仅增强 3D 场景而不增强 HUD，并测量 UI 后 HUD 亮度增量以实现完整 ABL 感知且 3D 切镜零延迟，同时保持 2D 菜单和预渲染视频不受影响。" },
    { "Automatic runs 1x per native frame before DLSS Frame Generation (falls back to Standard if needed).\n"
      "Before HUD (3D World Only) boosts only the 3D scene before HUD compositing, leaving the HUD unboosted and 2D menus untouched.",
      "自动模式会在 DLSS 帧生成之前，每个原生帧运行 1 次（必要时回退到标准模式）。\n"
      "HUD 之前（仅 3D 画面）仅在 HUD 合成前增强 3D 场景，保持 HUD 不被增强且 2D 菜单不受影响。" },
    { "Dark Shadow Lift Fade Range (Nits)", "暗部提亮淡出范围（尼特）" },
    { "Brightness range where Dark Shadow Lift smoothly fades back to normal.",
      "暗部提亮在此亮度范围内平滑淡出至正常状态。" },
    { "Highlight Color Protection Onset", "高光色彩保护起始点" },
    { "Controls how close to maximum brightness color protection starts holding back boost.",
      "控制当亮度接近最大值的何种程度时，色彩保护开始抑制增强。" },
    { "Peak Roll-Off Softness", "峰值滚降柔和度" },
    { "Controls how early highlights taper toward your Peak Brightness Limit.",
      "控制高光多早开始向峰值亮度上限平滑滚降。" },
    { "Brightness Transition Time (Seconds)", "亮度过渡时间（秒）" },
    { "Smoothness time in real-world seconds so brightness adapts naturally at any framerate (0 = instant).",
      "以真实秒数计的平滑过渡时间，让亮度在任何帧率下都能自然适应（0 = 立即完成）。" },
    { "Bright-to-Dark Speedup Scale", "亮转暗加速倍率" },
    { "Speeds up fade-out when entering a dark scene.", "进入暗场景时加快增强效果的淡出速度。" },
    { "Screen Scan Speed (Updates/Sec)", "屏幕扫描速度（次/秒）" },
    { "Screen bands measured per real-world second regardless of FPS (120 = full refresh every 50 ms).",
      "每秒按真实时间测量屏幕亮度分带的次数，不受 FPS 影响（120 = 每 50 毫秒完整刷新一次）。" },
    { "Hold Boost Above Scene Brightness (%)", "场景亮度超过此值时锁定增强（%）" },
    { "Freezes the boost curve above this overall scene brightness percentage (0 = off).",
      "当整体场景亮度高于该百分比时，冻结增强曲线（0 = 关闭）。" },

    // RenoDX Sync & Diagnostics
    { "RenoDX Brightness Sync & Diagnostics", "RenoDX 亮度同步与诊断" },
    { "Sync Brightness Levels from RenoDX", "从 RenoDX 同步亮度等级" },
    { "Reads Peak Brightness, Game Brightness, and Pre-UI calibration scale from RenoDX while keeping your manual values saved when unchecked.",
      "从 RenoDX 读取峰值亮度、游戏亮度与 UI 前校准基准；取消勾选后仍会保留手动保存的数值。" },
    { "RenoDX Preset Source", "RenoDX 预设来源" },
    { "Auto (Follow Last Changed Preset)", "自动（跟随最后修改的预设）" },
    { "Preset #1", "预设 #1" },
    { "Preset #2", "预设 #2" },
    { "Preset #3", "预设 #3" },
    { "RenoDX does not save an active preset index to disk. Auto follows whichever preset you edited most recently; pick Preset #1, #2, or #3 to lock to one slot.",
      "RenoDX 不会将当前启用的预设编号写入磁盘。自动模式会跟随你最近修改过的预设；也可手动选择预设 #1、#2 或 #3 固定同步目标。" },
    { "Peak Brightness (Nits)", "峰值亮度（尼特）" },
    { "Manual display peak brightness in nits (1000 default).", "手动设置显示器的峰值亮度（单位：尼特，默认 1000）。" },
    { "Game Brightness / Paper White (Nits)", "游戏亮度 / 纸白亮度（尼特）" },
    { "Manual diffuse game brightness in nits (203 default).", "手动设置游戏漫反射画面的亮度（单位：尼特，默认 203）。" },
    { "Active Brightness: Peak %.0f (%s)  |  Game %.0f (%s)  |  Pre-UI Scale %.0f nits",
      "当前亮度：峰值 %.0f（%s） |  游戏 %.0f（%s） |  UI 前基准 %.0f 尼特" },
    { "RenoDX Source: [%s]  |  Glow Timing: %s  |  Bloom Hash: 0x%08X",
      "RenoDX 来源：[%s]  |  辉光时机：%s  |  泛光哈希：0x%08X" },
    { "Waiting", "等待中" },
    { "Before HUD (After Tonemap)", "HUD 之前（色调映射后）" },
    { "Before HUD (UI Match)", "HUD 之前（界面匹配）" },
    { "Before HUD (Blend Fallback)", "HUD 之前（混合回退）" },
    { "After HUD (Present Fallback)", "HUD 之后（呈现回退）" },
    { "Before HUD (Pre-UI Ring)", "HUD 之前（UI 前代理环）" },
    { "After HUD (Pre-FG 1x)", "HUD 之后（帧生成前 1x）" },
    { "Skipped (2D Menu)", "已跳过（2D 菜单）" },

    // WuWa Footer
    { "Reset All Settings to Defaults", "将所有设置恢复为默认值" },
    { "Resets all add-on settings to recommended defaults while preserving your keyboard hotkeys.",
      "将所有插件设置恢复为推荐默认值，同时保留你的键盘快捷键。" },
};

inline std::atomic<int>  g_language{ 0 }; // 0 = English (default), 1 = Simplified Chinese
inline std::atomic<bool> g_language_loaded{ false };

inline bool IsChinese() {
    return g_language.load(std::memory_order_relaxed) != 0;
}

inline bool IsEnglish() {
    return !IsChinese();
}

inline const char *Tr(const char *english) {
    if (!english)
        return "";
    if (!IsChinese())
        return english;
    for (const Translation &entry : kTranslations) {
        if (std::strcmp(entry.en, english) == 0)
            return entry.zh;
    }
    return english;
}

inline void LoadSavedLanguage() {
    if (g_language_loaded.exchange(true, std::memory_order_acq_rel))
        return;
#ifndef FO32_I18N_NO_RESHADE
    char buf[32] = {};
    size_t sz = sizeof(buf);
    if (reshade::get_config_value(nullptr, kConfigSection, kConfigKey, buf, &sz)) {
        if (std::strcmp(buf, "zh-CN") == 0 || std::strcmp(buf, "zh") == 0 || std::strcmp(buf, "1") == 0) {
            g_language.store(1, std::memory_order_relaxed);
        } else if (std::strcmp(buf, "en") == 0 || std::strcmp(buf, "0") == 0) {
            g_language.store(0, std::memory_order_relaxed);
        }
    }
#endif
}

inline void ToggleLanguage() {
    const bool next_chinese = !IsChinese();
    g_language.store(next_chinese ? 1 : 0, std::memory_order_relaxed);
#ifndef FO32_I18N_NO_RESHADE
    reshade::set_config_value(nullptr, kConfigSection, kConfigKey, next_chinese ? "zh-CN" : "en");
#endif
}

#ifdef IMGUI_VERSION
inline bool HasChineseFontGlyphs() {
#ifndef FO32_I18N_NO_RESHADE
    const auto *tbl = imgui_function_table_instance();
    if (!tbl || !tbl->GetFont || !tbl->ImFont_IsGlyphInFont)
        return false;
    ImFont *font = tbl->GetFont();
    return font != nullptr && tbl->ImFont_IsGlyphInFont(font, static_cast<ImWchar>(0x4E2D)); // U+4E2D '中'
#else
    return false;
#endif
}

inline void DrawLanguageSwitchRow() {
    LoadSavedLanguage();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(Tr("Language: English"));
    ImGui::SameLine();
    const bool zh = IsChinese();
    const bool has_cjk = HasChineseFontGlyphs();
    // Show native "中文" ("\xE4\xB8\xAD\xE6\x96\x87") when the active ReShade font includes CJK glyphs;
    // otherwise show clean ASCII "Chinese (ZH)" so English ReShade installs never display missing-glyph boxes.
    const char *btn_label = zh
        ? "English###fo32_lang_btn"
        : (has_cjk ? "\xE4\xB8\xAD\xE6\x96\x87###fo32_lang_btn" : "Chinese (ZH)###fo32_lang_btn");
    if (ImGui::Button(btn_label)) {
        ToggleLanguage();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        if (!zh && !has_cjk) {
            ImGui::TextUnformatted(
                "Switch to Simplified Chinese (choose a Chinese font in ReShade Settings -> User Interface to display Chinese text).");
        } else {
            ImGui::TextUnformatted(Tr("Click to switch the add-on interface language."));
        }
        ImGui::EndTooltip();
    }
}
#endif

} // namespace fo32_i18n
