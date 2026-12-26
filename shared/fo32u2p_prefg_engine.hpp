#pragma once
// ============================================================================
// fo32u2p_prefg_engine.hpp — Canonical Shared Pre-FG Ring & D3D12 State Engine
// ============================================================================
// Single source of truth shared 1:1 between:
//   - FO32U2P_EOTF_PreFG.addon64   (Gigabyte AORUS FO32U2P Firmware Analysis)
//   - WuWa_GlareBloom.addon64      (D3D12 descriptor heap snapshot/restore)
//   - WuWa_GlareBloom_EOTF.addon64 (full Pre-FG ring + multi-handoff engine)
//
// Root-cause guarantees:
//   - Per-ring-resource RingSlotState (zero cross-slot race under multi-threaded
//     overlapping CL recording and zero 100 ms stutter frame-split timer).
//   - Structural mid-pass UI scratch pruning (detects SRV read while root RTV is
//     bound OR root write after derived read, scoped per ring slot).
//   - Zero-flash 3->1 handoff transition catch-up on Present + MFG-safe fallback
//     debounce (survives 4x Blackwell MFG 3-generated-frame bursts).
//   - Self-validating D3D12 descriptor-heap snapshot & restoration with zero-write
//     fallback to official ReShade bind_descriptor_tables if layout ever changes.
// ============================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fo32_prefg {

using namespace reshade::api;

// ============================================================================
// 1. Self-Validating D3D12 Descriptor Heap Snapshot & Restore
// ============================================================================

struct D3D12HeapSnapshot {
    bool                   probed = false;
    ID3D12DescriptorHeap **reshade_curr_heaps = nullptr;
    ID3D12DescriptorHeap  *heaps[2] = { nullptr, nullptr };
};

inline bool IsD3D12DirectCommandList(command_list *cmd) {
    if (!cmd) return false;
    device *dev = cmd->get_device();
    if (!dev) return false;
    if (dev->get_api() != device_api::d3d12)
        return true;
    auto *raw_cl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());
    return raw_cl != nullptr && raw_cl->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT;
}

inline D3D12HeapSnapshot SnapshotD3D12DescriptorHeaps(
    command_list *cmd,
    uint64_t expected_gfx_rs = 0,
    uint64_t expected_comp_rs = 0) {
    D3D12HeapSnapshot snap{};
    if (!cmd) return snap;
    device *dev = cmd->get_device();
    if (!dev || dev->get_api() != device_api::d3d12) return snap;
    auto *raw_cl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());
    if (!raw_cl) return snap;

    const auto *bytes = reinterpret_cast<const uint8_t *>(cmd);
    if (*reinterpret_cast<ID3D12GraphicsCommandList *const *>(bytes + sizeof(void *)) != raw_cl)
        return snap;

    // Locate `_device` in ReShade 6.8/6.9 `command_list_impl`, cross-checking adjacent
    // `_current_root_signature[2]` against our tracked root signatures so we never misidentify
    // an unrelated field if a future ReShade version alters member layout.
    static constexpr size_t kCandidateDevOffsets[] = {
        0x38u, 0x40u, 0x48u, 0x50u, 0x58u, 0x60u, 0x68u, 0x70u
    };
    for (size_t dev_off : kCandidateDevOffsets) {
        if (*reinterpret_cast<device *const *>(bytes + dev_off) != dev)
            continue;
        auto *const *rs = reinterpret_cast<ID3D12RootSignature *const *>(bytes + dev_off + sizeof(void *));
        if (expected_gfx_rs != 0 && reinterpret_cast<uint64_t>(rs[0]) != expected_gfx_rs)
            continue;
        if (expected_comp_rs != 0 && reinterpret_cast<uint64_t>(rs[1]) != expected_comp_rs)
            continue;
        auto **curr_heaps = reinterpret_cast<ID3D12DescriptorHeap **>(
            const_cast<uint8_t *>(bytes) + dev_off + 3u * sizeof(void *));
        const uintptr_t h0 = reinterpret_cast<uintptr_t>(curr_heaps[0]);
        const uintptr_t h1 = reinterpret_cast<uintptr_t>(curr_heaps[1]);
        if ((h0 != 0 && (h0 < 0x10000u || (h0 & (alignof(void *) - 1u)) != 0)) ||
            (h1 != 0 && (h1 < 0x10000u || (h1 & (alignof(void *) - 1u)) != 0)))
            continue;
        snap.probed = true;
        snap.reshade_curr_heaps = curr_heaps;
        snap.heaps[0] = curr_heaps[0];
        snap.heaps[1] = curr_heaps[1];
        break;
    }
    return snap;
}

inline void RestoreD3D12DescriptorHeaps(
    command_list *cmd,
    const D3D12HeapSnapshot *heap_snap,
    const descriptor_table *heap_tables,
    uint32_t heap_cnt) {
    if (!cmd) return;
    auto *raw_cl = reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native());

    // Self-proving post-dispatch validation: our compute dispatch calls push_descriptors, which
    // writes ReShade's two distinct internal GPU heaps into `_current_descriptor_heaps[0..1]`.
    // Only write back into `reshade_curr_heaps` if that exact invariant holds; otherwise perform
    // zero memory writes and rely purely on ReShade's official bind_descriptor_tables API.
    bool layout_verified = false;
    if (heap_snap && heap_snap->probed && heap_snap->reshade_curr_heaps && raw_cl) {
        ID3D12DescriptorHeap *post0 = heap_snap->reshade_curr_heaps[0];
        ID3D12DescriptorHeap *post1 = heap_snap->reshade_curr_heaps[1];
        if (post0 != nullptr && post1 != nullptr && post0 != post1) {
            layout_verified = true;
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
        }
    }

    if (!layout_verified) {
        // Official ReShade API fallback: restores both _previous_descriptor_heaps when 2 heaps
        // were bound (even with count==0) and restores the tracked heap when 1 table was bound.
        cmd->bind_descriptor_tables(static_cast<shader_stage>(0), { 0 }, 0,
                                    heap_cnt, heap_cnt > 0 ? heap_tables : nullptr);
    }
}

// ============================================================================
// 1b. Safe D3D12 Barrier Helpers (Elides Invalid Same-State Transitions)
// ============================================================================
// ReShade 6.8.0 forwards resource barriers verbatim to ID3D12GraphicsCommandList::ResourceBarrier
// without eliding old_state == new_state transitions. EmitSafeBarriers strips invalid same-state
// transition barriers while preserving explicit UAV barriers (unordered_access -> unordered_access)
// and skipping null handles or empty batches.

inline void EmitSafeBarriers(command_list *cmd, uint32_t count, const resource *resources,
                             const resource_usage *old_states, const resource_usage *new_states) {
    if (!cmd || !resources || !old_states || !new_states || count == 0)
        return;
    constexpr uint32_t kStackCap = 16u;
    resource       f_res[kStackCap]{};
    resource_usage f_old[kStackCap]{};
    resource_usage f_new[kStackCap]{};
    uint32_t       out_n = 0;

    auto flush = [&]() {
        if (out_n > 0) {
            cmd->barrier(out_n, f_res, f_old, f_new);
            out_n = 0;
        }
    };

    for (uint32_t i = 0; i < count; ++i) {
        if (!resources[i].handle)
            continue;
        const resource_usage o = old_states[i];
        const resource_usage n = new_states[i];
        const bool is_uav_barrier =
            (o == resource_usage::unordered_access && n == resource_usage::unordered_access);
        if (o == n && !is_uav_barrier)
            continue;
        if (out_n == kStackCap)
            flush();
        f_res[out_n] = resources[i];
        f_old[out_n] = o;
        f_new[out_n] = n;
        ++out_n;
    }
    flush();
}

inline void EmitSafeBarrier(command_list *cmd, resource res,
                            resource_usage old_state, resource_usage new_state) {
    if (!cmd || !res.handle)
        return;
    const bool is_uav_barrier =
        (old_state == resource_usage::unordered_access && new_state == resource_usage::unordered_access);
    if (old_state == new_state && !is_uav_barrier)
        return;
    cmd->barrier(res, old_state, new_state);
}

inline void EmitSafeBarrierPair(command_list *cmd,
                                resource r0, resource_usage o0, resource_usage n0,
                                resource r1, resource_usage o1, resource_usage n1) {
    const resource       res[2]   = { r0, r1 };
    const resource_usage old_s[2] = { o0, o1 };
    const resource_usage new_s[2] = { n0, n1 };
    EmitSafeBarriers(cmd, 2u, res, old_s, new_s);
}

// ============================================================================
// 2. Shared Pre-FG Proxy-Ring & Multi-Handoff Detector Engine
// ============================================================================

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

struct ProxyDetectorState {
    static constexpr size_t   kMaxProxyRingBuffers = 8;
    static constexpr size_t   kMaxFastDerived      = 16;
    static constexpr size_t   kMaxFastBoosted      = 16;
    static constexpr int      kUnlockedFallbackPresents = 10;
    static constexpr int      kLockedFallbackPresents   = 16; // Survives 4x Blackwell MFG bursts
    static constexpr uint64_t kLockedFallbackHoldMs     = 250ull;

    struct DerivedCopyTarget {
        uint64_t       res = 0;
        command_list  *recorded_cmd = nullptr;
        resource_usage last_state = resource_usage::copy_dest;
        resource_usage first_barrier_state = resource_usage::undefined;
        bool           state_from_barrier = false;
        bool           is_leaf = true;
        bool           boosted_this_frame = false;
        bool           seen_read_state = false;
        bool           read_while_root_rtv_bound = false;
        bool           consumed_or_overwritten = false;
        uint16_t       barrier_count = 0;
        uint32_t       read_handoff_idx = 0;
        uint32_t       read_write_epoch = 0;
        uint64_t       snapshot_key = 0;
        bool           full_copy = false;
    };

    // Per-ring-resource native-frame state: eliminates cross-frame races under overlapping
    // multi-threaded CL recording and eliminates the 100 ms wall-clock frame-split timer.
    struct RingSlotState {
        uint32_t handoff_idx          = 0;
        uint32_t write_epoch          = 0;
        uint32_t last_handoff_epoch   = 0;
        uint32_t partial_defer_count  = 0;
        uint64_t slot_gen             = 0;
        uint64_t last_frame_id        = 0;
        uint64_t last_present_seq     = 0;
        uint64_t eof_present_seq      = 0;
        bool     boosted              = false;
        bool     video_mode           = false;
        bool     video_decoded        = false;
        bool     copied_to_bb         = false;
        bool     saw_eof_present      = false;
        bool     learned_counted      = false;
        bool     retired_this_frame   = false;
        bool     clean_for_screenshot = false;
    };

    std::mutex mutex;
    uint64_t frame_id       = 1;
    uint64_t present_seq    = 1;
    uint64_t next_slot_gen  = 1;
    uint64_t latest_slot_gen = 0;
    std::unordered_map<uint64_t, CandidateScore> candidates;
    std::unordered_set<uint64_t> transitioned_this_frame;
    std::unordered_set<uint64_t> executed_transitions_this_frame;
    std::unordered_set<uint64_t> disqualified_this_frame;
    std::unordered_set<uint64_t> known_midframe_resources;
    std::unordered_set<uint64_t> locked_ring;
    format locked_ring_fmt      = format::unknown;
    bool   locked_ring_rtv_only = false;
    bool   seen_execute_cmd_list = false;

    // Lock-free seqlock cache of locked_ring handles (avoids mutex on 99.9% of write-state barriers)
    std::atomic<bool>     has_locked_ring{ false };
    std::atomic<uint32_t> ring_seq{ 0 };
    std::atomic<uint32_t> ring_count_fast{ 0 };
    std::array<std::atomic<uint64_t>, kMaxProxyRingBuffers> ring_handles_fast{};

    // Per-resource boost taint (res_handle -> present_seq when boosted/copied-from-boosted)
    std::unordered_map<uint64_t, uint64_t> boosted_resources;
    std::atomic<bool>     has_boosted_resources{ false };
    std::atomic<uint32_t> boosted_seq{ 0 };
    std::atomic<uint32_t> boosted_count_fast{ 0 };
    std::atomic<bool>     boosted_fast_overflow{ false };
    std::array<std::atomic<uint64_t>, kMaxFastBoosted> boosted_handles_fast{};

    // Swapchain backbuffer boost taint (bb_handle -> present_seq when copied from a boosted ring resource)
    std::unordered_map<uint64_t, uint64_t> boosted_backbuffers;
    std::atomic<bool>     has_boosted_backbuffers{ false };

    std::atomic<bool> has_transitioned_this_frame{ false };
    std::atomic<bool> has_executed_transitions{ false };
    bool     boosted_this_native_frame = false;
    bool     last_boost_was_fullframe  = false;
    int      presents_without_prefg    = 0;
    int      native_eofs_without_prefg = 0;
    uint64_t last_prefg_boost_ms       = 0;
    bool     allow_standard_fallback   = false;

    // Per-ring-resource multi-handoff state + per-root derived HUDLess copies
    std::unordered_map<uint64_t, RingSlotState> ring_slots;
    uint64_t last_learned_slot_gen        = 0;
    uint32_t learned_handoffs_per_frame   = 1;
    uint32_t last_multi_handoff_count     = 0;
    uint32_t stable_lower_handoff_frames  = 0;
    uint32_t stable_higher_handoff_frames = 0;
    uint32_t stable_single_video_frames   = 0;
    bool     saw_video_decode_in_single_streak = false;
    bool     video_demoted_to_single      = false;
    bool     has_demoted_handoffs         = false;
    bool     seen_multi_handoff           = false;
    std::atomic<bool> any_slot_video_mode_fast{ false };
    std::atomic<bool> ring_owns_preui_eotf{ false };

    std::unordered_map<uint64_t, std::vector<DerivedCopyTarget>> pending_derived_copies;
    std::unordered_map<uint64_t, uint64_t> derived_to_root;
    std::atomic<bool>     has_derived_copies{ false };
    std::atomic<uint32_t> derived_seq{ 0 };
    std::atomic<uint32_t> derived_count_fast{ 0 };
    std::atomic<bool>     derived_fast_overflow{ false };
    std::array<std::atomic<uint64_t>, kMaxFastDerived> derived_handles_fast{};

    void RefreshRingFastLocked() {
        ring_seq.fetch_add(1, std::memory_order_release);
        uint32_t n = 0;
        for (uint64_t h : locked_ring) {
            if (n < kMaxProxyRingBuffers)
                ring_handles_fast[n++].store(h, std::memory_order_relaxed);
        }
        ring_count_fast.store(n, std::memory_order_relaxed);
        has_locked_ring.store(!locked_ring.empty(), std::memory_order_relaxed);
        ring_seq.fetch_add(1, std::memory_order_release);
    }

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

    void RefreshVideoModeFastLocked() {
        bool any_vid = false;
        for (const auto &kv : ring_slots) {
            if (kv.second.video_mode && !kv.second.retired_this_frame) {
                any_vid = true;
                break;
            }
        }
        any_slot_video_mode_fast.store(any_vid, std::memory_order_release);
    }

    void UpdateRingOwnsPreUiEotfLocked() {
        if (learned_handoffs_per_frame >= 2u) {
            seen_multi_handoff = true;
            last_multi_handoff_count = learned_handoffs_per_frame;
        }
        ring_owns_preui_eotf.store(
            !locked_ring.empty() && (learned_handoffs_per_frame >= 2u || seen_multi_handoff),
            std::memory_order_release);
    }

    uint32_t EffectiveMultiHandoffTargetLocked() const {
        if (learned_handoffs_per_frame >= 2u)
            return learned_handoffs_per_frame;
        return (last_multi_handoff_count >= 2u) ? last_multi_handoff_count : 1u;
    }

    uint32_t EffectiveSlotTargetLocked(const RingSlotState &slot) const {
        if (slot.video_mode && seen_multi_handoff && !video_demoted_to_single)
            return EffectiveMultiHandoffTargetLocked();
        return learned_handoffs_per_frame;
    }

    // When a boosted ring slot has not been copied to a swapchain backbuffer yet and we previously
    // observed multi-handoff frames (after a 3->1 demotion), require the multi-handoff target before
    // retiring it on Present / RTV draw. Prevents an intervening MFG Present between CL_A (Handoff #1)
    // and CL_B (Handoffs #2..#N) from prematurely retiring the slot, resetting stable_higher_handoff_frames,
    // and locking learned_handoffs_per_frame == 1 with infinite 3D double-boosts.
    uint32_t EffectiveSlotRetireTargetLocked(const RingSlotState &slot) const {
        const uint32_t base = EffectiveSlotTargetLocked(slot);
        if (base < 2u && slot.boosted && !slot.copied_to_bb &&
            seen_multi_handoff && locked_ring.size() >= 2u) {
            return EffectiveMultiHandoffTargetLocked();
        }
        return base;
    }

    void NoteCompletedSlotVideoStateLocked(const RingSlotState &slot) {
        if (!slot.video_mode || slot.handoff_idx >= 2u) {
            stable_single_video_frames = 0;
            saw_video_decode_in_single_streak = false;
            video_demoted_to_single = false;
            return;
        }
        if (slot.handoff_idx == 1u) {
            if (slot.video_decoded)
                saw_video_decode_in_single_streak = true;
            if (stable_single_video_frames < 3u)
                stable_single_video_frames++;
            if (stable_single_video_frames >= 3u && saw_video_decode_in_single_streak)
                video_demoted_to_single = true;
        }
    }

    // Feed a completed slot's handoff count into the learner at most once and strictly in
    // monotonic slot_gen order so stale deferred 1-handoff slots rolling over after a newer
    // 3-handoff frame already completed can never reset stable_higher_handoff_frames.
    uint32_t RecordCompletedSlotForLearningLocked(RingSlotState &slot) {
        if (slot.handoff_idx == 0 || slot.learned_counted)
            return 0;
        slot.learned_counted = true;
        if (slot.slot_gen <= last_learned_slot_gen)
            return 0;
        last_learned_slot_gen = slot.slot_gen;
        const uint32_t promoted = LearnCompletedHandoffCountLocked(slot.handoff_idx);
        NoteCompletedSlotVideoStateLocked(slot);
        return promoted;
    }

    void NoteBackbufferCopy(uint64_t source_handle, uint64_t dest_bb_handle) {
        if (!dest_bb_handle)
            return;
        const bool src_may_be_boosted = (source_handle != 0) && MayBeBoostedFast(source_handle);
        const bool src_may_be_ring    = (source_handle != 0) && MayBeLockedRingFast(source_handle);
        if (!src_may_be_boosted && !src_may_be_ring && !has_boosted_backbuffers.load(std::memory_order_relaxed))
            return;
        std::lock_guard<std::mutex> dlock(mutex);
        if (source_handle != 0) {
            auto sit = ring_slots.find(source_handle);
            if (sit != ring_slots.end())
                sit->second.copied_to_bb = true;
        }
        if (source_handle != 0 && boosted_resources.find(source_handle) != boosted_resources.end()) {
            boosted_backbuffers[dest_bb_handle] = present_seq;
            has_boosted_backbuffers.store(true, std::memory_order_release);
        } else if (boosted_backbuffers.erase(dest_bb_handle) > 0) {
            has_boosted_backbuffers.store(!boosted_backbuffers.empty(), std::memory_order_release);
        }
    }

    bool MayBeLockedRingFast(uint64_t h) const {
        if (!h || !has_locked_ring.load(std::memory_order_relaxed))
            return false;
        const uint32_t s1 = ring_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0)
            return true;
        const uint32_t n = ring_count_fast.load(std::memory_order_relaxed);
        bool found = false;
        for (uint32_t i = 0; i < n && i < kMaxProxyRingBuffers; ++i) {
            if (ring_handles_fast[i].load(std::memory_order_relaxed) == h) {
                found = true;
                break;
            }
        }
        const uint32_t s2 = ring_seq.load(std::memory_order_acquire);
        return found || (s1 != s2);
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

    void DetachDerivedLeafLocked(uint64_t leaf_rh) {
        auto dit = derived_to_root.find(leaf_rh);
        if (dit == derived_to_root.end())
            return;
        auto pit = pending_derived_copies.find(dit->second);
        if (pit != pending_derived_copies.end()) {
            auto &vec = pit->second;
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                [&](const DerivedCopyTarget &t) { return t.res == leaf_rh; }), vec.end());
        }
        derived_to_root.erase(dit);
        RefreshDerivedFastLocked();
    }

    void ClearDerivedForRootLocked(uint64_t root_rh) {
        pending_derived_copies.erase(root_rh);
        bool erased = false;
        for (auto it = derived_to_root.begin(); it != derived_to_root.end();) {
            if (it->second == root_rh) {
                it = derived_to_root.erase(it);
                erased = true;
            } else {
                ++it;
            }
        }
        if (erased)
            RefreshDerivedFastLocked();
    }

    void ResetSlotLocked(uint64_t rh) {
        ring_slots.erase(rh);
        ClearDerivedForRootLocked(rh);
        RefreshVideoModeFastLocked();
    }

    void ResetMultiHandoffLocked(bool keep_learned = false) {
        ring_slots.clear();
        latest_slot_gen = 0;
        if (!keep_learned) {
            last_learned_slot_gen        = 0;
            learned_handoffs_per_frame   = 1;
            last_multi_handoff_count     = 0;
            stable_lower_handoff_frames  = 0;
            stable_higher_handoff_frames = 0;
            stable_single_video_frames   = 0;
            saw_video_decode_in_single_streak = false;
            video_demoted_to_single      = false;
            has_demoted_handoffs         = false;
            seen_multi_handoff           = false;
        }
        pending_derived_copies.clear();
        derived_to_root.clear();
        RefreshDerivedFastLocked();
        RefreshVideoModeFastLocked();
        UpdateRingOwnsPreUiEotfLocked();
    }

    void ResetAllLocked() {
        candidates.clear();
        locked_ring.clear();
        RefreshRingFastLocked();
        locked_ring_fmt = format::unknown;
        locked_ring_rtv_only = false;
        seen_execute_cmd_list = false;
        ResetMultiHandoffLocked(false);
        boosted_resources.clear();
        RefreshBoostedFastLocked();
        boosted_backbuffers.clear();
        has_boosted_backbuffers.store(false, std::memory_order_relaxed);
        transitioned_this_frame.clear();
        executed_transitions_this_frame.clear();
        disqualified_this_frame.clear();
        known_midframe_resources.clear();
        has_transitioned_this_frame.store(false, std::memory_order_relaxed);
        has_executed_transitions.store(false, std::memory_order_relaxed);
        boosted_this_native_frame = false;
        last_boost_was_fullframe = false;
        presents_without_prefg = 0;
        native_eofs_without_prefg = 0;
        last_prefg_boost_ms = 0;
        allow_standard_fallback = false;
    }

    uint32_t LearnCompletedHandoffCountLocked(uint32_t raw_cnt) {
        if (raw_cnt == 0) return 0;
        const uint32_t prev_cnt = (std::min)(raw_cnt, 4u);
        uint32_t promoted = 0;
        if (prev_cnt > learned_handoffs_per_frame) {
            stable_lower_handoff_frames = 0;
            stable_higher_handoff_frames++;
            // Cold-start 1->N promotes immediately (1 frame); returning from 2D menu after
            // demotion requires 2 frames; promoting an already multi-handoff count (>= 2, e.g. 3->4)
            // requires 3 consecutive frames so a single transition hiccup can never poison learned=4.
            const uint32_t needed = (learned_handoffs_per_frame >= 2u)
                ? 3u
                : (has_demoted_handoffs ? 2u : 1u);
            if (stable_higher_handoff_frames >= needed) {
                learned_handoffs_per_frame = prev_cnt;
                stable_higher_handoff_frames = 0;
                promoted = prev_cnt;
            }
        } else if (prev_cnt < learned_handoffs_per_frame) {
            stable_higher_handoff_frames = 0;
            stable_lower_handoff_frames++;
            if (stable_lower_handoff_frames >= 3u) {
                learned_handoffs_per_frame = prev_cnt;
                stable_lower_handoff_frames = 0;
                has_demoted_handoffs = true;
                promoted = prev_cnt;
            }
        } else {
            stable_lower_handoff_frames = 0;
            stable_higher_handoff_frames = 0;
        }
        UpdateRingOwnsPreUiEotfLocked();
        return promoted;
    }

    void DisqualifyEarlierLocked(uint64_t earlier, bool allow_permanent_midframe) {
        disqualified_this_frame.insert(earlier);
        const bool was_locked = (locked_ring.erase(earlier) > 0);
        if (allow_permanent_midframe && !was_locked)
            known_midframe_resources.insert(earlier);
        candidates.erase(earlier);
        if (was_locked) {
            RefreshRingFastLocked();
            if (locked_ring.empty()) {
                locked_ring_fmt = format::unknown;
                locked_ring_rtv_only = false;
                ResetMultiHandoffLocked(false);
            } else {
                ResetSlotLocked(earlier);
                UpdateRingOwnsPreUiEotfLocked();
            }
        }
    }

    void NoteFullResActivityLocked(uint64_t active_res) {
        if (active_res == 0) return;
        for (auto it = transitioned_this_frame.begin(); it != transitioned_this_frame.end();) {
            if (*it != active_res) {
                DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                it = transitioned_this_frame.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = executed_transitions_this_frame.begin(); it != executed_transitions_this_frame.end();) {
            if (*it != active_res && locked_ring.find(*it) == locked_ring.end()) {
                DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                it = executed_transitions_this_frame.erase(it);
            } else {
                ++it;
            }
        }
    }

    void OnDestroyResourceLocked(uint64_t rh) {
        candidates.erase(rh);
        if (locked_ring.erase(rh) > 0)
            RefreshRingFastLocked();
        if (locked_ring.empty()) {
            locked_ring_fmt = format::unknown;
            locked_ring_rtv_only = false;
            ResetMultiHandoffLocked(false);
        } else {
            ResetSlotLocked(rh);
            DetachDerivedLeafLocked(rh);
            UpdateRingOwnsPreUiEotfLocked();
        }
        if (boosted_resources.erase(rh) > 0)
            RefreshBoostedFastLocked();
        if (boosted_backbuffers.erase(rh) > 0)
            has_boosted_backbuffers.store(!boosted_backbuffers.empty(), std::memory_order_relaxed);
        transitioned_this_frame.erase(rh);
        executed_transitions_this_frame.erase(rh);
        disqualified_this_frame.erase(rh);
        known_midframe_resources.erase(rh);
    }

    bool IsSlotReadyForNewFrameLocked(const RingSlotState &slot) const {
        if (slot.handoff_idx == 0 || slot.retired_this_frame)
            return true;
        const bool single_buf_ring = (locked_ring.size() <= 1u);
        const uint32_t retire_target = EffectiveSlotRetireTargetLocked(slot);
        const bool is_complete = (slot.handoff_idx >= retire_target);
        if (slot.saw_eof_present) {
            if (single_buf_ring)
                return true;
            if (is_complete) {
                if (latest_slot_gen > slot.slot_gen)
                    return true;
                if (present_seq > slot.eof_present_seq)
                    return true;
            } else {
                // Partial/incomplete slot (handoff_idx < retire_target, e.g. Before-HUD Handoff #1
                // executed in CL_A while UI/Handoff #2..#3 are still pending in CL_B):
                // Do NOT roll over merely because Frame N+1 started on the next ring slot (frame_id delta <= 1),
                // which would prematurely retire the buffer right before Handoff #2 on 2- or 3-buffer rings.
                // Roll over if copied to a swapchain backbuffer (genuine 3->1 2D menu) OR if at least one
                // other slot started AND >= 2 native frames + a subsequent Present have elapsed (handles
                // both 2-buffer rings and active M < N subsets inside larger swapchain pools).
                if (slot.copied_to_bb)
                    return true;
                if (latest_slot_gen > slot.slot_gen &&
                    frame_id >= slot.last_frame_id + 2ull &&
                    present_seq > slot.eof_present_seq)
                    return true;
                if (!slot.boosted && present_seq > slot.eof_present_seq)
                    return true;
            }
        }
        // Wrap safeguard for deferred partial slots (saw_eof_present == false):
        // Every in-flight 2-CL / 3-CL split frame has frame_id - last_frame_id <= 1 (each CL updates
        // last_frame_id). Once another buffer has started a newer frame AND >= 2 native frames +
        // Present have elapsed since this slot's last handoff, this buffer is starting a new frame.
        if (!single_buf_ring &&
            latest_slot_gen > slot.slot_gen &&
            frame_id >= slot.last_frame_id + 2ull &&
            present_seq > slot.last_present_seq) {
            return true;
        }
        if (single_buf_ring && frame_id > slot.last_frame_id &&
            (slot.boosted || present_seq > slot.last_present_seq))
            return true;
        return false;
    }

    void NoteRtvDrawOnRingLocked(uint64_t rh, bool already_transitioned_in_cmd = false) {
        if (already_transitioned_in_cmd)
            return;
        auto bit = boosted_resources.find(rh);
        if (bit == boosted_resources.end() || present_seq <= bit->second)
            return;
        auto sit = ring_slots.find(rh);
        if (sit != ring_slots.end()) {
            const uint32_t retire_target = EffectiveSlotRetireTargetLocked(sit->second);
            const bool can_retire =
                IsSlotReadyForNewFrameLocked(sit->second) ||
                (sit->second.handoff_idx >= retire_target);
            if (!can_retire)
                return;
            sit->second.retired_this_frame = true;
        }
        boosted_resources.erase(bit);
        RefreshBoostedFastLocked();
    }

    // Track D3D12 write-state entry on locked ring buffers (per-slot write_epoch).
    void TrackWriteStateBarriers(uint32_t count, const resource *resources,
                                 const resource_usage *old_states, const resource_usage *new_states,
                                 bool diag_on, const char *log_prefix) {
        if (!has_locked_ring.load(std::memory_order_relaxed))
            return;
        bool any_ring = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (MayBeLockedRingFast(resources[i].handle)) {
                any_ring = true;
                break;
            }
        }
        if (!any_ring) return;

        std::lock_guard<std::mutex> dlock(mutex);
        for (uint32_t i = 0; i < count; ++i) {
            const uint64_t rh = resources[i].handle;
            if (locked_ring.find(rh) == locked_ring.end())
                continue;
            const resource_usage os = old_states[i];
            const resource_usage ns = new_states[i];
            const bool is_write_target =
                (ns != resource_usage::present) &&
                ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                        resource_usage::copy_dest | resource_usage::resolve_dest)) != resource_usage::undefined);
            // Ignore post-EOF / start-of-next-frame resets leaving COMMON/PRESENT (`general` / `present`)
            // or `undefined`: genuine intra-frame writes between handoffs leave a prior read state
            // (`shader_resource` / `copy_source`), never `COMMON`/`PRESENT` (`0x80000000`).
            const bool from_common_or_present =
                (os == resource_usage::undefined) ||
                ((os & resource_usage::general) != resource_usage::undefined);
            if (is_write_target && !from_common_or_present && os != ns) {
                auto sit = ring_slots.find(rh);
                if (sit != ring_slots.end() && !sit->second.retired_this_frame && sit->second.handoff_idx > 0) {
                    const uint32_t ep = ++sit->second.write_epoch;
                    if (diag_on) {
                        char msg[192] = {};
                        std::snprintf(msg, sizeof(msg),
                            "%s [diag]: Active ring entered write state res=0x%llX old=0x%X new=0x%X epoch=%u",
                            log_prefix,
                            static_cast<unsigned long long>(rh),
                            static_cast<unsigned int>(old_states[i]),
                            static_cast<unsigned int>(ns),
                            ep);
                        reshade::log::message(reshade::log::level::info, msg);
                    }
                }
            }
        }
    }

    // Track D3D12 resource states & structural read-while-root-RTV-bound on derived HUDLess copies.
    template <typename IsRootRtvBoundFn>
    void UpdateDerivedBarriers(uint32_t count, const resource *resources,
                               const resource_usage *old_states, const resource_usage *new_states,
                               IsRootRtvBoundFn &&is_root_rtv_bound) {
        if (!has_derived_copies.load(std::memory_order_relaxed))
            return;
        bool any_derived = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (MayBeDerivedFast(resources[i].handle)) {
                any_derived = true;
                break;
            }
        }
        if (!any_derived) return;

        std::lock_guard<std::mutex> dlock(mutex);
        for (uint32_t i = 0; i < count; ++i) {
            const uint64_t rh = resources[i].handle;
            auto dit = derived_to_root.find(rh);
            if (dit == derived_to_root.end()) continue;
            const uint64_t root_rh = dit->second;
            auto pit = pending_derived_copies.find(root_rh);
            if (pit == pending_derived_copies.end()) continue;
            const resource_usage os = old_states[i];
            const resource_usage ns = new_states[i];
            const bool new_is_write = ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                                              resource_usage::copy_dest | resource_usage::resolve_dest)) != resource_usage::undefined);
            const bool new_is_noncopy_write = ((ns & (resource_usage::render_target | resource_usage::unordered_access |
                                                      resource_usage::resolve_dest)) != resource_usage::undefined);
            const bool old_is_read = ((os & (resource_usage::shader_resource | resource_usage::copy_source)) != resource_usage::undefined);
            const bool new_is_read = ((ns & (resource_usage::shader_resource | resource_usage::copy_source)) != resource_usage::undefined);
            const bool new_is_srv  = ((ns & resource_usage::shader_resource) != resource_usage::undefined);
            const bool root_bound_rtv = new_is_srv && is_root_rtv_bound(root_rh);

            uint32_t root_h_idx = 0;
            uint32_t root_w_ep  = 0;
            auto sit = ring_slots.find(root_rh);
            if (sit != ring_slots.end()) {
                root_h_idx = sit->second.handoff_idx;
                root_w_ep  = sit->second.write_epoch;
            }

            for (auto &t : pit->second) {
                if (t.res == rh) {
                    if (!t.state_from_barrier)
                        t.first_barrier_state = ns;
                    t.last_state = ns;
                    t.state_from_barrier = true;
                    if (t.barrier_count < 65535u) t.barrier_count++;
                    if (root_bound_rtv)
                        t.read_while_root_rtv_bound = true;
                    if (old_is_read || new_is_read) {
                        if (!t.seen_read_state) {
                            t.read_handoff_idx = root_h_idx;
                            t.read_write_epoch = root_w_ep;
                        }
                        t.seen_read_state = true;
                    }
                    if (new_is_noncopy_write || (t.seen_read_state && new_is_write))
                        t.consumed_or_overwritten = true;
                }
            }
        }
    }

    // Track copy writes into full-res HDR textures (taint propagation + per-slot HUDLess derivation).
    // Returns true if handled as a tainted copy or tracked HUDLess derived copy (caller skips MarkWritten).
    bool HandleCopyWrite(command_list *cmd, uint64_t source_handle, uint64_t dest_handle,
                         bool is_full_copy, bool allow_derived_tracking,
                         bool diag_on, const char *log_prefix) {
        if (MayBeLockedRingFast(dest_handle)) {
            std::lock_guard<std::mutex> dlock(mutex);
            auto sit = ring_slots.find(dest_handle);
            if (sit != ring_slots.end() && !sit->second.retired_this_frame && sit->second.handoff_idx > 0)
                sit->second.write_epoch++;
        }

        if (source_handle == 0)
            return false;

        const bool may_taint  = MayBeBoostedFast(source_handle);
        const bool may_derive = allow_derived_tracking &&
            (MayBeLockedRingFast(source_handle) || MayBeDerivedFast(source_handle));
        if (!may_taint && !may_derive)
            return false;

        bool tainted = false;
        bool tracked_derived = false;
        uint64_t derived_root = 0;
        uint64_t diag_snap_key = 0;
        bool diag_copy_is_full = false;
        {
            std::lock_guard<std::mutex> dlock(mutex);
            if (boosted_resources.find(source_handle) != boosted_resources.end()) {
                boosted_resources[dest_handle] = present_seq;
                RefreshBoostedFastLocked();
                disqualified_this_frame.insert(dest_handle);
                candidates.erase(dest_handle);
                if (locked_ring.erase(dest_handle) > 0)
                    RefreshRingFastLocked();
                if (locked_ring.empty()) {
                    locked_ring_fmt = format::unknown;
                    locked_ring_rtv_only = false;
                    ResetMultiHandoffLocked(false);
                } else {
                    ResetSlotLocked(dest_handle);
                    DetachDerivedLeafLocked(dest_handle);
                }
                tainted = true;
            } else if (allow_derived_tracking &&
                       (learned_handoffs_per_frame >= 2u ||
                        (!video_demoted_to_single &&
                         any_slot_video_mode_fast.load(std::memory_order_relaxed) &&
                         EffectiveMultiHandoffTargetLocked() >= 2u))) {
                uint64_t snap_key = 0;
                bool copy_is_full = is_full_copy;
                auto sit = ring_slots.find(source_handle);
                if (sit != ring_slots.end() && !sit->second.boosted && !sit->second.retired_this_frame &&
                    sit->second.handoff_idx > 0 && EffectiveSlotTargetLocked(sit->second) >= 2u &&
                    locked_ring.find(source_handle) != locked_ring.end()) {
                    derived_root = source_handle;
                    snap_key = (static_cast<uint64_t>(sit->second.handoff_idx) << 32) |
                               static_cast<uint64_t>(sit->second.write_epoch);
                    if (snap_key == 0) snap_key = 1ull;
                } else {
                    auto dit = derived_to_root.find(source_handle);
                    if (dit != derived_to_root.end()) {
                        const uint64_t root_cand = dit->second;
                        auto rsit = ring_slots.find(root_cand);
                        if (rsit != ring_slots.end() && !rsit->second.boosted && !rsit->second.retired_this_frame &&
                            EffectiveSlotTargetLocked(rsit->second) >= 2u) {
                            derived_root = root_cand;
                            auto pit = pending_derived_copies.find(derived_root);
                            if (pit != pending_derived_copies.end()) {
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
                }
                if (derived_root != 0 && dest_handle != derived_root) {
                    if (boosted_resources.erase(dest_handle) > 0)
                        RefreshBoostedFastLocked();
                    disqualified_this_frame.insert(dest_handle);
                    candidates.erase(dest_handle);
                    if (locked_ring.erase(dest_handle) > 0)
                        RefreshRingFastLocked();
                    auto &vec = pending_derived_copies[derived_root];
                    if (source_handle != derived_root) {
                        for (auto &t : vec) {
                            if (t.res == source_handle)
                                t.is_leaf = false;
                        }
                    }
                    // If dest_handle previously belonged to an older root slot (e.g. shared 1-slot staging s_tmp),
                    // cleanly detach it from the old root's vector before attaching to derived_root.
                    auto prev_dit = derived_to_root.find(dest_handle);
                    if (prev_dit != derived_to_root.end() && prev_dit->second != derived_root)
                        DetachDerivedLeafLocked(dest_handle);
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
                            t.read_while_root_rtv_bound = false;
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
                    bool pushed = false;
                    if (!updated && vec.size() < 8u) {
                        vec.push_back(DerivedCopyTarget{
                            dest_handle, cmd, resource_usage::copy_dest, resource_usage::undefined,
                            false, true, false, false, false, false, 0, 0, 0, snap_key, copy_is_full
                        });
                        pushed = true;
                    }
                    if (updated || pushed) {
                        derived_to_root[dest_handle] = derived_root;
                        RefreshDerivedFastLocked();
                        tracked_derived = true;
                        diag_snap_key = snap_key;
                        diag_copy_is_full = copy_is_full;
                    }
                }
            }
        }

        if (tainted) {
            if (diag_on) {
                char msg[192] = {};
                std::snprintf(msg, sizeof(msg),
                    "%s [diag]: Copy taint propagated src=0x%llX -> dst=0x%llX (blocked double-boost)",
                    log_prefix,
                    static_cast<unsigned long long>(source_handle),
                    static_cast<unsigned long long>(dest_handle));
                reshade::log::message(reshade::log::level::info, msg);
            }
            return true;
        }
        if (tracked_derived) {
            if (diag_on) {
                char msg[224] = {};
                std::snprintf(msg, sizeof(msg),
                    "%s [diag]: Tracked pre-final HUDless copy src=0x%llX -> dst=0x%llX (root=0x%llX full=%d snap=0x%llX)",
                    log_prefix,
                    static_cast<unsigned long long>(source_handle),
                    static_cast<unsigned long long>(dest_handle),
                    static_cast<unsigned long long>(derived_root),
                    diag_copy_is_full ? 1 : 0,
                    static_cast<unsigned long long>(diag_snap_key));
                reshade::log::message(reshade::log::level::info, msg);
            }
            return true;
        }
        return false;
    }

    // Begin or advance a ring slot on a valid handoff barrier (caller holds mutex).
    RingSlotState &BeginOrAdvanceRingSlotLocked(uint64_t rh, bool video_mode_now, uint32_t &out_promoted_n,
                                                bool video_decoded_now = false) {
        out_promoted_n = 0;
        RingSlotState &slot = ring_slots[rh];
        const bool is_new_slot_frame = IsSlotReadyForNewFrameLocked(slot);

        if (is_new_slot_frame) {
            out_promoted_n = RecordCompletedSlotForLearningLocked(slot);
            if (!video_mode_now) {
                stable_single_video_frames = 0;
                saw_video_decode_in_single_streak = false;
                video_demoted_to_single = false;
            }
            slot = RingSlotState{};
            slot.slot_gen = ++next_slot_gen;
            latest_slot_gen = slot.slot_gen;
            slot.video_mode = video_mode_now;
            slot.video_decoded = video_decoded_now;
            ClearDerivedForRootLocked(rh);
            if (boosted_resources.erase(rh) > 0)
                RefreshBoostedFastLocked();
            RefreshVideoModeFastLocked();
        } else if (video_decoded_now) {
            slot.video_decoded = true;
        }

        slot.handoff_idx++;
        if (slot.handoff_idx >= 2u) {
            stable_single_video_frames = 0;
            saw_video_decode_in_single_streak = false;
            video_demoted_to_single = false;
        }
        slot.last_handoff_epoch = slot.write_epoch;
        slot.write_epoch = 0;
        slot.last_frame_id = frame_id;
        slot.last_present_seq = present_seq;
        return slot;
    }

    // Collect non-pruned derived HUDLess replay targets for ring slot `rh` (caller holds mutex).
    uint32_t CollectHudlessReplaysLocked(
        uint64_t rh, command_list *cmd, uint32_t h_idx, uint32_t handoff_prev_write_epoch,
        bool diag_on,
        std::vector<DerivedReplayTarget> &out_replays,
        std::vector<DerivedReplayTarget> &out_pruned) {
        uint32_t pruned_count = 0;
        auto pit = pending_derived_copies.find(rh);
        if (pit == pending_derived_copies.end())
            return 0;

        for (auto &t : pit->second) {
            if (!t.is_leaf || t.boosted_this_frame)
                continue;
            const uint32_t copy_handoff = static_cast<uint32_t>(t.snapshot_key >> 32);
            const uint32_t copy_epoch   = static_cast<uint32_t>(t.snapshot_key & 0xFFFFFFFFull);
            const bool root_wrote_after_read =
                t.seen_read_state &&
                (h_idx > t.read_handoff_idx ||
                 (h_idx == t.read_handoff_idx && handoff_prev_write_epoch > t.read_write_epoch));
            const bool is_mid_pass_ui_scratch =
                t.read_while_root_rtv_bound ||
                ((copy_epoch >= 1u) && (copy_handoff < h_idx) && root_wrote_after_read);
            if (t.consumed_or_overwritten || is_mid_pass_ui_scratch) {
                t.boosted_this_frame = true;
                pruned_count++;
                if (diag_on) {
                    out_pruned.push_back(DerivedReplayTarget{
                        resource{ t.res }, t.last_state, t.first_barrier_state,
                        t.barrier_count, t.snapshot_key, t.full_copy,
                        static_cast<uint8_t>(t.consumed_or_overwritten ? 1u : 2u)
                    });
                }
                continue;
            }
            if (t.recorded_cmd == cmd || t.state_from_barrier) {
                t.boosted_this_frame = true;
                out_replays.push_back(DerivedReplayTarget{
                    resource{ t.res }, t.last_state, t.first_barrier_state,
                    t.barrier_count, t.snapshot_key, t.full_copy, 0u
                });
                boosted_resources[t.res] = present_seq;
                disqualified_this_frame.insert(t.res);
            }
        }
        return pruned_count;
    }

    // Queue submit-time inter-CL mid-frame vs EOF tracking (identical for FO32U2P & WuWa_GlareBloom_EOTF).
    void ProcessExecuteCommandList(
        const uint64_t *written_fullres, uint32_t written_count,
        const uint64_t *rtv_written_fullres, uint32_t rtv_written_count,
        const uint64_t *transitioned_fullres, uint32_t transitioned_count) {
        if (((written_count > 0 || rtv_written_count > 0) &&
             has_executed_transitions.load(std::memory_order_relaxed)) ||
            transitioned_count > 0) {
            std::lock_guard<std::mutex> dlock(mutex);
            seen_execute_cmd_list = true;
            if (rtv_written_count > 0 && !executed_transitions_this_frame.empty()) {
                for (uint32_t wi = 0; wi < rtv_written_count; ++wi) {
                    const uint64_t active_res = rtv_written_fullres[wi];
                    for (auto it = executed_transitions_this_frame.begin();
                         it != executed_transitions_this_frame.end();) {
                        if (*it != active_res && locked_ring.find(*it) == locked_ring.end()) {
                            DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                            it = executed_transitions_this_frame.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
            } else if (written_count > 0 && !executed_transitions_this_frame.empty() && !locked_ring_rtv_only) {
                for (uint32_t wi = 0; wi < written_count; ++wi) {
                    const uint64_t active_res = written_fullres[wi];
                    for (auto it = executed_transitions_this_frame.begin();
                         it != executed_transitions_this_frame.end();) {
                        auto cit = candidates.find(*it);
                        const bool earlier_is_rtv = (cit != candidates.end() && cit->second.seen_rtv_write);
                        const bool earlier_is_locked = (locked_ring.find(*it) != locked_ring.end());
                        if (*it != active_res && !earlier_is_rtv && !earlier_is_locked) {
                            DisqualifyEarlierLocked(*it, /*allow_permanent_midframe=*/false);
                            it = executed_transitions_this_frame.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
            }
            for (uint32_t ti = 0; ti < transitioned_count; ++ti) {
                const uint64_t rh = transitioned_fullres[ti];
                if (disqualified_this_frame.find(rh) == disqualified_this_frame.end() &&
                    known_midframe_resources.find(rh) == known_midframe_resources.end()) {
                    executed_transitions_this_frame.insert(rh);
                    has_executed_transitions.store(true, std::memory_order_relaxed);
                }
            }
        }
    }

    struct PresentAdvanceResult {
        bool     catchup_boost_this_present = false; // Zero-flash 3->1 menu/video transition catch-up
        bool     should_fallback_standard   = false;
        bool     native_eof_observed        = false; // True when a real native EOF completed before this Present
        bool     split_cl_boosted_partial   = false; // Boosted slot saw Present before reaching learned_handoffs_per_frame
        uint32_t promoted_handoffs_n        = 0;
    };

    // Advance candidate learning, retire completed ring slots, update multi-handoff learner,
    // and compute MFG-safe Standard fallback (caller holds mutex).
    PresentAdvanceResult AdvanceOnPresentLocked(
        bool use_executed_set,
        int hook_timing,
        uint64_t now_ms,
        bool diag_on,
        const char *log_prefix,
        uint64_t present_bb_handle = 0) {
        PresentAdvanceResult res{};
        present_seq++;

        bool bb_already_boosted = false;
        if (present_bb_handle != 0 && !boosted_backbuffers.empty()) {
            auto bbit = boosted_backbuffers.find(present_bb_handle);
            if (bbit != boosted_backbuffers.end()) {
                bb_already_boosted = true;
                boosted_backbuffers.erase(bbit);
                has_boosted_backbuffers.store(!boosted_backbuffers.empty(), std::memory_order_relaxed);
            }
        }

        const auto &eof_set = use_executed_set
            ? executed_transitions_this_frame
            : transitioned_this_frame;

        if (!eof_set.empty()) {
            const bool was_unlocked = locked_ring.empty();
            bool has_rtv_ready = false;
            bool has_rtv_exact_ready = false;
            bool has_exact_ready = false;
            for (uint64_t rh : eof_set) {
                if (disqualified_this_frame.find(rh) != disqualified_this_frame.end() ||
                    known_midframe_resources.find(rh) != known_midframe_resources.end())
                    continue;
                auto cit = candidates.find(rh);
                if (cit == candidates.end())
                    continue;
                auto &cand = cit->second;
                if (cand.last_frame != frame_id) {
                    cand.last_frame = frame_id;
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

            if (!was_unlocked && presents_without_prefg >= kLockedFallbackPresents && (has_rtv_ready || has_exact_ready)) {
                bool old_ring_seen = false;
                for (uint64_t rh : eof_set) {
                    if (locked_ring.find(rh) != locked_ring.end()) {
                        old_ring_seen = true;
                        break;
                    }
                }
                if (!old_ring_seen) {
                    locked_ring.clear();
                    RefreshRingFastLocked();
                    locked_ring_fmt = format::unknown;
                    locked_ring_rtv_only = false;
                    known_midframe_resources.clear();
                    ResetMultiHandoffLocked(false);
                }
            }

            const bool unlocking_now = locked_ring.empty();
            const bool require_rtv = locked_ring_rtv_only || has_rtv_ready;
            const bool require_exact = require_rtv ? has_rtv_exact_ready : has_exact_ready;
            for (uint64_t rh : eof_set) {
                if (disqualified_this_frame.find(rh) != disqualified_this_frame.end() ||
                    known_midframe_resources.find(rh) != known_midframe_resources.end())
                    continue;
                auto cit = candidates.find(rh);
                if (cit == candidates.end())
                    continue;
                const auto &cand = cit->second;
                if (cand.clean_eofs >= 2 &&
                    locked_ring.size() < kMaxProxyRingBuffers &&
                    (!require_rtv || cand.seen_rtv_write) &&
                    (!require_exact || cand.exact_bbf_match) &&
                    (locked_ring_fmt == format::unknown || locked_ring_fmt == cand.norm_fmt)) {
                    const bool added = locked_ring.insert(rh).second;
                    if (locked_ring_fmt == format::unknown)
                        locked_ring_fmt = cand.norm_fmt;
                    if (cand.seen_rtv_write)
                        locked_ring_rtv_only = true;
                    if (added) {
                        RefreshRingFastLocked();
                        if (diag_on) {
                            char msg[192] = {};
                            std::snprintf(msg, sizeof(msg),
                                "%s [diag]: Locked proxy res=0x%llX fmt=%u rtv_only=%d ring_sz=%zu",
                                log_prefix,
                                static_cast<unsigned long long>(rh),
                                static_cast<unsigned int>(cand.norm_fmt),
                                locked_ring_rtv_only ? 1 : 0,
                                locked_ring.size());
                            reshade::log::message(reshade::log::level::info, msg);
                        }
                    }
                }
            }

            if (unlocking_now && !locked_ring.empty()) {
                for (const auto &kv : candidates) {
                    const uint64_t sib_rh = kv.first;
                    const auto &sib = kv.second;
                    if (locked_ring.size() >= kMaxProxyRingBuffers)
                        break;
                    if (disqualified_this_frame.find(sib_rh) != disqualified_this_frame.end() ||
                        known_midframe_resources.find(sib_rh) != known_midframe_resources.end())
                        continue;
                    if (sib.clean_eofs >= 1 &&
                        (!locked_ring_rtv_only || sib.seen_rtv_write) &&
                        (!require_exact || sib.exact_bbf_match) &&
                        locked_ring_fmt == sib.norm_fmt) {
                        const bool added = locked_ring.insert(sib_rh).second;
                        if (added) {
                            RefreshRingFastLocked();
                            if (diag_on) {
                                char msg[192] = {};
                                std::snprintf(msg, sizeof(msg),
                                    "%s [diag]: Locked sibling proxy res=0x%llX fmt=%u rtv_only=%d ring_sz=%zu",
                                    log_prefix,
                                    static_cast<unsigned long long>(sib_rh),
                                    static_cast<unsigned int>(sib.norm_fmt),
                                    locked_ring_rtv_only ? 1 : 0,
                                    locked_ring.size());
                                reshade::log::message(reshade::log::level::info, msg);
                            }
                        }
                    }
                }
            }

            // Retire completed ring slots & learn exact per-frame handoff count.
            // Two-pass design prevents H4 split-CL mid-frame wipes and MFG double-boost flashes:
            //   1. Never stamp saw_eof_present on partial unboosted slots (handoff_idx < learned)
            //      while a boosted slot is in eof_set, pending presentation, or already on the backbuffer,
            //      or while a partial slot already spawned Pre-UI HUDLess copies right after a boosted frame.
            //   2. Allow catch-up on Present for unboosted lower-handoff frames in Automatic mode (timing == 0)
            //      and for unboosted video_mode slots in Before HUD mode (timing == 2, H5 Video->2D Menu),
            //      strictly gated against already-boosted backbuffers / pending boosted ring slots.
            bool any_boosted_slot_pending = false;
            for (const auto &kv : ring_slots) {
                const auto &st = kv.second;
                if (st.boosted && !st.retired_this_frame && st.handoff_idx > 0 &&
                    !(st.saw_eof_present && present_seq > st.eof_present_seq)) {
                    any_boosted_slot_pending = true;
                    break;
                }
            }

            bool any_ring_boosted_in_eof = false;
            uint64_t oldest_unboosted_rh = 0;
            uint64_t oldest_unboosted_gen = UINT64_MAX;
            for (uint64_t rh : eof_set) {
                auto sit = ring_slots.find(rh);
                if (sit == ring_slots.end() || sit->second.retired_this_frame || sit->second.handoff_idx == 0)
                    continue;
                const uint32_t slot_target = EffectiveSlotTargetLocked(sit->second);
                const uint32_t retire_target = EffectiveSlotRetireTargetLocked(sit->second);
                if (sit->second.boosted) {
                    any_ring_boosted_in_eof = true;
                    sit->second.saw_eof_present = true;
                    sit->second.eof_present_seq = present_seq;
                    if (sit->second.handoff_idx >= retire_target) {
                        const uint32_t p = RecordCompletedSlotForLearningLocked(sit->second);
                        if (p != 0) res.promoted_handoffs_n = p;
                        sit->second.retired_this_frame = true;
                    } else if (!sit->second.copied_to_bb) {
                        res.split_cl_boosted_partial = true;
                    }
                } else {
                    if (sit->second.handoff_idx >= slot_target) {
                        sit->second.saw_eof_present = true;
                        sit->second.eof_present_seq = present_seq;
                    }
                    if (sit->second.slot_gen < oldest_unboosted_gen) {
                        oldest_unboosted_gen = sit->second.slot_gen;
                        oldest_unboosted_rh = rh;
                    }
                }
            }

            if (any_ring_boosted_in_eof) {
                native_eofs_without_prefg = 0;
                res.native_eof_observed = true;
            } else if (oldest_unboosted_rh != 0) {
                auto sit = ring_slots.find(oldest_unboosted_rh);
                if (sit != ring_slots.end()) {
                    const uint32_t slot_target = EffectiveSlotTargetLocked(sit->second);
                    const bool is_partial_slot = (sit->second.handoff_idx < slot_target);
                    bool has_derived_hudless = false;
                    if (is_partial_slot) {
                        auto pit = pending_derived_copies.find(oldest_unboosted_rh);
                        has_derived_hudless = (pit != pending_derived_copies.end() && !pit->second.empty());
                    }
                    const bool has_post_handoff_write = (sit->second.write_epoch > 0u);
                    const uint32_t max_slot_defers = (slot_target > 1u) ? (slot_target - 1u) : 0u;
                    const int max_global_defers = static_cast<int>(
                        (std::max)(locked_ring.size(), size_t{ 1u }) * max_slot_defers + 1u);
                    const bool defer_partial_slot = is_partial_slot &&
                        (any_boosted_slot_pending || bb_already_boosted ||
                         ((has_post_handoff_write || has_derived_hudless) &&
                          sit->second.partial_defer_count < max_slot_defers &&
                          native_eofs_without_prefg < max_global_defers));

                    if (defer_partial_slot) {
                        // Split-CL / MFG intervening Present: leave partial slot unstamped so CL_B/CL_C can
                        // finish Handoffs #2..#N without mid-frame wipe or HUDLess loss, and do not
                        // poison learned_handoffs_per_frame or double-boost the swapchain backbuffer.
                        if (!any_boosted_slot_pending && !bb_already_boosted) {
                            sit->second.partial_defer_count++;
                            if (native_eofs_without_prefg < 100)
                                native_eofs_without_prefg++;
                        }
                    } else {
                        // Genuine completed native frame with fewer handoffs than learned (e.g. 3->1 2D menu
                        // or H5 Video->2D Menu): feed exact handoff count into learner and catch up on Present.
                        sit->second.saw_eof_present = true;
                        sit->second.eof_present_seq = present_seq;
                        const uint32_t p = RecordCompletedSlotForLearningLocked(sit->second);
                        if (p != 0) res.promoted_handoffs_n = p;
                        if (!bb_already_boosted && !any_boosted_slot_pending &&
                            (hook_timing == 0 || (hook_timing == 2 && sit->second.video_mode))) {
                            res.catchup_boost_this_present = true;
                        }
                        res.native_eof_observed = true;
                        if (native_eofs_without_prefg < 100)
                            native_eofs_without_prefg++;
                    }
                } else {
                    res.native_eof_observed = true;
                    if (native_eofs_without_prefg < 100)
                        native_eofs_without_prefg++;
                }
            } else {
                res.native_eof_observed = true;
                if (native_eofs_without_prefg < 100)
                    native_eofs_without_prefg++;
            }

            RefreshVideoModeFastLocked();
            UpdateRingOwnsPreUiEotfLocked();
            frame_id++;
            transitioned_this_frame.clear();
            executed_transitions_this_frame.clear();
            disqualified_this_frame.clear();
            has_transitioned_this_frame.store(false, std::memory_order_relaxed);
            has_executed_transitions.store(false, std::memory_order_relaxed);
            boosted_this_native_frame = false;
            if (!locked_ring_rtv_only && !boosted_resources.empty()) {
                boosted_resources.clear();
                RefreshBoostedFastLocked();
            }
        } else if (!disqualified_this_frame.empty() && presents_without_prefg >= kLockedFallbackPresents) {
            disqualified_this_frame.clear();
            transitioned_this_frame.clear();
            has_transitioned_this_frame.store(false, std::memory_order_relaxed);
        }

        if (hook_timing == 0) {
            if (presents_without_prefg < 200)
                presents_without_prefg++;
            if (locked_ring.empty()) {
                res.should_fallback_standard = !bb_already_boosted && (presents_without_prefg >= kUnlockedFallbackPresents);
            } else {
                const bool time_expired = (last_prefg_boost_ms == 0) ||
                    (now_ms >= last_prefg_boost_ms && (now_ms - last_prefg_boost_ms) >= kLockedFallbackHoldMs);
                res.should_fallback_standard =
                    !bb_already_boosted &&
                    (presents_without_prefg >= kLockedFallbackPresents) &&
                    (time_expired || native_eofs_without_prefg >= 4);
            }
        }
        return res;
    }
};

} // namespace fo32_prefg
