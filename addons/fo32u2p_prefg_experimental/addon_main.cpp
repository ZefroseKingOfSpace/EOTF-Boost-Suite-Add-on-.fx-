// ============================================================================
// FO32U2P_EOTF_PreFG.addon64 — Universal DX12 + DX11 Pre-Frame-Gen ReShade Add-on
// ============================================================================
// Calibrated for Gigabyte AORUS FO32U2P (Peak 1000, Firmware F06) using the
// single canonical HLSL core shared with shaders/EOTF_Boost_FO32U2P_F06_v3.fx.
//   - Runs 1x per native rendered frame BEFORE DLSS/FSR Frame Generation when a
//     full-resolution HDR proxy backbuffer ring is detected (Fix #2 guards
//     scRGB mid-frame async-compute buffers against false locking).
//   - Supports DX12 (signed SM6.0 DXIL + root/heap state preservation) and DX11
//     (SM5.0 DXBC + native ID3D11DeviceContext CS state save/restore).
//   - Fix #1: Clean ReShade "Before" and "After" HDR screenshots under 3x/4x MFG
//     & SaveBeforeShot=1 via a 2-slot un-boosted io.src ring + GPU copy_fence.
//   - Runs alongside ReShade .fx shaders without auto-disabling them, and
//     persists settings per active ReShade preset.
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>

#define IMGUI_DISABLE_INCLUDE_IMCONFIG_H
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#endif
#ifndef ImTextureID
#define ImTextureID ImU64
#endif
#include <imgui.h>
#include <reshade.hpp>

#include "generated_shaders.hpp"
#include "fo32u2p_eotf_runtime.hpp"
#include "fo32u2p_ui_i18n.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace reshade::api;
using fo32_i18n::Tr;

namespace fo32_prefg_internal {

static constexpr const char *kConfigSection = "FO32U2P_EOTF_PreFG";
static constexpr const char *kOverlayTitle  = "FO32U2P HDR Brightness Boost (Pre-FG)";

// ============================================================================
// 1. Add-on Settings & Shared Constant Buffer Layout (from fo32u2p_eotf_runtime.hpp)
// ============================================================================

using AddonCB     = fo32_runtime::EotfAddonCB;
using AddonConfig = fo32_runtime::EotfConfig;
static constexpr AddonConfig kDefaults = fo32_runtime::kEotfBaseDefaults;

std::mutex g_cfg_mutex;
AddonConfig g_cfg = kDefaults;
std::string g_loaded_preset_path;
std::atomic<bool> g_addon_active_fast{ true };
std::atomic<int>  g_hook_timing_fast{ 0 };

// Hotkey runtime state
std::chrono::steady_clock::time_point g_hotkey_active_until{};
bool g_prev_down_eotf = false;

// ============================================================================
// 2. Preset-First Atomic INI Persistence (delegated to fo32_runtime)
// ============================================================================

using fo32_runtime::AtomicUpdateIniSection;
using fo32_runtime::CheckD3D12TypedUavLoadSupport;
using fo32_runtime::DetectSwapchainInputMode;
using fo32_runtime::GetPresetPathString;
using fo32_runtime::IsScreenshotHotkeyPressed;
using fo32_runtime::IsSwapchainHdrFormat;
using fo32_runtime::NormalizeColorViewFormat;
using fo32_runtime::ReadIniSectionFromFile;

void RefreshFastAtomicsLocked() {
    g_addon_active_fast.store(fo32_runtime::ComputeEotfNeed(g_cfg), std::memory_order_release);
    g_hook_timing_fast.store(g_cfg.hook_timing, std::memory_order_release);
}

void LoadSettings(effect_runtime *runtime) {
    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    AddonConfig loaded = kDefaults;
    const auto pairs = fo32_runtime::SerializeEotfConfigPairs(kDefaults);

    // 1. Seed defaults from ReShade.ini [FO32U2P_EOTF_PreFG] (optional fallback)
    for (const auto &kv : pairs) {
        char buf[128] = {};
        size_t sz = sizeof(buf);
        if (reshade::get_config_value(nullptr, kConfigSection, kv.first.c_str(), buf, &sz))
            fo32_runtime::ApplyEotfKeyValue(kv.first, buf, loaded);
    }

    // 2. Preset file ALWAYS overrides global INI (never overwriting preset silently)
    const std::string preset_path = GetPresetPathString(runtime);
    if (!preset_path.empty()) {
        const auto preset_map = ReadIniSectionFromFile(preset_path, kConfigSection);
        for (const auto &kv : preset_map)
            fo32_runtime::ApplyEotfKeyValue(kv.first, kv.second, loaded);
        g_loaded_preset_path = preset_path;
    } else {
        g_loaded_preset_path.clear();
    }

    loaded.hook_timing = std::clamp(loaded.hook_timing, 0, 1);
    g_cfg = loaded;
    RefreshFastAtomicsLocked();
}

void SaveSettingsLocked(effect_runtime *runtime) {
    const auto pairs = fo32_runtime::SerializeEotfConfigPairs(g_cfg);
    const std::string preset_path = GetPresetPathString(runtime);
    if (!preset_path.empty()) {
        if (AtomicUpdateIniSection(preset_path, kConfigSection, pairs))
            return;
    }
    for (const auto &kv : pairs)
        reshade::set_config_value(nullptr, kConfigSection, kv.first.c_str(), kv.second.c_str());
}

// ============================================================================
// 3. Screenshot Hotkey & Clean Frame Capture State (Fix #1)
// ============================================================================

std::atomic<bool> g_screenshot_pending_next_present{ false };
std::atomic<bool> g_screenshot_active_this_present{ false };
std::atomic<int>  g_screenshot_arm_presents{ 0 };

// ============================================================================
// 4. GPU Resource Helpers & Pipeline State
// ============================================================================

thread_local bool t_in_addon_dispatch = false;

struct ScopedAddonDispatch {
    bool prev;
    ScopedAddonDispatch() noexcept : prev(t_in_addon_dispatch) { t_in_addon_dispatch = true; }
    ~ScopedAddonDispatch() noexcept { t_in_addon_dispatch = prev; }
};

struct Tex2D {
    resource      res{ 0 };
    resource_view srv{ 0 };
    resource_view uav{ 0 };
    uint32_t      width  = 0;
    uint32_t      height = 0;
    format        fmt    = format::unknown;
    bool          valid() const { return res.handle != 0; }
};

struct RetiredGpuObject {
    resource      res{ 0 };
    resource_view srv{ 0 };
    resource_view uav{ 0 };
    uint64_t      retire_fence_val    = 0; // 0 = stamp on next command-queue fence signal
    int           grace_presents_left = 2; // Keep alive across queued command lists before stamping fence
};

void DestroyTex(device *dev, Tex2D &t) {
    ScopedAddonDispatch guard;
    if (dev) {
        if (t.srv.handle) dev->destroy_resource_view(t.srv);
        if (t.uav.handle) dev->destroy_resource_view(t.uav);
        if (t.res.handle) dev->destroy_resource(t.res);
    }
    t.srv = { 0 };
    t.uav = { 0 };
    t.res = { 0 };
    t.width = 0;
    t.height = 0;
    t.fmt = format::unknown;
}

bool CreateTex(device *dev, uint32_t w, uint32_t h, format fmt, resource_usage usage,
               resource_usage initial_state, bool want_srv, bool want_uav, Tex2D &out_tex,
               const char *dbg_name = nullptr) {
    ScopedAddonDispatch guard;
    DestroyTex(dev, out_tex);
    if (!dev || w == 0 || h == 0) return false;

    resource_desc desc(w, h, 1, 1, fmt, 1, memory_heap::default_, usage);
    if (!dev->create_resource(desc, nullptr, initial_state, &out_tex.res))
        return false;
    if (dbg_name)
        dev->set_resource_name(out_tex.res, dbg_name);

    if (want_srv) {
        if (!dev->create_resource_view(out_tex.res, resource_usage::shader_resource,
                                       resource_view_desc(fmt), &out_tex.srv)) {
            DestroyTex(dev, out_tex);
            return false;
        }
    }
    if (want_uav) {
        if (!dev->create_resource_view(out_tex.res, resource_usage::unordered_access,
                                       resource_view_desc(fmt), &out_tex.uav)) {
            DestroyTex(dev, out_tex);
            return false;
        }
    }
    out_tex.width  = w;
    out_tex.height = h;
    out_tex.fmt    = fmt;
    return true;
}

struct StageGpu {
    pipeline_layout layout{ 0 };
    pipeline        pipe{ 0 };
};

struct IoRingResources {
    Tex2D    src[2];       // 2-slot un-boosted native frame capture ring
    Tex2D    out_boost;    // Dedicated boosted UAV output target
    uint32_t width  = 0;
    uint32_t height = 0;
    format   fmt    = format::unknown;

    int      last_captured_slot = -1;
    int      next_capture_slot  = 0;
    uint64_t slot_fence_val[2]  = { 0, 0 };
    bool     slot_valid[2]      = { false, false };
};

struct GpuState {
    std::mutex mutex;
    bool       initialized           = false;
    bool       init_failed           = false;
    bool       is_d3d12              = false;
    bool       d3d12_typed_uav_load  = false;
    device    *dev                   = nullptr;

    StageGpu st_setup;
    StageGpu st_build;
    StageGpu st_solve;
    StageGpu st_hl_h;
    StageGpu st_hl_v;
    StageGpu st_main;
    StageGpu st_main_inplace;
    StageGpu st_inv_shot;

    sampler  smp_point{ 0 };
    sampler  smp_linear{ 0 };

    static constexpr uint32_t kTsSlots = 8;

    // Copy synchronization fence for io.src[2] screenshot reads (Fix #1) and timestamp telemetry
    fence    copy_fence{ 0 };
    uint64_t next_fence_val = 0;

    // Optional D3D12 hardware timestamp telemetry (non-blocking ring)
    query_heap ts_heap{ 0 };
    resource   ts_readback{ 0 };
    uint64_t   ts_fence_val[kTsSlots]{};
    bool       ts_in_flight[kTsSlots]{};
    uint32_t   ts_next_slot     = 0;
    int        last_imm_ts_slot = -1;

    // Cached SRVs/UAVs for zero-copy normal-frame reads & D3D12 in-place typed-UAV writes
    std::unordered_map<uint64_t, resource_view> target_srv_cache;
    std::unordered_map<uint64_t, resource_view> target_uav_cache;

    // Persistent 1D/small textures
    bool     persistent_ready = false;
    Tex2D    tex_apl;
    Tex2D    tex_boost_params;
    Tex2D    tex_apl_instant;
    Tex2D    tex_apl_prev;
    Tex2D    tex_fast_pq_nits;
    Tex2D    tex_pq_frame_nits;
    Tex2D    tex_pq_frame_boost;
    Tex2D    tex_apl_clock;
    Tex2D    tex_neural_prev;
    Tex2D    tex_neural_clock;
    Tex2D    tex_neural_state;

    // Resolution-dependent persistent textures & I/O ring
    uint32_t res_w = 0;
    uint32_t res_h = 0;
    Tex2D    tex_row_hist_count;
    Tex2D    tex_row_hist_offset10;
    Tex2D    tex_row_hist_max_nits;
    Tex2D    tex_row_meta;
    Tex2D    tex_hlpq_a;
    Tex2D    tex_hlpq_b;

    IoRingResources io;

    // Fenced D3D12 deferred-retirement queue (eliminates unfenced mid-frame destroy on resize/format recreation)
    std::vector<RetiredGpuObject> retired_queue;

    // Live diagnostics for status overlay
    std::atomic<uint32_t>   bb_width{ 0 };
    std::atomic<uint32_t>   bb_height{ 0 };
    std::atomic<uint32_t>   bb_format{ static_cast<uint32_t>(format::unknown) };
    std::atomic<int>        bb_color_space{ static_cast<int>(color_space::unknown) };
    std::atomic<bool>       bb_supports_srv{ false };
    std::atomic<bool>       bb_supports_uav{ false };
    std::atomic<bool>       running_prefg{ false };
    std::atomic<uint32_t>   boost_count_win{ 0 };
    std::atomic<uint32_t>   present_count_win{ 0 };
    std::atomic<float>      ui_boosts_per_sec{ 0.0f };
    std::atomic<float>      ui_presents_per_sec{ 0.0f };
    std::atomic<float>      ui_gpu_pass_ms{ -1.0f };
    uint64_t                rate_window_start_ms = 0;
    std::string             status_note = "Waiting for swapchain...";

    std::chrono::steady_clock::time_point start_time = std::chrono::steady_clock::now();
};

GpuState g_gpu;
std::atomic<command_queue *> g_queue{ nullptr };
std::atomic<uint64_t>        g_diag_log_until_ms{ 0 };

uint64_t GetSteadyNowMs() {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - g_gpu.start_time).count();
    return static_cast<uint64_t>(ms < 0 ? 0 : ms) + 1ull;
}

bool IsDiagLogActive() {
    const uint64_t until_ms = g_diag_log_until_ms.load(std::memory_order_relaxed);
    if (until_ms == 0) return false;
    if (GetSteadyNowMs() <= until_ms) return true;
    g_diag_log_until_ms.store(0, std::memory_order_relaxed);
    return false;
}

void RetireTexLocked(device *dev, Tex2D &t, bool defer_d3d12 = true) {
    if (!t.res.handle && !t.srv.handle && !t.uav.handle) {
        t.width = 0;
        t.height = 0;
        t.fmt = format::unknown;
        return;
    }
    if (defer_d3d12 && dev && g_gpu.is_d3d12 && g_gpu.copy_fence.handle) {
        g_gpu.retired_queue.push_back(RetiredGpuObject{ t.res, t.srv, t.uav, 0, 2 });
        t.res = { 0 };
        t.srv = { 0 };
        t.uav = { 0 };
        t.width = 0;
        t.height = 0;
        t.fmt = format::unknown;
        return;
    }
    DestroyTex(dev, t);
}

void RetireResourceViewLocked(device *dev, resource_view &v, bool defer_d3d12 = true) {
    if (!v.handle) return;
    if (defer_d3d12 && dev && g_gpu.is_d3d12 && g_gpu.copy_fence.handle) {
        g_gpu.retired_queue.push_back(RetiredGpuObject{ { 0 }, v, { 0 }, 0, 2 });
        v = { 0 };
        return;
    }
    if (dev) {
        ScopedAddonDispatch guard;
        dev->destroy_resource_view(v);
    }
    v = { 0 };
}

void FlushAllRetiredGpuObjectsLocked(device *dev) {
    if (g_gpu.retired_queue.empty()) return;
    ScopedAddonDispatch guard;
    if (dev && g_gpu.is_d3d12 && g_gpu.copy_fence.handle && g_gpu.next_fence_val > 0) {
        if (dev->get_completed_fence_value(g_gpu.copy_fence) < g_gpu.next_fence_val)
            dev->wait(g_gpu.copy_fence, g_gpu.next_fence_val, 500000000ull);
    }
    if (dev) {
        for (auto &r : g_gpu.retired_queue) {
            if (r.srv.handle) dev->destroy_resource_view(r.srv);
            if (r.uav.handle) dev->destroy_resource_view(r.uav);
            if (r.res.handle) dev->destroy_resource(r.res);
        }
    }
    g_gpu.retired_queue.clear();
}

void ReapRetiredGpuObjectsOnPresentLocked(command_queue *queue, device *dev) {
    if (g_gpu.retired_queue.empty()) return;
    if (!dev) {
        g_gpu.retired_queue.clear();
        return;
    }
    if (!g_gpu.is_d3d12 || !g_gpu.copy_fence.handle) {
        FlushAllRetiredGpuObjectsLocked(dev);
        return;
    }
    if (!queue)
        return;

    bool need_signal = false;
    for (auto &r : g_gpu.retired_queue) {
        if (r.grace_presents_left > 0) {
            --r.grace_presents_left;
        } else if (r.retire_fence_val == 0) {
            need_signal = true;
        }
    }
    if (need_signal) {
        const uint64_t val = ++g_gpu.next_fence_val;
        if (queue->signal(g_gpu.copy_fence, val)) {
            for (auto &r : g_gpu.retired_queue) {
                if (r.grace_presents_left <= 0 && r.retire_fence_val == 0)
                    r.retire_fence_val = val;
            }
        }
    }

    const uint64_t completed = dev->get_completed_fence_value(g_gpu.copy_fence);
    ScopedAddonDispatch guard;
    size_t write_idx = 0;
    for (size_t i = 0; i < g_gpu.retired_queue.size(); ++i) {
        RetiredGpuObject &r = g_gpu.retired_queue[i];
        if (r.grace_presents_left <= 0 && r.retire_fence_val != 0 && completed >= r.retire_fence_val) {
            if (r.srv.handle) dev->destroy_resource_view(r.srv);
            if (r.uav.handle) dev->destroy_resource_view(r.uav);
            if (r.res.handle) dev->destroy_resource(r.res);
        } else {
            if (write_idx != i)
                g_gpu.retired_queue[write_idx] = r;
            ++write_idx;
        }
    }
    g_gpu.retired_queue.resize(write_idx);
}

bool IsOwnInternalTextureHandleLocked(uint64_t h) {
    if (h == 0) return false;
    if (h == g_gpu.io.src[0].res.handle ||
        h == g_gpu.io.src[1].res.handle ||
        h == g_gpu.io.out_boost.res.handle ||
        h == g_gpu.ts_readback.handle)
        return true;
    if (h == g_gpu.tex_row_hist_count.res.handle ||
        h == g_gpu.tex_row_hist_offset10.res.handle ||
        h == g_gpu.tex_row_hist_max_nits.res.handle ||
        h == g_gpu.tex_row_meta.res.handle ||
        h == g_gpu.tex_hlpq_a.res.handle ||
        h == g_gpu.tex_hlpq_b.res.handle)
        return true;
    if (h == g_gpu.tex_apl.res.handle ||
        h == g_gpu.tex_boost_params.res.handle ||
        h == g_gpu.tex_apl_instant.res.handle ||
        h == g_gpu.tex_apl_prev.res.handle ||
        h == g_gpu.tex_fast_pq_nits.res.handle ||
        h == g_gpu.tex_pq_frame_nits.res.handle ||
        h == g_gpu.tex_pq_frame_boost.res.handle ||
        h == g_gpu.tex_apl_clock.res.handle ||
        h == g_gpu.tex_neural_prev.res.handle ||
        h == g_gpu.tex_neural_clock.res.handle ||
        h == g_gpu.tex_neural_state.res.handle)
        return true;
    for (const auto &r : g_gpu.retired_queue) {
        if (r.res.handle == h)
            return true;
    }
    return false;
}

void DestroyTargetSrvCacheLocked(device *dev, bool defer_d3d12 = true) {
    if (dev) {
        for (auto &kv : g_gpu.target_srv_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, defer_d3d12);
        }
        for (auto &kv : g_gpu.target_uav_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, defer_d3d12);
        }
    }
    g_gpu.target_srv_cache.clear();
    g_gpu.target_uav_cache.clear();
}

resource_view GetOrCreateTargetUavLocked(device *dev, resource target_res, const resource_desc &tdesc, bool is_swapchain_bb) {
    if (!dev || !target_res.handle || !g_gpu.is_d3d12 || !g_gpu.d3d12_typed_uav_load)
        return { 0 };
    if (is_swapchain_bb && !g_gpu.bb_supports_uav.load(std::memory_order_acquire))
        return { 0 };
    if ((tdesc.usage & resource_usage::unordered_access) == resource_usage::undefined)
        return { 0 };
    const format nf = NormalizeColorViewFormat(tdesc.texture.format);
    if (nf != format::r10g10b10a2_unorm && nf != format::r16g16b16a16_float)
        return { 0 };
    auto it = g_gpu.target_uav_cache.find(target_res.handle);
    if (it != g_gpu.target_uav_cache.end())
        return it->second;
    if (g_gpu.target_uav_cache.size() >= 32) {
        for (auto &kv : g_gpu.target_uav_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, true);
        }
        g_gpu.target_uav_cache.clear();
    }
    resource_view uav{ 0 };
    if (!dev->create_resource_view(target_res, resource_usage::unordered_access, resource_view_desc(nf), &uav))
        return { 0 };
    g_gpu.target_uav_cache[target_res.handle] = uav;
    return uav;
}

resource_view GetOrCreateTargetSrvLocked(device *dev, resource target_res, const resource_desc &tdesc, bool is_swapchain_bb) {
    if (!dev || !target_res.handle) return { 0 };
    if (is_swapchain_bb && !g_gpu.bb_supports_srv.load(std::memory_order_acquire))
        return { 0 };
    if ((tdesc.usage & resource_usage::shader_resource) == resource_usage::undefined)
        return { 0 };
    if (!g_gpu.is_d3d12) {
        auto *tex11 = reinterpret_cast<ID3D11Texture2D *>(target_res.handle);
        D3D11_TEXTURE2D_DESC d11 = {};
        if (tex11) tex11->GetDesc(&d11);
        if ((d11.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0)
            return { 0 };
    }
    auto it = g_gpu.target_srv_cache.find(target_res.handle);
    if (it != g_gpu.target_srv_cache.end())
        return it->second;
    if (g_gpu.target_srv_cache.size() >= 32) {
        for (auto &kv : g_gpu.target_srv_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, true);
        }
        g_gpu.target_srv_cache.clear();
    }
    const format nf = NormalizeColorViewFormat(tdesc.texture.format);
    resource_view srv{ 0 };
    if (!dev->create_resource_view(target_res, resource_usage::shader_resource, resource_view_desc(nf), &srv))
        return { 0 };
    g_gpu.target_srv_cache[target_res.handle] = srv;
    return srv;
}

void DestroyStage(device *dev, StageGpu &st) {
    if (!dev) return;
    if (st.pipe.handle) { dev->destroy_pipeline(st.pipe); st.pipe = { 0 }; }
    if (st.layout.handle) { dev->destroy_pipeline_layout(st.layout); st.layout = { 0 }; }
}

bool CreateStage(device *dev, uint32_t srv_count, uint32_t uav_count, const fo32_shaders::ShaderBlob &blob,
                 bool is_d3d12, const char *name, StageGpu &out_st) {
    DestroyStage(dev, out_st);

    constant_range c_range = {};
    c_range.binding = 0;
    c_range.dx_register_index = 0;
    c_range.dx_register_space = 0;
    c_range.count = static_cast<uint32_t>(sizeof(AddonCB) / sizeof(uint32_t));
    c_range.visibility = shader_stage::compute;

    descriptor_range srv_range = {};
    srv_range.binding = 0;
    srv_range.dx_register_index = 0;
    srv_range.dx_register_space = 0;
    srv_range.count = srv_count;
    srv_range.array_size = 1;
    srv_range.type = descriptor_type::texture_shader_resource_view;
    srv_range.visibility = shader_stage::compute;

    descriptor_range uav_range = {};
    uav_range.binding = 0;
    uav_range.dx_register_index = 0;
    uav_range.dx_register_space = 0;
    uav_range.count = uav_count;
    uav_range.array_size = 1;
    uav_range.type = descriptor_type::texture_unordered_access_view;
    uav_range.visibility = shader_stage::compute;

    descriptor_range smp_range = {};
    smp_range.binding = 0;
    smp_range.dx_register_index = 0;
    smp_range.dx_register_space = 0;
    smp_range.count = 2;
    smp_range.array_size = 1;
    smp_range.type = descriptor_type::sampler;
    smp_range.visibility = shader_stage::compute;

    pipeline_layout_param params[4] = {
        pipeline_layout_param(c_range),
        pipeline_layout_param(srv_range),
        pipeline_layout_param(uav_range),
        pipeline_layout_param(smp_range),
    };

    if (!dev->create_pipeline_layout(4, params, &out_st.layout)) {
        reshade::log::message(reshade::log::level::error,
            (std::string("FO32U2P_EOTF_PreFG: create_pipeline_layout failed for ") + name).c_str());
        return false;
    }

    shader_desc cs_desc = {};
    cs_desc.code = is_d3d12 ? blob.dxil : blob.dxbc;
    cs_desc.code_size = is_d3d12 ? blob.dxil_size : blob.dxbc_size;

    pipeline_subobject subobj = {};
    subobj.type = pipeline_subobject_type::compute_shader;
    subobj.count = 1;
    subobj.data = &cs_desc;

    if (!dev->create_pipeline(out_st.layout, 1, &subobj, &out_st.pipe)) {
        reshade::log::message(reshade::log::level::error,
            (std::string("FO32U2P_EOTF_PreFG: create_pipeline failed for ") + name).c_str());
        DestroyStage(dev, out_st);
        return false;
    }
    return true;
}

void DestroyResolutionTexturesLocked(device *dev, bool defer_d3d12 = true) {
    DestroyTargetSrvCacheLocked(dev, defer_d3d12);
    RetireTexLocked(dev, g_gpu.io.src[0], defer_d3d12);
    RetireTexLocked(dev, g_gpu.io.src[1], defer_d3d12);
    RetireTexLocked(dev, g_gpu.io.out_boost, defer_d3d12);
    g_gpu.io.width = 0;
    g_gpu.io.height = 0;
    g_gpu.io.fmt = format::unknown;
    g_gpu.io.last_captured_slot = -1;
    g_gpu.io.next_capture_slot = 0;
    g_gpu.io.slot_fence_val[0] = 0;
    g_gpu.io.slot_fence_val[1] = 0;
    g_gpu.io.slot_valid[0] = false;
    g_gpu.io.slot_valid[1] = false;

    RetireTexLocked(dev, g_gpu.tex_row_hist_count, defer_d3d12);
    RetireTexLocked(dev, g_gpu.tex_row_hist_offset10, defer_d3d12);
    RetireTexLocked(dev, g_gpu.tex_row_hist_max_nits, defer_d3d12);
    RetireTexLocked(dev, g_gpu.tex_row_meta, defer_d3d12);
    RetireTexLocked(dev, g_gpu.tex_hlpq_a, defer_d3d12);
    RetireTexLocked(dev, g_gpu.tex_hlpq_b, defer_d3d12);
    g_gpu.res_w = 0;
    g_gpu.res_h = 0;
}

void DestroyPersistentTexturesLocked(device *dev) {
    DestroyTex(dev, g_gpu.tex_apl);
    DestroyTex(dev, g_gpu.tex_boost_params);
    DestroyTex(dev, g_gpu.tex_apl_instant);
    DestroyTex(dev, g_gpu.tex_apl_prev);
    DestroyTex(dev, g_gpu.tex_fast_pq_nits);
    DestroyTex(dev, g_gpu.tex_pq_frame_nits);
    DestroyTex(dev, g_gpu.tex_pq_frame_boost);
    DestroyTex(dev, g_gpu.tex_apl_clock);
    DestroyTex(dev, g_gpu.tex_neural_prev);
    DestroyTex(dev, g_gpu.tex_neural_clock);
    DestroyTex(dev, g_gpu.tex_neural_state);
    g_gpu.persistent_ready = false;
}

void DestroyAllGpuLocked(device *dev) {
    if (!dev) return;
    ScopedAddonDispatch guard;

    // Drain GPU work BEFORE destroying active resolution, persistent, or retired resources.
    if (command_queue *q = g_queue.load(std::memory_order_acquire)) {
        if (q->get_device() == dev) {
            q->wait_idle();
            g_queue.compare_exchange_strong(q, nullptr, std::memory_order_acq_rel);
        }
    }
    if (g_gpu.is_d3d12 && g_gpu.copy_fence.handle && g_gpu.next_fence_val > 0) {
        if (dev->get_completed_fence_value(g_gpu.copy_fence) < g_gpu.next_fence_val)
            dev->wait(g_gpu.copy_fence, g_gpu.next_fence_val, 500000000ull);
    }

    FlushAllRetiredGpuObjectsLocked(dev);
    DestroyResolutionTexturesLocked(dev, false);
    DestroyPersistentTexturesLocked(dev);

    if (g_gpu.ts_readback.handle) { dev->destroy_resource(g_gpu.ts_readback); g_gpu.ts_readback = { 0 }; }
    if (g_gpu.ts_heap.handle) { dev->destroy_query_heap(g_gpu.ts_heap); g_gpu.ts_heap = { 0 }; }
    std::memset(g_gpu.ts_fence_val, 0, sizeof(g_gpu.ts_fence_val));
    std::memset(g_gpu.ts_in_flight, 0, sizeof(g_gpu.ts_in_flight));
    g_gpu.ts_next_slot = 0;
    g_gpu.last_imm_ts_slot = -1;

    if (g_gpu.copy_fence.handle) { dev->destroy_fence(g_gpu.copy_fence); g_gpu.copy_fence = { 0 }; }
    g_gpu.next_fence_val = 0;
    g_gpu.bb_supports_srv.store(false, std::memory_order_release);
    g_gpu.bb_supports_uav.store(false, std::memory_order_release);
    g_gpu.d3d12_typed_uav_load = false;
    g_gpu.boost_count_win.store(0, std::memory_order_release);
    g_gpu.present_count_win.store(0, std::memory_order_release);
    g_gpu.ui_boosts_per_sec.store(0.0f, std::memory_order_release);
    g_gpu.ui_presents_per_sec.store(0.0f, std::memory_order_release);
    g_gpu.ui_gpu_pass_ms.store(-1.0f, std::memory_order_release);
    g_gpu.rate_window_start_ms = 0;

    DestroyStage(dev, g_gpu.st_setup);
    DestroyStage(dev, g_gpu.st_build);
    DestroyStage(dev, g_gpu.st_solve);
    DestroyStage(dev, g_gpu.st_hl_h);
    DestroyStage(dev, g_gpu.st_hl_v);
    DestroyStage(dev, g_gpu.st_main);
    DestroyStage(dev, g_gpu.st_main_inplace);
    DestroyStage(dev, g_gpu.st_inv_shot);

    if (g_gpu.smp_point.handle)  { dev->destroy_sampler(g_gpu.smp_point);  g_gpu.smp_point = { 0 }; }
    if (g_gpu.smp_linear.handle) { dev->destroy_sampler(g_gpu.smp_linear); g_gpu.smp_linear = { 0 }; }

    g_gpu.initialized = false;
    g_gpu.init_failed = false;
    g_gpu.dev = nullptr;
}

bool EnsurePipelinesLocked(device *dev) {
    if (g_gpu.initialized && g_gpu.dev == dev) return true;
    if (g_gpu.init_failed && g_gpu.dev == dev) return false;
    if (g_gpu.dev && g_gpu.dev != dev)
        DestroyAllGpuLocked(g_gpu.dev);

    const device_api api = dev->get_api();
    if (api != device_api::d3d12 && api != device_api::d3d11) {
        g_gpu.init_failed = true;
        g_gpu.dev = dev;
        g_gpu.status_note = "Unsupported graphics API (requires DX11 or DX12)";
        return false;
    }

    const bool is_d3d12 = (api == device_api::d3d12);
    g_gpu.is_d3d12 = is_d3d12;
    g_gpu.d3d12_typed_uav_load = is_d3d12 && CheckD3D12TypedUavLoadSupport(dev);
    g_gpu.dev = dev;

    sampler_desc pt_desc(filter_mode::min_mag_mip_point, texture_address_mode::clamp,
                         texture_address_mode::clamp, texture_address_mode::clamp);
    sampler_desc ln_desc(filter_mode::min_mag_linear_mip_point, texture_address_mode::clamp,
                         texture_address_mode::clamp, texture_address_mode::clamp);
    if (!dev->create_sampler(pt_desc, &g_gpu.smp_point) ||
        !dev->create_sampler(ln_desc, &g_gpu.smp_linear)) {
        DestroyAllGpuLocked(dev);
        g_gpu.init_failed = true;
        g_gpu.dev = dev;
        return false;
    }

    if (!dev->create_fence(0, fence_flags::none, &g_gpu.copy_fence)) {
        DestroyAllGpuLocked(dev);
        g_gpu.init_failed = true;
        g_gpu.dev = dev;
        return false;
    }

    if (!CreateStage(dev, 2, 7, fo32_shaders::kSetupBlob, is_d3d12, "CS_SetupAndClear", g_gpu.st_setup) ||
        !CreateStage(dev, 3, 4, fo32_shaders::kBuildBlob, is_d3d12, "CS_BuildRowHistogram", g_gpu.st_build) ||
        !CreateStage(dev, 8, 8, fo32_shaders::kSolveBlob, is_d3d12, "CS_SolveSmoothAndBuildLUT", g_gpu.st_solve) ||
        !CreateStage(dev, 3, 1, fo32_shaders::kHlHBlob,   is_d3d12, "CS_HL_ExtractAndBilateralH", g_gpu.st_hl_h) ||
        !CreateStage(dev, 2, 1, fo32_shaders::kHlVBlob,     is_d3d12, "CS_HL_BilateralV", g_gpu.st_hl_v) ||
        !CreateStage(dev, 8, 1, fo32_shaders::kMainBlob,    is_d3d12, "CS_MainBoost", g_gpu.st_main) ||
        !CreateStage(dev, 4, 1, fo32_shaders::kInvShotBlob, is_d3d12, "CS_InverseBoostForScreenshot", g_gpu.st_inv_shot)) {
        DestroyAllGpuLocked(dev);
        g_gpu.init_failed = true;
        g_gpu.dev = dev;
        g_gpu.status_note = "Compute shader creation failed";
        return false;
    }

    if (is_d3d12 && g_gpu.d3d12_typed_uav_load) {
        // Optional zero-copy in-place UAV main pass (gracefully falls back to st_main + copy if unavailable)
        if (!CreateStage(dev, 7, 1, fo32_shaders::kMainInPlaceBlob, true, "CS_MainBoostInPlace", g_gpu.st_main_inplace))
            g_gpu.d3d12_typed_uav_load = false;
    }

    if (is_d3d12 && dev->check_capability(device_caps::copy_query_heap_results)) {
        query_heap qh{ 0 };
        if (dev->create_query_heap(query_type::timestamp, GpuState::kTsSlots * 2u, &qh)) {
            resource rb{ 0 };
            resource_desc rbd(static_cast<uint64_t>(GpuState::kTsSlots) * 2ull * sizeof(uint64_t),
                              memory_heap::readback, resource_usage::copy_dest);
            if (dev->create_resource(rbd, nullptr, resource_usage::copy_dest, &rb)) {
                g_gpu.ts_heap = qh;
                g_gpu.ts_readback = rb;
                dev->set_resource_name(g_gpu.ts_readback, "FO32_TsReadback");
            } else {
                dev->destroy_query_heap(qh);
            }
        }
    }

    g_gpu.initialized = true;
    g_gpu.init_failed = false;
    return true;
}

bool EnsurePersistentTexturesLocked(device *dev) {
    if (g_gpu.persistent_ready) return true;
    constexpr auto rw_usage = resource_usage::shader_resource | resource_usage::unordered_access;
    constexpr auto init_uav = resource_usage::unordered_access;

    const bool ok =
        CreateTex(dev, 2,    1,  format::r32g32b32a32_float, rw_usage, init_uav, true, true, g_gpu.tex_apl,            "FO32_APL") &&
        CreateTex(dev, 5,    1,  format::r32g32b32a32_float, rw_usage, init_uav, true, true, g_gpu.tex_boost_params,   "FO32_BoostParams") &&
        CreateTex(dev, 1,    1,  format::r32g32b32a32_float, rw_usage, init_uav, true, true, g_gpu.tex_apl_instant,    "FO32_APLInstant") &&
        CreateTex(dev, 2,    1,  format::r32g32b32a32_float, rw_usage, init_uav, true, true, g_gpu.tex_apl_prev,       "FO32_APLPrev") &&
        CreateTex(dev, 129,  1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_fast_pq_nits,   "FO32_FastPQNits") &&
        CreateTex(dev, 1024, 1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_pq_frame_nits,  "FO32_PQFrameNits") &&
        CreateTex(dev, 1024, 1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_pq_frame_boost, "FO32_PQFrameBoost") &&
        CreateTex(dev, 5,    1,  format::r32_sint,           rw_usage, init_uav, true, true, g_gpu.tex_apl_clock,      "FO32_APLClock") &&
        CreateTex(dev, 16,   16, format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_neural_prev,    "FO32_NeuralPrev") &&
        CreateTex(dev, 3,    1,  format::r32_sint,           rw_usage, init_uav, true, true, g_gpu.tex_neural_clock,   "FO32_NeuralClock") &&
        CreateTex(dev, 4,    1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_neural_state,   "FO32_NeuralState");

    if (!ok) {
        DestroyPersistentTexturesLocked(dev);
        return false;
    }
    g_gpu.persistent_ready = true;
    return true;
}

bool EnsureResolutionTexturesLocked(device *dev, uint32_t w, uint32_t h, format fmt) {
    const format norm_fmt = NormalizeColorViewFormat(fmt);
    if (w == 0 || h == 0 || norm_fmt == format::unknown) return false;

    if (g_gpu.res_w != w || g_gpu.res_h != h) {
        RetireTexLocked(dev, g_gpu.tex_row_hist_count, true);
        RetireTexLocked(dev, g_gpu.tex_row_hist_offset10, true);
        RetireTexLocked(dev, g_gpu.tex_row_hist_max_nits, true);
        RetireTexLocked(dev, g_gpu.tex_row_meta, true);
        RetireTexLocked(dev, g_gpu.tex_hlpq_a, true);
        RetireTexLocked(dev, g_gpu.tex_hlpq_b, true);

        const uint32_t tile_y = (h + 31u) / 32u;
        const uint32_t row_tex_h = tile_y * 16u;
        const uint32_t half_w = (w + 1u) / 2u;
        const uint32_t half_h = (h + 1u) / 2u;
        constexpr auto rw_usage = resource_usage::shader_resource | resource_usage::unordered_access;
        constexpr auto init_uav = resource_usage::unordered_access;

        const bool ok =
            CreateTex(dev, 17, row_tex_h, format::r32_sint,  rw_usage, init_uav, true, true, g_gpu.tex_row_hist_count,    "FO32_RowHistCount") &&
            CreateTex(dev, 16, row_tex_h, format::r32_sint,  rw_usage, init_uav, true, true, g_gpu.tex_row_hist_offset10, "FO32_RowHistOffset10") &&
            CreateTex(dev, 16, row_tex_h, format::r32_sint,  rw_usage, init_uav, true, true, g_gpu.tex_row_hist_max_nits, "FO32_RowHistMaxNits") &&
            CreateTex(dev, 1,  tile_y,    format::r32_sint,  rw_usage, init_uav, true, true, g_gpu.tex_row_meta,          "FO32_RowMeta") &&
            CreateTex(dev, half_w, half_h, format::r16_float, rw_usage, init_uav, true, true, g_gpu.tex_hlpq_a,           "FO32_HLPQ_A") &&
            CreateTex(dev, half_w, half_h, format::r16_float, rw_usage, init_uav, true, true, g_gpu.tex_hlpq_b,           "FO32_HLPQ_B");

        if (!ok) {
            DestroyResolutionTexturesLocked(dev, true);
            return false;
        }
        g_gpu.res_w = w;
        g_gpu.res_h = h;
    }

    if (g_gpu.io.width != w || g_gpu.io.height != h || g_gpu.io.fmt != norm_fmt ||
        !g_gpu.io.src[0].valid() || !g_gpu.io.src[1].valid() || !g_gpu.io.out_boost.valid()) {
        DestroyTargetSrvCacheLocked(dev, true);
        RetireTexLocked(dev, g_gpu.io.src[0], true);
        RetireTexLocked(dev, g_gpu.io.src[1], true);
        RetireTexLocked(dev, g_gpu.io.out_boost, true);

        for (int s = 0; s < 2; ++s) {
            if (!CreateTex(dev, w, h, norm_fmt,
                           resource_usage::shader_resource | resource_usage::copy_dest | resource_usage::copy_source,
                           resource_usage::shader_resource, true, false, g_gpu.io.src[s],
                           s == 0 ? "FO32_IoSrc0" : "FO32_IoSrc1")) {
                DestroyResolutionTexturesLocked(dev, true);
                return false;
            }
        }
        if (!CreateTex(dev, w, h, norm_fmt,
                       resource_usage::unordered_access | resource_usage::copy_source,
                       resource_usage::unordered_access, false, true, g_gpu.io.out_boost, "FO32_OutBoost")) {
            DestroyResolutionTexturesLocked(dev, true);
            return false;
        }
        g_gpu.io.width = w;
        g_gpu.io.height = h;
        g_gpu.io.fmt = norm_fmt;
        g_gpu.io.last_captured_slot = -1;
        g_gpu.io.next_capture_slot = 0;
        g_gpu.io.slot_fence_val[0] = 0;
        g_gpu.io.slot_fence_val[1] = 0;
        g_gpu.io.slot_valid[0] = false;
        g_gpu.io.slot_valid[1] = false;
    }

    return true;
}

// ============================================================================
// 5. DX12 Command-List State Tracking + Native Frame Pre-FG Detector (Fix #2)
// ============================================================================

struct TrackedConst {
    uint32_t param = 0;
    uint32_t first = 0;
    uint32_t count = 0;
    std::array<uint32_t, 64> values{};
};

struct TrackedRootDesc {
    uint32_t        param = 0;
    descriptor_type type  = descriptor_type::constant_buffer;
    buffer_range    range{};
    resource_view   view{ 0 };
};

static constexpr uint32_t kMaxTrackedTables    = 64;
static constexpr uint32_t kMaxTrackedRootDescs = 16;

struct __declspec(uuid("B4F03206-7E3A-4C9E-9A1B-3C8F0D2E1001")) CmdTrack {
    bool tracked_from_reset = false;
    uint8_t cl_direct_state = 0; // 0=unknown, 1=non-direct, 2=direct (immutable per D3D12 command list)
    pipeline_layout gfx_root_layout{ 0 };
    pipeline_layout comp_root_layout{ 0 };
    uint64_t gfx_table_mask  = 0;
    uint64_t comp_table_mask = 0;
    std::array<descriptor_table, kMaxTrackedTables> gfx_tables{};
    std::array<descriptor_table, kMaxTrackedTables> comp_tables{};
    std::array<TrackedConst, 8> gfx_consts{};
    std::array<TrackedConst, 8> comp_consts{};
    uint32_t gfx_const_count  = 0;
    uint32_t comp_const_count = 0;
    std::array<TrackedRootDesc, kMaxTrackedRootDescs> gfx_root_descs{};
    std::array<TrackedRootDesc, kMaxTrackedRootDescs> comp_root_descs{};
    uint32_t gfx_root_desc_count  = 0;
    uint32_t comp_root_desc_count = 0;

    descriptor_table last_view_table{ 0 };
    uint64_t         view_heap_handle  = 0;
    uint64_t         view_heap_gpu_beg = 0;
    uint64_t         view_heap_gpu_end = 0;

    descriptor_table last_sampler_table{ 0 };
    uint64_t         sampler_heap_handle  = 0;
    uint64_t         sampler_heap_gpu_beg = 0;
    uint64_t         sampler_heap_gpu_end = 0;

    pipeline gfx_pipeline{ 0 };
    pipeline comp_pipeline{ 0 };
    pipeline rt_pipeline{ 0 };
    pipeline_stage last_bound_stage = static_cast<pipeline_stage>(0);
    static constexpr uint32_t kLocalCacheSlots = 8;
    std::array<uint64_t, kLocalCacheSlots> pipe_cache_key{};
    std::array<uint8_t, kLocalCacheSlots>  pipe_cache_is_comp{};
    uint64_t pipe_cache_epoch = 0;
    std::array<uint64_t, kLocalCacheSlots> view_cache_key{};
    std::array<uint64_t, kLocalCacheSlots> view_cache_res{};
    std::array<uint8_t, kLocalCacheSlots>  view_cache_hdr{};
    uint64_t view_cache_epoch = 0;

    std::array<resource_view, 8> curr_rtvs{};
    std::array<uint64_t, 8>      curr_rtv_res{};
    uint32_t      curr_rtv_count = 0;
    resource_view curr_dsv{ 0 };
    uint64_t      curr_dsv_res = 0;

    // Mid-frame vs end-of-frame tracking on this command list (lock-free fixed arrays)
    std::array<uint64_t, 8> written_fullres{};
    uint32_t written_fullres_count = 0;
    std::array<uint64_t, 8> rtv_written_fullres{};
    uint32_t rtv_written_fullres_count = 0;
    std::array<uint64_t, 8> transitioned_fullres{};
    uint32_t transitioned_fullres_count = 0;
    int pending_src_slot = -1;
    int pending_ts_slot  = -1;

    void ClearDescriptorHeaps() {
        last_view_table      = { 0 };
        view_heap_handle     = 0;
        view_heap_gpu_beg    = 0;
        view_heap_gpu_end    = 0;
        last_sampler_table   = { 0 };
        sampler_heap_handle  = 0;
        sampler_heap_gpu_beg = 0;
        sampler_heap_gpu_end = 0;
    }

    void Reset(bool active_now = true) {
        tracked_from_reset = active_now;
        gfx_root_layout  = { 0 };
        comp_root_layout = { 0 };
        gfx_table_mask   = 0;
        comp_table_mask  = 0;
        gfx_const_count  = 0;
        comp_const_count = 0;
        gfx_root_desc_count  = 0;
        comp_root_desc_count = 0;
        ClearDescriptorHeaps();
        gfx_pipeline  = { 0 };
        comp_pipeline = { 0 };
        rt_pipeline   = { 0 };
        last_bound_stage = static_cast<pipeline_stage>(0);
        pipe_cache_epoch = 0;
        view_cache_epoch = 0;
        curr_rtv_count = 0;
        curr_dsv = { 0 };
        curr_dsv_res = 0;
        written_fullres_count = 0;
        rtv_written_fullres_count = 0;
        transitioned_fullres_count = 0;
        pending_src_slot = -1;
        pending_ts_slot  = -1;
    }

    void MarkWritten(uint64_t res_handle) {
        if (res_handle == 0) return;
        for (uint32_t i = 0; i < written_fullres_count; ++i)
            if (written_fullres[i] == res_handle) return;
        if (written_fullres_count < static_cast<uint32_t>(written_fullres.size()))
            written_fullres[written_fullres_count++] = res_handle;
    }

    bool WasWritten(uint64_t res_handle) const {
        for (uint32_t i = 0; i < written_fullres_count; ++i)
            if (written_fullres[i] == res_handle) return true;
        return false;
    }

    void MarkRtvWritten(uint64_t res_handle) {
        if (res_handle == 0) return;
        for (uint32_t i = 0; i < rtv_written_fullres_count; ++i)
            if (rtv_written_fullres[i] == res_handle) return;
        if (rtv_written_fullres_count < static_cast<uint32_t>(rtv_written_fullres.size()))
            rtv_written_fullres[rtv_written_fullres_count++] = res_handle;
    }

    bool WasRtvWritten(uint64_t res_handle) const {
        for (uint32_t i = 0; i < rtv_written_fullres_count; ++i)
            if (rtv_written_fullres[i] == res_handle) return true;
        return false;
    }

    void MarkTransitioned(uint64_t res_handle) {
        if (res_handle == 0) return;
        for (uint32_t i = 0; i < transitioned_fullres_count; ++i)
            if (transitioned_fullres[i] == res_handle) return;
        if (transitioned_fullres_count < static_cast<uint32_t>(transitioned_fullres.size()))
            transitioned_fullres[transitioned_fullres_count++] = res_handle;
    }
};

inline bool TrackingActive() {
    return !t_in_addon_dispatch &&
           g_hook_timing_fast.load(std::memory_order_acquire) == 0 &&
           g_addon_active_fast.load(std::memory_order_acquire);
}

std::shared_mutex g_res_mutex;
struct FullResInfo {
    uint32_t width  = 0;
    uint32_t height = 0;
    format   fmt    = format::unknown;
};
struct CachedViewInfo {
    uint64_t res = 0;
    bool     is_hdr_2d = false;
};
std::unordered_map<uint64_t, FullResInfo>    g_fullres_resources;
std::unordered_map<uint64_t, CachedViewInfo> g_rtv_to_res;
std::unordered_set<uint64_t>                 g_swapchain_backbuffers;
std::atomic<uint64_t>                        g_view_cache_epoch{ 1 };

std::shared_mutex            g_pipe_mutex;
std::unordered_set<uint64_t> g_compute_pipelines;
std::atomic<uint64_t>        g_pipe_cache_epoch{ 1 };

bool IsD3D12ComputePipeline(uint64_t pipe_handle) {
    if (!pipe_handle) return false;
    std::shared_lock<std::shared_mutex> lock(g_pipe_mutex);
    return g_compute_pipelines.find(pipe_handle) != g_compute_pipelines.end();
}

// Pre-FG proxy-ring detector state (guarded by g_det.mutex)
struct CandidateScore {
    uint64_t last_frame      = 0;
    int      clean_eofs      = 0;
    format   norm_fmt        = format::unknown;
    bool     exact_bbf_match = false;
    bool     seen_rtv_write  = false;
};

struct DerivedReplayTarget {
    resource       res{ 0 };
    resource_usage state = resource_usage::copy_dest;
    resource_usage first_barrier_state = resource_usage::undefined;
    uint16_t       barrier_count = 0;
    uint64_t       snapshot_key = 0;
    bool           full_copy = false;
    uint8_t        prune_reason = 0; // 0=none, 1=consumed_before_handoff, 2=mid_pass_ui_scratch
};

struct HudlessLeafDiag {
    uint64_t       res = 0;
    uint64_t       snap = 0;
    uint32_t       fmt = 0;
    uint32_t       usage = 0;
    uint32_t       state = 0;
    uint32_t       first_state = 0;
    uint16_t       barriers = 0;
    uint8_t        full_copy = 0;
    uint8_t        uav_cap = 0;
    uint8_t        srv_cap = 0;
    uint8_t        path = 0; // 0=skip, 1=uav, 2=srv_out, 3=copy_in, 4=dma
};

struct HudlessReplayStats {
    uint32_t uav_dispatches = 0;
    uint32_t srv_out_dispatches = 0;
    uint32_t copy_in_dispatches = 0;
    uint32_t dma_copies = 0;
    uint32_t bilateral_runs = 0;
    uint32_t pruned_consumed = 0;
    bool     main_used_uav = false;
    uint32_t leaf_count = 0;
    HudlessLeafDiag leaves[8]{};
};

struct ProxyDetectorState {
    static constexpr size_t kMaxProxyRingBuffers = 8;
    static constexpr size_t kMaxFastDerived = 8;
    static constexpr size_t kMaxFastBoosted = 16;

    struct DerivedCopyTarget {
        uint64_t       res = 0;
        command_list  *recorded_cmd = nullptr;
        resource_usage last_state = resource_usage::copy_dest;
        resource_usage first_barrier_state = resource_usage::undefined;
        bool           state_from_barrier = false;
        bool           is_leaf = true;
        bool           boosted_this_frame = false;
        bool           seen_read_state = false;
        bool           consumed_or_overwritten = false;
        uint16_t       barrier_count = 0;
        uint32_t       read_handoff_idx = 0;
        uint32_t       read_write_epoch = 0;
        uint64_t       snapshot_key = 0;
        bool           full_copy = false;
    };

    std::mutex mutex;
    uint64_t frame_id    = 1;
    uint64_t present_seq = 1;
    std::unordered_map<uint64_t, CandidateScore> candidates;
    std::unordered_set<uint64_t> transitioned_this_frame;
    std::unordered_set<uint64_t> executed_transitions_this_frame;
    std::unordered_set<uint64_t> disqualified_this_frame;
    std::unordered_set<uint64_t> known_midframe_resources;
    std::unordered_set<uint64_t> locked_ring;
    format locked_ring_fmt     = format::unknown;
    bool   locked_ring_rtv_only = false;
    bool   seen_execute_cmd_list = false;
    // Per-resource boost taint (res_handle -> present_seq when boosted/copied-from-boosted).
    // Prevents Streamline 2x/3x/4x FG staging copies or extra non-RTV handoffs from double-boosting
    // native frames across generated-frame OnPresent ticks.
    std::unordered_map<uint64_t, uint64_t> boosted_resources;
    std::atomic<bool> has_boosted_resources{ false };
    std::atomic<uint32_t> boosted_seq{ 0 };
    std::atomic<uint32_t> boosted_count_fast{ 0 };
    std::atomic<bool>     boosted_fast_overflow{ false };
    std::array<std::atomic<uint64_t>, kMaxFastBoosted> boosted_handles_fast{};
    std::atomic<bool> has_transitioned_this_frame{ false };
    std::atomic<bool> has_executed_transitions{ false };
    bool boosted_this_native_frame = false;
    int  presents_without_prefg    = 0;
    bool allow_standard_fallback   = false;

    // Multi-handoff per-native-frame tracking (e.g. UE4 + DLSS-FG reuses the same proxy buffer R
    // across Pre-HUD RTV->SRV, Post-UI RTV->SRV, and Post-UI UAV->SRV). Auto-learns N in [1..4]
    // so Automatic (Before Frame Gen) boosts on the final Post-UI handoff and replays the solved
    // boost LUT onto Streamline's captured HUDLess copies for zero-flicker luminance parity.
    uint64_t active_native_ring_res = 0;
    std::atomic<uint64_t> active_native_ring_res_fast{ 0 };
    std::atomic<uint32_t> active_native_write_epoch{ 0 };
    uint32_t active_native_handoff_idx = 0;
    uint64_t active_native_last_frame_id = 0;
    uint64_t active_native_last_ms = 0;
    bool     active_native_boosted = false;
    uint32_t learned_handoffs_per_frame = 1;
    uint32_t stable_lower_handoff_frames = 0;
    uint32_t stable_higher_handoff_frames = 0;
    bool     has_demoted_handoffs = false;
    std::unordered_map<uint64_t, std::vector<DerivedCopyTarget>> pending_derived_copies;
    std::unordered_map<uint64_t, uint64_t> derived_to_root;
    std::atomic<bool> has_derived_copies{ false };
    std::atomic<uint32_t> derived_seq{ 0 };
    std::atomic<uint32_t> derived_count_fast{ 0 };
    std::atomic<bool>     derived_fast_overflow{ false };
    std::array<std::atomic<uint64_t>, kMaxFastDerived> derived_handles_fast{};

    void RefreshBoostedFastLocked() {
        boosted_seq.fetch_add(1, std::memory_order_release);
        uint32_t n = 0;
        bool overflow = false;
        for (const auto &kv : boosted_resources) {
            if (n < kMaxFastBoosted) {
                boosted_handles_fast[n++].store(kv.first, std::memory_order_relaxed);
            } else {
                overflow = true;
                break;
            }
        }
        boosted_fast_overflow.store(overflow, std::memory_order_relaxed);
        boosted_count_fast.store(n, std::memory_order_relaxed);
        has_boosted_resources.store(!boosted_resources.empty(), std::memory_order_relaxed);
        boosted_seq.fetch_add(1, std::memory_order_release);
    }

    void RefreshDerivedFastLocked() {
        derived_seq.fetch_add(1, std::memory_order_release);
        uint32_t n = 0;
        bool overflow = false;
        for (const auto &kv : derived_to_root) {
            if (n < kMaxFastDerived) {
                derived_handles_fast[n++].store(kv.first, std::memory_order_relaxed);
            } else {
                overflow = true;
                break;
            }
        }
        derived_fast_overflow.store(overflow, std::memory_order_relaxed);
        derived_count_fast.store(n, std::memory_order_relaxed);
        has_derived_copies.store(!derived_to_root.empty(), std::memory_order_relaxed);
        derived_seq.fetch_add(1, std::memory_order_release);
    }

    void SetActiveNativeRingResLocked(uint64_t rh) {
        active_native_ring_res = rh;
        active_native_ring_res_fast.store(rh, std::memory_order_release);
        active_native_write_epoch.store(0, std::memory_order_release);
    }

    bool MayBeBoostedFast(uint64_t h) const {
        if (!h || !has_boosted_resources.load(std::memory_order_relaxed))
            return false;
        const uint32_t s1 = boosted_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0 || boosted_fast_overflow.load(std::memory_order_relaxed))
            return true;
        const uint32_t n = boosted_count_fast.load(std::memory_order_relaxed);
        bool found = false;
        for (uint32_t i = 0; i < n && i < kMaxFastBoosted; ++i) {
            if (boosted_handles_fast[i].load(std::memory_order_relaxed) == h) {
                found = true;
                break;
            }
        }
        const uint32_t s2 = boosted_seq.load(std::memory_order_acquire);
        return found || (s1 != s2);
    }

    bool MayBeDerivedFast(uint64_t h) const {
        if (!h || !has_derived_copies.load(std::memory_order_relaxed))
            return false;
        const uint32_t s1 = derived_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0 || derived_fast_overflow.load(std::memory_order_relaxed))
            return true;
        const uint32_t n = derived_count_fast.load(std::memory_order_relaxed);
        bool found = false;
        for (uint32_t i = 0; i < n && i < kMaxFastDerived; ++i) {
            if (derived_handles_fast[i].load(std::memory_order_relaxed) == h) {
                found = true;
                break;
            }
        }
        const uint32_t s2 = derived_seq.load(std::memory_order_acquire);
        return found || (s1 != s2);
    }
};

ProxyDetectorState g_det;

void ResetMultiHandoffLocked(bool keep_learned = false) {
    g_det.SetActiveNativeRingResLocked(0);
    g_det.active_native_handoff_idx = 0;
    g_det.active_native_last_frame_id = 0;
    g_det.active_native_last_ms = 0;
    g_det.active_native_boosted = false;
    if (!keep_learned) {
        g_det.learned_handoffs_per_frame = 1;
        g_det.stable_lower_handoff_frames = 0;
        g_det.stable_higher_handoff_frames = 0;
        g_det.has_demoted_handoffs = false;
    }
    g_det.pending_derived_copies.clear();
    g_det.derived_to_root.clear();
    g_det.RefreshDerivedFastLocked();
}

void DisqualifyEarlierLocked(uint64_t earlier, bool allow_permanent_midframe) {
    g_det.disqualified_this_frame.insert(earlier);
    const bool was_locked = (g_det.locked_ring.erase(earlier) > 0);
    if (allow_permanent_midframe && !was_locked)
        g_det.known_midframe_resources.insert(earlier);
    g_det.candidates.erase(earlier);
    if (was_locked) {
        if (g_det.locked_ring.empty()) {
            g_det.locked_ring_fmt = format::unknown;
            g_det.locked_ring_rtv_only = false;
            ResetMultiHandoffLocked(false);
        } else if (g_det.active_native_ring_res == earlier) {
            ResetMultiHandoffLocked(true);
        }
    }
}

void NoteFullResActivityLocked(uint64_t active_res) {
    if (active_res == 0) return;
    // Mandatory Fix #2 (scRGB Mid-Frame Async-Compute Guard):
    // Disqualify any earlier full-res transition in the same native frame before this RTV draw.
    for (auto it = g_det.transitioned_this_frame.begin(); it != g_det.transitioned_this_frame.end();) {
        if (*it != active_res) {
            DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
            it = g_det.transitioned_this_frame.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_det.executed_transitions_this_frame.begin(); it != g_det.executed_transitions_this_frame.end();) {
        if (*it != active_res && g_det.locked_ring.find(*it) == g_det.locked_ring.end()) {
            DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
            it = g_det.executed_transitions_this_frame.erase(it);
        } else {
            ++it;
        }
    }
}

void RecordFullResRtvDraw(CmdTrack *tr, uint64_t res_handle) {
    if (!res_handle || !TrackingActive()) return;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_swapchain_backbuffers.find(res_handle) != g_swapchain_backbuffers.end())
            return; // Ignore real DXGI swapchain backbuffers
        auto it = g_fullres_resources.find(res_handle);
        if (it == g_fullres_resources.end()) return;
        const uint32_t bw  = g_gpu.bb_width.load(std::memory_order_acquire);
        const uint32_t bh  = g_gpu.bb_height.load(std::memory_order_acquire);
        const format   bbf = NormalizeColorViewFormat(static_cast<format>(g_gpu.bb_format.load(std::memory_order_acquire)));
        if (bw == 0 || bh == 0 || bbf == format::unknown ||
            it->second.width != bw || it->second.height != bh ||
            !IsSwapchainHdrFormat(it->second.fmt))
            return;
    }
    const uint64_t active_ring = g_det.active_native_ring_res_fast.load(std::memory_order_relaxed);
    if (res_handle != active_ring && g_det.MayBeBoostedFast(res_handle)) {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        auto bit = g_det.boosted_resources.find(res_handle);
        if (bit != g_det.boosted_resources.end() &&
            res_handle != g_det.active_native_ring_res &&
            g_det.present_seq > bit->second) {
            g_det.boosted_resources.erase(bit);
            g_det.RefreshBoostedFastLocked();
        }
    }
    if (tr) {
        tr->MarkWritten(res_handle);
        tr->MarkRtvWritten(res_handle);
        if (tr->transitioned_fullres_count == 0)
            return;
        bool has_earlier = false;
        for (uint32_t i = 0; i < tr->transitioned_fullres_count; ++i) {
            if (tr->transitioned_fullres[i] != res_handle) {
                has_earlier = true;
                break;
            }
        }
        if (!has_earlier) return;
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        uint32_t write_idx = 0;
        for (uint32_t i = 0; i < tr->transitioned_fullres_count; ++i) {
            const uint64_t earlier = tr->transitioned_fullres[i];
            if (earlier != res_handle) {
                DisqualifyEarlierLocked(earlier, /*allow_permanent_midframe=*/true);
                g_det.transitioned_this_frame.erase(earlier);
                g_det.executed_transitions_this_frame.erase(earlier);
            } else {
                tr->transitioned_fullres[write_idx++] = earlier;
            }
        }
        tr->transitioned_fullres_count = write_idx;
        return;
    }

    if (!g_det.has_transitioned_this_frame.load(std::memory_order_relaxed) &&
        !g_det.has_executed_transitions.load(std::memory_order_relaxed))
        return;
    std::lock_guard<std::mutex> dlock(g_det.mutex);
    NoteFullResActivityLocked(res_handle);
}

inline bool IsFullSubresourceCopy(const subresource_box *src_box, const subresource_box *dst_box,
                                  uint32_t src_subresource, uint32_t dst_subresource,
                                  uint32_t w, uint32_t h) {
    if (src_subresource != 0u || dst_subresource != 0u || w == 0u || h == 0u)
        return false;
    if (src_box != nullptr) {
        if (src_box->left != 0u || src_box->top != 0u || src_box->front != 0u ||
            src_box->right != w || src_box->bottom != h ||
            (src_box->back != 0u && src_box->back != 1u))
            return false;
    }
    if (dst_box != nullptr) {
        if (dst_box->left != 0u || dst_box->top != 0u || dst_box->front != 0u)
            return false;
        if ((dst_box->right != 0u && dst_box->right != w) ||
            (dst_box->bottom != 0u && dst_box->bottom != h) ||
            (dst_box->back != 0u && dst_box->back != 1u))
            return false;
    }
    return true;
}

void RecordFullResCopyWrite(command_list *cmd, CmdTrack *tr, uint64_t source_handle, uint64_t dest_handle,
                            const subresource_box *src_box = nullptr, const subresource_box *dst_box = nullptr,
                            uint32_t src_subresource = 0u, uint32_t dst_subresource = 0u) {
    if (!dest_handle || !TrackingActive()) return;
    bool dest_fullres = false;
    uint32_t copy_bw = 0;
    uint32_t copy_bh = 0;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_swapchain_backbuffers.find(dest_handle) != g_swapchain_backbuffers.end())
            return;
        auto it = g_fullres_resources.find(dest_handle);
        if (it != g_fullres_resources.end()) {
            const uint32_t bw  = g_gpu.bb_width.load(std::memory_order_acquire);
            const uint32_t bh  = g_gpu.bb_height.load(std::memory_order_acquire);
            const format   bbf = NormalizeColorViewFormat(static_cast<format>(g_gpu.bb_format.load(std::memory_order_acquire)));
            dest_fullres = (bw != 0 && bh != 0 && bbf != format::unknown &&
                            it->second.width == bw && it->second.height == bh &&
                            IsSwapchainHdrFormat(it->second.fmt));
            copy_bw = bw;
            copy_bh = bh;
        }
    }
    if (!dest_fullres) return;
    if (dest_handle == g_det.active_native_ring_res_fast.load(std::memory_order_relaxed)) {
        g_det.active_native_write_epoch.fetch_add(1, std::memory_order_relaxed);
    }
    const bool is_full_copy = IsFullSubresourceCopy(src_box, dst_box, src_subresource, dst_subresource, copy_bw, copy_bh);

    if (source_handle != 0) {
        const bool may_taint = g_det.MayBeBoostedFast(source_handle);
        const bool may_derive =
            (source_handle == g_det.active_native_ring_res_fast.load(std::memory_order_relaxed)) ||
            g_det.MayBeDerivedFast(source_handle);
        if (may_taint || may_derive) {
            bool tainted = false;
            bool tracked_derived = false;
            uint64_t derived_root = 0;
            uint64_t diag_snap_key = 0;
            bool diag_copy_is_full = false;
            {
                std::lock_guard<std::mutex> dlock(g_det.mutex);
                if (g_det.boosted_resources.find(source_handle) != g_det.boosted_resources.end()) {
                    // Propagate boost taint to downstream staging/passthrough copy (e.g. Streamline DLSS-G)
                    // and remove only dest from candidates/locked_ring without resetting the rest of locked_ring.
                    g_det.boosted_resources[dest_handle] = g_det.present_seq;
                    g_det.RefreshBoostedFastLocked();
                    g_det.disqualified_this_frame.insert(dest_handle);
                    g_det.candidates.erase(dest_handle);
                    g_det.locked_ring.erase(dest_handle);
                    if (g_det.locked_ring.empty()) {
                        g_det.locked_ring_fmt = format::unknown;
                        g_det.locked_ring_rtv_only = false;
                        ResetMultiHandoffLocked(false);
                    }
                    tainted = true;
                } else if (!g_det.active_native_boosted && g_det.active_native_ring_res != 0 &&
                           g_det.learned_handoffs_per_frame >= 2u) {
                    uint64_t snap_key = 0;
                    bool copy_is_full = is_full_copy;
                    if (source_handle == g_det.active_native_ring_res) {
                        derived_root = source_handle;
                        snap_key = (static_cast<uint64_t>(g_det.active_native_handoff_idx) << 32) |
                                   static_cast<uint64_t>(g_det.active_native_write_epoch.load(std::memory_order_acquire));
                        if (snap_key == 0) snap_key = 1ull;
                    } else {
                        auto dit = g_det.derived_to_root.find(source_handle);
                        if (dit != g_det.derived_to_root.end() && dit->second == g_det.active_native_ring_res) {
                            derived_root = dit->second;
                            auto pit = g_det.pending_derived_copies.find(derived_root);
                            if (pit != g_det.pending_derived_copies.end()) {
                                for (const auto &st : pit->second) {
                                    if (st.res == source_handle) {
                                        snap_key = st.snapshot_key;
                                        copy_is_full = copy_is_full && st.full_copy;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    if (derived_root != 0 && dest_handle != derived_root) {
                        // Fresh unboosted pixels are overwriting dest_handle (e.g. persistent Streamline HUDLess staging):
                        // clear any prior-frame boost taint on dest_handle so downstream 2-hop copies (s_tmp -> hudless[pi])
                        // are tracked as unboosted HUDless leaves rather than skipped as stale tainted copies.
                        if (g_det.boosted_resources.erase(dest_handle) > 0)
                            g_det.RefreshBoostedFastLocked();
                        g_det.disqualified_this_frame.insert(dest_handle);
                        g_det.candidates.erase(dest_handle);
                        g_det.locked_ring.erase(dest_handle);
                        auto &vec = g_det.pending_derived_copies[derived_root];
                        if (source_handle != derived_root) {
                            for (auto &t : vec) {
                                if (t.res == source_handle)
                                    t.is_leaf = false;
                            }
                        }
                        bool updated = false;
                        for (auto &t : vec) {
                            if (t.res == dest_handle) {
                                t.recorded_cmd = cmd;
                                t.last_state = resource_usage::copy_dest;
                                t.first_barrier_state = resource_usage::undefined;
                                t.state_from_barrier = false;
                                t.is_leaf = true;
                                t.boosted_this_frame = false;
                                t.seen_read_state = false;
                                t.consumed_or_overwritten = false;
                                t.barrier_count = 0;
                                t.read_handoff_idx = 0;
                                t.read_write_epoch = 0;
                                t.snapshot_key = snap_key;
                                t.full_copy = copy_is_full;
                                updated = true;
                                break;
                            }
                        }
                        if (!updated && vec.size() < 8u) {
                            vec.push_back(ProxyDetectorState::DerivedCopyTarget{
                                dest_handle, cmd, resource_usage::copy_dest, resource_usage::undefined,
                                false, true, false, false, false, 0, 0, 0, snap_key, copy_is_full
                            });
                        }
                        g_det.derived_to_root[dest_handle] = derived_root;
                        g_det.RefreshDerivedFastLocked();
                        tracked_derived = true;
                        diag_snap_key = snap_key;
                        diag_copy_is_full = copy_is_full;
                    }
                }
            }
            if (tainted) {
                if (IsDiagLogActive()) {
                    char msg[192] = {};
                    std::snprintf(msg, sizeof(msg),
                        "FO32U2P_EOTF_PreFG [diag]: Copy taint propagated src=0x%llX -> dst=0x%llX (blocked double-boost)",
                        static_cast<unsigned long long>(source_handle),
                        static_cast<unsigned long long>(dest_handle));
                    reshade::log::message(reshade::log::level::info, msg);
                }
                return;
            }
            if (tracked_derived) {
                if (IsDiagLogActive()) {
                    char msg[224] = {};
                    std::snprintf(msg, sizeof(msg),
                        "FO32U2P_EOTF_PreFG [diag]: Tracked pre-final HUDless copy src=0x%llX -> dst=0x%llX (root=0x%llX full=%d snap=0x%llX)",
                        static_cast<unsigned long long>(source_handle),
                        static_cast<unsigned long long>(dest_handle),
                        static_cast<unsigned long long>(derived_root),
                        diag_copy_is_full ? 1 : 0,
                        static_cast<unsigned long long>(diag_snap_key));
                    reshade::log::message(reshade::log::level::info, msg);
                }
                return;
            }
        }
    }

    if (tr)
        tr->MarkWritten(dest_handle);
}

void OnInitResource(device *dev, const resource_desc &desc, const subresource_data *, resource_usage, resource res) {
    if (t_in_addon_dispatch) return;
    if (!res.handle) return;
    if (desc.type != resource_type::texture_2d) return;
    if (desc.texture.width < 640 || desc.texture.height < 360) return;
    if (!IsSwapchainHdrFormat(desc.texture.format)) return;

    // Exclude our own internally created resources
    {
        std::lock_guard<std::mutex> glock(g_gpu.mutex);
        if (IsOwnInternalTextureHandleLocked(res.handle))
            return;
    }
    (void)dev;
    std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
    g_fullres_resources[res.handle] = { desc.texture.width, desc.texture.height, desc.texture.format };
}

void OnDestroyResource(device *dev, resource res) {
    if (!res.handle) return;
    {
        std::lock_guard<std::mutex> glock(g_gpu.mutex);
        auto sit = g_gpu.target_srv_cache.find(res.handle);
        if (sit != g_gpu.target_srv_cache.end()) {
            if (sit->second.handle)
                RetireResourceViewLocked(dev, sit->second, true);
            g_gpu.target_srv_cache.erase(sit);
        }
        auto uit = g_gpu.target_uav_cache.find(res.handle);
        if (uit != g_gpu.target_uav_cache.end()) {
            if (uit->second.handle)
                RetireResourceViewLocked(dev, uit->second, true);
            g_gpu.target_uav_cache.erase(uit);
        }
    }
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_fullres_resources.erase(res.handle);
        bool erased_any_view = false;
        for (auto it = g_rtv_to_res.begin(); it != g_rtv_to_res.end();) {
            if (it->second.res == res.handle) {
                it = g_rtv_to_res.erase(it);
                erased_any_view = true;
            } else {
                ++it;
            }
        }
        if (erased_any_view)
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
    }
    std::lock_guard<std::mutex> dlock(g_det.mutex);
    g_det.candidates.erase(res.handle);
    g_det.locked_ring.erase(res.handle);
    if (g_det.locked_ring.empty()) {
        g_det.locked_ring_fmt = format::unknown;
        g_det.locked_ring_rtv_only = false;
        ResetMultiHandoffLocked(false);
    } else {
        if (g_det.active_native_ring_res == res.handle)
            ResetMultiHandoffLocked(true);
        g_det.pending_derived_copies.erase(res.handle);
        auto dit = g_det.derived_to_root.find(res.handle);
        if (dit != g_det.derived_to_root.end()) {
            auto pit = g_det.pending_derived_copies.find(dit->second);
            if (pit != g_det.pending_derived_copies.end()) {
                auto &vec = pit->second;
                vec.erase(std::remove_if(vec.begin(), vec.end(),
                    [&](const ProxyDetectorState::DerivedCopyTarget &t) { return t.res == res.handle; }), vec.end());
            }
            g_det.derived_to_root.erase(dit);
            g_det.RefreshDerivedFastLocked();
        }
    }
    if (g_det.boosted_resources.erase(res.handle) > 0)
        g_det.RefreshBoostedFastLocked();
    g_det.transitioned_this_frame.erase(res.handle);
    g_det.executed_transitions_this_frame.erase(res.handle);
    g_det.disqualified_this_frame.erase(res.handle);
    g_det.known_midframe_resources.erase(res.handle);
}

void OnInitResourceView(device *dev, resource res, resource_usage usage, const resource_view_desc &, resource_view view) {
    if (t_in_addon_dispatch) return;
    if (!res.handle || !view.handle) return;
    const bool is_rt_or_ds =
        ((usage & (resource_usage::render_target | resource_usage::depth_stencil | resource_usage::depth_stencil_write)) != resource_usage::undefined);
    bool tracked = false;
    bool had_existing_view = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        tracked = (g_fullres_resources.find(res.handle) != g_fullres_resources.end());
        if (!tracked && !is_rt_or_ds)
            had_existing_view = (g_rtv_to_res.find(view.handle) != g_rtv_to_res.end());
    }
    if (!tracked && is_rt_or_ds && dev) {
        const resource_desc desc = dev->get_resource_desc(res);
        if (desc.type == resource_type::texture_2d && desc.texture.width >= 640 &&
            desc.texture.height >= 360 && IsSwapchainHdrFormat(desc.texture.format)) {
            bool is_internal = false;
            {
                std::lock_guard<std::mutex> glock(g_gpu.mutex);
                is_internal = IsOwnInternalTextureHandleLocked(res.handle);
            }
            if (!is_internal) {
                std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
                g_fullres_resources[res.handle] = { desc.texture.width, desc.texture.height, desc.texture.format };
                tracked = true;
            }
        }
    }
    if (tracked || is_rt_or_ds) {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_rtv_to_res.size() >= 65536u) {
            g_rtv_to_res.clear();
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        }
        auto existing = g_rtv_to_res.find(view.handle);
        const CachedViewInfo next_info{ res.handle, tracked };
        if (existing != g_rtv_to_res.end() &&
            (existing->second.res != next_info.res || existing->second.is_hdr_2d != next_info.is_hdr_2d)) {
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        }
        g_rtv_to_res[view.handle] = next_info;
    } else if (had_existing_view) {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_rtv_to_res.erase(view.handle) > 0)
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
    }
}

void OnDestroyResourceView(device *, resource_view view) {
    if (!view.handle) return;
    std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
    if (g_rtv_to_res.erase(view.handle) > 0)
        g_view_cache_epoch.fetch_add(1, std::memory_order_release);
}

CachedViewInfo ResolveViewInfo(device *dev, resource_view view, CmdTrack *tr = nullptr) {
    if (!view.handle) return {};
    const uint64_t vepoch = g_view_cache_epoch.load(std::memory_order_acquire);
    const uint32_t vslot = static_cast<uint32_t>((view.handle ^ (view.handle >> 6) ^ (view.handle >> 13)) & (CmdTrack::kLocalCacheSlots - 1u));
    if (tr) {
        if (tr->view_cache_epoch == vepoch) {
            if (tr->view_cache_key[vslot] == view.handle)
                return CachedViewInfo{ tr->view_cache_res[vslot], tr->view_cache_hdr[vslot] != 0 };
        } else {
            tr->view_cache_key.fill(0);
            tr->view_cache_epoch = vepoch;
        }
    }
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        auto it = g_rtv_to_res.find(view.handle);
        if (it != g_rtv_to_res.end()) {
            if (tr) {
                tr->view_cache_key[vslot] = view.handle;
                tr->view_cache_res[vslot] = it->second.res;
                tr->view_cache_hdr[vslot] = it->second.is_hdr_2d ? 1u : 0u;
            }
            return it->second;
        }
    }
    if (!dev) return {};
    const resource res = dev->get_resource_from_view(view);
    if (!res.handle) return {};
    const resource_desc desc = dev->get_resource_desc(res);
    bool is_hdr_2d = false;
    if (desc.type == resource_type::texture_2d && IsSwapchainHdrFormat(desc.texture.format)) {
        bool is_internal = false;
        {
            std::lock_guard<std::mutex> glock(g_gpu.mutex);
            is_internal = IsOwnInternalTextureHandleLocked(res.handle);
        }
        is_hdr_2d = !is_internal;
    }
    const CachedViewInfo info{ res.handle, is_hdr_2d };
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        if (is_hdr_2d)
            g_fullres_resources[res.handle] = { desc.texture.width, desc.texture.height, desc.texture.format };
        if (g_rtv_to_res.size() >= 65536u) {
            g_rtv_to_res.clear();
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        }
        g_rtv_to_res[view.handle] = info;
    }
    if (tr && tr->view_cache_epoch == g_view_cache_epoch.load(std::memory_order_acquire)) {
        tr->view_cache_key[vslot] = view.handle;
        tr->view_cache_res[vslot] = info.res;
        tr->view_cache_hdr[vslot] = info.is_hdr_2d ? 1u : 0u;
    }
    return info;
}

CmdTrack *FindCmdTrack(command_list *cmd) {
    return cmd ? cmd->get_private_data<CmdTrack>() : nullptr;
}

void OnInitCommandList(command_list *cmd) {
    if (!cmd) return;
    const bool active = TrackingActive();
    if (CmdTrack *tr = cmd->get_private_data<CmdTrack>())
        tr->Reset(active);
    else if (CmdTrack *ntr = cmd->create_private_data<CmdTrack>())
        ntr->Reset(active);
}

void OnResetCommandList(command_list *cmd) {
    if (!cmd) return;
    const bool active = TrackingActive();
    if (CmdTrack *tr = cmd->get_private_data<CmdTrack>())
        tr->Reset(active);
    else if (CmdTrack *ntr = cmd->create_private_data<CmdTrack>())
        ntr->Reset(active);
}

void OnDestroyCommandList(command_list *cmd) {
    if (!cmd) return;
    cmd->destroy_private_data<CmdTrack>();
}

void OnInitPipeline(device *dev, pipeline_layout, uint32_t subobject_count,
                    const pipeline_subobject *subobjects, pipeline pipe) {
    if (t_in_addon_dispatch || !dev || dev->get_api() != device_api::d3d12 || !subobjects || !pipe.handle)
        return;
    bool is_compute = false;
    for (uint32_t i = 0; i < subobject_count; ++i) {
        if (subobjects[i].type == pipeline_subobject_type::compute_shader && subobjects[i].data) {
            const auto *cs = static_cast<const shader_desc *>(subobjects[i].data);
            if (cs->code && cs->code_size > 0) {
                is_compute = true;
                break;
            }
        }
    }
    if (is_compute) {
        std::unique_lock<std::shared_mutex> lock(g_pipe_mutex);
        g_compute_pipelines.insert(pipe.handle);
        g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
    }
}

void OnDestroyPipeline(device *, pipeline pipe) {
    if (!pipe.handle) return;
    std::unique_lock<std::shared_mutex> lock(g_pipe_mutex);
    if (g_compute_pipelines.erase(pipe.handle) > 0)
        g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
}

bool IsD3D12DirectCommandList(command_list *cmd);
inline bool IsCmdDirectCached(command_list *cmd, CmdTrack *tr) {
    if (tr) {
        if (tr->cl_direct_state != 0)
            return tr->cl_direct_state == 2;
        const bool direct = IsD3D12DirectCommandList(cmd);
        tr->cl_direct_state = direct ? 2 : 1;
        return direct;
    }
    return IsD3D12DirectCommandList(cmd);
}

void OnBindPipeline(command_list *cmd, pipeline_stage stages, pipeline pipe) {
    if (!TrackingActive() || !cmd) return;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;
    if (!pipe.handle) {
        tr->gfx_pipeline = { 0 };
        tr->comp_pipeline = { 0 };
        tr->rt_pipeline = { 0 };
        tr->last_bound_stage = static_cast<pipeline_stage>(0);
        return;
    }
    device *dev = cmd->get_device();
    if (dev && dev->get_api() == device_api::d3d12) {
        if (stages == pipeline_stage::all_ray_tracing) {
            tr->rt_pipeline = pipe;
            tr->last_bound_stage = pipeline_stage::all_ray_tracing;
        } else {
            bool is_comp = false;
            const uint64_t pepoch = g_pipe_cache_epoch.load(std::memory_order_acquire);
            const uint32_t slot = static_cast<uint32_t>((pipe.handle ^ (pipe.handle >> 6) ^ (pipe.handle >> 13)) & (CmdTrack::kLocalCacheSlots - 1u));
            if (tr->pipe_cache_epoch == pepoch && tr->pipe_cache_key[slot] == pipe.handle) {
                is_comp = (tr->pipe_cache_is_comp[slot] != 0);
            } else {
                if (tr->pipe_cache_epoch != pepoch) {
                    tr->pipe_cache_key.fill(0);
                    tr->pipe_cache_epoch = pepoch;
                }
                is_comp = IsD3D12ComputePipeline(pipe.handle);
                if (tr->pipe_cache_epoch == g_pipe_cache_epoch.load(std::memory_order_acquire)) {
                    tr->pipe_cache_key[slot] = pipe.handle;
                    tr->pipe_cache_is_comp[slot] = is_comp ? 1u : 0u;
                }
            }
            if (is_comp) {
                tr->comp_pipeline = pipe;
                tr->last_bound_stage = pipeline_stage::all_compute;
            } else {
                tr->gfx_pipeline = pipe;
                tr->last_bound_stage = pipeline_stage::all_graphics;
            }
        }
        return;
    }
    if ((stages & pipeline_stage::all_compute) == pipeline_stage::all_compute) {
        tr->comp_pipeline = pipe;
        tr->last_bound_stage = pipeline_stage::all_compute;
    } else if ((stages & pipeline_stage::all_ray_tracing) != static_cast<pipeline_stage>(0)) {
        tr->rt_pipeline = pipe;
        tr->last_bound_stage = pipeline_stage::all_ray_tracing;
    } else if ((stages & pipeline_stage::all_graphics) != static_cast<pipeline_stage>(0)) {
        tr->gfx_pipeline = pipe;
        tr->last_bound_stage = pipeline_stage::all_graphics;
    }
}

void InvalidateTablesOutsideRange(uint64_t &mask,
                                  const std::array<descriptor_table, kMaxTrackedTables> &tables,
                                  uint64_t keep_beg0, uint64_t keep_end0,
                                  uint64_t keep_beg1, uint64_t keep_end1) {
    uint64_t m = mask;
    while (m != 0) {
        const uint32_t slot = static_cast<uint32_t>(std::countr_zero(m));
        m &= (m - 1);
        const uint64_t h = tables[slot].handle;
        const bool in0 = (keep_end0 > keep_beg0) && (h >= keep_beg0 && h < keep_end0);
        const bool in1 = (keep_end1 > keep_beg1) && (h >= keep_beg1 && h < keep_end1);
        if (!in0 && !in1)
            mask &= ~(1ull << slot);
    }
}

void TrackDescriptorTableHeap(device *dev, CmdTrack *tr, descriptor_table t) {
    if (!t.handle || !dev || !tr) return;

    if ((t.handle & 0xF000000000000000ull) != 0xF000000000000000ull) {
        if (tr->view_heap_gpu_end > tr->view_heap_gpu_beg &&
            t.handle >= tr->view_heap_gpu_beg && t.handle < tr->view_heap_gpu_end) {
            tr->last_view_table = t;
            return;
        }
        if (tr->sampler_heap_gpu_end > tr->sampler_heap_gpu_beg &&
            t.handle >= tr->sampler_heap_gpu_beg && t.handle < tr->sampler_heap_gpu_end) {
            tr->last_sampler_table = t;
            return;
        }
    }

    descriptor_heap dh{ 0 };
    dev->get_descriptor_heap_offset(t, 0, 0, &dh, nullptr);
    if (!dh.handle) return;

    auto *raw_heap = reinterpret_cast<ID3D12DescriptorHeap *>(dh.handle);
    const D3D12_DESCRIPTOR_HEAP_DESC hdesc = raw_heap->GetDesc();
    uint64_t beg = 0;
    uint64_t end = 0;
    if ((hdesc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) != 0 && dev->get_native() != 0) {
        auto *raw_dev = reinterpret_cast<ID3D12Device *>(dev->get_native());
        const uint64_t inc = raw_dev->GetDescriptorHandleIncrementSize(hdesc.Type);
        beg = raw_heap->GetGPUDescriptorHandleForHeapStart().ptr;
        end = beg + static_cast<uint64_t>(hdesc.NumDescriptors) * inc;
    }

    if (hdesc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        const bool heap_changed = (tr->view_heap_handle != 0 && tr->view_heap_handle != dh.handle);
        tr->last_view_table = t;
        tr->view_heap_handle = dh.handle;
        tr->view_heap_gpu_beg = beg;
        tr->view_heap_gpu_end = end;
        if (heap_changed && end > beg) {
            InvalidateTablesOutsideRange(tr->gfx_table_mask, tr->gfx_tables,
                                         beg, end, tr->sampler_heap_gpu_beg, tr->sampler_heap_gpu_end);
            InvalidateTablesOutsideRange(tr->comp_table_mask, tr->comp_tables,
                                         beg, end, tr->sampler_heap_gpu_beg, tr->sampler_heap_gpu_end);
        }
    } else if (hdesc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER) {
        const bool heap_changed = (tr->sampler_heap_handle != 0 && tr->sampler_heap_handle != dh.handle);
        tr->last_sampler_table = t;
        tr->sampler_heap_handle = dh.handle;
        tr->sampler_heap_gpu_beg = beg;
        tr->sampler_heap_gpu_end = end;
        if (heap_changed && end > beg) {
            InvalidateTablesOutsideRange(tr->gfx_table_mask, tr->gfx_tables,
                                         tr->view_heap_gpu_beg, tr->view_heap_gpu_end, beg, end);
            InvalidateTablesOutsideRange(tr->comp_table_mask, tr->comp_tables,
                                         tr->view_heap_gpu_beg, tr->view_heap_gpu_end, beg, end);
        }
    }
}

struct D3D12HeapSnapshot {
    bool                   probed = false;
    ID3D12DescriptorHeap **reshade_curr_heaps = nullptr;
    ID3D12DescriptorHeap  *heaps[2] = { nullptr, nullptr };
};

bool IsD3D12DirectCommandList(command_list *cmd) {
    if (!cmd) return false;
    device *dev = cmd->get_device();
    if (!dev) return false;
    if (dev->get_api() != device_api::d3d12)
        return true;
    auto *raw_cl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());
    return raw_cl != nullptr && raw_cl->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT;
}

D3D12HeapSnapshot SnapshotD3D12DescriptorHeaps(command_list *cmd) {
    D3D12HeapSnapshot snap{};
    if (!cmd) return snap;
    device *dev = cmd->get_device();
    if (!dev || dev->get_api() != device_api::d3d12) return snap;
    auto *raw_cl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());
    if (!raw_cl) return snap;

    const auto *bytes = reinterpret_cast<const uint8_t *>(cmd);
    if (*reinterpret_cast<ID3D12GraphicsCommandList *const *>(bytes + sizeof(void *)) != raw_cl)
        return snap;

    // Locate `_device` pointer right after `api_object_impl::_private_data` in ReShade 6.8.0 `command_list_impl`.
    static constexpr size_t kCandidateDevOffsets[] = { 0x48u, 0x50u, 0x58u, 0x60u };
    for (size_t dev_off : kCandidateDevOffsets) {
        if (*reinterpret_cast<device *const *>(bytes + dev_off) == dev) {
            auto **curr_heaps = reinterpret_cast<ID3D12DescriptorHeap **>(
                const_cast<uint8_t *>(bytes) + dev_off + 3u * sizeof(void *));
            snap.probed = true;
            snap.reshade_curr_heaps = curr_heaps;
            snap.heaps[0] = curr_heaps[0];
            snap.heaps[1] = curr_heaps[1];
            break;
        }
    }
    return snap;
}

void InvalidateTransitionedRenderTargets(device *dev, CmdTrack *tr, uint32_t count,
                                         const resource *resources, const resource_usage *new_states) {
    if (!tr || !resources || !new_states || count == 0) return;
    if (tr->curr_rtv_count == 0 && tr->curr_dsv.handle == 0) return;
    (void)dev;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t rh = resources[i].handle;
        if (!rh) continue;
        const resource_usage n = new_states[i];

        if (tr->curr_rtv_count > 0 &&
            (n & resource_usage::render_target) == resource_usage::undefined) {
            for (uint32_t r = 0; r < tr->curr_rtv_count; ++r) {
                if (tr->curr_rtv_res[r] == rh) {
                    tr->curr_rtv_count = 0;
                    break;
                }
            }
        }

        if (tr->curr_dsv.handle != 0 &&
            (n & (resource_usage::depth_stencil | resource_usage::depth_stencil_write)) == resource_usage::undefined) {
            if (tr->curr_dsv_res == rh) {
                tr->curr_dsv = { 0 };
                tr->curr_dsv_res = 0;
            }
        }
    }
}

void OnBindDescriptorTables(command_list *cmd, shader_stage stages, pipeline_layout layout,
                            uint32_t first, uint32_t count, const descriptor_table *tables,
                            uint32_t, const uint32_t *) {
    if (!TrackingActive() || !cmd) return;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    device *dev = cmd->get_device();
    const bool is_d3d12 = dev && (dev->get_api() == device_api::d3d12);

    // ClearState() fires layout == {0}, count == 0; heap-only binds fire layout == {0}, count > 0.
    if (!layout.handle) {
        if (count > 0 && tables && is_d3d12) {
            tr->ClearDescriptorHeaps();
            for (uint32_t i = 0; i < count; ++i)
                TrackDescriptorTableHeap(dev, tr, tables[i]);
            InvalidateTablesOutsideRange(tr->gfx_table_mask, tr->gfx_tables,
                                         tr->view_heap_gpu_beg, tr->view_heap_gpu_end,
                                         tr->sampler_heap_gpu_beg, tr->sampler_heap_gpu_end);
            InvalidateTablesOutsideRange(tr->comp_table_mask, tr->comp_tables,
                                         tr->view_heap_gpu_beg, tr->view_heap_gpu_end,
                                         tr->sampler_heap_gpu_beg, tr->sampler_heap_gpu_end);
        } else if (stages == shader_stage::all && count == 0) {
            tr->ClearDescriptorHeaps();
            tr->gfx_root_layout      = { 0 };
            tr->gfx_table_mask       = 0;
            tr->gfx_const_count      = 0;
            tr->gfx_root_desc_count  = 0;
            tr->comp_root_layout     = { 0 };
            tr->comp_table_mask      = 0;
            tr->comp_const_count     = 0;
            tr->comp_root_desc_count = 0;
        }
        return;
    }

    if (is_d3d12 && count > 0 && tables) {
        for (uint32_t i = 0; i < count; ++i)
            TrackDescriptorTableHeap(dev, tr, tables[i]);
    }

    if ((stages & shader_stage::all_graphics) != static_cast<shader_stage>(0)) {
        if (count == 0 || tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout     = layout;
            tr->gfx_table_mask      = 0;
            tr->gfx_const_count     = 0;
            tr->gfx_root_desc_count = 0;
        }
        if (count > 0 && tables) {
            for (uint32_t i = 0; i < count && (first + i) < kMaxTrackedTables; ++i) {
                tr->gfx_tables[first + i] = tables[i];
                tr->gfx_table_mask |= (1ull << (first + i));
            }
        }
    }
    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != static_cast<shader_stage>(0)) {
        if (count == 0 || tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout     = layout;
            tr->comp_table_mask      = 0;
            tr->comp_const_count     = 0;
            tr->comp_root_desc_count = 0;
        }
        if (count > 0 && tables) {
            for (uint32_t i = 0; i < count && (first + i) < kMaxTrackedTables; ++i) {
                tr->comp_tables[first + i] = tables[i];
                tr->comp_table_mask |= (1ull << (first + i));
            }
        }
    }
}

void RecordTrackedConstants(std::array<TrackedConst, 8> &arr, uint32_t &cnt,
                            uint32_t param, uint32_t first, uint32_t count, const void *values) {
    if (!values || count == 0 || first >= 64) return;
    const uint32_t end = std::min<uint32_t>(first + count, 64u);
    const uint32_t copy_count = end - first;
    TrackedConst *slot = nullptr;
    for (uint32_t i = 0; i < cnt; ++i) {
        if (arr[i].param == param) { slot = &arr[i]; break; }
    }
    if (!slot) {
        if (cnt >= 8) return;
        slot = &arr[cnt++];
        slot->param = param;
        slot->first = first;
        slot->count = end;
    } else {
        slot->first = std::min(slot->first, first);
        slot->count = std::max(slot->count, end);
    }
    std::memcpy(slot->values.data() + first, values, copy_count * sizeof(uint32_t));
}

void OnPushConstants(command_list *cmd, shader_stage stages, pipeline_layout layout,
                     uint32_t param, uint32_t first, uint32_t count, const void *values) {
    if (!TrackingActive()) return;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !layout.handle || !IsCmdDirectCached(cmd, tr)) return;
    if ((stages & shader_stage::all_graphics) != static_cast<shader_stage>(0)) {
        if (tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout     = layout;
            tr->gfx_table_mask      = 0;
            tr->gfx_const_count     = 0;
            tr->gfx_root_desc_count = 0;
        }
        RecordTrackedConstants(tr->gfx_consts, tr->gfx_const_count, param, first, count, values);
    }
    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != static_cast<shader_stage>(0)) {
        if (tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout     = layout;
            tr->comp_table_mask      = 0;
            tr->comp_const_count     = 0;
            tr->comp_root_desc_count = 0;
        }
        RecordTrackedConstants(tr->comp_consts, tr->comp_const_count, param, first, count, values);
    }
}

bool IsInlineRootDescriptorUpdate(const descriptor_table_update &update) {
    if (update.binding != 0 || update.count != 1 || !update.descriptors)
        return false;
    switch (update.type) {
    case descriptor_type::constant_buffer:
    case descriptor_type::shader_storage_buffer:
    case descriptor_type::buffer_shader_resource_view:
    case descriptor_type::shader_resource_view:
    case descriptor_type::buffer_unordered_access_view:
    case descriptor_type::unordered_access_view:
    case descriptor_type::acceleration_structure:
        return true;
    default:
        return false;
    }
}

void RecordTrackedRootDesc(std::array<TrackedRootDesc, kMaxTrackedRootDescs> &arr, uint32_t &cnt,
                           uint32_t param, const descriptor_table_update &update) {
    TrackedRootDesc entry{};
    entry.param = param;
    if (update.type == descriptor_type::constant_buffer ||
        update.type == descriptor_type::shader_storage_buffer) {
        entry.type  = descriptor_type::constant_buffer;
        entry.range = *static_cast<const buffer_range *>(update.descriptors);
    } else if (update.type == descriptor_type::buffer_unordered_access_view ||
               update.type == descriptor_type::unordered_access_view) {
        entry.type = descriptor_type::buffer_unordered_access_view;
        entry.view = *static_cast<const resource_view *>(update.descriptors);
    } else if (update.type == descriptor_type::acceleration_structure) {
        entry.type = descriptor_type::acceleration_structure;
        entry.view = *static_cast<const resource_view *>(update.descriptors);
    } else {
        entry.type = descriptor_type::buffer_shader_resource_view;
        entry.view = *static_cast<const resource_view *>(update.descriptors);
    }

    for (uint32_t i = 0; i < cnt; ++i) {
        if (arr[i].param == param) { arr[i] = entry; return; }
    }
    if (cnt < kMaxTrackedRootDescs)
        arr[cnt++] = entry;
}

void OnPushDescriptors(command_list *cmd, shader_stage stages, pipeline_layout layout,
                       uint32_t param, const descriptor_table_update &update) {
    if (!TrackingActive()) return;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !layout.handle || !IsCmdDirectCached(cmd, tr)) return;

    const bool is_inline = IsInlineRootDescriptorUpdate(update);
    if ((stages & shader_stage::all_graphics) != static_cast<shader_stage>(0)) {
        if (tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout     = layout;
            tr->gfx_table_mask      = 0;
            tr->gfx_const_count     = 0;
            tr->gfx_root_desc_count = 0;
        }
        if (is_inline)
            RecordTrackedRootDesc(tr->gfx_root_descs, tr->gfx_root_desc_count, param, update);
    }
    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != static_cast<shader_stage>(0)) {
        if (tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout     = layout;
            tr->comp_table_mask      = 0;
            tr->comp_const_count     = 0;
            tr->comp_root_desc_count = 0;
        }
        if (is_inline)
            RecordTrackedRootDesc(tr->comp_root_descs, tr->comp_root_desc_count, param, update);
    }
}

void OnBindRenderTargets(command_list *cmd, uint32_t count, const resource_view *rtvs, resource_view dsv) {
    if (!TrackingActive()) return;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;
    uint32_t n = rtvs ? std::min<uint32_t>(count, 8u) : 0u;
    device *dev = cmd->get_device();
    for (uint32_t i = 0; i < n; ++i) {
        tr->curr_rtvs[i] = rtvs[i];
        if (rtvs[i].handle != 0) {
            const CachedViewInfo vi = ResolveViewInfo(dev, rtvs[i], tr);
            tr->curr_rtv_res[i] = vi.res;
            if (vi.is_hdr_2d) RecordFullResRtvDraw(tr, vi.res);
        } else {
            tr->curr_rtv_res[i] = 0;
        }
    }
    // Trim trailing {0} null RTV handles (e.g. ClearState() passing 8 null RTVs),
    // and on D3D12 clamp to contiguous non-null prefix so OMSetRenderTargets never sees .ptr == 0.
    while (n > 0 && tr->curr_rtvs[n - 1].handle == 0)
        --n;
    if (dev && dev->get_api() == device_api::d3d12) {
        uint32_t valid_n = 0;
        while (valid_n < n && tr->curr_rtvs[valid_n].handle != 0)
            ++valid_n;
        n = valid_n;
    }
    tr->curr_rtv_count = n;
    tr->curr_dsv = dsv;
    tr->curr_dsv_res = (dsv.handle != 0) ? ResolveViewInfo(dev, dsv, tr).res : 0ull;
}

bool OnBeginRenderPass(command_list *cmd, uint32_t count, const render_pass_render_target_desc *rts,
                       const render_pass_depth_stencil_desc *ds, render_pass_flags) {
    if (!TrackingActive()) return false;
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return false;
    uint32_t n = rts ? std::min<uint32_t>(count, 8u) : 0u;
    device *dev = cmd->get_device();
    for (uint32_t i = 0; i < n; ++i) {
        tr->curr_rtvs[i] = rts[i].view;
        if (rts[i].view.handle != 0) {
            const CachedViewInfo vi = ResolveViewInfo(dev, rts[i].view, tr);
            tr->curr_rtv_res[i] = vi.res;
            if (vi.is_hdr_2d) RecordFullResRtvDraw(tr, vi.res);
        } else {
            tr->curr_rtv_res[i] = 0;
        }
    }
    while (n > 0 && tr->curr_rtvs[n - 1].handle == 0)
        --n;
    if (dev && dev->get_api() == device_api::d3d12) {
        uint32_t valid_n = 0;
        while (valid_n < n && tr->curr_rtvs[valid_n].handle != 0)
            ++valid_n;
        n = valid_n;
    }
    tr->curr_rtv_count = n;
    tr->curr_dsv = (ds && ds->view.handle) ? ds->view : resource_view{ 0 };
    tr->curr_dsv_res = (tr->curr_dsv.handle != 0) ? ResolveViewInfo(dev, tr->curr_dsv, tr).res : 0ull;
    return false;
}

bool OnEndRenderPass(command_list *cmd) {
    if (t_in_addon_dispatch || !cmd) return false;
    if (CmdTrack *tr = FindCmdTrack(cmd)) {
        tr->curr_rtv_count = 0;
        tr->curr_dsv = { 0 };
        tr->curr_dsv_res = 0;
    }
    return false;
}

bool OnCopyResource(command_list *cmd, resource source, resource dest) {
    if (!TrackingActive()) return false;
    if (dest.handle) RecordFullResCopyWrite(cmd, FindCmdTrack(cmd), source.handle, dest.handle);
    return false;
}

bool OnCopyTextureRegion(command_list *cmd, resource source, uint32_t src_subresource, const subresource_box *src_box,
                         resource dest, uint32_t dst_subresource, const subresource_box *dst_box, filter_mode) {
    if (!TrackingActive()) return false;
    if (dest.handle) RecordFullResCopyWrite(cmd, FindCmdTrack(cmd), source.handle, dest.handle,
                                            src_box, dst_box, src_subresource, dst_subresource);
    return false;
}

void ReplayTrackedTableRuns(command_list *cmd, shader_stage stage, pipeline_layout layout,
                            uint64_t mask, const std::array<descriptor_table, kMaxTrackedTables> &tables) {
    uint32_t slot = 0;
    while (slot < kMaxTrackedTables) {
        while (slot < kMaxTrackedTables && (mask & (1ull << slot)) == 0) ++slot;
        if (slot >= kMaxTrackedTables) break;
        const uint32_t run_start = slot;
        while (slot < kMaxTrackedTables && (mask & (1ull << slot)) != 0) ++slot;
        cmd->bind_descriptor_tables(stage, layout, run_start, slot - run_start, &tables[run_start]);
    }
}

void ReplayTrackedRootDescs(command_list *cmd, ID3D12GraphicsCommandList *raw_cl,
                            shader_stage stage, pipeline_layout layout,
                            const std::array<TrackedRootDesc, kMaxTrackedRootDescs> &arr, uint32_t cnt) {
    const bool is_gfx = (stage == shader_stage::all_graphics);
    for (uint32_t i = 0; i < cnt; ++i) {
        const auto &rd = arr[i];
        if (rd.type == descriptor_type::constant_buffer) {
            if (rd.range.buffer.handle != 0) {
                descriptor_table_update upd = {};
                upd.binding = 0; upd.count = 1;
                upd.type = descriptor_type::constant_buffer;
                upd.descriptors = &rd.range;
                cmd->push_descriptors(stage, layout, rd.param, upd);
            }
        } else if (rd.view.handle != 0) {
            if (is_gfx && rd.type == descriptor_type::buffer_unordered_access_view && raw_cl != nullptr) {
                // Avoid ReShade 6.8.0 graphics root UAV bug (`SetGraphicsRootShaderResourceView` typo).
                raw_cl->SetGraphicsRootUnorderedAccessView(rd.param, rd.view.handle);
            } else {
                descriptor_table_update upd = {};
                upd.binding = 0; upd.count = 1;
                upd.type = rd.type;
                upd.descriptors = &rd.view;
                cmd->push_descriptors(stage, layout, rd.param, upd);
            }
        }
    }
}

void RestoreD3D12State(command_list *cmd, const CmdTrack &tr,
                       bool restore_rtvs = true, const D3D12HeapSnapshot *heap_snap = nullptr) {
    auto *raw_cl = cmd ? reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native()) : nullptr;

    if (heap_snap && heap_snap->probed && raw_cl) {
        heap_snap->reshade_curr_heaps[0] = heap_snap->heaps[0];
        heap_snap->reshade_curr_heaps[1] = heap_snap->heaps[1];
        ID3D12DescriptorHeap *bind_heaps[2] = {};
        uint32_t hc = 0;
        if (heap_snap->heaps[0])
            bind_heaps[hc++] = heap_snap->heaps[0];
        if (heap_snap->heaps[1] && heap_snap->heaps[1] != heap_snap->heaps[0])
            bind_heaps[hc++] = heap_snap->heaps[1];
        if (hc > 0)
            raw_cl->SetDescriptorHeaps(hc, bind_heaps);
    } else {
        descriptor_table heap_tables[2] = {};
        uint32_t heap_cnt = 0;
        if (tr.last_view_table.handle)    heap_tables[heap_cnt++] = tr.last_view_table;
        if (tr.last_sampler_table.handle) heap_tables[heap_cnt++] = tr.last_sampler_table;
        cmd->bind_descriptor_tables(static_cast<shader_stage>(0), { 0 }, 0,
                                    heap_cnt, heap_cnt > 0 ? heap_tables : nullptr);
        if (raw_cl && heap_cnt == 1) {
            const uint64_t single_h = tr.view_heap_handle ? tr.view_heap_handle : tr.sampler_heap_handle;
            if (single_h != 0) {
                auto *raw_hp = reinterpret_cast<ID3D12DescriptorHeap *>(single_h);
                raw_cl->SetDescriptorHeaps(1, &raw_hp);
            }
        }
    }

    if (tr.gfx_root_layout.handle) {
        if (tr.gfx_table_mask != 0)
            ReplayTrackedTableRuns(cmd, shader_stage::all_graphics, tr.gfx_root_layout, tr.gfx_table_mask, tr.gfx_tables);
        else
            cmd->bind_descriptor_tables(shader_stage::all_graphics, tr.gfx_root_layout, 0, 0, nullptr);
        for (uint32_t i = 0; i < tr.gfx_const_count; ++i) {
            const auto &c = tr.gfx_consts[i];
            if (c.count > c.first)
                cmd->push_constants(shader_stage::all_graphics, tr.gfx_root_layout, c.param,
                                    c.first, c.count - c.first, c.values.data() + c.first);
        }
        ReplayTrackedRootDescs(cmd, raw_cl, shader_stage::all_graphics, tr.gfx_root_layout,
                               tr.gfx_root_descs, tr.gfx_root_desc_count);
    }

    if (tr.comp_root_layout.handle) {
        if (tr.comp_table_mask != 0)
            ReplayTrackedTableRuns(cmd, shader_stage::all_compute, tr.comp_root_layout, tr.comp_table_mask, tr.comp_tables);
        else
            cmd->bind_descriptor_tables(shader_stage::all_compute, tr.comp_root_layout, 0, 0, nullptr);
        for (uint32_t i = 0; i < tr.comp_const_count; ++i) {
            const auto &c = tr.comp_consts[i];
            if (c.count > c.first)
                cmd->push_constants(shader_stage::all_compute, tr.comp_root_layout, c.param,
                                    c.first, c.count - c.first, c.values.data() + c.first);
        }
        ReplayTrackedRootDescs(cmd, raw_cl, shader_stage::all_compute, tr.comp_root_layout,
                               tr.comp_root_descs, tr.comp_root_desc_count);
    }

    if (tr.last_bound_stage == pipeline_stage::all_compute && tr.comp_pipeline.handle)
        cmd->bind_pipeline(pipeline_stage::all_compute, tr.comp_pipeline);
    else if (tr.last_bound_stage == pipeline_stage::all_ray_tracing && tr.rt_pipeline.handle)
        cmd->bind_pipeline(pipeline_stage::all_ray_tracing, tr.rt_pipeline);
    else if (tr.gfx_pipeline.handle)
        cmd->bind_pipeline(pipeline_stage::all_graphics, tr.gfx_pipeline);

    if (restore_rtvs && (tr.curr_rtv_count > 0 || tr.curr_dsv.handle)) {
        uint32_t safe_rtv_count = tr.curr_rtv_count;
        while (safe_rtv_count > 0 && tr.curr_rtvs[safe_rtv_count - 1].handle == 0)
            --safe_rtv_count;
        if (safe_rtv_count > 0 || tr.curr_dsv.handle) {
            cmd->bind_render_targets_and_depth_stencil(safe_rtv_count,
                                                       safe_rtv_count > 0 ? tr.curr_rtvs.data() : nullptr,
                                                       tr.curr_dsv);
        }
    }
}

struct D3D11CSBackup {
    ID3D11DeviceContext      *ctx = nullptr;
    ID3D11ComputeShader      *cs  = nullptr;
    ID3D11Buffer             *cb0 = nullptr;
    ID3D11ShaderResourceView *srvs[8]{};
    ID3D11UnorderedAccessView *uavs[8]{};
    ID3D11SamplerState       *smps[2]{};

    void Save(command_list *cmd) {
        ctx = reinterpret_cast<ID3D11DeviceContext *>(cmd->get_native());
        if (!ctx) return;
        ctx->CSGetShader(&cs, nullptr, nullptr);
        ctx->CSGetConstantBuffers(0, 1, &cb0);
        ctx->CSGetShaderResources(0, 8, srvs);
        ctx->CSGetUnorderedAccessViews(0, 8, uavs);
        ctx->CSGetSamplers(0, 2, smps);
    }

    static void UnbindAllCS(ID3D11DeviceContext *c) {
        if (!c) return;
        ID3D11ShaderResourceView *null_srv[8]{};
        ID3D11UnorderedAccessView *null_uav[8]{};
        c->CSSetShaderResources(0, 8, null_srv);
        c->CSSetUnorderedAccessViews(0, 8, null_uav, nullptr);
    }

    void Restore() {
        if (!ctx) return;
        UnbindAllCS(ctx);
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->CSSetConstantBuffers(0, 1, &cb0);
        ctx->CSSetShaderResources(0, 8, srvs);
        ctx->CSSetUnorderedAccessViews(0, 8, uavs, nullptr);
        ctx->CSSetSamplers(0, 2, smps);
        if (cs)  { cs->Release(); cs = nullptr; }
        if (cb0) { cb0->Release(); cb0 = nullptr; }
        for (auto *&p : srvs) { if (p) { p->Release(); p = nullptr; } }
        for (auto *&p : uavs) { if (p) { p->Release(); p = nullptr; } }
        for (auto *&p : smps) { if (p) { p->Release(); p = nullptr; } }
    }
};

// ============================================================================
// 6. Core Pre-FG / Standard Dispatch Execution
// ============================================================================

AddonCB BuildAddonCB(uint32_t w, uint32_t h, format fmt, const AddonConfig &cfg, int eff_mode, uint32_t clock_ms) {
    (void)fmt;
    return fo32_runtime::BuildEotfAddonCB(w, h, cfg, cfg.boost_roll_off, eff_mode, clock_ms);
}

void DispatchStage(command_list *cmd, const StageGpu &st, const AddonCB &cb,
                   const resource_view *srvs, uint32_t srv_count,
                   const resource_view *uavs, uint32_t uav_count,
                   const sampler *smps,
                   uint32_t dx, uint32_t dy, uint32_t dz,
                   bool is_d3d11, ID3D11DeviceContext *d3d11_ctx) {
    if (is_d3d11 && d3d11_ctx)
        D3D11CSBackup::UnbindAllCS(d3d11_ctx);

    cmd->bind_pipeline(pipeline_stage::all_compute, st.pipe);
    cmd->push_constants(shader_stage::compute, st.layout, 0, 0,
                        static_cast<uint32_t>(sizeof(AddonCB) / sizeof(uint32_t)), &cb);

    if (srv_count > 0) {
        descriptor_table_update u_srv = {};
        u_srv.binding = 0; u_srv.count = srv_count;
        u_srv.type = descriptor_type::texture_shader_resource_view;
        u_srv.descriptors = srvs;
        cmd->push_descriptors(shader_stage::compute, st.layout, 1, u_srv);
    }

    if (uav_count > 0) {
        descriptor_table_update u_uav = {};
        u_uav.binding = 0; u_uav.count = uav_count;
        u_uav.type = descriptor_type::texture_unordered_access_view;
        u_uav.descriptors = uavs;
        cmd->push_descriptors(shader_stage::compute, st.layout, 2, u_uav);
    }

    descriptor_table_update u_smp = {};
    u_smp.binding = 0; u_smp.count = 2;
    u_smp.type = descriptor_type::sampler;
    u_smp.descriptors = smps;
    cmd->push_descriptors(shader_stage::compute, st.layout, 3, u_smp);

    cmd->dispatch(dx, dy, dz);
}

// Execute Pre-FG or Standard compute pipeline on `target_res`.
// - On normal frames, binds `target_res` directly via a cached SRV (zero 4K pre-copy).
// - When clean screenshot capture is armed (`need_clean_shot_copy`) or target cannot bind as SRV,
//   copies untouched `target_res -> io.src[slot]` first so Before/After screenshots stay untouched.
bool RunBoostOnTarget(command_list *cmd, resource target_res, resource_usage target_state,
                      bool is_immediate, command_queue *imm_queue, bool capture_only,
                      const std::vector<DerivedReplayTarget> *hudless_replays = nullptr,
                      HudlessReplayStats *out_hl_stats = nullptr) {
    if (!cmd || !target_res.handle) return false;
    ScopedAddonDispatch dispatch_guard;
    device *dev = cmd->get_device();
    if (!dev) return false;

    const resource_desc tdesc = dev->get_resource_desc(target_res);
    if (tdesc.type != resource_type::texture_2d || !IsSwapchainHdrFormat(tdesc.texture.format))
        return false;

    bool is_swapchain_bb = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        is_swapchain_bb = (g_swapchain_backbuffers.find(target_res.handle) != g_swapchain_backbuffers.end());
    }

    AddonConfig cfg_snap;
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        cfg_snap = g_cfg;
    }

    const int eff_mode = DetectSwapchainInputMode(
        static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire)),
        tdesc.texture.format);

    std::lock_guard<std::mutex> glock(g_gpu.mutex);
    if (!EnsurePipelinesLocked(dev) ||
        !EnsurePersistentTexturesLocked(dev) ||
        !EnsureResolutionTexturesLocked(dev, tdesc.texture.width, tdesc.texture.height, tdesc.texture.format))
        return false;

    if (is_immediate)
        g_gpu.last_imm_ts_slot = -1;

    const bool need_clean_shot_copy =
        cfg_snap.exclude_from_screenshots &&
        (capture_only ||
         g_screenshot_pending_next_present.load(std::memory_order_acquire) ||
         g_screenshot_active_this_present.load(std::memory_order_acquire));

    const resource_view direct_srv = (!need_clean_shot_copy)
        ? GetOrCreateTargetSrvLocked(dev, target_res, tdesc, is_swapchain_bb)
        : resource_view{ 0 };
    const bool use_direct_target_srv = (direct_srv.handle != 0);

    const bool is_d3d11 = !g_gpu.is_d3d12;
    CmdTrack *tr = (!is_immediate && !is_d3d11) ? FindCmdTrack(cmd) : nullptr;
    const D3D12HeapSnapshot d3d12_heap_snap = (!is_immediate && !is_d3d11)
        ? SnapshotD3D12DescriptorHeaps(cmd)
        : D3D12HeapSnapshot{};
    D3D11CSBackup d3d11_save;
    if (is_d3d11)
        d3d11_save.Save(cmd);

    resource_view active_src_srv = direct_srv;
    if (!use_direct_target_srv) {
        const int slot = g_gpu.io.next_capture_slot & 1;
        g_gpu.io.next_capture_slot = slot ^ 1;
        Tex2D &src_tex = g_gpu.io.src[slot];

        // Capture untouched native frame into io.src[slot] BEFORE any boost runs
        const resource bar_res[2] = { target_res, src_tex.res };
        const resource_usage old_st[2] = { target_state, resource_usage::shader_resource };
        const resource_usage new_st[2] = { resource_usage::copy_source, resource_usage::copy_dest };
        cmd->barrier(2, bar_res, old_st, new_st);
        cmd->copy_resource(target_res, src_tex.res);
        const resource_usage post_st[2] = { target_state, resource_usage::shader_resource };
        cmd->barrier(2, bar_res, new_st, post_st);

        active_src_srv = src_tex.srv;
        if (tr) {
            tr->pending_src_slot = slot;
        } else if (is_immediate && imm_queue) {
            g_gpu.io.last_captured_slot = slot;
            g_gpu.io.slot_valid[slot] = true;
        }
    } else {
        // Normal zero-copy frame: do not expose stale io.src buffers from an older scene
        g_gpu.io.slot_valid[0] = false;
        g_gpu.io.slot_valid[1] = false;
        g_gpu.io.last_captured_slot = -1;
    }

    Tex2D &out_tex = g_gpu.io.out_boost;
    const bool any_work = cfg_snap.enable_eotf_boost || cfg_snap.enable_neural_sharpen ||
                          cfg_snap.enable_split_screen_compare || cfg_snap.show_osd;

    if (!capture_only && any_work && (eff_mode < 2 || cfg_snap.show_osd) && active_src_srv.handle) {
        g_gpu.boost_count_win.fetch_add(1, std::memory_order_relaxed);

        int ts_slot = -1;
        if (g_gpu.ts_heap.handle && g_gpu.ts_readback.handle) {
            const uint32_t cand_ts = g_gpu.ts_next_slot % GpuState::kTsSlots;
            if (!g_gpu.ts_in_flight[cand_ts]) {
                ts_slot = static_cast<int>(cand_ts);
                g_gpu.ts_next_slot = (cand_ts + 1u) % GpuState::kTsSlots;
                cmd->end_query(g_gpu.ts_heap, query_type::timestamp, static_cast<uint32_t>(ts_slot * 2));
            }
        }

        if (use_direct_target_srv && target_state != resource_usage::shader_resource)
            cmd->barrier(target_res, target_state, resource_usage::shader_resource);

        const auto elapsed_ms = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - g_gpu.start_time).count());
        const AddonCB cb = BuildAddonCB(tdesc.texture.width, tdesc.texture.height,
                                        tdesc.texture.format, cfg_snap, eff_mode, elapsed_ms);
        const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };

        // --- Pass 1: CS_SetupAndClear ---
        {
            const resource bar_srv[2] = { g_gpu.tex_apl_instant.res, g_gpu.tex_apl.res };
            const resource_usage u_uav[2] = { resource_usage::unordered_access, resource_usage::unordered_access };
            const resource_usage u_srv[2] = { resource_usage::shader_resource, resource_usage::shader_resource };
            cmd->barrier(2, bar_srv, u_uav, u_srv);

            const resource_view srvs[2] = { g_gpu.tex_apl_instant.srv, g_gpu.tex_apl.srv };
            const resource_view uavs[7] = {
                g_gpu.tex_apl_clock.uav,
                g_gpu.tex_apl_prev.uav,
                g_gpu.tex_fast_pq_nits.uav,
                g_gpu.tex_row_hist_count.uav,
                g_gpu.tex_row_hist_offset10.uav,
                g_gpu.tex_row_hist_max_nits.uav,
                g_gpu.tex_row_meta.uav
            };
            DispatchStage(cmd, g_gpu.st_setup, cb, srvs, 2, uavs, 7, smps, 1, 1, 1, is_d3d11, d3d11_save.ctx);

            cmd->barrier(2, bar_srv, u_srv, u_uav);
        }

        // --- Pass 2: CS_BuildRowHistogram ---
        {
            const resource bar_srv[2] = { g_gpu.tex_apl_prev.res, g_gpu.tex_fast_pq_nits.res };
            const resource_usage u_uav[2] = { resource_usage::unordered_access, resource_usage::unordered_access };
            const resource_usage u_srv[2] = { resource_usage::shader_resource, resource_usage::shader_resource };
            cmd->barrier(2, bar_srv, u_uav, u_srv);

            const resource bar_rw[4] = {
                g_gpu.tex_row_hist_count.res, g_gpu.tex_row_hist_offset10.res,
                g_gpu.tex_row_hist_max_nits.res, g_gpu.tex_row_meta.res
            };
            const resource_usage u_uav4[4] = {
                resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access
            };
            cmd->barrier(4, bar_rw, u_uav4, u_uav4);

            const resource_view srvs[3] = { active_src_srv, g_gpu.tex_apl_prev.srv, g_gpu.tex_fast_pq_nits.srv };
            const resource_view uavs[4] = {
                g_gpu.tex_row_hist_count.uav, g_gpu.tex_row_hist_offset10.uav,
                g_gpu.tex_row_hist_max_nits.uav, g_gpu.tex_row_meta.uav
            };
            DispatchStage(cmd, g_gpu.st_build, cb, srvs, 3, uavs, 4, smps,
                          cb.TileCountX, cb.RollingRowSlots, 1, is_d3d11, d3d11_save.ctx);

            cmd->barrier(2, bar_srv, u_srv, u_uav);
        }

        // --- Pass 3: CS_SolveSmoothAndBuildLUT (2 groups: APL/LUT + neural pan motion) ---
        {
            const resource bar_srv[7] = {
                g_gpu.tex_apl_prev.res, g_gpu.tex_row_hist_count.res, g_gpu.tex_row_hist_offset10.res,
                g_gpu.tex_row_hist_max_nits.res, g_gpu.tex_row_meta.res, g_gpu.tex_apl_clock.res,
                g_gpu.tex_fast_pq_nits.res
            };
            const resource_usage u_uav[7] = {
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access
            };
            const resource_usage u_srv[7] = {
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource
            };
            cmd->barrier(7, bar_srv, u_uav, u_srv);

            const resource_view srvs[8] = {
                active_src_srv, g_gpu.tex_apl_prev.srv, g_gpu.tex_row_hist_count.srv,
                g_gpu.tex_row_hist_offset10.srv, g_gpu.tex_row_hist_max_nits.srv,
                g_gpu.tex_row_meta.srv, g_gpu.tex_apl_clock.srv,
                g_gpu.tex_fast_pq_nits.srv // 1-channel R32_FLOAT dummy t7 (Pre-UI HUD delta is WuWa-only)
            };
            const resource_view uavs[8] = {
                g_gpu.tex_apl.uav, g_gpu.tex_boost_params.uav, g_gpu.tex_apl_instant.uav,
                g_gpu.tex_pq_frame_nits.uav, g_gpu.tex_pq_frame_boost.uav,
                g_gpu.tex_neural_prev.uav, g_gpu.tex_neural_clock.uav, g_gpu.tex_neural_state.uav
            };
            DispatchStage(cmd, g_gpu.st_solve, cb, srvs, 8, uavs, 8, smps, 2, 1, 1, is_d3d11, d3d11_save.ctx);

            cmd->barrier(7, bar_srv, u_srv, u_uav);
        }

        // Prepare SRVs needed by HL passes & CS_MainBoost
        {
            const bool run_main_bilateral = (cfg_snap.boost_mode != 0 && cfg_snap.enable_eotf_boost &&
                                             cfg_snap.highlight_contrast_strength > 0.01f && cfg_snap.boost_roll_off > 0.0f);
            const resource bar_main[7] = {
                g_gpu.tex_apl.res, g_gpu.tex_boost_params.res, g_gpu.tex_apl_instant.res,
                g_gpu.tex_pq_frame_nits.res, g_gpu.tex_pq_frame_boost.res, g_gpu.tex_neural_state.res,
                g_gpu.tex_hlpq_a.res
            };
            const resource_usage u_uav[7] = {
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access
            };
            const resource_usage u_srv[7] = {
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource
            };
            cmd->barrier(run_main_bilateral ? 6u : 7u, bar_main, u_uav, u_srv);

            // --- Passes 4 & 5: Optional Highlight Bilateral Contrast (Full mode only!) ---
            if (run_main_bilateral) {
                const resource_view srvs_h[3] = { active_src_srv, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv };
                const resource_view uavs_h[1] = { g_gpu.tex_hlpq_b.uav };
                DispatchStage(cmd, g_gpu.st_hl_h, cb, srvs_h, 3, uavs_h, 1, smps,
                              (cb.HalfWidth + 127u) / 128u, (cb.HalfHeight + 3u) / 4u, 1, is_d3d11, d3d11_save.ctx);

                cmd->barrier(g_gpu.tex_hlpq_b.res, resource_usage::unordered_access, resource_usage::shader_resource);
                const resource_view srvs_v[2] = { g_gpu.tex_hlpq_b.srv, g_gpu.tex_boost_params.srv };
                const resource_view uavs_v[1] = { g_gpu.tex_hlpq_a.uav };
                DispatchStage(cmd, g_gpu.st_hl_v, cb, srvs_v, 2, uavs_v, 1, smps,
                              (cb.HalfWidth + 15u) / 16u, (cb.HalfHeight + 127u) / 128u, 1, is_d3d11, d3d11_save.ctx);
                const resource hl_done_res[2] = { g_gpu.tex_hlpq_b.res, g_gpu.tex_hlpq_a.res };
                const resource_usage hl_done_old[2] = { resource_usage::shader_resource, resource_usage::unordered_access };
                const resource_usage hl_done_new[2] = { resource_usage::unordered_access, resource_usage::shader_resource };
                cmd->barrier(2, hl_done_res, hl_done_old, hl_done_new);
            }

            // --- Pass 6: CS_MainBoostInPlace (D3D12 zero-copy UAV when sharpen off) or CS_MainBoost + copy ---
            const resource_view direct_uav = (!is_d3d11 && use_direct_target_srv && !need_clean_shot_copy &&
                                              !cfg_snap.enable_neural_sharpen && g_gpu.st_main_inplace.pipe.handle != 0)
                ? GetOrCreateTargetUavLocked(dev, target_res, tdesc, is_swapchain_bb)
                : resource_view{ 0 };
            if (out_hl_stats)
                out_hl_stats->main_used_uav = (direct_uav.handle != 0);
            if (direct_uav.handle != 0) {
                cmd->barrier(target_res, resource_usage::shader_resource, resource_usage::unordered_access);
                const resource_view srvs_ip[7] = {
                    g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                    g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                    g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                };
                const resource_view uavs_ip[1] = { direct_uav };
                DispatchStage(cmd, g_gpu.st_main_inplace, cb, srvs_ip, 7, uavs_ip, 1, smps,
                              (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1, false, nullptr);

                if (target_state != resource_usage::unordered_access)
                    cmd->barrier(target_res, resource_usage::unordered_access, target_state);
            } else {
                const resource_view srvs_m[8] = {
                    active_src_srv, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                    g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                    g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                };
                const resource_view uavs_m[1] = { out_tex.uav };
                DispatchStage(cmd, g_gpu.st_main, cb, srvs_m, 8, uavs_m, 1, smps,
                              (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1, is_d3d11, d3d11_save.ctx);

                // Copy out_tex -> target_res and restore target_res back to target_state
                const resource copy_res[2] = { out_tex.res, target_res };
                const resource_usage target_cur_st = use_direct_target_srv ? resource_usage::shader_resource : target_state;
                const resource_usage copy_old[2] = { resource_usage::unordered_access, target_cur_st };
                const resource_usage copy_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                cmd->barrier(2, copy_res, copy_old, copy_mid);
                cmd->copy_resource(out_tex.res, target_res);
                const resource_usage copy_done[2] = { resource_usage::unordered_access, target_state };
                cmd->barrier(2, copy_res, copy_mid, copy_done);
            }

            // Multi-handoff DLSS-G consistency: replay Pass 6 using the exact solved frame LUT onto
            // Streamline's pre-UI HUDLess leaf copies (rebuilding half-res bilateral base ONCE per unique
            // pre-UI snapshot, ordering UAV-capable primaries first, batching barriers, and DMA-copying
            // boosted output to pixel-identical sibling leaves).
            if (hudless_replays && !hudless_replays->empty() && !is_d3d11) {
                struct PreparedHlTarget {
                    DerivedReplayTarget ht{};
                    format              norm_fmt = format::unknown;
                    uint32_t            usage = 0;
                    int                 h_mode = 0;
                    resource_view       srv{ 0 };
                    resource_view       uav{ 0 };
                };
                PreparedHlTarget prepared[8];
                size_t prep_count = 0;
                const bool allow_hl_uav = (!cfg_snap.enable_neural_sharpen && g_gpu.st_main_inplace.pipe.handle != 0);
                const auto bb_cs = static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire));
                for (const auto &ht : *hudless_replays) {
                    if (prep_count >= 8u || !ht.res.handle || ht.res.handle == target_res.handle)
                        continue;
                    const resource_desc hdesc = dev->get_resource_desc(ht.res);
                    if (hdesc.type != resource_type::texture_2d ||
                        hdesc.texture.width != tdesc.texture.width ||
                        hdesc.texture.height != tdesc.texture.height ||
                        !IsSwapchainHdrFormat(hdesc.texture.format))
                        continue;
                    const format h_norm_fmt = NormalizeColorViewFormat(hdesc.texture.format);
                    const int h_mode = DetectSwapchainInputMode(bb_cs, hdesc.texture.format);
                    if (h_mode != 0 && h_mode != 1)
                        continue;
                    PreparedHlTarget &pe = prepared[prep_count++];
                    pe.ht = ht;
                    pe.norm_fmt = h_norm_fmt;
                    pe.usage = static_cast<uint32_t>(hdesc.usage);
                    pe.h_mode = h_mode;
                    pe.srv = GetOrCreateTargetSrvLocked(dev, ht.res, hdesc, false);
                    pe.uav = allow_hl_uav ? GetOrCreateTargetUavLocked(dev, ht.res, hdesc, false) : resource_view{ 0 };
                }

                if (prep_count > 1u) {
                    std::stable_sort(prepared, prepared + prep_count,
                        [](const PreparedHlTarget &a, const PreparedHlTarget &b) {
                            if (a.ht.snapshot_key != b.ht.snapshot_key)
                                return a.ht.snapshot_key < b.ht.snapshot_key;
                            if (a.norm_fmt != b.norm_fmt)
                                return static_cast<uint32_t>(a.norm_fmt) < static_cast<uint32_t>(b.norm_fmt);
                            if (a.ht.full_copy != b.ht.full_copy)
                                return a.ht.full_copy && !b.ht.full_copy;
                            const bool a_uav = (a.uav.handle != 0);
                            const bool b_uav = (b.uav.handle != 0);
                            if (a_uav != b_uav)
                                return a_uav && !b_uav;
                            const bool a_srv = (a.srv.handle != 0);
                            const bool b_srv = (b.srv.handle != 0);
                            return a_srv && !b_srv;
                        });
                }

                const bool need_hl_bilateral = run_main_bilateral;
                uint64_t hl_bilateral_snap_key = 0;
                uint64_t cached_hl_snap_key = 0;
                format   cached_hl_norm_fmt = format::unknown;
                resource cached_hl_src{ 0 };
                resource_usage cached_hl_orig_state = resource_usage::undefined;
                bool     cached_hl_in_copy_source = false;
                bool     out_tex_in_copy_source = false;

                auto flush_held_copy_sources = [&]() {
                    if (out_tex_in_copy_source) {
                        cmd->barrier(out_tex.res, resource_usage::copy_source, resource_usage::unordered_access);
                        out_tex_in_copy_source = false;
                    }
                    if (cached_hl_in_copy_source) {
                        if (cached_hl_src.handle != 0 && cached_hl_orig_state != resource_usage::copy_source)
                            cmd->barrier(cached_hl_src, resource_usage::copy_source, cached_hl_orig_state);
                        cached_hl_in_copy_source = false;
                    }
                };

                auto record_leaf_diag = [&](const PreparedHlTarget &pe_d, uint8_t path_code) {
                    if (!out_hl_stats || out_hl_stats->leaf_count >= 8u)
                        return;
                    HudlessLeafDiag &ld = out_hl_stats->leaves[out_hl_stats->leaf_count++];
                    ld.res = pe_d.ht.res.handle;
                    ld.snap = pe_d.ht.snapshot_key;
                    ld.fmt = static_cast<uint32_t>(pe_d.norm_fmt);
                    ld.usage = pe_d.usage;
                    ld.state = static_cast<uint32_t>(pe_d.ht.state);
                    ld.first_state = static_cast<uint32_t>(pe_d.ht.first_barrier_state);
                    ld.barriers = pe_d.ht.barrier_count;
                    ld.full_copy = pe_d.ht.full_copy ? 1u : 0u;
                    ld.uav_cap = (pe_d.uav.handle != 0) ? 1u : 0u;
                    ld.srv_cap = (pe_d.srv.handle != 0) ? 1u : 0u;
                    ld.path = path_code;
                };

                for (size_t idx = 0; idx < prep_count; ++idx) {
                    const PreparedHlTarget &pe = prepared[idx];
                    const DerivedReplayTarget &ht = pe.ht;
                    const format h_norm_fmt = pe.norm_fmt;
                    const bool has_next_matching_sibling =
                        (idx + 1u < prep_count && ht.full_copy && ht.snapshot_key != 0 &&
                         prepared[idx + 1u].ht.full_copy &&
                         prepared[idx + 1u].ht.snapshot_key == ht.snapshot_key &&
                         prepared[idx + 1u].norm_fmt == h_norm_fmt);

                    // Fast-path: pixel-identical full-copy sibling leaf from the exact same unmodified
                    // pre-UI snapshot -> hardware CopyResource instead of rerunning bilateral + MainBoost.
                    if (ht.full_copy && ht.snapshot_key != 0 &&
                        ht.snapshot_key == cached_hl_snap_key && h_norm_fmt == cached_hl_norm_fmt) {
                        if (out_tex_in_copy_source && out_tex.res.handle != 0) {
                            if (ht.state != resource_usage::copy_dest)
                                cmd->barrier(ht.res, ht.state, resource_usage::copy_dest);
                            cmd->copy_resource(out_tex.res, ht.res);
                            if (!has_next_matching_sibling) {
                                if (ht.state != resource_usage::copy_dest) {
                                    const resource r2[2] = { out_tex.res, ht.res };
                                    const resource_usage o2[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                                    const resource_usage n2[2] = { resource_usage::unordered_access, ht.state };
                                    cmd->barrier(2, r2, o2, n2);
                                } else {
                                    cmd->barrier(out_tex.res, resource_usage::copy_source, resource_usage::unordered_access);
                                }
                                out_tex_in_copy_source = false;
                            } else if (ht.state != resource_usage::copy_dest) {
                                cmd->barrier(ht.res, resource_usage::copy_dest, ht.state);
                            }
                            if (out_hl_stats) out_hl_stats->dma_copies++;
                            record_leaf_diag(pe, 4u);
                            continue;
                        }
                        if (cached_hl_in_copy_source && cached_hl_src.handle != 0 && cached_hl_src.handle != ht.res.handle) {
                            if (ht.state != resource_usage::copy_dest)
                                cmd->barrier(ht.res, ht.state, resource_usage::copy_dest);
                            cmd->copy_resource(cached_hl_src, ht.res);
                            if (!has_next_matching_sibling) {
                                const bool restore_src = (cached_hl_orig_state != resource_usage::copy_source);
                                const bool restore_dst = (ht.state != resource_usage::copy_dest);
                                if (restore_src && restore_dst) {
                                    const resource r2[2] = { cached_hl_src, ht.res };
                                    const resource_usage o2[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                                    const resource_usage n2[2] = { cached_hl_orig_state, ht.state };
                                    cmd->barrier(2, r2, o2, n2);
                                } else if (restore_src) {
                                    cmd->barrier(cached_hl_src, resource_usage::copy_source, cached_hl_orig_state);
                                } else if (restore_dst) {
                                    cmd->barrier(ht.res, resource_usage::copy_dest, ht.state);
                                }
                                cached_hl_in_copy_source = false;
                            } else if (ht.state != resource_usage::copy_dest) {
                                cmd->barrier(ht.res, resource_usage::copy_dest, ht.state);
                            }
                            if (out_hl_stats) out_hl_stats->dma_copies++;
                            record_leaf_diag(pe, 4u);
                            continue;
                        }
                    }

                    flush_held_copy_sources();

                    AddonCB cb_h = cb;
                    cb_h.EffectiveInputMode = pe.h_mode;
                    cb_h.ShowOSD = 0u;

                    resource_usage cur_h_st = ht.state;
                    bool src0_copied = false;
                    const auto copy_ht_to_src0 = [&]() -> bool {
                        if (src0_copied) return true;
                        if (need_clean_shot_copy || !g_gpu.io.src[0].srv.handle ||
                            h_norm_fmt != g_gpu.io.fmt)
                            return false;
                        if (cur_h_st != resource_usage::copy_source) {
                            const resource r2[2] = { ht.res, g_gpu.io.src[0].res };
                            const resource_usage o2[2] = { cur_h_st, resource_usage::shader_resource };
                            const resource_usage n2[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                            cmd->barrier(2, r2, o2, n2);
                        } else {
                            cmd->barrier(g_gpu.io.src[0].res, resource_usage::shader_resource, resource_usage::copy_dest);
                        }
                        cmd->copy_resource(ht.res, g_gpu.io.src[0].res);
                        cmd->barrier(g_gpu.io.src[0].res, resource_usage::copy_dest, resource_usage::shader_resource);
                        cur_h_st = resource_usage::copy_source;
                        src0_copied = true;
                        return true;
                    };

                    if (need_hl_bilateral && (ht.snapshot_key == 0 || hl_bilateral_snap_key != ht.snapshot_key)) {
                        resource_view hl_src = pe.srv;
                        if (hl_src.handle != 0) {
                            if (cur_h_st != resource_usage::shader_resource) {
                                cmd->barrier(ht.res, cur_h_st, resource_usage::shader_resource);
                                cur_h_st = resource_usage::shader_resource;
                            }
                        } else if (copy_ht_to_src0()) {
                            hl_src = g_gpu.io.src[0].srv;
                        }
                        if (hl_src.handle != 0) {
                            cmd->barrier(g_gpu.tex_hlpq_a.res, resource_usage::shader_resource, resource_usage::unordered_access);
                            const resource_view srvs_h[3] = { hl_src, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv };
                            const resource_view uavs_h[1] = { g_gpu.tex_hlpq_b.uav };
                            DispatchStage(cmd, g_gpu.st_hl_h, cb_h, srvs_h, 3, uavs_h, 1, smps,
                                          (cb_h.HalfWidth + 127u) / 128u, (cb_h.HalfHeight + 3u) / 4u, 1, false, nullptr);

                            cmd->barrier(g_gpu.tex_hlpq_b.res, resource_usage::unordered_access, resource_usage::shader_resource);
                            const resource_view srvs_v[2] = { g_gpu.tex_hlpq_b.srv, g_gpu.tex_boost_params.srv };
                            const resource_view uavs_v[1] = { g_gpu.tex_hlpq_a.uav };
                            DispatchStage(cmd, g_gpu.st_hl_v, cb_h, srvs_v, 2, uavs_v, 1, smps,
                                          (cb_h.HalfWidth + 15u) / 16u, (cb_h.HalfHeight + 127u) / 128u, 1, false, nullptr);
                            const resource hl_done_res[2] = { g_gpu.tex_hlpq_b.res, g_gpu.tex_hlpq_a.res };
                            const resource_usage hl_done_old[2] = { resource_usage::shader_resource, resource_usage::unordered_access };
                            const resource_usage hl_done_new[2] = { resource_usage::unordered_access, resource_usage::shader_resource };
                            cmd->barrier(2, hl_done_res, hl_done_old, hl_done_new);
                            hl_bilateral_snap_key = ht.snapshot_key;
                            if (out_hl_stats) out_hl_stats->bilateral_runs++;
                        }
                    }

                    if (pe.uav.handle != 0) {
                        if (cur_h_st != resource_usage::unordered_access)
                            cmd->barrier(ht.res, cur_h_st, resource_usage::unordered_access);
                        const resource_view srvs_ip[7] = {
                            g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                            g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                            g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                        };
                        const resource_view uavs_ip[1] = { pe.uav };
                        DispatchStage(cmd, g_gpu.st_main_inplace, cb_h, srvs_ip, 7, uavs_ip, 1, smps,
                                      (cb_h.BufferWidth + 15u) / 16u, (cb_h.BufferHeight + 15u) / 16u, 1, false, nullptr);
                        if (out_hl_stats) out_hl_stats->uav_dispatches++;
                        record_leaf_diag(pe, 1u);
                        if (has_next_matching_sibling) {
                            cmd->barrier(ht.res, resource_usage::unordered_access, resource_usage::copy_source);
                            cached_hl_snap_key = ht.snapshot_key;
                            cached_hl_norm_fmt = h_norm_fmt;
                            cached_hl_src = ht.res;
                            cached_hl_orig_state = ht.state;
                            cached_hl_in_copy_source = true;
                        } else if (ht.state != resource_usage::unordered_access) {
                            cmd->barrier(ht.res, resource_usage::unordered_access, ht.state);
                        }
                    } else if (h_norm_fmt == g_gpu.io.fmt && out_tex.uav.handle != 0) {
                        resource_view replay_src = pe.srv;
                        bool used_copy_in = false;
                        if (replay_src.handle != 0) {
                            if (cur_h_st != resource_usage::shader_resource) {
                                cmd->barrier(ht.res, cur_h_st, resource_usage::shader_resource);
                                cur_h_st = resource_usage::shader_resource;
                            }
                        } else if (copy_ht_to_src0()) {
                            replay_src = g_gpu.io.src[0].srv;
                            used_copy_in = true;
                        }
                        if (replay_src.handle != 0) {
                            const resource_view srvs_m[8] = {
                                replay_src, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                                g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                                g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                            };
                            const resource_view uavs_m[1] = { out_tex.uav };
                            DispatchStage(cmd, g_gpu.st_main, cb_h, srvs_m, 8, uavs_m, 1, smps,
                                          (cb_h.BufferWidth + 15u) / 16u, (cb_h.BufferHeight + 15u) / 16u, 1, false, nullptr);
                            if (out_hl_stats) {
                                if (used_copy_in) out_hl_stats->copy_in_dispatches++;
                                else out_hl_stats->srv_out_dispatches++;
                            }
                            record_leaf_diag(pe, used_copy_in ? 3u : 2u);
                            if (cur_h_st != resource_usage::copy_dest) {
                                const resource r2[2] = { out_tex.res, ht.res };
                                const resource_usage o2[2] = { resource_usage::unordered_access, cur_h_st };
                                const resource_usage n2[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                                cmd->barrier(2, r2, o2, n2);
                            } else {
                                cmd->barrier(out_tex.res, resource_usage::unordered_access, resource_usage::copy_source);
                            }
                            cmd->copy_resource(out_tex.res, ht.res);
                            if (has_next_matching_sibling) {
                                if (ht.state != resource_usage::copy_dest)
                                    cmd->barrier(ht.res, resource_usage::copy_dest, ht.state);
                                cached_hl_snap_key = ht.snapshot_key;
                                cached_hl_norm_fmt = h_norm_fmt;
                                cached_hl_src = { 0 };
                                out_tex_in_copy_source = true;
                            } else if (ht.state != resource_usage::copy_dest) {
                                const resource r2[2] = { out_tex.res, ht.res };
                                const resource_usage o2[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                                const resource_usage n2[2] = { resource_usage::unordered_access, ht.state };
                                cmd->barrier(2, r2, o2, n2);
                            } else {
                                cmd->barrier(out_tex.res, resource_usage::copy_source, resource_usage::unordered_access);
                            }
                        } else {
                            if (cur_h_st != ht.state)
                                cmd->barrier(ht.res, cur_h_st, ht.state);
                            record_leaf_diag(pe, 0u);
                        }
                    } else {
                        if (cur_h_st != ht.state)
                            cmd->barrier(ht.res, cur_h_st, ht.state);
                        record_leaf_diag(pe, 0u);
                    }
                }
                flush_held_copy_sources();
            }

            // Restore SRVs back to UAV initial states for next frame
            cmd->barrier(7, bar_main, u_srv, u_uav);
        }

        if (ts_slot >= 0) {
            cmd->end_query(g_gpu.ts_heap, query_type::timestamp, static_cast<uint32_t>(ts_slot * 2 + 1));
            cmd->copy_query_heap_results(g_gpu.ts_heap, query_type::timestamp,
                                         static_cast<uint32_t>(ts_slot * 2), 2u,
                                         g_gpu.ts_readback, static_cast<uint64_t>(ts_slot) * 2ull * sizeof(uint64_t),
                                         sizeof(uint64_t));
            if (tr) {
                tr->pending_ts_slot = ts_slot;
                g_gpu.ts_in_flight[ts_slot] = true;
            } else if (is_immediate && imm_queue && g_gpu.copy_fence.handle) {
                g_gpu.ts_in_flight[ts_slot] = true;
                g_gpu.ts_fence_val[ts_slot] = 0;
                g_gpu.last_imm_ts_slot = ts_slot;
            }
        }
    }

    if (is_d3d11) {
        d3d11_save.Restore();
    } else if (tr) {
        const bool can_restore_rtvs = ((target_state & resource_usage::render_target) != resource_usage::undefined);
        bool target_was_bound_rtv = false;
        if (!can_restore_rtvs && tr->curr_rtv_count > 0) {
            for (uint32_t r = 0; r < tr->curr_rtv_count; ++r) {
                if (tr->curr_rtv_res[r] == target_res.handle) {
                    target_was_bound_rtv = true;
                    break;
                }
            }
        }
        RestoreD3D12State(cmd, *tr, !target_was_bound_rtv, &d3d12_heap_snap);
    }

    return true;
}

// ============================================================================
// 7. Barrier Pre-FG Trigger + ExecuteCommandList Fence Signal
// ============================================================================

void OnBarrier(command_list *cmd, uint32_t count, const resource *resources,
               const resource_usage *old_states, const resource_usage *new_states) {
    if (!TrackingActive()) return;
    if (!cmd || !resources || !old_states || !new_states || count == 0) return;

    device *dev = cmd->get_device();
    if (!dev) return;

    CmdTrack *tr = FindCmdTrack(cmd);
    if (!IsCmdDirectCached(cmd, tr)) return;

    if (tr && dev->get_api() == device_api::d3d12)
        InvalidateTransitionedRenderTargets(dev, tr, count, resources, new_states);

    if (tr && !tr->tracked_from_reset) return;

    // Track actual D3D12 write-state entry on the active proxy ring buffer so snapshot_key only
    // increments when the GPU can genuinely modify pixels (not on bare OMSetRenderTargets binds).
    const uint64_t active_ring_fast = g_det.active_native_ring_res_fast.load(std::memory_order_relaxed);
    if (active_ring_fast != 0) {
        for (uint32_t i = 0; i < count; ++i) {
            if (resources[i].handle == active_ring_fast) {
                const resource_usage ns = new_states[i];
                if ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                           resource_usage::copy_dest | resource_usage::resolve_dest)) != resource_usage::undefined) {
                    const uint32_t ep = g_det.active_native_write_epoch.fetch_add(1, std::memory_order_relaxed) + 1u;
                    if (IsDiagLogActive()) {
                        char msg[192] = {};
                        std::snprintf(msg, sizeof(msg),
                            "FO32U2P_EOTF_PreFG [diag]: Active ring entered write state res=0x%llX old=0x%X new=0x%X epoch=%u",
                            static_cast<unsigned long long>(active_ring_fast),
                            static_cast<unsigned int>(old_states[i]),
                            static_cast<unsigned int>(ns),
                            ep);
                        reshade::log::message(reshade::log::level::info, msg);
                    }
                }
            }
        }
    }

    // Keep exact D3D12 resource states updated for any tracked pre-final HUDless derived copies
    // BEFORE filtering out copy/non-handoff barriers (lock-free seqlock pre-filter avoids mutex on 99.9% of barriers).
    if (g_det.has_derived_copies.load(std::memory_order_relaxed)) {
        bool any_derived = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (g_det.MayBeDerivedFast(resources[i].handle)) {
                any_derived = true;
                break;
            }
        }
        if (any_derived) {
            std::lock_guard<std::mutex> dlock(g_det.mutex);
            for (uint32_t i = 0; i < count; ++i) {
                const uint64_t rh = resources[i].handle;
                auto dit = g_det.derived_to_root.find(rh);
                if (dit == g_det.derived_to_root.end()) continue;
                auto pit = g_det.pending_derived_copies.find(dit->second);
                if (pit == g_det.pending_derived_copies.end()) continue;
                const resource_usage os = old_states[i];
                const resource_usage ns = new_states[i];
                const bool new_is_write = ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                                                  resource_usage::copy_dest | resource_usage::resolve_dest)) != resource_usage::undefined);
                const bool new_is_noncopy_write = ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                                                          resource_usage::resolve_dest)) != resource_usage::undefined);
                const bool old_is_read = ((os & (resource_usage::shader_resource | resource_usage::copy_source)) != resource_usage::undefined);
                const bool new_is_read = ((ns & (resource_usage::shader_resource | resource_usage::copy_source)) != resource_usage::undefined);
                for (auto &t : pit->second) {
                    if (t.res == rh) {
                        if (!t.state_from_barrier)
                            t.first_barrier_state = ns;
                        t.last_state = ns;
                        t.state_from_barrier = true;
                        if (t.barrier_count < 65535u) t.barrier_count++;
                        if (old_is_read || new_is_read) {
                            if (!t.seen_read_state) {
                                t.read_handoff_idx = g_det.active_native_handoff_idx;
                                t.read_write_epoch = g_det.active_native_write_epoch.load(std::memory_order_acquire);
                            }
                            t.seen_read_state = true;
                        }
                        if (new_is_noncopy_write || (t.seen_read_state && new_is_write))
                            t.consumed_or_overwritten = true;
                    }
                }
            }
        }
    }

    const uint32_t bw  = g_gpu.bb_width.load(std::memory_order_acquire);
    const uint32_t bh  = g_gpu.bb_height.load(std::memory_order_acquire);
    const format   bbf = NormalizeColorViewFormat(static_cast<format>(g_gpu.bb_format.load(std::memory_order_acquire)));
    if (bw == 0 || bh == 0 || bbf == format::unknown) return;

    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t rh = resources[i].handle;
        if (!rh) continue;

        const resource_usage o = old_states[i];
        const resource_usage n = new_states[i];
        const bool is_rtv_handoff = ((o & resource_usage::render_target) != resource_usage::undefined);
        const bool was_written_usage =
            is_rtv_handoff ||
            ((o & (resource_usage::unordered_access | resource_usage::copy_dest)) != resource_usage::undefined);
        const bool is_handoff =
            ((n & (resource_usage::general | resource_usage::present | resource_usage::copy_source | resource_usage::shader_resource)) != resource_usage::undefined) &&
            ((n & (resource_usage::render_target | resource_usage::copy_dest | resource_usage::unordered_access)) == resource_usage::undefined);
        if (!was_written_usage || !is_handoff || o == n)
            continue;

        format res_norm_fmt = format::unknown;
        {
            std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
            if (g_swapchain_backbuffers.find(rh) == g_swapchain_backbuffers.end()) {
                auto it = g_fullres_resources.find(rh);
                if (it != g_fullres_resources.end() &&
                    it->second.width == bw && it->second.height == bh &&
                    IsSwapchainHdrFormat(it->second.fmt))
                    res_norm_fmt = NormalizeColorViewFormat(it->second.fmt);
            }
        }
        if (res_norm_fmt == format::unknown) continue;

        bool should_trigger = false;
        const bool diag_on = IsDiagLogActive();
        bool diag_skip_boosted = false;
        bool diag_skip_non_rtv = false;
        bool diag_wait_final = false;
        uint32_t diag_h_idx = 0;
        uint32_t diag_h_target = 1;
        uint32_t diag_promoted_n = 0;
        uint32_t diag_pruned_consumed = 0;
        std::vector<DerivedReplayTarget> hudless_replays;
        std::vector<DerivedReplayTarget> pruned_leaves;
        {
            std::lock_guard<std::mutex> dlock(g_det.mutex);
            if (g_det.disqualified_this_frame.find(rh) != g_det.disqualified_this_frame.end() ||
                g_det.known_midframe_resources.find(rh) != g_det.known_midframe_resources.end())
                continue;

            const bool rtv_ok = is_rtv_handoff || (tr && tr->WasRtvWritten(rh));

            g_det.transitioned_this_frame.insert(rh);
            g_det.has_transitioned_this_frame.store(true, std::memory_order_relaxed);
            if (tr) tr->MarkTransitioned(rh);

            auto &cand = g_det.candidates[rh];
            cand.norm_fmt = res_norm_fmt;
            cand.exact_bbf_match = (res_norm_fmt == bbf);
            if (rtv_ok)
                cand.seen_rtv_write = true;

            if (g_det.locked_ring_rtv_only && !rtv_ok) {
                diag_skip_non_rtv = diag_on;
            } else {
                // Only trigger on buffers verified in OnPresent (never speculatively insert mid-frame RTs here)
                const bool in_ring = (g_det.locked_ring.find(rh) != g_det.locked_ring.end());
                if (in_ring) {
                    const uint64_t now_ms = GetSteadyNowMs();
                    const bool single_buf_ring = (g_det.locked_ring.size() <= 1u);
                    const bool is_new_native_frame =
                        (g_det.active_native_ring_res == 0) ||
                        (rh != g_det.active_native_ring_res) ||
                        (single_buf_ring &&
                         g_det.active_native_handoff_idx >= g_det.learned_handoffs_per_frame &&
                         g_det.frame_id > g_det.active_native_last_frame_id) ||
                        (now_ms >= g_det.active_native_last_ms && (now_ms - g_det.active_native_last_ms) >= 100ull);

                    if (is_new_native_frame) {
                        if (g_det.active_native_ring_res != 0 && g_det.active_native_handoff_idx > 0) {
                            const uint32_t prev_cnt = (std::min)(g_det.active_native_handoff_idx, 4u);
                            if (prev_cnt > g_det.learned_handoffs_per_frame) {
                                g_det.stable_lower_handoff_frames = 0;
                                g_det.stable_higher_handoff_frames++;
                                if (!g_det.has_demoted_handoffs || g_det.stable_higher_handoff_frames >= 2u) {
                                    g_det.learned_handoffs_per_frame = prev_cnt;
                                    g_det.stable_higher_handoff_frames = 0;
                                    diag_promoted_n = prev_cnt;
                                }
                            } else if (prev_cnt < g_det.learned_handoffs_per_frame) {
                                g_det.stable_higher_handoff_frames = 0;
                                g_det.stable_lower_handoff_frames++;
                                if (g_det.stable_lower_handoff_frames >= 3u) {
                                    g_det.learned_handoffs_per_frame = prev_cnt;
                                    g_det.stable_lower_handoff_frames = 0;
                                    g_det.has_demoted_handoffs = true;
                                    diag_promoted_n = prev_cnt;
                                }
                            } else {
                                g_det.stable_lower_handoff_frames = 0;
                                g_det.stable_higher_handoff_frames = 0;
                            }
                        }
                        g_det.SetActiveNativeRingResLocked(rh);
                        g_det.active_native_handoff_idx = 0;
                        g_det.active_native_boosted = false;
                        g_det.pending_derived_copies.clear();
                        g_det.derived_to_root.clear();
                        g_det.RefreshDerivedFastLocked();
                        if (g_det.boosted_resources.erase(rh) > 0)
                            g_det.RefreshBoostedFastLocked();
                    }

                    g_det.active_native_handoff_idx++;
                    const uint32_t handoff_prev_write_epoch = g_det.active_native_write_epoch.exchange(0, std::memory_order_acq_rel);
                    g_det.active_native_last_frame_id = g_det.frame_id;
                    g_det.active_native_last_ms = now_ms;
                    diag_h_idx = g_det.active_native_handoff_idx;
                    diag_h_target = g_det.learned_handoffs_per_frame;

                    const bool already_boosted =
                        g_det.active_native_boosted ||
                        (g_det.boosted_resources.find(rh) != g_det.boosted_resources.end());
                    const bool gate_ok = g_det.locked_ring_rtv_only
                        ? !already_boosted
                        : (!g_det.boosted_this_native_frame && !already_boosted);

                    if (gate_ok && diag_h_idx >= diag_h_target) {
                        g_det.active_native_boosted = true;
                        g_det.boosted_this_native_frame = true;
                        g_det.boosted_resources[rh] = g_det.present_seq;
                        g_det.presents_without_prefg = 0;
                        g_det.allow_standard_fallback = false;
                        should_trigger = true;

                        auto pit = g_det.pending_derived_copies.find(rh);
                        if (pit != g_det.pending_derived_copies.end()) {
                            for (auto &t : pit->second) {
                                if (!t.is_leaf || t.boosted_this_frame)
                                    continue;
                                const uint32_t copy_handoff = static_cast<uint32_t>(t.snapshot_key >> 32);
                                const uint32_t copy_epoch   = static_cast<uint32_t>(t.snapshot_key & 0xFFFFFFFFull);
                                const bool root_wrote_after_read =
                                    t.seen_read_state &&
                                    (diag_h_idx > t.read_handoff_idx ||
                                     (diag_h_idx == t.read_handoff_idx && handoff_prev_write_epoch > t.read_write_epoch));
                                const bool is_mid_pass_ui_scratch =
                                    (copy_epoch >= 1u) && (copy_handoff < diag_h_idx) && root_wrote_after_read;
                                if (t.consumed_or_overwritten || is_mid_pass_ui_scratch) {
                                    t.boosted_this_frame = true;
                                    diag_pruned_consumed++;
                                    if (diag_on) {
                                        pruned_leaves.push_back(DerivedReplayTarget{
                                            resource{ t.res }, t.last_state, t.first_barrier_state,
                                            t.barrier_count, t.snapshot_key, t.full_copy,
                                            static_cast<uint8_t>(t.consumed_or_overwritten ? 1u : 2u)
                                        });
                                    }
                                    continue;
                                }
                                if (t.recorded_cmd == cmd || t.state_from_barrier) {
                                    t.boosted_this_frame = true;
                                    hudless_replays.push_back(DerivedReplayTarget{
                                        resource{ t.res }, t.last_state, t.first_barrier_state,
                                        t.barrier_count, t.snapshot_key, t.full_copy, 0u
                                    });
                                    g_det.boosted_resources[t.res] = g_det.present_seq;
                                    g_det.disqualified_this_frame.insert(t.res);
                                }
                            }
                        }
                        g_det.RefreshBoostedFastLocked();
                    } else if (gate_ok && diag_h_idx < diag_h_target) {
                        diag_wait_final = diag_on;
                    } else if (already_boosted) {
                        diag_skip_boosted = diag_on;
                    }
                }
            }
        }

        if (diag_on && diag_promoted_n != 0) {
            char msg[192] = {};
            std::snprintf(msg, sizeof(msg),
                "FO32U2P_EOTF_PreFG [diag]: Learned multi-handoff count=%u per native frame",
                diag_promoted_n);
            reshade::log::message(reshade::log::level::info, msg);
        }

        if (diag_skip_non_rtv || diag_skip_boosted || diag_wait_final) {
            char msg[192] = {};
            if (diag_wait_final) {
                std::snprintf(msg, sizeof(msg),
                    "FO32U2P_EOTF_PreFG [diag]: Waiting for final Post-UI handoff res=0x%llX old=0x%X new=0x%X (%u/%u)",
                    static_cast<unsigned long long>(rh),
                    static_cast<unsigned int>(o),
                    static_cast<unsigned int>(n),
                    diag_h_idx, diag_h_target);
            } else {
                std::snprintf(msg, sizeof(msg),
                    "FO32U2P_EOTF_PreFG [diag]: Skipped barrier res=0x%llX old=0x%X new=0x%X reason=%s",
                    static_cast<unsigned long long>(rh),
                    static_cast<unsigned int>(o),
                    static_cast<unsigned int>(n),
                    diag_skip_boosted ? "already_boosted" : "non_rtv_handoff");
            }
            reshade::log::message(reshade::log::level::info, msg);
        }

        if (should_trigger) {
            const bool capture_only = g_screenshot_pending_next_present.load(std::memory_order_acquire) ||
                                      !g_addon_active_fast.load(std::memory_order_acquire);
            HudlessReplayStats hl_stats{};
            hl_stats.pruned_consumed = diag_pruned_consumed;
            const bool ran = RunBoostOnTarget(cmd, resources[i], n, false, nullptr, capture_only,
                                              hudless_replays.empty() ? nullptr : &hudless_replays,
                                              diag_on ? &hl_stats : nullptr);
            if (ran) {
                g_gpu.running_prefg.store(true, std::memory_order_release);
                if (diag_on) {
                    char msg[320] = {};
                    std::snprintf(msg, sizeof(msg),
                        "FO32U2P_EOTF_PreFG [diag]: Triggered Pre-FG boost res=0x%llX old=0x%X new=0x%X handoff=%u/%u hudless_replays=%zu (uav=%u srv_out=%u copy_in=%u dma=%u bilat=%u pruned=%u) main_uav=%d capture_only=%d",
                        static_cast<unsigned long long>(rh),
                        static_cast<unsigned int>(o),
                        static_cast<unsigned int>(n),
                        diag_h_idx, diag_h_target,
                        hudless_replays.size(),
                        hl_stats.uav_dispatches,
                        hl_stats.srv_out_dispatches,
                        hl_stats.copy_in_dispatches,
                        hl_stats.dma_copies,
                        hl_stats.bilateral_runs,
                        hl_stats.pruned_consumed,
                        hl_stats.main_used_uav ? 1 : 0,
                        capture_only ? 1 : 0);
                    reshade::log::message(reshade::log::level::info, msg);
                    static constexpr const char *kPathNames[5] = { "skip", "uav", "srv_out", "copy_in", "dma" };
                    for (uint32_t li = 0; li < hl_stats.leaf_count && li < 8u; ++li) {
                        const HudlessLeafDiag &ld = hl_stats.leaves[li];
                        const char *pname = (ld.path < 5u) ? kPathNames[ld.path] : "unk";
                        std::snprintf(msg, sizeof(msg),
                            "FO32U2P_EOTF_PreFG [diag]:   HUDless leaf[%u]: res=0x%llX fmt=%u usage=0x%X state=0x%X first=0x%X bar=%u full=%u snap=0x%llX uav=%u srv=%u path=%s",
                            li,
                            static_cast<unsigned long long>(ld.res),
                            ld.fmt, ld.usage, ld.state, ld.first_state,
                            static_cast<unsigned int>(ld.barriers),
                            static_cast<unsigned int>(ld.full_copy),
                            static_cast<unsigned long long>(ld.snap),
                            static_cast<unsigned int>(ld.uav_cap),
                            static_cast<unsigned int>(ld.srv_cap),
                            pname);
                        reshade::log::message(reshade::log::level::info, msg);
                    }
                    for (const auto &pl : pruned_leaves) {
                        const char *preason = (pl.prune_reason == 2u) ? "mid_pass_ui_scratch" : "consumed_before_handoff";
                        std::snprintf(msg, sizeof(msg),
                            "FO32U2P_EOTF_PreFG [diag]:   HUDless leaf[pruned]: res=0x%llX state=0x%X first=0x%X bar=%u full=%u snap=0x%llX reason=%s",
                            static_cast<unsigned long long>(pl.res.handle),
                            static_cast<unsigned int>(pl.state),
                            static_cast<unsigned int>(pl.first_barrier_state),
                            static_cast<unsigned int>(pl.barrier_count),
                            pl.full_copy ? 1u : 0u,
                            static_cast<unsigned long long>(pl.snapshot_key),
                            preason);
                        reshade::log::message(reshade::log::level::info, msg);
                    }
                }
            } else {
                std::lock_guard<std::mutex> dlock(g_det.mutex);
                g_det.active_native_boosted = false;
                g_det.boosted_resources.erase(rh);
                g_det.RefreshBoostedFastLocked();
            }
            break;
        }
    }
}

void OnExecuteCommandList(command_queue *queue, command_list *cmd) {
    if (!queue || !cmd) return;
    if (static_cast<uint32_t>(queue->get_type() & command_queue_type::graphics) != 0)
        g_queue.store(queue, std::memory_order_release);
    CmdTrack *tr = FindCmdTrack(cmd);
    if (!tr) return;

    // Inter-CL submit-time mid-frame vs EOF tracking in exact GPU queue execution order.
    // Never let a downstream copy-only write (e.g. Streamline staging CopyResource) disqualify an RTV-written EOF candidate.
    if (((tr->written_fullres_count > 0 || tr->rtv_written_fullres_count > 0) &&
         g_det.has_executed_transitions.load(std::memory_order_relaxed)) ||
        tr->transitioned_fullres_count > 0) {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.seen_execute_cmd_list = true;
        if (tr->rtv_written_fullres_count > 0 && !g_det.executed_transitions_this_frame.empty()) {
            for (uint32_t wi = 0; wi < tr->rtv_written_fullres_count; ++wi) {
                const uint64_t active_res = tr->rtv_written_fullres[wi];
                for (auto it = g_det.executed_transitions_this_frame.begin();
                     it != g_det.executed_transitions_this_frame.end();) {
                    // Never evict an already-verified locked ring buffer across CLs (2-frame-in-flight pipelining
                    // submits CL(P_next) before Streamline's async Present clears P_prev from executed_transitions),
                    // and never permanently banish inter-CL candidates to known_midframe_resources.
                    if (*it != active_res && g_det.locked_ring.find(*it) == g_det.locked_ring.end()) {
                        DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                        it = g_det.executed_transitions_this_frame.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        } else if (tr->written_fullres_count > 0 && !g_det.executed_transitions_this_frame.empty() && !g_det.locked_ring_rtv_only) {
            for (uint32_t wi = 0; wi < tr->written_fullres_count; ++wi) {
                const uint64_t active_res = tr->written_fullres[wi];
                for (auto it = g_det.executed_transitions_this_frame.begin();
                     it != g_det.executed_transitions_this_frame.end();) {
                    auto cit = g_det.candidates.find(*it);
                    const bool earlier_is_rtv = (cit != g_det.candidates.end() && cit->second.seen_rtv_write);
                    const bool earlier_is_locked = (g_det.locked_ring.find(*it) != g_det.locked_ring.end());
                    if (*it != active_res && !earlier_is_rtv && !earlier_is_locked) {
                        DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                        it = g_det.executed_transitions_this_frame.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }
        for (uint32_t ti = 0; ti < tr->transitioned_fullres_count; ++ti) {
            const uint64_t rh = tr->transitioned_fullres[ti];
            if (g_det.disqualified_this_frame.find(rh) == g_det.disqualified_this_frame.end() &&
                g_det.known_midframe_resources.find(rh) == g_det.known_midframe_resources.end()) {
                g_det.executed_transitions_this_frame.insert(rh);
                g_det.has_executed_transitions.store(true, std::memory_order_relaxed);
            }
        }
    }
    tr->written_fullres_count = 0;
    tr->rtv_written_fullres_count = 0;
    tr->transitioned_fullres_count = 0;

    const int src_slot = tr->pending_src_slot;
    const int ts_slot  = tr->pending_ts_slot;
    tr->pending_src_slot = -1;
    tr->pending_ts_slot  = -1;
    if (src_slot < 0 && ts_slot < 0) return;

    std::lock_guard<std::mutex> glock(g_gpu.mutex);
    if (g_gpu.copy_fence.handle) {
        const uint64_t val = ++g_gpu.next_fence_val;
        if (queue->signal(g_gpu.copy_fence, val)) {
            if (src_slot >= 0) {
                g_gpu.io.slot_fence_val[src_slot] = val;
                g_gpu.io.slot_valid[src_slot] = true;
                g_gpu.io.last_captured_slot = src_slot;
            }
            if (ts_slot >= 0) {
                g_gpu.ts_fence_val[ts_slot] = val;
            }
        } else if (ts_slot >= 0) {
            g_gpu.ts_in_flight[ts_slot] = false;
            g_gpu.ts_fence_val[ts_slot] = 0;
        }
    } else if (ts_slot >= 0) {
        g_gpu.ts_in_flight[ts_slot] = false;
        g_gpu.ts_fence_val[ts_slot] = 0;
    }
}

// ============================================================================
// 8. Swapchain / Present / ReShadePresent Lifecycle
// ============================================================================

void UpdateSwapchainMetadata(swapchain *sc) {
    if (!sc) return;
    g_gpu.bb_color_space.store(static_cast<int>(sc->get_color_space()), std::memory_order_release);

    const resource bb = sc->get_current_back_buffer();
    if (!bb.handle) return;
    device *dev = sc->get_device();
    if (!dev) return;

    const uint32_t prev_w = g_gpu.bb_width.load(std::memory_order_relaxed);
    const uint32_t prev_h = g_gpu.bb_height.load(std::memory_order_relaxed);
    const uint32_t prev_f = g_gpu.bb_format.load(std::memory_order_relaxed);
    bool meta_changed = (prev_w == 0 || prev_h == 0 || prev_f == 0);

    const resource_desc desc = dev->get_resource_desc(bb);
    if (desc.texture.width != prev_w ||
        desc.texture.height != prev_h ||
        static_cast<uint32_t>(desc.texture.format) != prev_f) {
        g_gpu.bb_width.store(desc.texture.width, std::memory_order_release);
        g_gpu.bb_height.store(desc.texture.height, std::memory_order_release);
        g_gpu.bb_format.store(static_cast<uint32_t>(desc.texture.format), std::memory_order_release);
        meta_changed = true;
    }

    const uint32_t bb_count = sc->get_back_buffer_count();
    uint64_t bbs[16] = {};
    uint32_t valid_bbs = 0;
    for (uint32_t i = 0; i < bb_count && valid_bbs < 16u; ++i) {
        const resource r = sc->get_back_buffer(i);
        if (r.handle) bbs[valid_bbs++] = r.handle;
    }
    bool bbs_changed = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_swapchain_backbuffers.size() != valid_bbs) {
            bbs_changed = true;
        } else {
            for (uint32_t i = 0; i < valid_bbs; ++i) {
                if (g_swapchain_backbuffers.find(bbs[i]) == g_swapchain_backbuffers.end()) {
                    bbs_changed = true;
                    break;
                }
            }
        }
    }
    if (bbs_changed) {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_swapchain_backbuffers.clear();
        for (uint32_t i = 0; i < valid_bbs; ++i)
            g_swapchain_backbuffers.insert(bbs[i]);
        meta_changed = true;
    }

    if (meta_changed) {
        bool supports_srv = false;
        bool supports_uav = false;
        if (const uint64_t nat = sc->get_native()) {
            const device_api api = dev->get_api();
            if (api == device_api::d3d12 || api == device_api::d3d11) {
                DXGI_SWAP_CHAIN_DESC scd = {};
                if (SUCCEEDED(reinterpret_cast<IDXGISwapChain *>(nat)->GetDesc(&scd))) {
                    supports_srv = ((scd.BufferUsage & DXGI_USAGE_SHADER_INPUT) != 0);
                    supports_uav = ((scd.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) != 0);
                }
            }
        }
        g_gpu.bb_supports_srv.store(supports_srv, std::memory_order_release);
        g_gpu.bb_supports_uav.store(supports_uav, std::memory_order_release);
    }
}

void OnInitSwapchain(swapchain *sc, bool) {
    UpdateSwapchainMetadata(sc);
}

void OnDestroySwapchain(swapchain *sc, bool resize) {
    if (!sc) return;
    (void)resize;
    {
        std::lock_guard<std::mutex> glock(g_gpu.mutex);
        DestroyResolutionTexturesLocked(sc->get_device(), true);
    }
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_swapchain_backbuffers.clear();
    }
    std::lock_guard<std::mutex> dlock(g_det.mutex);
    g_det.candidates.clear();
    g_det.locked_ring.clear();
    g_det.locked_ring_fmt = format::unknown;
    g_det.locked_ring_rtv_only = false;
    g_det.seen_execute_cmd_list = false;
    ResetMultiHandoffLocked(false);
    g_det.boosted_resources.clear();
    g_det.RefreshBoostedFastLocked();
    g_det.transitioned_this_frame.clear();
    g_det.executed_transitions_this_frame.clear();
    g_det.disqualified_this_frame.clear();
    g_det.known_midframe_resources.clear();
    g_det.has_transitioned_this_frame.store(false, std::memory_order_relaxed);
    g_det.has_executed_transitions.store(false, std::memory_order_relaxed);
    g_det.boosted_this_native_frame = false;
}

void OnInitEffectRuntime(effect_runtime *runtime) {
    if (!runtime) return;
    LoadSettings(runtime);
}

void OnDestroyEffectRuntime(effect_runtime *) {}

void OnDestroyCommandQueue(command_queue *queue) {
    if (!queue) return;
    command_queue *expected = queue;
    g_queue.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void OnDestroyDevice(device *dev) {
    {
        std::lock_guard<std::mutex> glock(g_gpu.mutex);
        if (g_gpu.dev == dev)
            DestroyAllGpuLocked(dev);
    }
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_fullres_resources.clear();
        g_rtv_to_res.clear();
        g_swapchain_backbuffers.clear();
        g_view_cache_epoch.fetch_add(1, std::memory_order_release);
    }
    {
        std::unique_lock<std::shared_mutex> plock(g_pipe_mutex);
        g_compute_pipelines.clear();
        g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
    }
    std::lock_guard<std::mutex> dlock(g_det.mutex);
    g_det.candidates.clear();
    g_det.locked_ring.clear();
    g_det.locked_ring_fmt = format::unknown;
    g_det.locked_ring_rtv_only = false;
    g_det.seen_execute_cmd_list = false;
    ResetMultiHandoffLocked(false);
    g_det.boosted_resources.clear();
    g_det.RefreshBoostedFastLocked();
    g_det.transitioned_this_frame.clear();
    g_det.executed_transitions_this_frame.clear();
    g_det.disqualified_this_frame.clear();
    g_det.known_midframe_resources.clear();
    g_det.has_transitioned_this_frame.store(false, std::memory_order_relaxed);
    g_det.has_executed_transitions.store(false, std::memory_order_relaxed);
    g_det.boosted_this_native_frame = false;
}

void PollTelemetryOnPresentLocked(command_queue *queue, device *dev) {
    ReapRetiredGpuObjectsOnPresentLocked(queue, dev);

    const uint64_t now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - g_gpu.start_time).count());
    if (g_gpu.rate_window_start_ms == 0) {
        g_gpu.rate_window_start_ms = now_ms;
    } else if (now_ms > g_gpu.rate_window_start_ms && (now_ms - g_gpu.rate_window_start_ms) >= 250) {
        const double sec = static_cast<double>(now_ms - g_gpu.rate_window_start_ms) * 0.001;
        const uint32_t bc = g_gpu.boost_count_win.exchange(0, std::memory_order_relaxed);
        const uint32_t pc = g_gpu.present_count_win.exchange(0, std::memory_order_relaxed);
        g_gpu.ui_boosts_per_sec.store(static_cast<float>(static_cast<double>(bc) / sec), std::memory_order_release);
        g_gpu.ui_presents_per_sec.store(static_cast<float>(static_cast<double>(pc) / sec), std::memory_order_release);
        g_gpu.rate_window_start_ms = now_ms;
    }

    if (g_gpu.ts_heap.handle && g_gpu.ts_readback.handle && g_gpu.copy_fence.handle && dev && queue) {
        const uint64_t completed = dev->get_completed_fence_value(g_gpu.copy_fence);
        uint64_t freq = 0;
        for (uint32_t s = 0; s < GpuState::kTsSlots; ++s) {
            if (!g_gpu.ts_in_flight[s] || g_gpu.ts_fence_val[s] == 0 || completed < g_gpu.ts_fence_val[s])
                continue;
            if (freq == 0)
                freq = queue->get_timestamp_frequency();
            void *ptr = nullptr;
            if (freq > 0 && dev->map_buffer_region(
                    g_gpu.ts_readback,
                    static_cast<uint64_t>(s) * 2ull * sizeof(uint64_t),
                    2ull * sizeof(uint64_t),
                    map_access::read_only, &ptr) && ptr) {
                const uint64_t *ts = static_cast<const uint64_t *>(ptr);
                if (ts[1] >= ts[0]) {
                    const float cur_ms = static_cast<float>(
                        static_cast<double>(ts[1] - ts[0]) * 1000.0 / static_cast<double>(freq));
                    const float prev_ms = g_gpu.ui_gpu_pass_ms.load(std::memory_order_relaxed);
                    const float smoothed = (prev_ms < 0.0f) ? cur_ms : (prev_ms * 0.75f + cur_ms * 0.25f);
                    g_gpu.ui_gpu_pass_ms.store(smoothed, std::memory_order_release);
                }
                dev->unmap_buffer_region(g_gpu.ts_readback);
            }
            g_gpu.ts_in_flight[s] = false;
            g_gpu.ts_fence_val[s] = 0;
        }
    }
}

void OnPresent(command_queue *queue, swapchain *sc, const rect *, const rect *, uint32_t, const rect *) {
    if (!queue || !sc) return;
    g_queue.store(queue, std::memory_order_release);
    UpdateSwapchainMetadata(sc);
    g_gpu.present_count_win.fetch_add(1, std::memory_order_relaxed);

    device *dev = sc->get_device();
    const bool is_d3d12 = dev && (dev->get_api() == device_api::d3d12);
    bool use_standard = false;
    bool was_prefg = false;
    {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.present_seq++;
        const auto &eof_set = (is_d3d12 || g_det.seen_execute_cmd_list)
            ? g_det.executed_transitions_this_frame
            : g_det.transitioned_this_frame;
        // Advance learning frame at Present only once a submitted native frame completes (non-empty eof_set).
        // Never gate on locked_ring membership: unboosted/late ring siblings (e.g. P1/P2 after partial lock on P0)
        // must always be scored and cleared here so they join locked_ring cleanly instead of stranding in executed_transitions.
        if (!eof_set.empty()) {
            const bool was_unlocked = g_det.locked_ring.empty();
            bool has_rtv_ready = false;
            bool has_rtv_exact_ready = false;
            bool has_exact_ready = false;
            for (uint64_t rh : eof_set) {
                if (g_det.disqualified_this_frame.find(rh) != g_det.disqualified_this_frame.end() ||
                    g_det.known_midframe_resources.find(rh) != g_det.known_midframe_resources.end())
                    continue;
                auto cit = g_det.candidates.find(rh);
                if (cit == g_det.candidates.end())
                    continue;
                auto &cand = cit->second;
                if (cand.last_frame != g_det.frame_id) {
                    cand.last_frame = g_det.frame_id;
                    cand.clean_eofs++;
                }
                if (cand.clean_eofs >= 2) {
                    if (cand.exact_bbf_match)
                        has_exact_ready = true;
                    if (cand.seen_rtv_write) {
                        has_rtv_ready = true;
                        if (cand.exact_bbf_match)
                            has_rtv_exact_ready = true;
                    }
                }
            }
            if (!was_unlocked && g_det.presents_without_prefg >= 8 && (has_rtv_ready || has_exact_ready)) {
                bool old_ring_seen = false;
                for (uint64_t rh : eof_set) {
                    if (g_det.locked_ring.find(rh) != g_det.locked_ring.end()) {
                        old_ring_seen = true;
                        break;
                    }
                }
                if (!old_ring_seen) {
                    g_det.locked_ring.clear();
                    g_det.locked_ring_fmt = format::unknown;
                    g_det.locked_ring_rtv_only = false;
                    g_det.known_midframe_resources.clear();
                    ResetMultiHandoffLocked(false);
                }
            }
            const bool unlocking_now = g_det.locked_ring.empty();
            const bool require_rtv = g_det.locked_ring_rtv_only || has_rtv_ready;
            const bool require_exact = require_rtv ? has_rtv_exact_ready : has_exact_ready;
            for (uint64_t rh : eof_set) {
                if (g_det.disqualified_this_frame.find(rh) != g_det.disqualified_this_frame.end() ||
                    g_det.known_midframe_resources.find(rh) != g_det.known_midframe_resources.end())
                    continue;
                auto cit = g_det.candidates.find(rh);
                if (cit == g_det.candidates.end())
                    continue;
                const auto &cand = cit->second;
                if (cand.clean_eofs >= 2 &&
                    g_det.locked_ring.size() < ProxyDetectorState::kMaxProxyRingBuffers &&
                    (!require_rtv || cand.seen_rtv_write) &&
                    (!require_exact || cand.exact_bbf_match) &&
                    (g_det.locked_ring_fmt == format::unknown || g_det.locked_ring_fmt == cand.norm_fmt)) {
                    const bool added = g_det.locked_ring.insert(rh).second;
                    if (g_det.locked_ring_fmt == format::unknown)
                        g_det.locked_ring_fmt = cand.norm_fmt;
                    if (cand.seen_rtv_write)
                        g_det.locked_ring_rtv_only = true;
                    if (added && IsDiagLogActive()) {
                        char msg[192] = {};
                        std::snprintf(msg, sizeof(msg),
                            "FO32U2P_EOTF_PreFG [diag]: Locked proxy res=0x%llX fmt=%u rtv_only=%d ring_sz=%zu",
                            static_cast<unsigned long long>(rh),
                            static_cast<unsigned int>(cand.norm_fmt),
                            g_det.locked_ring_rtv_only ? 1 : 0,
                            g_det.locked_ring.size());
                        reshade::log::message(reshade::log::level::info, msg);
                    }
                }
            }
            // When the first anchor buffer locks at clean_eofs >= 2, admit its sibling ring buffers
            // that already survived an earlier full frame cleanly (clean_eofs >= 1, zero mid-frame writes).
            if (unlocking_now && !g_det.locked_ring.empty()) {
                for (const auto &kv : g_det.candidates) {
                    const uint64_t sib_rh = kv.first;
                    const auto &sib = kv.second;
                    if (g_det.locked_ring.size() >= ProxyDetectorState::kMaxProxyRingBuffers)
                        break;
                    if (g_det.disqualified_this_frame.find(sib_rh) != g_det.disqualified_this_frame.end() ||
                        g_det.known_midframe_resources.find(sib_rh) != g_det.known_midframe_resources.end())
                        continue;
                    if (sib.clean_eofs >= 1 &&
                        (!g_det.locked_ring_rtv_only || sib.seen_rtv_write) &&
                        (!require_exact || sib.exact_bbf_match) &&
                        g_det.locked_ring_fmt == sib.norm_fmt) {
                        const bool added = g_det.locked_ring.insert(sib_rh).second;
                        if (added && IsDiagLogActive()) {
                            char msg[192] = {};
                            std::snprintf(msg, sizeof(msg),
                                "FO32U2P_EOTF_PreFG [diag]: Locked sibling proxy res=0x%llX fmt=%u rtv_only=%d ring_sz=%zu",
                                static_cast<unsigned long long>(sib_rh),
                                static_cast<unsigned int>(sib.norm_fmt),
                                g_det.locked_ring_rtv_only ? 1 : 0,
                                g_det.locked_ring.size());
                            reshade::log::message(reshade::log::level::info, msg);
                        }
                    }
                }
            }
            g_det.frame_id++;
            g_det.transitioned_this_frame.clear();
            g_det.executed_transitions_this_frame.clear();
            g_det.disqualified_this_frame.clear();
            g_det.has_transitioned_this_frame.store(false, std::memory_order_relaxed);
            g_det.has_executed_transitions.store(false, std::memory_order_relaxed);
            g_det.boosted_this_native_frame = false;
            // Never clear boosted_resources for RTV-locked rings on Present (Streamline generated frames call OnPresent);
            // only clear in pure-UAV fallback where RecordFullResRtvDraw does not run.
            if (!g_det.locked_ring_rtv_only && !g_det.boosted_resources.empty()) {
                g_det.boosted_resources.clear();
                g_det.RefreshBoostedFastLocked();
            }
        } else if (!g_det.disqualified_this_frame.empty() && g_det.presents_without_prefg >= 8) {
            g_det.disqualified_this_frame.clear();
            g_det.transitioned_this_frame.clear();
            g_det.has_transitioned_this_frame.store(false, std::memory_order_relaxed);
        }

        if (g_hook_timing_fast.load(std::memory_order_acquire) != 0) {
            use_standard = true;
            was_prefg = false;
            g_det.allow_standard_fallback = true;
            g_gpu.running_prefg.store(false, std::memory_order_release);
            if (!g_det.boosted_resources.empty() || g_det.active_native_ring_res != 0) {
                g_det.boosted_resources.clear();
                g_det.RefreshBoostedFastLocked();
                ResetMultiHandoffLocked(true);
            }
        } else {
            if (g_det.presents_without_prefg < 100)
                g_det.presents_without_prefg++;
            if (g_det.presents_without_prefg >= 8) {
                g_det.allow_standard_fallback = true;
                g_gpu.running_prefg.store(false, std::memory_order_release);
                use_standard = true;
            } else {
                was_prefg = g_gpu.running_prefg.load(std::memory_order_acquire);
            }
        }
    }

    const resource backbuffer = sc->get_current_back_buffer();
    if (!backbuffer.handle || !dev) return;

    {
        std::lock_guard<std::mutex> glock(g_gpu.mutex);
        PollTelemetryOnPresentLocked(queue, dev);
    }

    // Mandatory Fix #1: Clean ReShade screenshot substitution on Present P_b BEFORE ReShade captures Before & After
    if (g_screenshot_pending_next_present.load(std::memory_order_acquire)) {
        g_screenshot_active_this_present.store(true, std::memory_order_release);

        if (was_prefg) {
            AddonConfig cfg_snap;
            {
                std::lock_guard<std::mutex> lock(g_cfg_mutex);
                cfg_snap = g_cfg;
            }
            std::lock_guard<std::mutex> glock(g_gpu.mutex);
            const resource_desc bb_desc = dev->get_resource_desc(backbuffer);
            const format bb_norm = NormalizeColorViewFormat(bb_desc.texture.format);
            if (g_gpu.io.width == bb_desc.texture.width && g_gpu.io.height == bb_desc.texture.height &&
                g_gpu.io.fmt == bb_norm && g_gpu.copy_fence.handle) {
                const uint64_t completed = dev->get_completed_fence_value(g_gpu.copy_fence);
                int chosen_slot = -1;
                const int newest = g_gpu.io.last_captured_slot;
                if (newest == 0 || newest == 1) {
                    const int older = newest ^ 1;
                    if (g_gpu.io.slot_valid[newest] && completed >= g_gpu.io.slot_fence_val[newest]) {
                        chosen_slot = newest;
                    } else if (g_gpu.io.slot_valid[older] && completed >= g_gpu.io.slot_fence_val[older]) {
                        chosen_slot = older;
                    } else if (g_gpu.io.slot_valid[newest]) {
                        // Brief bounded wait (up to 5 ms) if frame-0 capture is still finishing
                        dev->wait(g_gpu.copy_fence, g_gpu.io.slot_fence_val[newest], 5000000ull);
                        if (dev->get_completed_fence_value(g_gpu.copy_fence) >= g_gpu.io.slot_fence_val[newest])
                            chosen_slot = newest;
                    }
                }

                if (chosen_slot >= 0) {
                    command_list *imm = queue->get_immediate_command_list();
                    if (imm) {
                        ScopedAddonDispatch dispatch_guard;
                        const resource copy_res[2] = { g_gpu.io.src[chosen_slot].res, backbuffer };
                        const resource_usage old_u[2] = { resource_usage::shader_resource, resource_usage::present };
                        const resource_usage mid_u[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                        imm->barrier(2, copy_res, old_u, mid_u);
                        imm->copy_resource(g_gpu.io.src[chosen_slot].res, backbuffer);
                        const resource_usage done_u[2] = { resource_usage::shader_resource, resource_usage::present };
                        imm->barrier(2, copy_res, mid_u, done_u);
                        queue->flush_immediate_command_list();
                    }
                } else if (cfg_snap.enable_eotf_boost &&
                           g_gpu.st_inv_shot.pipe.handle &&
                           g_gpu.tex_apl.res.handle &&
                           g_gpu.tex_boost_params.res.handle &&
                           g_gpu.tex_pq_frame_nits.res.handle &&
                           g_gpu.io.src[0].res.handle &&
                           g_gpu.io.out_boost.res.handle) {
                    // Generated frame under 2x/3x/4x FG before next native OnBarrier:
                    // strip boost analytically via 16-step monotonic bisection (0.000 ms cost during normal play).
                    const int eff_mode = DetectSwapchainInputMode(
                        static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire)),
                        bb_desc.texture.format);
                    if (eff_mode < 2) {
                        if (command_list *imm = queue->get_immediate_command_list()) {
                            ScopedAddonDispatch dispatch_guard;
                            const bool is_d3d11 = !g_gpu.is_d3d12;
                            D3D11CSBackup d3d11_save;
                            if (is_d3d11)
                                d3d11_save.Save(imm);

                            const resource in_res[2] = { backbuffer, g_gpu.io.src[0].res };
                            const resource_usage in_old[2] = { resource_usage::present, resource_usage::shader_resource };
                            const resource_usage in_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                            imm->barrier(2, in_res, in_old, in_mid);
                            imm->copy_resource(backbuffer, g_gpu.io.src[0].res);
                            const resource_usage in_done[2] = { resource_usage::present, resource_usage::shader_resource };
                            imm->barrier(2, in_res, in_mid, in_done);

                            const resource meta_res[3] = {
                                g_gpu.tex_apl.res, g_gpu.tex_boost_params.res, g_gpu.tex_pq_frame_nits.res
                            };
                            const resource_usage u_uav[3] = {
                                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access
                            };
                            const resource_usage u_srv[3] = {
                                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource
                            };
                            imm->barrier(3, meta_res, u_uav, u_srv);

                            const auto elapsed_ms = static_cast<uint32_t>(
                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - g_gpu.start_time).count());
                            const AddonCB cb = BuildAddonCB(bb_desc.texture.width, bb_desc.texture.height,
                                                            bb_desc.texture.format, cfg_snap, eff_mode, elapsed_ms);
                            const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };
                            const resource_view srvs[4] = {
                                g_gpu.io.src[0].srv, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv
                            };
                            const resource_view uavs[1] = { g_gpu.io.out_boost.uav };
                            DispatchStage(imm, g_gpu.st_inv_shot, cb, srvs, 4, uavs, 1, smps,
                                          (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1,
                                          is_d3d11, d3d11_save.ctx);

                            imm->barrier(3, meta_res, u_srv, u_uav);

                            const resource out_res[2] = { g_gpu.io.out_boost.res, backbuffer };
                            const resource_usage out_old[2] = { resource_usage::unordered_access, resource_usage::present };
                            const resource_usage out_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                            imm->barrier(2, out_res, out_old, out_mid);
                            imm->copy_resource(g_gpu.io.out_boost.res, backbuffer);
                            const resource_usage out_done[2] = { resource_usage::unordered_access, resource_usage::present };
                            imm->barrier(2, out_res, out_mid, out_done);

                            if (is_d3d11)
                                d3d11_save.Restore();
                            queue->flush_immediate_command_list();
                        }
                    }
                }
            }
        }
        return; // Skip Standard boost on Present P_b too
    }

    if (use_standard && g_addon_active_fast.load(std::memory_order_acquire)) {
        command_list *imm = queue->get_immediate_command_list();
        if (imm) {
            if (RunBoostOnTarget(imm, backbuffer, resource_usage::present, true, queue, false)) {
                queue->flush_immediate_command_list();
                std::lock_guard<std::mutex> glock(g_gpu.mutex);
                const int imm_ts = g_gpu.last_imm_ts_slot;
                g_gpu.last_imm_ts_slot = -1;
                if (g_gpu.copy_fence.handle) {
                    const uint64_t val = ++g_gpu.next_fence_val;
                    if (queue->signal(g_gpu.copy_fence, val)) {
                        if (g_gpu.io.last_captured_slot >= 0)
                            g_gpu.io.slot_fence_val[g_gpu.io.last_captured_slot] = val;
                        if (imm_ts >= 0 && imm_ts < static_cast<int>(GpuState::kTsSlots))
                            g_gpu.ts_fence_val[imm_ts] = val;
                    } else if (imm_ts >= 0 && imm_ts < static_cast<int>(GpuState::kTsSlots)) {
                        g_gpu.ts_in_flight[imm_ts] = false;
                        g_gpu.ts_fence_val[imm_ts] = 0;
                    }
                } else if (imm_ts >= 0 && imm_ts < static_cast<int>(GpuState::kTsSlots)) {
                    g_gpu.ts_in_flight[imm_ts] = false;
                    g_gpu.ts_fence_val[imm_ts] = 0;
                }
            }
        }
    }
}

void OnReShadePresent(effect_runtime *runtime) {
    if (!runtime) return;

    // Clear screenshot bypass ONLY AFTER Present P_b's synchronous Before & After captures completed
    if (g_screenshot_active_this_present.load(std::memory_order_acquire)) {
        g_screenshot_active_this_present.store(false, std::memory_order_release);
        g_screenshot_pending_next_present.store(false, std::memory_order_release);
        g_screenshot_arm_presents.store(0, std::memory_order_release);
    } else if (g_screenshot_pending_next_present.load(std::memory_order_acquire)) {
        const int age = g_screenshot_arm_presents.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (age > 4) {
            g_screenshot_pending_next_present.store(false, std::memory_order_release);
            g_screenshot_arm_presents.store(0, std::memory_order_release);
        }
    }

    // Arm for Present P_b when user presses KeyScreenshot on Present P_a (while _input state is still live!)
    bool excl_shot = true;
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        excl_shot = g_cfg.exclude_from_screenshots;
    }
    if (excl_shot && IsScreenshotHotkeyPressed(runtime)) {
        g_screenshot_pending_next_present.store(true, std::memory_order_release);
        g_screenshot_arm_presents.store(0, std::memory_order_release);
    }

    // Re-load preset settings if user switched ReShade presets cleanly
    const std::string cur_preset = GetPresetPathString(runtime);
    {
        bool preset_changed = false;
        {
            std::lock_guard<std::mutex> lock(g_cfg_mutex);
            preset_changed = (!cur_preset.empty() && cur_preset != g_loaded_preset_path);
        }
        if (preset_changed)
            LoadSettings(runtime);
    }

    // Poll Toggle Brightness Boost hotkey while game window is focused (skip during hotkey capture)
    const auto now = std::chrono::steady_clock::now();
    if (now >= g_hotkey_active_until && fo32_runtime::IsGameWindowFocused()) {
        int hk_eotf = 0;
        {
            std::lock_guard<std::mutex> lock(g_cfg_mutex);
            hk_eotf = g_cfg.hotkey_eotf;
        }
        const bool down_eotf = (hk_eotf > 0 && hk_eotf < 256) ? ((GetAsyncKeyState(hk_eotf) & 0x8000) != 0) : false;
        if (down_eotf && !g_prev_down_eotf) {
            std::lock_guard<std::mutex> lock(g_cfg_mutex);
            g_cfg.enable_eotf_boost = !g_cfg.enable_eotf_boost;
            RefreshFastAtomicsLocked();
            SaveSettingsLocked(runtime);
        }
        g_prev_down_eotf = down_eotf;
    } else {
        g_prev_down_eotf = false;
    }
}

// ============================================================================
// 9. Plain-English ImGui Overlay UI (Rules 8 & 9 + Fix #3)
// ============================================================================

void HelpTooltip(const char *text) {
    const char *loc = Tr(text);
    if (!loc || !loc[0]) return;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted(loc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

float ComputeSliderWidth(const char *label) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float btn_sz = ImGui::GetFrameHeight();
    float w = (avail - btn_sz - st.ItemSpacing.x) * 0.54f;
    if (label && label[0]) {
        const float label_w = ImGui::CalcTextSize(label, nullptr, true).x;
        if (label_w > 0.0f) {
            const float max_for_label = avail - btn_sz - st.ItemSpacing.x - st.ItemInnerSpacing.x - label_w - 4.0f;
            if (max_for_label < w)
                w = max_for_label;
        }
    }
    return (std::max)(110.0f, w);
}

bool ResetIconButton(const char *id, bool is_modified) {
    ImGui::SameLine();
    ImGui::PushID(id);
    if (!is_modified) ImGui::BeginDisabled();
    const float sz = ImGui::GetFrameHeight();
    const bool clicked = ImGui::Button("R", ImVec2(sz, sz));
    if (!is_modified) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(Tr(is_modified ? "Reset this setting back to FO32U2P default" : "Already at default"));
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return clicked && is_modified;
}

bool SliderFloatWithReset(const char *label, float &val, float def_val, float min_v, float max_v,
                          const char *fmt, const char *tooltip) {
    bool ch = false;
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###val", disp);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    ch |= ImGui::SliderFloat(wlabel, &val, min_v, max_v, fmt);
    HelpTooltip(tooltip);
    if (ResetIconButton("##rst", std::fabs(val - def_val) > 1e-4f)) {
        val = def_val;
        ch = true;
    }
    ImGui::PopID();
    return ch;
}

bool SliderIntWithReset(const char *label, int &val, int def_val, int min_v, int max_v, const char *tooltip) {
    bool ch = false;
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###val", disp);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    ch |= ImGui::SliderInt(wlabel, &val, min_v, max_v);
    HelpTooltip(tooltip);
    if (ResetIconButton("##rst", val != def_val)) {
        val = def_val;
        ch = true;
    }
    ImGui::PopID();
    return ch;
}

bool CheckboxWithReset(const char *label, bool &val, bool def_val, const char *tooltip) {
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###chk", disp);
    ImGui::PushID(label);
    bool ch = ImGui::Checkbox(wlabel, &val);
    HelpTooltip(tooltip);
    if (val != def_val && ResetIconButton("##rst", true)) {
        val = def_val;
        ch = true;
    }
    ImGui::PopID();
    return ch;
}

bool ComboWithReset(const char *label, int &val, int def_val, const char *const items[], int count, const char *tooltip) {
    bool ch = false;
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###cmb", disp);
    const char *loc_items[16] = {};
    const int safe_count = (std::min)(count, 16);
    for (int i = 0; i < safe_count; ++i)
        loc_items[i] = Tr(items[i]);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    ch |= ImGui::Combo(wlabel, &val, loc_items, safe_count);
    HelpTooltip(tooltip);
    if (ResetIconButton("##rst", val != def_val)) {
        val = def_val;
        ch = true;
    }
    ImGui::PopID();
    return ch;
}

int GetLastKeyPressedImGui() {
    struct KeyMapping { ImGuiKey imgui_key; int vk_code; };
    static constexpr auto kMappings = std::to_array<KeyMapping>({
        { ImGuiKey_F1, VK_F1 }, { ImGuiKey_F2, VK_F2 }, { ImGuiKey_F3, VK_F3 }, { ImGuiKey_F4, VK_F4 },
        { ImGuiKey_F5, VK_F5 }, { ImGuiKey_F6, VK_F6 }, { ImGuiKey_F7, VK_F7 }, { ImGuiKey_F8, VK_F8 },
        { ImGuiKey_F9, VK_F9 }, { ImGuiKey_F10, VK_F10 }, { ImGuiKey_F11, VK_F11 }, { ImGuiKey_F12, VK_F12 },
        { ImGuiKey_Insert, VK_INSERT }, { ImGuiKey_Delete, VK_DELETE }, { ImGuiKey_Home, VK_HOME }, { ImGuiKey_End, VK_END },
        { ImGuiKey_PageUp, VK_PRIOR }, { ImGuiKey_PageDown, VK_NEXT },
        { ImGuiKey_LeftArrow, VK_LEFT }, { ImGuiKey_RightArrow, VK_RIGHT }, { ImGuiKey_UpArrow, VK_UP }, { ImGuiKey_DownArrow, VK_DOWN },
        { ImGuiKey_Backspace, VK_BACK }, { ImGuiKey_Space, VK_SPACE }, { ImGuiKey_Enter, VK_RETURN },
        { ImGuiKey_Escape, VK_ESCAPE }, { ImGuiKey_Tab, VK_TAB },
        { ImGuiKey_Pause, VK_PAUSE }, { ImGuiKey_ScrollLock, VK_SCROLL }, { ImGuiKey_PrintScreen, VK_SNAPSHOT },
        { ImGuiKey_Keypad0, VK_NUMPAD0 }, { ImGuiKey_Keypad1, VK_NUMPAD1 }, { ImGuiKey_Keypad2, VK_NUMPAD2 },
        { ImGuiKey_Keypad3, VK_NUMPAD3 }, { ImGuiKey_Keypad4, VK_NUMPAD4 }, { ImGuiKey_Keypad5, VK_NUMPAD5 },
        { ImGuiKey_Keypad6, VK_NUMPAD6 }, { ImGuiKey_Keypad7, VK_NUMPAD7 }, { ImGuiKey_Keypad8, VK_NUMPAD8 },
        { ImGuiKey_Keypad9, VK_NUMPAD9 }, { ImGuiKey_KeypadDecimal, VK_DECIMAL },
        { ImGuiKey_KeypadDivide, VK_DIVIDE }, { ImGuiKey_KeypadMultiply, VK_MULTIPLY },
        { ImGuiKey_KeypadSubtract, VK_SUBTRACT }, { ImGuiKey_KeypadAdd, VK_ADD }, { ImGuiKey_KeypadEnter, VK_RETURN },
        { ImGuiKey_A, 'A' }, { ImGuiKey_B, 'B' }, { ImGuiKey_C, 'C' }, { ImGuiKey_D, 'D' }, { ImGuiKey_E, 'E' },
        { ImGuiKey_F, 'F' }, { ImGuiKey_G, 'G' }, { ImGuiKey_H, 'H' }, { ImGuiKey_I, 'I' }, { ImGuiKey_J, 'J' },
        { ImGuiKey_K, 'K' }, { ImGuiKey_L, 'L' }, { ImGuiKey_M, 'M' }, { ImGuiKey_N, 'N' }, { ImGuiKey_O, 'O' },
        { ImGuiKey_P, 'P' }, { ImGuiKey_Q, 'Q' }, { ImGuiKey_R, 'R' }, { ImGuiKey_S, 'S' }, { ImGuiKey_T, 'T' },
        { ImGuiKey_U, 'U' }, { ImGuiKey_V, 'V' }, { ImGuiKey_W, 'W' }, { ImGuiKey_X, 'X' }, { ImGuiKey_Y, 'Y' },
        { ImGuiKey_Z, 'Z' },
        { ImGuiKey_0, '0' }, { ImGuiKey_1, '1' }, { ImGuiKey_2, '2' }, { ImGuiKey_3, '3' }, { ImGuiKey_4, '4' },
        { ImGuiKey_5, '5' }, { ImGuiKey_6, '6' }, { ImGuiKey_7, '7' }, { ImGuiKey_8, '8' }, { ImGuiKey_9, '9' },
        { ImGuiKey_GraveAccent, VK_OEM_3 }, { ImGuiKey_Minus, VK_OEM_MINUS }, { ImGuiKey_Equal, VK_OEM_PLUS },
        { ImGuiKey_LeftBracket, VK_OEM_4 }, { ImGuiKey_RightBracket, VK_OEM_6 }, { ImGuiKey_Backslash, VK_OEM_5 },
        { ImGuiKey_Semicolon, VK_OEM_1 }, { ImGuiKey_Apostrophe, VK_OEM_7 },
        { ImGuiKey_Comma, VK_OEM_COMMA }, { ImGuiKey_Period, VK_OEM_PERIOD }, { ImGuiKey_Slash, VK_OEM_2 }
    });
    for (const auto &m : kMappings) {
        if (ImGui::IsKeyPressed(m.imgui_key, false))
            return m.vk_code;
    }
    return 0;
}

bool HotkeyPicker(const char *label, int &keycode, const char *tooltip, bool &any_active) {
    static ImGuiID s_active_id = 0;
    static int s_last_key_held = 0;
    bool changed = false;
    char buf[64] = {};
    const char *kname = Tr(fo32_runtime::GetKeyName(keycode));
    if (kname && kname[0]) std::snprintf(buf, sizeof(buf), "%s", kname);
    const char *disp = Tr(label);
    const char *hint = Tr("Click & press key...");
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###hk", disp);
    ImGui::PushID(label);
    const ImGuiID item_id = ImGui::GetID(wlabel);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    ImGui::InputTextWithHint(wlabel, hint, buf, sizeof(buf),
                             ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_NoHorizontalScroll);
    HelpTooltip(tooltip);
    if (ImGui::IsItemActive()) {
        if (s_active_id != item_id) {
            s_active_id = item_id;
            s_last_key_held = 0;
        }
        any_active = true;
        const int vk = GetLastKeyPressedImGui();
        if (vk != 0 && vk != s_last_key_held) {
            if (vk == VK_BACK || vk == VK_DELETE) {
                if (keycode != 0) { keycode = 0; changed = true; }
            } else if (vk != VK_ESCAPE) {
                if (keycode != vk) { keycode = vk; changed = true; }
            }
            s_last_key_held = vk;
        } else if (vk == 0) {
            s_last_key_held = 0;
        }
    } else if (s_active_id == item_id) {
        s_active_id = 0;
        s_last_key_held = 0;
    }
    if (keycode != 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("X")) {
            keycode = 0;
            changed = true;
        }
        HelpTooltip("Clear this shortcut key.");
    }
    ImGui::PopID();
    return changed;
}

bool IsMainSectionModified(const AddonConfig &c) {
    return c.enable_eotf_boost != kDefaults.enable_eotf_boost ||
           c.boost_mode != kDefaults.boost_mode ||
           c.hook_timing != kDefaults.hook_timing ||
           c.exclude_from_screenshots != kDefaults.exclude_from_screenshots ||
           std::fabs(c.max_apl_boost_strength - kDefaults.max_apl_boost_strength) > 1e-4f ||
           std::fabs(c.boost_roll_off - kDefaults.boost_roll_off) > 1e-4f ||
           std::fabs(c.highlight_contrast_strength - kDefaults.highlight_contrast_strength) > 1e-4f ||
           c.enable_shadow_protection != kDefaults.enable_shadow_protection ||
           std::fabs(c.shadow_protect_nits - kDefaults.shadow_protect_nits) > 1e-4f ||
           c.enable_near_black_lift != kDefaults.enable_near_black_lift ||
           std::fabs(c.near_black_lift_nits - kDefaults.near_black_lift_nits) > 1e-4f ||
           c.enable_color_preserve != kDefaults.enable_color_preserve ||
           std::fabs(c.color_preserving_boost_pct - kDefaults.color_preserving_boost_pct) > 1e-4f;
}

void ResetMainSection(AddonConfig &c) {
    c.enable_eotf_boost           = kDefaults.enable_eotf_boost;
    c.boost_mode                  = kDefaults.boost_mode;
    c.hook_timing                 = kDefaults.hook_timing;
    c.exclude_from_screenshots    = kDefaults.exclude_from_screenshots;
    c.max_apl_boost_strength      = kDefaults.max_apl_boost_strength;
    c.boost_roll_off              = kDefaults.boost_roll_off;
    c.highlight_contrast_strength = kDefaults.highlight_contrast_strength;
    c.enable_shadow_protection    = kDefaults.enable_shadow_protection;
    c.shadow_protect_nits         = kDefaults.shadow_protect_nits;
    c.enable_near_black_lift      = kDefaults.enable_near_black_lift;
    c.near_black_lift_nits        = kDefaults.near_black_lift_nits;
    c.enable_color_preserve       = kDefaults.enable_color_preserve;
    c.color_preserving_boost_pct  = kDefaults.color_preserving_boost_pct;
}

bool IsPerAplSectionModified(const AddonConfig &c)   { return fo32_runtime::IsEotfPerAplModified(c); }
void ResetPerAplSection(AddonConfig &c)              { fo32_runtime::ResetEotfPerApl(c); }
bool IsSharpenSectionModified(const AddonConfig &c)  { return fo32_runtime::IsEotfSharpenModified(c); }
void ResetSharpenSection(AddonConfig &c)             { fo32_runtime::ResetEotfSharpen(c); }
bool IsToolsSectionModified(const AddonConfig &c)    { return fo32_runtime::IsEotfToolsModified(c); }
void ResetToolsSection(AddonConfig &c)               { fo32_runtime::ResetEotfTools(c); }
bool IsAdvancedSectionModified(const AddonConfig &c) { return fo32_runtime::IsEotfAdvModified(c); }
void ResetAdvancedSection(AddonConfig &c)            { fo32_runtime::ResetEotfAdv(c); }

bool BeginSectionWithReset(const char *title, bool default_open, bool is_mod, bool &out_reset) {
    ImGui::PushID(title);
    const char *disp = Tr(title);
    char hdr_label[256] = {};
    std::snprintf(hdr_label, sizeof(hdr_label), "%s###hdr", disp);
    const ImGuiTreeNodeFlags flags = default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0;
    const bool open = ImGui::CollapsingHeader(hdr_label, flags);
    if (ImGui::BeginPopupContextItem("sec_ctx")) {
        char ctx_label[256] = {};
        std::snprintf(ctx_label, sizeof(ctx_label), Tr("Reset all in '%s' to default"), disp);
        if (ImGui::MenuItem(ctx_label))
            out_reset = true;
        ImGui::EndPopup();
    }
    if (open && is_mod) {
        char btn_label[256] = {};
        std::snprintf(btn_label, sizeof(btn_label), Tr("Reset '%s' to Defaults"), disp);
        if (ImGui::SmallButton(btn_label))
            out_reset = true;
        HelpTooltip("Right-click section header or click here to restore this section to FO32U2P defaults.");
    }
    ImGui::PopID();
    return open;
}

void DrawSettingsOverlay(effect_runtime *runtime) {
    fo32_i18n::DrawLanguageSwitchRow();
    ImGui::Separator();

    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    bool changed = false;
    bool any_hotkey_active = false;

    // 1-line plain-English status at top (technical telemetry tucked inside collapsed Advanced)
    const bool prefg = g_gpu.running_prefg.load(std::memory_order_acquire) && (g_cfg.hook_timing == 0);
    if (!g_cfg.enable_eotf_boost) {
        ImGui::TextUnformatted(Tr("Status: HDR Brightness Boost Off"));
    } else if (prefg) {
        ImGui::TextColored(ImVec4(0.30f, 1.00f, 0.35f, 1.0f),
            "%s", Tr("Status: Running Before Frame Generation (1x per Native Frame)"));
    } else {
        ImGui::TextColored(ImVec4(1.00f, 0.85f, 0.25f, 1.0f),
            "%s", Tr("Status: Running After Frame Generation (Standard)"));
    }
    ImGui::Separator();

    bool reset_main = false;
    if (BeginSectionWithReset("Main Brightness Boost", true, IsMainSectionModified(g_cfg), reset_main)) {
        changed |= CheckboxWithReset("Enable HDR Brightness Boost", g_cfg.enable_eotf_boost, kDefaults.enable_eotf_boost,
            "Turns automatic HDR scene-brightness recovery on or off.");

        changed |= HotkeyPicker("Toggle Brightness Boost Hotkey", g_cfg.hotkey_eotf,
            "Click this box and press any key to toggle HDR Brightness Boost in-game (Backspace/Delete clears).",
            any_hotkey_active);

        static const char *kBoostModes[] = {
            "Fast - Best FPS (Skips Highlight Contrast)",
            "Full - Extra Highlight Contrast"
        };
        changed |= ComboWithReset("Boost Quality Mode", g_cfg.boost_mode, kDefaults.boost_mode, kBoostModes, 2,
            "Full keeps extra local contrast inside bright clouds, fire, and reflections. Fast skips those extra passes for maximum frame rate.");

        static const char *kTimingModes[] = {
            "Automatic (Before Frame Gen)",
            "Force Standard (After Frame Gen)"
        };
        changed |= ComboWithReset("Hook Timing", g_cfg.hook_timing, kDefaults.hook_timing, kTimingModes, 2,
            "Automatic runs 1x per native frame before DLSS/FSR Frame Generation when supported, falling back to Standard if no proxy backbuffer is detected.");

        changed |= CheckboxWithReset("Hide Boost in ReShade Screenshots", g_cfg.exclude_from_screenshots, kDefaults.exclude_from_screenshots,
            "Leaves brightness boost, sharpening, and overlays out of ReShade screenshots so After captures show clean un-boosted game output.");

        changed |= SliderFloatWithReset("Overall Boost Strength (Master)", g_cfg.max_apl_boost_strength,
            kDefaults.max_apl_boost_strength, 0.0f, 2.0f, "%.2f",
            "Master brightness boost multiplier (1.00 = recommended balance). Scales the curve below when Fine Tuning is enabled, or acts as a single flat level when Fine Tuning is off.");

        changed |= SliderFloatWithReset("Peak Brightness Limit (Nits)", g_cfg.boost_roll_off,
            kDefaults.boost_roll_off, 0.0f, fo32_runtime::kMonitorMaxNits, "%.0f",
            "Sets the top brightness (in nits) where added boost gently fades out so bright highlights keep their detail (1000 default).");

        if (g_cfg.boost_mode != 0) {
            changed |= SliderFloatWithReset("Highlight Contrast Strength (%)", g_cfg.highlight_contrast_strength,
                kDefaults.highlight_contrast_strength, 0.0f, 150.0f, "%.0f",
                "Controls how much fine detail is brought back inside bright highlights when Boost Quality Mode is set to Full.");
        }

        changed |= CheckboxWithReset("Protect Deep Shadows", g_cfg.enable_shadow_protection, kDefaults.enable_shadow_protection,
            "Leaves near-black details untouched so pure black stays at 0.000 nits and dark scenes do not look washed out.");

        if (g_cfg.enable_shadow_protection) {
            changed |= SliderFloatWithReset("Shadow Protection Cutoff (Nits)", g_cfg.shadow_protect_nits,
                kDefaults.shadow_protect_nits, 0.0f, 15.0f, "%.2f",
                "Shadows darker than this brightness level skip brightness boosting and smoothly blend into boost up to 4x this level.");
        }

        changed |= CheckboxWithReset("Lift Very Dark Shadows", g_cfg.enable_near_black_lift, kDefaults.enable_near_black_lift,
            "Gently brightens barely-visible shadow detail in overly dark games without raising pure 0.000-nit black.");

        if (g_cfg.enable_near_black_lift) {
            changed |= SliderFloatWithReset("Dark Shadow Lift Amount", g_cfg.near_black_lift_nits,
                kDefaults.near_black_lift_nits, 0.0f, 5.0f, "%.2f",
                "How much gentle brightness lift to add to very faint shadows just above pure black.");
        }

        changed |= CheckboxWithReset("Protect Rich Colors in Highlights", g_cfg.enable_color_preserve, kDefaults.enable_color_preserve,
            "Holds back boost on deeply saturated colors near maximum brightness so reds, oranges, and blues stay vivid instead of washing out.");

        if (g_cfg.enable_color_preserve) {
            changed |= SliderFloatWithReset("Highlight Color Protection Strength (%)", g_cfg.color_preserving_boost_pct,
                kDefaults.color_preserving_boost_pct, 0.0f, 100.0f, "%.0f",
                "How strongly vivid highlight colors are protected from washing out (100% = full protection).");
        }
    }
    if (reset_main) { ResetMainSection(g_cfg); changed = true; }

    bool reset_per_apl = false;
    if (BeginSectionWithReset("Per-Brightness-Level Fine Tuning", false, IsPerAplSectionModified(g_cfg), reset_per_apl)) {
        changed |= CheckboxWithReset("Use Per-Level Brightness Curve", g_cfg.enable_per_apl_boost_strength, kDefaults.enable_per_apl_boost_strength,
            "Uses custom boost multipliers for each scene brightness level instead of a single flat multiplier.");
        changed |= SliderFloatWithReset("Boost at 3% Brightness",   g_cfg.per_apl_03,  kDefaults.per_apl_03,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 3% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 5% Brightness",   g_cfg.per_apl_05,  kDefaults.per_apl_05,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 5% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 7% Brightness",   g_cfg.per_apl_07,  kDefaults.per_apl_07,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 7% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 10% Brightness",  g_cfg.per_apl_10,  kDefaults.per_apl_10,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 10% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 14% Brightness",  g_cfg.per_apl_14,  kDefaults.per_apl_14,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 14% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 18% Brightness",  g_cfg.per_apl_18,  kDefaults.per_apl_18,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 18% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 22% Brightness",  g_cfg.per_apl_22,  kDefaults.per_apl_22,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 22% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 25% Brightness",  g_cfg.per_apl_25,  kDefaults.per_apl_25,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 25% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 35% Brightness",  g_cfg.per_apl_35,  kDefaults.per_apl_35,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 35% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 50% Brightness",  g_cfg.per_apl_50,  kDefaults.per_apl_50,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 50% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 75% Brightness",  g_cfg.per_apl_75,  kDefaults.per_apl_75,  0.0f, 2.0f, "%.2f", "Multiplies overall boost when about 75% of the screen is bright.");
        changed |= SliderFloatWithReset("Boost at 100% Brightness", g_cfg.per_apl_100, kDefaults.per_apl_100, 0.0f, 2.0f, "%.2f", "Multiplies overall boost when the screen is bright full-field.");
    }
    if (reset_per_apl) { ResetPerAplSection(g_cfg); changed = true; }

    bool reset_sharpen = false;
    if (BeginSectionWithReset("Optional HDR Sharpening", false, IsSharpenSectionModified(g_cfg), reset_sharpen)) {
        changed |= CheckboxWithReset("Enable HDR Image Sharpening", g_cfg.enable_neural_sharpen, kDefaults.enable_neural_sharpen,
            "Adds subtle HDR texture crispness before brightness boosting. Turning this off disables both stationary and camera-motion sharpening.");
        if (g_cfg.enable_neural_sharpen) {
            changed |= SliderFloatWithReset("Stationary Sharpening Amount", g_cfg.neural_sharpen_intensity,
                kDefaults.neural_sharpen_intensity, 0.0f, 2.0f, "%.2f",
                "Sharpening strength when the camera is still. Set to 0 with Extra Sharpening During Camera Pans above 0 to sharpen only while panning.");
            changed |= SliderFloatWithReset("Extra Sharpening During Camera Pans", g_cfg.neural_sharpen_motion_boost,
                kDefaults.neural_sharpen_motion_boost, 0.0f, 2.0f, "%.2f",
                "Adds extra crispness during fast camera movement at a steady real-time rate across all framerates. Set to 0 to disable motion tracking.");
        }
    }
    if (reset_sharpen) { ResetSharpenSection(g_cfg); changed = true; }

    bool reset_tools = false;
    if (BeginSectionWithReset("Compare & Stats Tools", false, IsToolsSectionModified(g_cfg), reset_tools)) {
        changed |= CheckboxWithReset("Split-Screen Before / After", g_cfg.enable_split_screen_compare, kDefaults.enable_split_screen_compare,
            "Shows the original unboosted image on the left and the boosted image on the right.");
        if (g_cfg.enable_split_screen_compare) {
            changed |= SliderFloatWithReset("Split-Screen Divider Position", g_cfg.split_screen_position,
                kDefaults.split_screen_position, 0.0f, 1.0f, "%.2f",
                "Moves the vertical Before / After line across the screen.");
        }
        changed |= CheckboxWithReset("Show On-Screen Brightness Stats", g_cfg.show_osd, kDefaults.show_osd,
            "Displays live input brightness, boosted brightness, peak nits, and HDR signal mode.");
        if (g_cfg.show_osd) {
            changed |= SliderFloatWithReset("Stats Text Brightness", g_cfg.osd_brightness,
                kDefaults.osd_brightness, 0.05f, 1.0f, "%.2f",
                "Adjusts how bright the on-screen stats text appears.");
        }
    }
    if (reset_tools) { ResetToolsSection(g_cfg); changed = true; }

    bool reset_adv = false;
    if (BeginSectionWithReset("Advanced", false, IsAdvancedSectionModified(g_cfg), reset_adv)) {
        {
            const float bps = g_gpu.ui_boosts_per_sec.load(std::memory_order_acquire);
            const float pps = g_gpu.ui_presents_per_sec.load(std::memory_order_acquire);
            const float gms = g_gpu.ui_gpu_pass_ms.load(std::memory_order_acquire);
            char gpu_buf[64] = {};
            if (gms >= 0.0f) {
                if (pps >= 1.0f && bps >= 0.5f) {
                    const double ms_per_pres = static_cast<double>(gms) * (static_cast<double>(bps) / static_cast<double>(pps));
                    const double gpu_pct = static_cast<double>(gms) * static_cast<double>(bps) * 0.1;
                    std::snprintf(gpu_buf, sizeof(gpu_buf), "%.2f ms/call (%.2f ms/pres, %.1f%%)",
                                  static_cast<double>(gms), ms_per_pres, gpu_pct);
                } else {
                    std::snprintf(gpu_buf, sizeof(gpu_buf), "%.2f ms/call", static_cast<double>(gms));
                }
            } else {
                std::snprintf(gpu_buf, sizeof(gpu_buf), "--");
            }
            ImGui::TextDisabled(Tr("Stage: %s | Boosts/s: %.1f | Presents/s: %.1f | GPU: %s"),
                                Tr(prefg ? "Pre-FG 1x" : "Post-FG"),
                                static_cast<double>(bps),
                                static_cast<double>(pps),
                                gpu_buf);
            if (ImGui::SmallButton(Tr("Log 2s Pre-FG Diagnostics"))) {
                g_diag_log_until_ms.store(GetSteadyNowMs() + 2000ull, std::memory_order_release);
                reshade::log::message(reshade::log::level::info,
                    "FO32U2P_EOTF_PreFG: Started 2-second Pre-FG diagnostic capture.");
            }
            HelpTooltip("Writes 2 seconds of Pre-FG barrier, copy, and ring-lock events to ReShade.log for troubleshooting Frame Generation.");
        }

        changed |= SliderFloatWithReset("Dark Shadow Lift Fade Range (Nits)", g_cfg.near_black_lift_range_nits,
            kDefaults.near_black_lift_range_nits, 0.5f, 50.0f, "%.1f",
            "Brightness range where Dark Shadow Lift smoothly fades back to normal.");
        changed |= SliderFloatWithReset("Highlight Color Protection Onset", g_cfg.color_preserving_boost_knee,
            kDefaults.color_preserving_boost_knee, 0.50f, 0.98f, "%.2f",
            "Controls how close to maximum brightness color protection starts holding back boost (0.85 recommended).");
        changed |= SliderFloatWithReset("Peak Roll-Off Softness", g_cfg.boost_roll_off_shape,
            kDefaults.boost_roll_off_shape, 0.25f, 4.0f, "%.2f",
            "Controls how early highlights taper toward your Peak Brightness Limit.");
        changed |= SliderFloatWithReset("Brightness Transition Time (Seconds)", g_cfg.transition_speed,
            kDefaults.transition_speed, 0.0f, 2.0f, "%.2f",
            "Smoothness time in real-world seconds so brightness adapts naturally at any framerate (0 = instant).");
        changed |= SliderFloatWithReset("Bright-to-Dark Speedup Scale", g_cfg.transition_fall_scale,
            kDefaults.transition_fall_scale, 0.1f, 2.0f, "%.2f",
            "Speeds up fade-out when entering a dark scene so bright boost does not linger.");
        changed |= SliderIntWithReset("Screen Scan Speed (Updates/Sec)", g_cfg.apl_measurement_rate,
            kDefaults.apl_measurement_rate, 30, 360,
            "Sets how many screen bands are measured per real-world second regardless of FPS (120 = full screen refresh every 50 ms).");
        changed |= SliderFloatWithReset("Hold Boost Above Scene Brightness (%)", g_cfg.compensation_freeze_apl_pct,
            kDefaults.compensation_freeze_apl_pct, 0.0f, 95.0f, "%.1f",
            "Freezes the monitor dimming boost curve above this overall screen brightness percentage (0 = off, uses full 3% to 100% curve).");
        changed |= SliderFloatWithReset("Panel Reference White for APL Meter (Nits)", g_cfg.apl_reference_white_nits,
            kDefaults.apl_reference_white_nits, 10.0f, fo32_runtime::kMonitorMaxNits, "%.0f",
            "Brightness level (in nits) treated as 100% APL by the panel dimming table and saturated-highlight ceiling (1000 default for Peak 1000 OLEDs).");
    }
    if (reset_adv) { ResetAdvancedSection(g_cfg); changed = true; }

    ImGui::Separator();
    if (ImGui::Button(Tr("Reset All to FO32U2P Defaults"))) {
        const int saved_hk = g_cfg.hotkey_eotf;
        g_cfg = kDefaults;
        g_cfg.hotkey_eotf = saved_hk;
        changed = true;
    }
    HelpTooltip("Resets all add-on settings to FO32U2P defaults while preserving your keyboard hotkey.");

    if (any_hotkey_active)
        g_hotkey_active_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);

    if (changed) {
        RefreshFastAtomicsLocked();
        SaveSettingsLocked(runtime);
    }
}

} // namespace fo32_prefg_internal

using namespace fo32_prefg_internal;

// ============================================================================
// 10. DLL Entry Point
// ============================================================================

extern "C" __declspec(dllexport) const char *NAME = "FO32U2P HDR Brightness Boost (Pre-FG)";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "Gigabyte AORUS FO32U2P (F06) HDR brightness recovery running 1x per native frame before DLSS/FSR Frame Generation.";

BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID) {
    switch (fdwReason) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        if (!reshade::register_addon(hModule))
            return FALSE;
        reshade::register_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
        reshade::register_event<reshade::addon_event::destroy_swapchain>(OnDestroySwapchain);
        reshade::register_event<reshade::addon_event::init_effect_runtime>(OnInitEffectRuntime);
        reshade::register_event<reshade::addon_event::destroy_effect_runtime>(OnDestroyEffectRuntime);
        reshade::register_event<reshade::addon_event::destroy_command_queue>(OnDestroyCommandQueue);
        reshade::register_event<reshade::addon_event::destroy_device>(OnDestroyDevice);
        reshade::register_event<reshade::addon_event::init_resource>(OnInitResource);
        reshade::register_event<reshade::addon_event::destroy_resource>(OnDestroyResource);
        reshade::register_event<reshade::addon_event::init_resource_view>(OnInitResourceView);
        reshade::register_event<reshade::addon_event::destroy_resource_view>(OnDestroyResourceView);
        reshade::register_event<reshade::addon_event::init_pipeline>(OnInitPipeline);
        reshade::register_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);
        reshade::register_event<reshade::addon_event::init_command_list>(OnInitCommandList);
        reshade::register_event<reshade::addon_event::reset_command_list>(OnResetCommandList);
        reshade::register_event<reshade::addon_event::destroy_command_list>(OnDestroyCommandList);
        reshade::register_event<reshade::addon_event::bind_pipeline>(OnBindPipeline);
        reshade::register_event<reshade::addon_event::bind_descriptor_tables>(OnBindDescriptorTables);
        reshade::register_event<reshade::addon_event::push_constants>(OnPushConstants);
        reshade::register_event<reshade::addon_event::push_descriptors>(OnPushDescriptors);
        reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargets);
        reshade::register_event<reshade::addon_event::begin_render_pass>(OnBeginRenderPass);
        reshade::register_event<reshade::addon_event::end_render_pass>(OnEndRenderPass);
        reshade::register_event<reshade::addon_event::copy_resource>(OnCopyResource);
        reshade::register_event<reshade::addon_event::copy_texture_region>(OnCopyTextureRegion);
        reshade::register_event<reshade::addon_event::barrier>(OnBarrier);
        reshade::register_event<reshade::addon_event::execute_command_list>(OnExecuteCommandList);
        reshade::register_event<reshade::addon_event::present>(OnPresent);
        reshade::register_event<reshade::addon_event::reshade_present>(OnReShadePresent);
        reshade::register_overlay(kOverlayTitle, DrawSettingsOverlay);
        break;

    case DLL_PROCESS_DETACH:
        reshade::unregister_overlay(kOverlayTitle, DrawSettingsOverlay);
        reshade::unregister_event<reshade::addon_event::reshade_present>(OnReShadePresent);
        reshade::unregister_event<reshade::addon_event::present>(OnPresent);
        reshade::unregister_event<reshade::addon_event::execute_command_list>(OnExecuteCommandList);
        reshade::unregister_event<reshade::addon_event::barrier>(OnBarrier);
        reshade::unregister_event<reshade::addon_event::copy_texture_region>(OnCopyTextureRegion);
        reshade::unregister_event<reshade::addon_event::copy_resource>(OnCopyResource);
        reshade::unregister_event<reshade::addon_event::end_render_pass>(OnEndRenderPass);
        reshade::unregister_event<reshade::addon_event::begin_render_pass>(OnBeginRenderPass);
        reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargets);
        reshade::unregister_event<reshade::addon_event::push_descriptors>(OnPushDescriptors);
        reshade::unregister_event<reshade::addon_event::push_constants>(OnPushConstants);
        reshade::unregister_event<reshade::addon_event::bind_descriptor_tables>(OnBindDescriptorTables);
        reshade::unregister_event<reshade::addon_event::bind_pipeline>(OnBindPipeline);
        reshade::unregister_event<reshade::addon_event::destroy_command_list>(OnDestroyCommandList);
        reshade::unregister_event<reshade::addon_event::reset_command_list>(OnResetCommandList);
        reshade::unregister_event<reshade::addon_event::init_command_list>(OnInitCommandList);
        reshade::unregister_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);
        reshade::unregister_event<reshade::addon_event::init_pipeline>(OnInitPipeline);
        reshade::unregister_event<reshade::addon_event::destroy_resource_view>(OnDestroyResourceView);
        reshade::unregister_event<reshade::addon_event::init_resource_view>(OnInitResourceView);
        reshade::unregister_event<reshade::addon_event::destroy_resource>(OnDestroyResource);
        reshade::unregister_event<reshade::addon_event::init_resource>(OnInitResource);
        reshade::unregister_event<reshade::addon_event::destroy_device>(OnDestroyDevice);
        reshade::unregister_event<reshade::addon_event::destroy_command_queue>(OnDestroyCommandQueue);
        reshade::unregister_event<reshade::addon_event::destroy_effect_runtime>(OnDestroyEffectRuntime);
        reshade::unregister_event<reshade::addon_event::init_effect_runtime>(OnInitEffectRuntime);
        reshade::unregister_event<reshade::addon_event::destroy_swapchain>(OnDestroySwapchain);
        reshade::unregister_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
        reshade::unregister_addon(hModule);
        break;
    }
    return TRUE;
}
