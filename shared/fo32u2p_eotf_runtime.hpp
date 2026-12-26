#pragma once
// ============================================================================
// fo32u2p_eotf_runtime.hpp — Canonical Shared C++20 FO32U2P EOTF Runtime Core
// ============================================================================
// Single source of truth shared 1:1 between:
//   - FO32U2P_EOTF_PreFG.addon64 (Gigabyte AORUS FO32U2P Firmware Analysis)
//   - WuWa_GlareBloom_EOTF.addon64 (WuWa_GlareBloom / WuWa_HDR_FO32U2P_Suite)
//
// Contains:
//   1. EotfConfig + kEotfDefaults + 224-byte EotfAddonCB + BuildEotfAddonCB()
//   2. Atomic preset-first INI persistence (UTF-8 BOM / CRLF / LF preserving)
//   3. ReShade KeyScreenshot hotkey reader
//   4. HDR format/color-space detection + D3D12 Typed UAV Load feature check
//   5. Section modification & reset helpers
// ============================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fo32_runtime {

// ============================================================================
// 0. Monitor Profile Constants (Keep synced with fo32u2p_f06_eotf_core.hlsli)
// ============================================================================
// Tuned for Gigabyte AORUS FO32U2P (Peak 1000, Firmware F06).
// Edit this block alongside the top block of fo32u2p_f06_eotf_core.hlsli to
// adapt default values and slider ranges for another OLED display.
inline constexpr float kMonitorDefaultRollOffNits  = 1000.0f;
inline constexpr float kMonitorDefaultRefWhiteNits = 1000.0f;
inline constexpr float kMonitorMaxNits             = 4000.0f;
inline constexpr float kMonitorDefaultPerApl03     = 0.40f;
inline constexpr float kMonitorDefaultPerApl05     = 0.80f;
inline constexpr float kMonitorDefaultPerApl07     = 0.90f;
inline constexpr float kMonitorDefaultPerApl10     = 0.80f;
inline constexpr float kMonitorDefaultPerApl14     = 0.65f;
inline constexpr float kMonitorDefaultPerApl18     = 0.54f;
inline constexpr float kMonitorDefaultPerApl22     = 0.50f;
inline constexpr float kMonitorDefaultPerApl25     = 0.50f;
inline constexpr float kMonitorDefaultPerApl35     = 0.50f;
inline constexpr float kMonitorDefaultPerApl50     = 0.50f;
inline constexpr float kMonitorDefaultPerApl75     = 0.50f;
inline constexpr float kMonitorDefaultPerApl100    = 0.50f;

// ============================================================================
// 1. Shared Constant Buffer (224 bytes / 56 DWORDs) & EOTF Settings
// ============================================================================

struct alignas(16) EotfAddonCB {
    uint32_t BufferWidth;
    uint32_t BufferHeight;
    float    BufferRcpWidth;
    float    BufferRcpHeight;

    uint32_t MeasurementClockMs;
    uint32_t EnableEOTFBoost;
    uint32_t BoostMode;                 // 0 = Fast, 1 = Full
    int32_t  EffectiveInputMode;        // 0 = scRGB, 1 = PQ, 4 = RenoDX Pre-UI FP16

    float    MaxAPLBoostStrength;
    float    BoostRollOff;
    float    HighlightContrastStrength;
    uint32_t EnableShadowProtection;

    float    ShadowProtectNits;
    uint32_t EnableNearBlackLift;
    float    NearBlackLiftNits;
    float    NearBlackLiftRangeNits;

    uint32_t EnableColorPreserve;
    float    ColorPreservingBoostPercent;
    float    ColorPreservingBoostKnee;
    float    BoostRollOffShape;

    uint32_t EnablePerAPLBoostStrength;
    uint32_t APLMeasurementRate;
    float    TransitionSpeed;
    float    TransitionFallScale;

    float    PerAPLStrength03_10[4];
    float    PerAPLStrength14_25[4];
    float    PerAPLStrength35_100[4];

    float    CompensationFreezeAPLPercent;
    float    APLReferenceWhiteNits;
    uint32_t EnableNeuralSharpen;
    float    NeuralSharpenIntensity;

    float    NeuralSharpenMotionBoost;
    uint32_t EnableSplitScreenCompare;
    float    SplitScreenPosition;
    uint32_t ShowOSD;

    float    OSDBrightness;
    uint32_t RollingPhases;
    uint32_t TileCountX;
    uint32_t TileCountY;

    uint32_t RollingRowSlots;
    uint32_t HalfWidth;
    uint32_t HalfHeight;
    float    PreUIWhiteNits;

    int32_t  PreUIGamma;                // 0 = sRGB, 1 = Gamma 2.2, 2 = Gamma 2.4
    uint32_t HudMeasurePass;            // 0 = Pre-UI post-boost, 1 = Post-UI final, 2 = Clear HUD APL state
    uint32_t UseHudAplDelta;            // 1 = include measured Post-UI HUD APL delta in solver (Before-HUD 3D-only mode)
    uint32_t Pad2;
};

static_assert(sizeof(EotfAddonCB) == 224, "EotfAddonCB must stay 224 bytes (56 DWORDs)");
static_assert((sizeof(EotfAddonCB) % 16) == 0, "EotfAddonCB must be 16-byte aligned");
static_assert((sizeof(EotfAddonCB) / sizeof(uint32_t)) + 3 <= 64, "DX12 root signature 64-DWORD budget");

struct EotfConfig {
    bool  enable_eotf_boost             = true;
    int   boost_mode                    = 1;     // 0 = Fast, 1 = Full
    bool  exclude_from_screenshots      = true;
    float max_apl_boost_strength        = 1.00f;
    float boost_roll_off                = kMonitorDefaultRollOffNits;
    float highlight_contrast_strength   = 75.0f;
    bool  enable_shadow_protection      = true;
    float shadow_protect_nits           = 1.50f;
    bool  enable_near_black_lift        = false;
    float near_black_lift_nits          = 0.20f;
    bool  enable_color_preserve         = true;
    float color_preserving_boost_pct    = 100.0f;

    // Collapsed: Per-Brightness-Level Fine Tuning
    bool  enable_per_apl_boost_strength = true;
    float per_apl_03                    = kMonitorDefaultPerApl03;
    float per_apl_05                    = kMonitorDefaultPerApl05;
    float per_apl_07                    = kMonitorDefaultPerApl07;
    float per_apl_10                    = kMonitorDefaultPerApl10;
    float per_apl_14                    = kMonitorDefaultPerApl14;
    float per_apl_18                    = kMonitorDefaultPerApl18;
    float per_apl_22                    = kMonitorDefaultPerApl22;
    float per_apl_25                    = kMonitorDefaultPerApl25;
    float per_apl_35                    = kMonitorDefaultPerApl35;
    float per_apl_50                    = kMonitorDefaultPerApl50;
    float per_apl_75                    = kMonitorDefaultPerApl75;
    float per_apl_100                   = kMonitorDefaultPerApl100;

    // Collapsed: Optional HDR Sharpening
    bool  enable_neural_sharpen         = false;
    float neural_sharpen_intensity      = 0.25f;
    float neural_sharpen_motion_boost   = 0.00f;

    // Collapsed: Compare & Stats Tools
    bool  enable_split_screen_compare   = false;
    float split_screen_position         = 0.50f;
    bool  show_osd                      = false;
    float osd_brightness                = 0.50f;

    // Collapsed: Advanced
    int   hook_timing                   = 0;     // 0 = Automatic (Before Frame Gen), 1 = Force Standard, 2 = Before HUD (3D Only, WuWa)
    float near_black_lift_range_nits    = 10.0f;
    float color_preserving_boost_knee   = 0.85f;
    float boost_roll_off_shape          = 1.25f;
    float transition_speed              = 0.15f;
    float transition_fall_scale         = 0.65f;
    int   apl_measurement_rate          = 120;
    float compensation_freeze_apl_pct   = 0.0f;
    float apl_reference_white_nits      = kMonitorDefaultRefWhiteNits;
    int   hotkey_eotf                   = 0;     // VK code (0 = unbound; preserved across resets)
};

inline constexpr EotfConfig kEotfBaseDefaults{};

inline bool ComputeEotfNeed(const EotfConfig &c) {
    return c.enable_eotf_boost || c.enable_neural_sharpen ||
           c.enable_split_screen_compare || c.show_osd;
}

inline EotfAddonCB BuildEotfAddonCB(uint32_t w, uint32_t h, const EotfConfig &cfg,
                                    float eff_rolloff, int eff_mode, uint32_t clock_ms,
                                    float pre_ui_white_nits = 203.0f, int pre_ui_gamma = 1,
                                    uint32_t hud_measure_pass = 0u, uint32_t use_hud_apl_delta = 0u) {
    EotfAddonCB cb = {};
    cb.BufferWidth = w;
    cb.BufferHeight = h;
    cb.BufferRcpWidth = 1.0f / static_cast<float>((std::max)(w, 1u));
    cb.BufferRcpHeight = 1.0f / static_cast<float>((std::max)(h, 1u));

    cb.MeasurementClockMs = clock_ms;
    cb.EnableEOTFBoost = cfg.enable_eotf_boost ? 1u : 0u;
    cb.BoostMode = static_cast<uint32_t>(std::clamp(cfg.boost_mode, 0, 1));
    cb.EffectiveInputMode = eff_mode;

    cb.MaxAPLBoostStrength = cfg.max_apl_boost_strength;
    cb.BoostRollOff = eff_rolloff;
    cb.HighlightContrastStrength = cfg.highlight_contrast_strength;
    cb.EnableShadowProtection = cfg.enable_shadow_protection ? 1u : 0u;

    cb.ShadowProtectNits = cfg.shadow_protect_nits;
    cb.EnableNearBlackLift = cfg.enable_near_black_lift ? 1u : 0u;
    cb.NearBlackLiftNits = cfg.near_black_lift_nits;
    cb.NearBlackLiftRangeNits = cfg.near_black_lift_range_nits;

    cb.EnableColorPreserve = cfg.enable_color_preserve ? 1u : 0u;
    cb.ColorPreservingBoostPercent = cfg.color_preserving_boost_pct;
    cb.ColorPreservingBoostKnee = cfg.color_preserving_boost_knee;
    cb.BoostRollOffShape = cfg.boost_roll_off_shape;

    cb.EnablePerAPLBoostStrength = cfg.enable_per_apl_boost_strength ? 1u : 0u;
    cb.APLMeasurementRate = static_cast<uint32_t>(std::clamp(cfg.apl_measurement_rate, 30, 360));
    cb.TransitionSpeed = cfg.transition_speed;
    cb.TransitionFallScale = cfg.transition_fall_scale;

    cb.PerAPLStrength03_10[0] = cfg.per_apl_03;
    cb.PerAPLStrength03_10[1] = cfg.per_apl_05;
    cb.PerAPLStrength03_10[2] = cfg.per_apl_07;
    cb.PerAPLStrength03_10[3] = cfg.per_apl_10;

    cb.PerAPLStrength14_25[0] = cfg.per_apl_14;
    cb.PerAPLStrength14_25[1] = cfg.per_apl_18;
    cb.PerAPLStrength14_25[2] = cfg.per_apl_22;
    cb.PerAPLStrength14_25[3] = cfg.per_apl_25;

    cb.PerAPLStrength35_100[0] = cfg.per_apl_35;
    cb.PerAPLStrength35_100[1] = cfg.per_apl_50;
    cb.PerAPLStrength35_100[2] = cfg.per_apl_75;
    cb.PerAPLStrength35_100[3] = cfg.per_apl_100;

    cb.CompensationFreezeAPLPercent = cfg.compensation_freeze_apl_pct;
    cb.APLReferenceWhiteNits = cfg.apl_reference_white_nits;
    cb.EnableNeuralSharpen = cfg.enable_neural_sharpen ? 1u : 0u;
    cb.NeuralSharpenIntensity = cfg.neural_sharpen_intensity;

    cb.NeuralSharpenMotionBoost = cfg.neural_sharpen_motion_boost;
    cb.EnableSplitScreenCompare = cfg.enable_split_screen_compare ? 1u : 0u;
    cb.SplitScreenPosition = cfg.split_screen_position;
    cb.ShowOSD = cfg.show_osd ? 1u : 0u;

    cb.OSDBrightness = cfg.osd_brightness;
    cb.RollingPhases = 6u;
    cb.TileCountX = (w + 31u) / 32u;
    cb.TileCountY = (h + 31u) / 32u;

    cb.RollingRowSlots = (cb.TileCountY + cb.RollingPhases - 1u) / cb.RollingPhases;
    cb.HalfWidth = (w + 1u) / 2u;
    cb.HalfHeight = (h + 1u) / 2u;
    cb.PreUIWhiteNits = pre_ui_white_nits;
    cb.PreUIGamma = std::clamp(pre_ui_gamma, 0, 2);
    cb.HudMeasurePass = hud_measure_pass;
    cb.UseHudAplDelta = use_hud_apl_delta;
    cb.Pad2 = 0u;
    return cb;
}

// ============================================================================
// 2. Preset-First Atomic INI Persistence Helpers
// ============================================================================

inline std::string TrimCopy(std::string s) {
    auto is_ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

inline bool ParseIniBool(const std::string &v, bool fallback) {
    std::string t = TrimCopy(v);
    for (char &c : t) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    if (t == "1" || t == "true" || t == "yes" || t == "on") return true;
    if (t == "0" || t == "false" || t == "no" || t == "off") return false;
    return fallback;
}

inline int ParseIniInt(const std::string &v, int fallback) {
    std::string t = TrimCopy(v);
    if (t.empty()) return fallback;
    char *endp = nullptr;
    long val = std::strtol(t.c_str(), &endp, 10);
    if (endp == t.c_str()) return fallback;
    return static_cast<int>(val);
}

inline float ParseIniFloat(const std::string &v, float fallback) {
    std::string t = TrimCopy(v);
    if (t.empty()) return fallback;
    char *endp = nullptr;
    float val = std::strtof(t.c_str(), &endp);
    if (endp == t.c_str() || !std::isfinite(val)) return fallback;
    return val;
}

inline std::filesystem::path Utf8ToPath(const std::string &utf8) {
    if (utf8.empty()) return {};
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return std::filesystem::path(utf8);
    std::wstring w(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), wlen);
    return std::filesystem::path(w);
}

inline std::unordered_map<std::string, std::string> ReadIniSectionFromFile(
    const std::string &path_utf8, const char *section_name) {
    std::unordered_map<std::string, std::string> out;
    if (path_utf8.empty()) return out;

    std::error_code ec;
    const std::filesystem::path p = Utf8ToPath(path_utf8);
    if (!std::filesystem::exists(p, ec)) return out;

    std::ifstream in(p, std::ios::in | std::ios::binary);
    if (!in) return out;

    std::string line;
    bool in_sec = false;
    bool first_line = true;
    while (std::getline(in, line)) {
        if (first_line) {
            first_line = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        std::string t = TrimCopy(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;
        if (t.front() == '[' && t.back() == ']') {
            std::string sec = TrimCopy(t.substr(1, t.size() - 2));
            in_sec = (_stricmp(sec.c_str(), section_name) == 0);
            continue;
        }
        if (!in_sec) continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = TrimCopy(t.substr(0, eq));
        std::string v = TrimCopy(t.substr(eq + 1));
        if (!k.empty()) out[k] = v;
    }
    return out;
}

inline std::string FormatBoolIni(bool v) { return v ? "1" : "0"; }
inline std::string FormatIntIni(int v) { return std::to_string(v); }
inline std::string FormatFloatIni(float v) {
    char buf[48] = {};
    std::snprintf(buf, sizeof(buf), "%.6f", static_cast<double>(v));
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.push_back('0');
    }
    return s;
}

inline std::vector<std::pair<std::string, std::string>> SerializeEotfConfigPairs(const EotfConfig &c) {
    return {
        { "EnableEOTFBoost",              FormatBoolIni(c.enable_eotf_boost) },
        { "BoostMode",                    FormatIntIni(c.boost_mode) },
        { "ExcludeFromScreenshots",       FormatBoolIni(c.exclude_from_screenshots) },
        { "MaxAPLBoostStrength",          FormatFloatIni(c.max_apl_boost_strength) },
        { "BoostRollOff",                 FormatFloatIni(c.boost_roll_off) },
        { "HighlightContrastStrength",    FormatFloatIni(c.highlight_contrast_strength) },
        { "EnableShadowProtection",       FormatBoolIni(c.enable_shadow_protection) },
        { "ShadowProtectNits",            FormatFloatIni(c.shadow_protect_nits) },
        { "EnableNearBlackLift",          FormatBoolIni(c.enable_near_black_lift) },
        { "NearBlackLiftNits",            FormatFloatIni(c.near_black_lift_nits) },
        { "EnableColorPreserve",          FormatBoolIni(c.enable_color_preserve) },
        { "ColorPreservingBoostPercent",  FormatFloatIni(c.color_preserving_boost_pct) },

        { "EnablePerAPLBoostStrength",    FormatBoolIni(c.enable_per_apl_boost_strength) },
        { "APLBoostStrength03",           FormatFloatIni(c.per_apl_03) },
        { "APLBoostStrength05",           FormatFloatIni(c.per_apl_05) },
        { "APLBoostStrength07",           FormatFloatIni(c.per_apl_07) },
        { "APLBoostStrength10",           FormatFloatIni(c.per_apl_10) },
        { "APLBoostStrength14",           FormatFloatIni(c.per_apl_14) },
        { "APLBoostStrength18",           FormatFloatIni(c.per_apl_18) },
        { "APLBoostStrength22",           FormatFloatIni(c.per_apl_22) },
        { "APLBoostStrength25",           FormatFloatIni(c.per_apl_25) },
        { "APLBoostStrength35",           FormatFloatIni(c.per_apl_35) },
        { "APLBoostStrength50",           FormatFloatIni(c.per_apl_50) },
        { "APLBoostStrength75",           FormatFloatIni(c.per_apl_75) },
        { "APLBoostStrength100",          FormatFloatIni(c.per_apl_100) },

        { "EnableNeuralSharpen",          FormatBoolIni(c.enable_neural_sharpen) },
        { "NeuralSharpenIntensity",       FormatFloatIni(c.neural_sharpen_intensity) },
        { "NeuralSharpenMotionBoost",     FormatFloatIni(c.neural_sharpen_motion_boost) },

        { "EnableSplitScreenCompare",     FormatBoolIni(c.enable_split_screen_compare) },
        { "SplitScreenPosition",          FormatFloatIni(c.split_screen_position) },
        { "ShowOSD",                      FormatBoolIni(c.show_osd) },
        { "OSDBrightness",                FormatFloatIni(c.osd_brightness) },

        { "HookTiming",                   FormatIntIni(c.hook_timing) },
        { "NearBlackLiftRangeNits",       FormatFloatIni(c.near_black_lift_range_nits) },
        { "COLOR_PRESERVING_BOOST_KNEE",  FormatFloatIni(c.color_preserving_boost_knee) },
        { "BoostRollOffShape",            FormatFloatIni(c.boost_roll_off_shape) },
        { "TransitionSpeed",              FormatFloatIni(c.transition_speed) },
        { "TransitionFallScale",          FormatFloatIni(c.transition_fall_scale) },
        { "APLMeasurementRate",           FormatIntIni(c.apl_measurement_rate) },
        { "CompensationFreezeAPLPercent", FormatFloatIni(c.compensation_freeze_apl_pct) },
        { "APLReferenceWhiteNits",        FormatFloatIni(c.apl_reference_white_nits) },
        { "HotkeyEOTF",                   FormatIntIni(c.hotkey_eotf) },
    };
}

inline bool ApplyEotfKeyValue(const std::string &key, const std::string &val, EotfConfig &c) {
    if      (key == "EnableEOTFBoost")              c.enable_eotf_boost = ParseIniBool(val, c.enable_eotf_boost);
    else if (key == "BoostMode")                    c.boost_mode = std::clamp(ParseIniInt(val, c.boost_mode), 0, 1);
    else if (key == "ExcludeFromScreenshots")       c.exclude_from_screenshots = ParseIniBool(val, c.exclude_from_screenshots);
    else if (key == "MaxAPLBoostStrength")          c.max_apl_boost_strength = std::clamp(ParseIniFloat(val, c.max_apl_boost_strength), 0.0f, 2.0f);
    else if (key == "BoostRollOff")                 c.boost_roll_off = std::clamp(ParseIniFloat(val, c.boost_roll_off), 0.0f, kMonitorMaxNits);
    else if (key == "HighlightContrastStrength")    c.highlight_contrast_strength = std::clamp(ParseIniFloat(val, c.highlight_contrast_strength), 0.0f, 150.0f);
    else if (key == "EnableShadowProtection")       c.enable_shadow_protection = ParseIniBool(val, c.enable_shadow_protection);
    else if (key == "ShadowProtectNits")            c.shadow_protect_nits = std::clamp(ParseIniFloat(val, c.shadow_protect_nits), 0.0f, 15.0f);
    else if (key == "EnableNearBlackLift")          c.enable_near_black_lift = ParseIniBool(val, c.enable_near_black_lift);
    else if (key == "NearBlackLiftNits")            c.near_black_lift_nits = std::clamp(ParseIniFloat(val, c.near_black_lift_nits), 0.0f, 5.0f);
    else if (key == "EnableColorPreserve")          c.enable_color_preserve = ParseIniBool(val, c.enable_color_preserve);
    else if (key == "ColorPreservingBoostPercent")  c.color_preserving_boost_pct = std::clamp(ParseIniFloat(val, c.color_preserving_boost_pct), 0.0f, 100.0f);

    else if (key == "EnablePerAPLBoostStrength")    c.enable_per_apl_boost_strength = ParseIniBool(val, c.enable_per_apl_boost_strength);
    else if (key == "APLBoostStrength03")           c.per_apl_03  = std::clamp(ParseIniFloat(val, c.per_apl_03), 0.0f, 2.0f);
    else if (key == "APLBoostStrength05")           c.per_apl_05  = std::clamp(ParseIniFloat(val, c.per_apl_05), 0.0f, 2.0f);
    else if (key == "APLBoostStrength07")           c.per_apl_07  = std::clamp(ParseIniFloat(val, c.per_apl_07), 0.0f, 2.0f);
    else if (key == "APLBoostStrength10")           c.per_apl_10  = std::clamp(ParseIniFloat(val, c.per_apl_10), 0.0f, 2.0f);
    else if (key == "APLBoostStrength14")           c.per_apl_14  = std::clamp(ParseIniFloat(val, c.per_apl_14), 0.0f, 2.0f);
    else if (key == "APLBoostStrength18")           c.per_apl_18  = std::clamp(ParseIniFloat(val, c.per_apl_18), 0.0f, 2.0f);
    else if (key == "APLBoostStrength22")           c.per_apl_22  = std::clamp(ParseIniFloat(val, c.per_apl_22), 0.0f, 2.0f);
    else if (key == "APLBoostStrength25")           c.per_apl_25  = std::clamp(ParseIniFloat(val, c.per_apl_25), 0.0f, 2.0f);
    else if (key == "APLBoostStrength35")           c.per_apl_35  = std::clamp(ParseIniFloat(val, c.per_apl_35), 0.0f, 2.0f);
    else if (key == "APLBoostStrength50")           c.per_apl_50  = std::clamp(ParseIniFloat(val, c.per_apl_50), 0.0f, 2.0f);
    else if (key == "APLBoostStrength75")           c.per_apl_75  = std::clamp(ParseIniFloat(val, c.per_apl_75), 0.0f, 2.0f);
    else if (key == "APLBoostStrength100")          c.per_apl_100 = std::clamp(ParseIniFloat(val, c.per_apl_100), 0.0f, 2.0f);

    else if (key == "EnableNeuralSharpen")          c.enable_neural_sharpen = ParseIniBool(val, c.enable_neural_sharpen);
    else if (key == "NeuralSharpenIntensity")       c.neural_sharpen_intensity = std::clamp(ParseIniFloat(val, c.neural_sharpen_intensity), 0.0f, 2.0f);
    else if (key == "NeuralSharpenMotionBoost")     c.neural_sharpen_motion_boost = std::clamp(ParseIniFloat(val, c.neural_sharpen_motion_boost), 0.0f, 2.0f);

    else if (key == "EnableSplitScreenCompare")     c.enable_split_screen_compare = ParseIniBool(val, c.enable_split_screen_compare);
    else if (key == "SplitScreenPosition")          c.split_screen_position = std::clamp(ParseIniFloat(val, c.split_screen_position), 0.0f, 1.0f);
    else if (key == "ShowOSD")                      c.show_osd = ParseIniBool(val, c.show_osd);
    else if (key == "OSDBrightness")                c.osd_brightness = std::clamp(ParseIniFloat(val, c.osd_brightness), 0.05f, 1.0f);

    else if (key == "HookTiming")                   c.hook_timing = std::clamp(ParseIniInt(val, c.hook_timing), 0, 2);
    else if (key == "NearBlackLiftRangeNits")       c.near_black_lift_range_nits = std::clamp(ParseIniFloat(val, c.near_black_lift_range_nits), 0.5f, 50.0f);
    else if (key == "COLOR_PRESERVING_BOOST_KNEE")  c.color_preserving_boost_knee = std::clamp(ParseIniFloat(val, c.color_preserving_boost_knee), 0.50f, 0.98f);
    else if (key == "BoostRollOffShape")            c.boost_roll_off_shape = std::clamp(ParseIniFloat(val, c.boost_roll_off_shape), 0.25f, 4.0f);
    else if (key == "TransitionSpeed")              c.transition_speed = std::clamp(ParseIniFloat(val, c.transition_speed), 0.0f, 2.0f);
    else if (key == "TransitionFallScale")          c.transition_fall_scale = std::clamp(ParseIniFloat(val, c.transition_fall_scale), 0.1f, 2.0f);
    else if (key == "APLMeasurementRate")           c.apl_measurement_rate = std::clamp(ParseIniInt(val, c.apl_measurement_rate), 30, 360);
    else if (key == "CompensationFreezeAPLPercent") c.compensation_freeze_apl_pct = std::clamp(ParseIniFloat(val, c.compensation_freeze_apl_pct), 0.0f, 95.0f);
    else if (key == "APLReferenceWhiteNits")        c.apl_reference_white_nits = std::clamp(ParseIniFloat(val, c.apl_reference_white_nits), 10.0f, kMonitorMaxNits);
    else if (key == "HotkeyEOTF")                   c.hotkey_eotf = std::clamp(ParseIniInt(val, c.hotkey_eotf), 0, 255);
    else return false;
    return true;
}

inline void EnsureCollisionSafePresetBackup(const std::filesystem::path &target) {
    static std::mutex s_bak_mutex;
    static std::unordered_set<std::wstring> s_backed_up_this_session;

    std::lock_guard<std::mutex> lock(s_bak_mutex);
    const std::wstring key = target.wstring();
    if (s_backed_up_this_session.find(key) != s_backed_up_this_session.end())
        return;

    const std::filesystem::path primary_bak(key + L".bak");
    if (CopyFileW(target.c_str(), primary_bak.c_str(), TRUE)) {
        s_backed_up_this_session.insert(key);
        return;
    }
    if (GetLastError() == ERROR_FILE_EXISTS) {
        const DWORD pid = GetCurrentProcessId();
        for (uint32_t seq = 1; seq <= 256; ++seq) {
            const std::filesystem::path alt_bak(
                key + L"." + std::to_wstring(pid) + L"_" + std::to_wstring(seq) + L".bak");
            if (CopyFileW(target.c_str(), alt_bak.c_str(), TRUE)) {
                s_backed_up_this_session.insert(key);
                return;
            }
            if (GetLastError() != ERROR_FILE_EXISTS)
                break;
        }
    }
}

struct IniSectionBlock {
    const char *name = nullptr;
    std::vector<std::pair<std::string, std::string>> pairs;
};

inline bool AtomicUpdateIniSections(const std::string &path_utf8, const std::vector<IniSectionBlock> &sections) {
    if (path_utf8.empty() || sections.empty()) return false;
    const std::filesystem::path target = Utf8ToPath(path_utf8);
    std::vector<std::string> lines;
    std::string newline_seq = "\r\n";
    bool had_bom = false;

    std::error_code ec;
    const bool target_existed = std::filesystem::exists(target, ec);
    if (target_existed) {
        std::ifstream in(target, std::ios::in | std::ios::binary);
        if (!in) return false;
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (raw.size() >= 3 &&
            static_cast<unsigned char>(raw[0]) == 0xEF &&
            static_cast<unsigned char>(raw[1]) == 0xBB &&
            static_cast<unsigned char>(raw[2]) == 0xBF) {
            had_bom = true;
            raw.erase(0, 3);
        }
        if (raw.find("\r\n") != std::string::npos)
            newline_seq = "\r\n";
        else if (raw.find('\n') != std::string::npos)
            newline_seq = "\n";

        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            std::string l = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(std::move(l));
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }

        EnsureCollisionSafePresetBackup(target);
    }

    std::vector<bool> wrote(sections.size(), false);
    std::vector<std::string> out_lines;
    out_lines.reserve(lines.size() + sections.size() * 32);
    bool skipping = false;

    auto emit_block = [&](size_t idx) {
        out_lines.push_back(std::string("[") + sections[idx].name + "]");
        for (const auto &kv : sections[idx].pairs)
            out_lines.push_back(kv.first + "=" + kv.second);
        wrote[idx] = true;
    };

    for (const auto &l : lines) {
        std::string t = TrimCopy(l);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            std::string sec = TrimCopy(t.substr(1, t.size() - 2));
            int match_idx = -1;
            for (size_t i = 0; i < sections.size(); ++i) {
                if (sections[i].name && _stricmp(sec.c_str(), sections[i].name) == 0) {
                    match_idx = static_cast<int>(i);
                    break;
                }
            }
            if (match_idx >= 0) {
                if (!wrote[static_cast<size_t>(match_idx)])
                    emit_block(static_cast<size_t>(match_idx));
                skipping = true;
                continue;
            }
            skipping = false;
        }
        if (!skipping)
            out_lines.push_back(l);
    }

    for (size_t i = 0; i < sections.size(); ++i) {
        if (!wrote[i] && sections[i].name) {
            if (!out_lines.empty() && !out_lines.back().empty())
                out_lines.emplace_back("");
            emit_block(i);
        }
    }

    std::string out_bytes;
    if (had_bom) out_bytes.append("\xEF\xBB\xBF", 3);
    for (size_t i = 0; i < out_lines.size(); ++i) {
        out_bytes += out_lines[i];
        out_bytes += newline_seq;
    }

    static std::atomic<uint32_t> s_tmp_seq{ 0 };
    const uint32_t seq = ++s_tmp_seq;
    const std::filesystem::path tmp_path = target.parent_path() /
        (target.filename().wstring() + L"." +
         std::to_wstring(GetCurrentProcessId()) + L"_" +
         std::to_wstring(GetCurrentThreadId()) + L"_" +
         std::to_wstring(GetTickCount64()) + L"_" +
         std::to_wstring(seq) + L".tmp");
    HANDLE hf = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = out_bytes.empty() ? TRUE : WriteFile(hf, out_bytes.data(), static_cast<DWORD>(out_bytes.size()), &written, nullptr);
    if (ok && written == out_bytes.size()) FlushFileBuffers(hf);
    else ok = FALSE;
    CloseHandle(hf);
    if (!ok) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    if (!MoveFileExW(tmp_path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    return true;
}

inline bool AtomicUpdateIniSection(const std::string &path_utf8, const char *section_name,
                                   const std::vector<std::pair<std::string, std::string>> &pairs) {
    if (!section_name) return false;
    std::vector<IniSectionBlock> blocks;
    blocks.push_back(IniSectionBlock{ section_name, pairs });
    return AtomicUpdateIniSections(path_utf8, blocks);
}

inline std::string GetPresetPathString(reshade::api::effect_runtime *runtime) {
    if (!runtime) return {};
    char buf[1024] = {};
    size_t sz = sizeof(buf);
    runtime->get_current_preset_path(buf, &sz);
    if (buf[0] == '\0') return {};
    return std::string(buf);
}

// Allocation-free preset path change check for per-frame OnReShadePresent hot path.
inline bool HasPresetPathChanged(reshade::api::effect_runtime *runtime, const std::string &loaded_preset_path) {
    if (!runtime) return false;
    char buf[1024] = {};
    size_t sz = sizeof(buf);
    runtime->get_current_preset_path(buf, &sz);
    if (buf[0] == '\0') return false;
    const size_t len = std::strlen(buf);
    return (len != loaded_preset_path.size()) || (std::memcmp(buf, loaded_preset_path.data(), len) != 0);
}

// ============================================================================
// 3. ReShade Screenshot Hotkey Detection
// ============================================================================

struct ScreenshotKeyConfig {
    uint32_t keycode = 0;
    bool     ctrl    = false;
    bool     shift   = false;
    bool     alt     = false;
    bool     force_modifiers = false;
};

inline ScreenshotKeyConfig ParseKeyDataBuffer(const char *buf, size_t len) {
    ScreenshotKeyConfig out{};
    if (!buf || len == 0) return out;
    uint32_t vals[4] = {};
    int idx = 0;
    size_t i = 0;
    while (i < len && idx < 4) {
        while (i < len && (buf[i] == '\0' || buf[i] == ',' || buf[i] == ' ' || buf[i] == '\t')) ++i;
        if (i >= len) break;
        char *endp = nullptr;
        unsigned long v = std::strtoul(buf + i, &endp, 10);
        if (endp == buf + i) break;
        vals[idx++] = static_cast<uint32_t>(v);
        i = static_cast<size_t>(endp - buf);
    }
    out.keycode = vals[0];
    out.ctrl    = (vals[1] != 0);
    out.shift   = (vals[2] != 0);
    out.alt     = (vals[3] != 0);
    return out;
}

inline ScreenshotKeyConfig ReadScreenshotKeyConfig(reshade::api::effect_runtime *runtime) {
    ScreenshotKeyConfig cfg{};
    char buf[128] = {};
    size_t sz = sizeof(buf);
    if (reshade::get_config_value(nullptr, "INPUT", "KeyScreenshot", buf, &sz)) {
        cfg = ParseKeyDataBuffer(buf, sz);
    } else {
        sz = sizeof(buf);
        if (reshade::get_config_value(nullptr, "SCREENSHOT", "KeyScreenshot", buf, &sz)) {
            cfg = ParseKeyDataBuffer(buf, sz);
        } else if (runtime) {
            sz = sizeof(buf);
            if (reshade::get_config_value(runtime, "INPUT", "KeyScreenshot", buf, &sz))
                cfg = ParseKeyDataBuffer(buf, sz);
        }
    }
    bool force_mod = false;
    if (reshade::get_config_value(nullptr, "INPUT", "ForceShortcutModifiers", force_mod))
        cfg.force_modifiers = force_mod;
    return cfg;
}

inline bool IsScreenshotHotkeyPressed(reshade::api::effect_runtime *runtime) {
    if (!runtime) return false;
    const ScreenshotKeyConfig sk = ReadScreenshotKeyConfig(runtime);
    if (sk.keycode == 0) return false;
    if (!runtime->is_key_pressed(sk.keycode)) return false;

    const bool ctrl_down  = runtime->is_key_down(VK_CONTROL);
    const bool shift_down = runtime->is_key_down(VK_SHIFT);
    const bool alt_down   = runtime->is_key_down(VK_MENU);

    if (sk.force_modifiers)
        return (ctrl_down == sk.ctrl) && (shift_down == sk.shift) && (alt_down == sk.alt);
    return (!sk.ctrl || ctrl_down) && (!sk.shift || shift_down) && (!sk.alt || alt_down);
}

// ============================================================================
// 4. HDR Format, Swapchain Input Mode & D3D12 Typed-UAV Capability Helpers
// ============================================================================

inline reshade::api::format NormalizeColorViewFormat(reshade::api::format fmt) {
    using reshade::api::format;
    switch (fmt) {
    case format::r10g10b10a2_typeless:   return format::r10g10b10a2_unorm;
    case format::r16g16b16a16_typeless:  return format::r16g16b16a16_float;
    case format::r8g8b8a8_typeless:      return format::r8g8b8a8_unorm;
    case format::b8g8r8a8_typeless:      return format::b8g8r8a8_unorm;
    default:                             return fmt;
    }
}

inline bool IsSwapchainHdrFormat(reshade::api::format fmt) {
    using reshade::api::format;
    switch (NormalizeColorViewFormat(fmt)) {
    case format::r10g10b10a2_unorm:
    case format::r16g16b16a16_float:
        return true;
    default:
        return false;
    }
}

inline int DetectSwapchainInputMode(reshade::api::color_space cs, reshade::api::format fmt, int user_input_mode = 2) {
    using reshade::api::color_space;
    using reshade::api::format;
    if (user_input_mode == 0) return 0; // scRGB
    if (user_input_mode == 1) return 1; // PQ

    if (cs == color_space::srgb)      return 2; // SDR
    if (cs == color_space::hdr10_hlg) return 3; // Unsupported HLG

    // Automatic (2): prefer buffer format so FP16 Pre-FG targets on PQ swapchains decode as linear scRGB,
    // and unknown (0) under RenoDX + Frame Generation infers cleanly from HDR buffer format.
    const format nf = NormalizeColorViewFormat(fmt);
    if (nf == format::r16g16b16a16_float) return 0; // scRGB
    if (nf == format::r10g10b10a2_unorm)  return 1; // PQ

    if (cs == color_space::scrgb)    return 0;
    if (cs == color_space::hdr10_pq) return 1;
    return 3; // Unknown / inactive
}

inline bool CheckD3D12TypedUavLoadSupport(reshade::api::device *dev) {
    if (!dev || dev->get_api() != reshade::api::device_api::d3d12)
        return false;
    auto *d12 = reinterpret_cast<ID3D12Device *>(dev->get_native());
    if (!d12)
        return false;
    D3D12_FEATURE_DATA_D3D12_OPTIONS opts = {};
    if (FAILED(d12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &opts, sizeof(opts))))
        return false;
    if (!opts.TypedUAVLoadAdditionalFormats)
        return false;
    auto check_fmt = [&](DXGI_FORMAT dxgi_fmt) -> bool {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs = {};
        fs.Format = dxgi_fmt;
        if (FAILED(d12->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs))))
            return false;
        return (fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0 &&
               (fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
    };
    return check_fmt(DXGI_FORMAT_R10G10B10A2_UNORM) &&
           check_fmt(DXGI_FORMAT_R16G16B16A16_FLOAT);
}

// ============================================================================
// 5. EOTF Section Modification & Reset Helpers
// ============================================================================

inline bool IsEotfPerAplModified(const EotfConfig &c) {
    return c.enable_per_apl_boost_strength != kEotfBaseDefaults.enable_per_apl_boost_strength ||
           std::fabs(c.per_apl_03  - kEotfBaseDefaults.per_apl_03)  > 1e-4f ||
           std::fabs(c.per_apl_05  - kEotfBaseDefaults.per_apl_05)  > 1e-4f ||
           std::fabs(c.per_apl_07  - kEotfBaseDefaults.per_apl_07)  > 1e-4f ||
           std::fabs(c.per_apl_10  - kEotfBaseDefaults.per_apl_10)  > 1e-4f ||
           std::fabs(c.per_apl_14  - kEotfBaseDefaults.per_apl_14)  > 1e-4f ||
           std::fabs(c.per_apl_18  - kEotfBaseDefaults.per_apl_18)  > 1e-4f ||
           std::fabs(c.per_apl_22  - kEotfBaseDefaults.per_apl_22)  > 1e-4f ||
           std::fabs(c.per_apl_25  - kEotfBaseDefaults.per_apl_25)  > 1e-4f ||
           std::fabs(c.per_apl_35  - kEotfBaseDefaults.per_apl_35)  > 1e-4f ||
           std::fabs(c.per_apl_50  - kEotfBaseDefaults.per_apl_50)  > 1e-4f ||
           std::fabs(c.per_apl_75  - kEotfBaseDefaults.per_apl_75)  > 1e-4f ||
           std::fabs(c.per_apl_100 - kEotfBaseDefaults.per_apl_100) > 1e-4f;
}

inline void ResetEotfPerApl(EotfConfig &c) {
    c.enable_per_apl_boost_strength = kEotfBaseDefaults.enable_per_apl_boost_strength;
    c.per_apl_03  = kEotfBaseDefaults.per_apl_03;
    c.per_apl_05  = kEotfBaseDefaults.per_apl_05;
    c.per_apl_07  = kEotfBaseDefaults.per_apl_07;
    c.per_apl_10  = kEotfBaseDefaults.per_apl_10;
    c.per_apl_14  = kEotfBaseDefaults.per_apl_14;
    c.per_apl_18  = kEotfBaseDefaults.per_apl_18;
    c.per_apl_22  = kEotfBaseDefaults.per_apl_22;
    c.per_apl_25  = kEotfBaseDefaults.per_apl_25;
    c.per_apl_35  = kEotfBaseDefaults.per_apl_35;
    c.per_apl_50  = kEotfBaseDefaults.per_apl_50;
    c.per_apl_75  = kEotfBaseDefaults.per_apl_75;
    c.per_apl_100 = kEotfBaseDefaults.per_apl_100;
}

inline bool IsEotfSharpenModified(const EotfConfig &c) {
    return c.enable_neural_sharpen != kEotfBaseDefaults.enable_neural_sharpen ||
           std::fabs(c.neural_sharpen_intensity - kEotfBaseDefaults.neural_sharpen_intensity) > 1e-4f ||
           std::fabs(c.neural_sharpen_motion_boost - kEotfBaseDefaults.neural_sharpen_motion_boost) > 1e-4f;
}

inline void ResetEotfSharpen(EotfConfig &c) {
    c.enable_neural_sharpen       = kEotfBaseDefaults.enable_neural_sharpen;
    c.neural_sharpen_intensity    = kEotfBaseDefaults.neural_sharpen_intensity;
    c.neural_sharpen_motion_boost = kEotfBaseDefaults.neural_sharpen_motion_boost;
}

inline bool IsEotfToolsModified(const EotfConfig &c) {
    return c.enable_split_screen_compare != kEotfBaseDefaults.enable_split_screen_compare ||
           std::fabs(c.split_screen_position - kEotfBaseDefaults.split_screen_position) > 1e-4f ||
           c.show_osd != kEotfBaseDefaults.show_osd ||
           std::fabs(c.osd_brightness - kEotfBaseDefaults.osd_brightness) > 1e-4f;
}

inline void ResetEotfTools(EotfConfig &c) {
    c.enable_split_screen_compare = kEotfBaseDefaults.enable_split_screen_compare;
    c.split_screen_position       = kEotfBaseDefaults.split_screen_position;
    c.show_osd                    = kEotfBaseDefaults.show_osd;
    c.osd_brightness              = kEotfBaseDefaults.osd_brightness;
}

inline bool IsEotfAdvModified(const EotfConfig &c) {
    return std::fabs(c.near_black_lift_range_nits - kEotfBaseDefaults.near_black_lift_range_nits) > 1e-3f ||
           std::fabs(c.color_preserving_boost_knee - kEotfBaseDefaults.color_preserving_boost_knee) > 1e-4f ||
           std::fabs(c.boost_roll_off_shape - kEotfBaseDefaults.boost_roll_off_shape) > 1e-4f ||
           std::fabs(c.transition_speed - kEotfBaseDefaults.transition_speed) > 1e-4f ||
           std::fabs(c.transition_fall_scale - kEotfBaseDefaults.transition_fall_scale) > 1e-4f ||
           c.apl_measurement_rate != kEotfBaseDefaults.apl_measurement_rate ||
           std::fabs(c.compensation_freeze_apl_pct - kEotfBaseDefaults.compensation_freeze_apl_pct) > 1e-3f ||
           std::fabs(c.apl_reference_white_nits - kEotfBaseDefaults.apl_reference_white_nits) > 1e-2f;
}

inline void ResetEotfAdv(EotfConfig &c) {
    c.near_black_lift_range_nits  = kEotfBaseDefaults.near_black_lift_range_nits;
    c.color_preserving_boost_knee = kEotfBaseDefaults.color_preserving_boost_knee;
    c.boost_roll_off_shape        = kEotfBaseDefaults.boost_roll_off_shape;
    c.transition_speed            = kEotfBaseDefaults.transition_speed;
    c.transition_fall_scale       = kEotfBaseDefaults.transition_fall_scale;
    c.apl_measurement_rate        = kEotfBaseDefaults.apl_measurement_rate;
    c.compensation_freeze_apl_pct = kEotfBaseDefaults.compensation_freeze_apl_pct;
    c.apl_reference_white_nits    = kEotfBaseDefaults.apl_reference_white_nits;
}

inline const char *GetKeyName(int keycode) {
    if (keycode <= 0 || keycode >= 256) return "";
    static const char *kKeyNames[256] = {
        "", "Left Mouse", "Right Mouse", "Cancel", "Middle Mouse", "X1 Mouse", "X2 Mouse", "", "Backspace", "Tab", "", "", "Clear", "Enter", "", "",
        "Shift", "Control", "Alt", "Pause", "Caps Lock", "", "", "", "", "", "", "Escape", "", "", "", "",
        "Space", "Page Up", "Page Down", "End", "Home", "Left Arrow", "Up Arrow", "Right Arrow", "Down Arrow", "Select", "", "", "Print Screen", "Insert", "Delete", "Help",
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "", "", "", "", "", "",
        "", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
        "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "Left Win", "Right Win", "Apps", "", "Sleep",
        "Numpad 0", "Numpad 1", "Numpad 2", "Numpad 3", "Numpad 4", "Numpad 5", "Numpad 6", "Numpad 7", "Numpad 8", "Numpad 9", "Numpad *", "Numpad +", "", "Numpad -", "Numpad .", "Numpad /",
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "F13", "F14", "F15", "F16",
        "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24", "", "", "", "", "", "", "", "",
        "Num Lock", "Scroll Lock", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
        "Left Shift", "Right Shift", "Left Ctrl", "Right Ctrl", "Left Alt", "Right Alt", "", "", "", "", "", "", "", "", "", "",
        "", "", "", "", "", "", "", "", "", "", ";", "=", ",", "-", ".", "/",
        "`", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
        "", "", "", "", "", "", "", "", "", "", "", "[", "\\", "]", "'", "",
        "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
        "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", ""
    };
    return kKeyNames[keycode];
}

inline bool IsGameWindowFocused() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
}

} // namespace fo32_runtime
