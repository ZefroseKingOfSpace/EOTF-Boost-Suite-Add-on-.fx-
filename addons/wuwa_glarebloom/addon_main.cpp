// ============================================================================
// WuWa_GlareBloom.addon64 / WuWa_GlareBloom_EOTF.addon64
// Native DirectX 12 ReShade 6.x Add-on for Wuthering Waves:
//   Stage 1 (Pre-Tonemap, no extra passes):
//     In-place UE4 BloomCombinePS Stiles-Holladay / CIE eye-glare upgrade
//   Stage 2 (Post-Tonemap / Pre-UI FP16, optional - default Off):
//     5-Mip HDR Ocular Glare Compute Pyramid (1/2 .. 1/32)
//   Stage 3 (WUWA_INCLUDE_EOTF=1, Post-UI / Pre-FG R10G10B10A2 3840x2160):
//     FO32U2P (Firmware F06) HDR Brightness Boost + Highlight Contrast +
//     Clean Screenshot Capture Ring running 1x per native frame before DLSS-FG
//
// Build targets:
//   /DWUWA_INCLUDE_EOTF=0 -> WuWa_GlareBloom.addon64 (zero EOTF compiled in)
//   /DWUWA_INCLUDE_EOTF=1 -> WuWa_GlareBloom_EOTF.addon64 (shared CmdTrack)
// ============================================================================

#ifndef WUWA_INCLUDE_EOTF
#define WUWA_INCLUDE_EOTF 0
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#pragma comment(lib, "user32.lib")

#define IMGUI_DISABLE_INCLUDE_IMCONFIG_H
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#endif
#ifndef ImTextureID
#define ImTextureID ImU64
#endif
#include <imgui.h>
#include <reshade.hpp>

#include "bloom_combine_dxil.hpp"
#include "wuwa_glare_dxil.hpp"
#include "fo32u2p_eotf_runtime.hpp"
#include "fo32u2p_prefg_engine.hpp"
#include "fo32u2p_ui_i18n.hpp"
#if WUWA_INCLUDE_EOTF
#include "fo32u2p_eotf_dxil.hpp"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace reshade::api;
using fo32_i18n::Tr;

#if WUWA_INCLUDE_EOTF
extern "C" __declspec(dllexport) const char *NAME = "WuWa Ocular Glare Bloom + FO32U2P EOTF";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "DX12 WuWa Eye-Glare, Extra HDR Glow, and Pre-Frame-Gen FO32U2P (F06) HDR Brightness Boost.";
#else
extern "C" __declspec(dllexport) const char *NAME = "WuWa Ocular Glare Bloom";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "Native DX12 WuWa Eye-Glare Patch and Optional 5-Mip HDR Glow with RenoDX Sync.";
#endif

namespace wuwa_glare_internal {

constexpr const char *kConfigSection = "WuWa_GlareBloom";
#if WUWA_INCLUDE_EOTF
constexpr const char *kEotfConfigSection = "FO32U2P_EOTF_PreFG";
constexpr const char *kOverlayTitle      = "Glare Bloom + EOTF";
#else
constexpr const char *kOverlayTitle      = "Glare Bloom";
#endif

constexpr const char *kPresetSections[3] = {
    "renodx-preset1",
    "renodx-preset2",
    "renodx-preset3"
};

constexpr int      kBloomMips = 5; // 1/2 .. 1/32
constexpr int      kPresentFallbackDebounceFrames = 6; // Skips DLSS FG (2x) / Blackwell MFG (3x/4x) generated frames
constexpr uint32_t kMaxTrackedRTVs = 8;
constexpr uint32_t kMaxTrackedTableSlots = 64;
constexpr uint32_t kMaxTrackedConstEntries = 8;
constexpr uint32_t kMaxTrackedConstDwords = 64; // Sized for full D3D12 root signature constant range
constexpr uint32_t kMaxTrackedRootDescs = 16;
constexpr uint32_t kWuWaBloomCombineHashLive   = 0xA46C7647u; // Current WuWa BloomCombinePS (cb0[52/59/66/73/74])
constexpr uint32_t kWuWaBloomCombineHashLegacy = 0x49CAEB7Bu; // Legacy 3.4/3.5 BloomCombinePS fallback (cb0[51/58/65/72/73], zero runtime cost)

// Verified Wuthering Waves LGUI UI / Menu / Text / Status / Map / Video pixel shader CRC32 hashes
// (26 current 1-RT DX12 hashes + 15 legacy 3.4/3.5 fallback hashes + 26 RenoDX DXIL replacement hashes).
// Excludes 7-MRT G-Buffer shaders; legacy entries have zero per-frame cost (checked once at OnInitPipeline).
constexpr uint32_t kWuWaUIShaderHashes[] = {
    // Current WuWa GBRT RenoDX LGUI UI / Menu / Text / Status / Map hashes
    0x9DF71C53u, 0xBFC63B9Cu, 0xC1B1BADEu, 0x10D94CFFu, 0xB3327C57u,
    0x1C8C1E28u, 0x4D0ABA74u, 0x65BAC21Au, 0xF252B569u, 0x85E6992Fu,
    0x251EC412u, 0x49021225u, 0x8F1EA393u, 0x1A10C2DBu, 0xB29A616Cu,
    0x95E83965u, 0xB3AAC094u, 0xF16240DAu, 0xD8C1505Fu,
    0xFA3E8559u, 0xFA7ED3CCu, 0x4D28DB5Du, 0x84139AA0u, 0x23F53820u,
    0x2A48E6CCu, 0x5A28BA02u,
    // Legacy 3.5 / 3.4 UI & Video fallback hashes
    0x9D8F9163u, 0x8DAC982Au, 0x92A0A9ACu, 0x2C3E9989u, 0x51E854CFu,
    0x9B7C5123u, 0x3EE7FE93u, 0x43483FD7u,
    0x10A5FBBAu, 0xD18D8A41u, 0x69F7CB0Du, 0xC998F274u, 0x798ACE19u,
    0xF31E31F7u, 0xDBEC487Cu,
    // RenoDX GBRT replacement UI DXIL hashes
    0x00C58D50u, 0x055FFD19u, 0x1285AB59u, 0x18C159B0u, 0x1B7F6746u,
    0x27F5F6DEu, 0x2CA3A887u, 0x2DE6D47Du, 0x305C3BBBu, 0x4084482Bu,
    0x4EB135BAu, 0x584487A4u, 0x5B1838D5u, 0x5D3AE5C4u, 0x6ADE37EFu,
    0x715B9D86u, 0x737E1860u, 0x97F0406Fu, 0xA86C8957u, 0xB7E0CDECu,
    0xC863F731u, 0xCE5E677Cu, 0xE958F66Fu, 0xF89000D4u, 0xF90CA3CCu,
    0xFC8021A9u,
    // WuWa 4.0 LGUI UI game hashes (verified from RenoDX v0.2026.1223.0832 + v0.2026.1225.0438)
    0x11632A82u, 0x16A0F01Du, 0x17937FB1u, 0x314431BDu, 0x31B79E7Eu,
    0x3C1DCA87u, 0x3E9B9F3Du, 0x50FC9A1Du, 0x5E27090Bu, 0x85898E9Eu,
    0x85B3B15Cu, 0x9C7B6454u, 0xA6AA0958u, 0xA731F330u, 0xAD63BBD9u,
    0xB44B2B93u, 0xB4B37435u, 0xB82D584Fu, 0xBB764C0Bu, 0xBD8598D2u,
    0xCE0A4F20u, 0xF32E7F82u, 0xFF9DCA89u,
    // WuWa 4.0 LGUI UI RenoDX DXIL replacement hashes
    0x74F41BD8u, 0x9C6A1624u, 0x27D90CEEu, 0x857709A9u, 0x0A9DFB9Au,
    0x83627906u, 0x56285F1Du, 0x89583489u, 0x433FEAA6u, 0xA7A59121u,
    0xE356A19Eu, 0xC22C4932u, 0xB41B694Bu, 0x24A326C5u, 0x0CC25584u,
    0x838C9CACu, 0x6BBA6EBDu, 0x81E91570u, 0xB0E8CCA4u, 0xEE6CA66Bu,
    0x41842666u, 0x3BA09B32u, 0x459D1824u
};

// Verified 1-RT DX12 Output / Tonemapper pixel shader CRC32 hashes (zero runtime cost at OnInitPipeline).
constexpr uint32_t kWuWaOutputShaderHashes[] = {
    // 3.4 / 3.5 Output & Tonemapper fallback hashes
    0x152F9C49u, 0x17F3919Bu, 0x26EBFEECu, 0x2A860B0Fu, 0x3300EA97u,
    0x3514C8E5u, 0x48AE954Bu, 0x4EF0A3BBu, 0x7591FD94u, 0x78E96492u,
    0x972473D4u, 0xA8277D9Cu, 0xAB68A073u, 0xBA55D64Du, 0xDFC0F998u,
    0xE97D41C7u, 0xF8B26AE0u, 0x1E413351u, 0x6691F295u, 0x825AFCC9u,
    0x8FCFEF14u, 0xCB3EFD82u, 0xDCDE30DEu, 0xABEC133Cu, 0x71C6EE59u,
    0x581ECAA5u, 0x4EB6E00Eu, 0x7EFBF817u, 0x91ED54E1u, 0xD2E356A6u,
    0xED7679CAu,
    // Current GBRT RenoDX Output & Tonemapper shaders
    0x5B5687D5u, 0x5E54FB0Bu, 0x79E3A78Au, 0x7D6141D6u, 0xA41B8637u,
    0xED0BAE77u, 0xF3173511u, 0xDC0AA668u, 0xED9E3DE1u, 0x13E41BD6u,
    0x3D43ABDAu, 0x4AE2284Bu, 0x56D7B418u, 0x573060A3u, 0x5C4FF5B3u,
    0x5E4A3879u, 0x6A032570u, 0x844A0F97u, 0x8D0FD493u, 0xDCFD2686u,
    0xE5CAB17Du, 0x4BA51CDAu, 0x767A7636u, 0xD57F43E3u, 0xF5D10B2Eu,
    0x07D1F17Au, 0x2233AF2Eu, 0x4155E884u, 0x5142F288u, 0x61E1E4A3u,
    0x75973802u, 0x7EBDB983u, 0x87D96707u, 0x91F5048Au, 0x97FD5850u,
    0xA4B7CE7Au, 0xBD7A2D3Bu, 0xC119E749u, 0xCBF934A8u, 0xD85B3BDAu,
    0xEE4A50ADu, 0xF708B2AEu, 0x00A875FDu, 0x326F4BCDu, 0x33DE963Au,
    0x4125F9FBu, 0x759953B9u, 0x78BBF26Cu, 0x85BE1B49u, 0xABC4115Eu,
    0x0D924ABEu, 0x3A69BD62u, 0x432C86D1u, 0x55CFAE4Eu, 0x5F0A7378u,
    0x5FB03709u, 0x60E4BC31u, 0x64C7CB8Du, 0x76F500C0u, 0x792C10C2u,
    0x798B4CC4u, 0x7B3B3D45u, 0x8B9DF5DEu, 0x92A874EDu, 0x9B50815Fu,
    0x9E15FA8Bu, 0x9F337E4Du, 0xA2FFAED7u, 0xC6355784u, 0xC6AD4BB2u,
    0xD0BD4973u, 0xD2217A4Du, 0xD2562CF6u, 0xD9B44C22u, 0xE150EC58u,
    0xEC4DC14Du, 0xF4B812CBu,
    // RenoDX GBRT replacement Output / Tonemapper DXIL hashes
    0x0309F96Eu, 0x03A054C9u, 0x03F2F822u, 0x0409A7CBu, 0x06898D90u,
    0x108758AEu, 0x11275779u, 0x132C6B11u, 0x19B530BAu, 0x1A51FAF4u,
    0x1D9469EAu, 0x1DD62F38u, 0x2066FF39u, 0x222AC0B8u, 0x23215AD9u,
    0x25E5BF81u, 0x269D070Cu, 0x2B9D2886u, 0x2F21F11Fu, 0x2F5A265Fu,
    0x310B56CCu, 0x34594332u, 0x4029987Fu, 0x420FA454u, 0x42651444u,
    0x42B2FB52u, 0x4353FEA0u, 0x47EA31F8u, 0x49E005F9u, 0x4BE44F16u,
    0x4BED2E6Du, 0x4C023DA8u, 0x4C84E8DDu, 0x4CA217D7u, 0x4E5C02F2u,
    0x500E2D23u, 0x52C052A6u, 0x58DF6736u, 0x5D97F8AAu, 0x6084A43Fu,
    0x679E50C7u, 0x6A4AA375u, 0x6E465AF6u, 0x717C3420u, 0x71DE1E15u,
    0x75378837u, 0x78F4A086u, 0x7954B385u, 0x7A132A53u, 0x7C99E5D2u,
    0x80202782u, 0x82DED8A3u, 0x84A0CAA8u, 0x84CED59Au, 0x86A7A8A8u,
    0x88B4D4FBu, 0x8A21A544u, 0x8CC0F635u, 0x8ED90F89u, 0x8F5868BFu,
    0x92ED9CA1u, 0x96319C6Du, 0x9A43F48Fu, 0x9D053F86u, 0xA02D51D3u,
    0xA6F936B5u, 0xA75DED17u, 0xAA9A5592u, 0xB013CBB8u, 0xB0451994u,
    0xB0509C0Bu, 0xB3BA27F2u, 0xB6E9B495u, 0xB943886Bu, 0xBAC4979Du,
    0xBCFA944Eu, 0xBDAB6F6Du, 0xBDE2487Fu, 0xCA558C18u, 0xCCFACCD8u,
    0xD273F0B4u, 0xD31F06D2u, 0xD431B480u, 0xD643EE7Eu, 0xD64BA38Du,
    0xD73C0D91u, 0xDA7092E8u, 0xDC2BFDD2u, 0xDE8FEDC6u, 0xDFEE3548u,
    0xE0F17EC2u, 0xEA9ADE9Cu, 0xED5F27B9u, 0xF2B25254u, 0xF342EC7Eu,
    0xF5160936u, 0xFA88358Cu, 0xFB305EEEu, 0xFBA3CA5Eu, 0xFC148AEDu,
    0xFC3BF3EBu,
    // RenoDX 18:05 (build_utc=2026-12-14T00:15:38Z) recompiled 1-RT Output / Tonemapper DXIL hashes
    0x3F731DA0u, 0x729D1173u, 0x9B56E508u, 0xD2403809u,
    // WuWa 4.0 3D-LUT Output / Tonemapper game hashes (verified from RenoDX v0.2026.1223.0832 + v0.2026.1225.0438)
    0x08C0F972u, 0x0A216F83u, 0x1D060CDFu, 0x20CF480Bu, 0x22ABEC90u,
    0x249CB02Eu, 0x261F8D6Du, 0x267C84A9u, 0x47C059A5u, 0x4A1D989Bu,
    0x4B770926u, 0x4F716DD6u, 0x58F43D44u, 0x5BD69131u, 0x6DBCB59Bu,
    0x707CA6A7u, 0x7299B017u, 0x74BA273Fu, 0x80D496ACu, 0x87216239u,
    0x8D567E3Bu, 0x8F0FA799u, 0x961E2D13u, 0xA0676A95u, 0xA2648524u,
    0xAB0398B3u, 0xC03CFEE8u, 0xC2DEF71Bu, 0xD408AF31u, 0xDB37C193u,
    0xE044EB32u, 0xE1E4E40Bu, 0xEED0FE85u, 0xF03F46D8u,
    // WuWa 4.0 3D-LUT Output / Tonemapper RenoDX DXIL replacement hashes
    0x8CAFFC3Bu, 0x0CF30FE5u, 0x1BCBA2B9u, 0xC82775A0u, 0x8906CA76u,
    0x08EA6013u, 0xBF0CBCF3u, 0xB1B072A9u, 0xDF6EE9ACu, 0xEB340831u,
    0x7EC666C0u, 0x6F806A99u, 0x14888FAEu, 0xC21F5285u, 0x946C103Cu,
    0x4EB5AF77u, 0xD5D06921u, 0x515D0902u, 0xE7B51475u, 0xE512A8EDu,
    0x2F7C86CCu, 0x8B0C7F3Au, 0x2915AA2Cu, 0x0A4AC5E4u, 0xA2C2BB3Du,
    0xEA63CBD6u, 0xF9580F0Bu, 0xFA04B07Du, 0x160B7BDDu, 0x3EA6F1A5u,
    0x64895AFFu, 0x72ECD8FEu, 0x3F4C919Bu, 0x88C5BA46u
};

uint32_t ComputeCRC32(const uint8_t *data, size_t size) {
    static constexpr uint32_t kTable[256] = {
        0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu, 0x076DC419u, 0x706AF48Fu, 0xE963A535u, 0x9E6495A3u,
        0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u, 0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u,
        0x1DB71064u, 0x6AB020F2u, 0xF3B97148u, 0x84BE41DEu, 0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
        0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu, 0x14015C4Fu, 0x63066CD9u, 0xFA0F3D63u, 0x8D080DF5u,
        0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u, 0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu,
        0x35B5A8FAu, 0x42B2986Cu, 0xDBBBC9D6u, 0xACBCF940u, 0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
        0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u, 0x21B4F4B5u, 0x56B3C423u, 0xCFBA9599u, 0xB8BDA50Fu,
        0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u, 0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du,
        0x76DC4190u, 0x01DB7106u, 0x98D220BCu, 0xEFD5102Au, 0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
        0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u, 0x7F6A0DBBu, 0x086D3D2Du, 0x91646C97u, 0xE6635C01u,
        0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu, 0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u,
        0x65B0D9C6u, 0x12B7E950u, 0x8BBEB8EAu, 0xFCB9887Cu, 0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
        0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u, 0x4ADFA541u, 0x3DD895D7u, 0xA4D1C46Du, 0xD3D6F4FBu,
        0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u, 0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u,
        0x5005713Cu, 0x270241AAu, 0xBE0B1010u, 0xC90C2086u, 0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
        0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u, 0x59B33D17u, 0x2EB40D81u, 0xB7BD5C3Bu, 0xC0BA6CADu,
        0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au, 0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u,
        0xE3630B12u, 0x94643B84u, 0x0D6D6A3Eu, 0x7A6A5AA8u, 0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
        0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu, 0xF762575Du, 0x806567CBu, 0x196C3671u, 0x6E6B06E7u,
        0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu, 0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u,
        0xD6D6A3E8u, 0xA1D1937Eu, 0x38D8C2C4u, 0x4FDFF252u, 0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
        0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u, 0xDF60EFC3u, 0xA867DF55u, 0x316E8EEFu, 0x4669BE79u,
        0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u, 0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu,
        0xC5BA3BBEu, 0xB2BD0B28u, 0x2BB45A92u, 0x5CB36A04u, 0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
        0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au, 0x9C0906A9u, 0xEB0E363Fu, 0x72076785u, 0x05005713u,
        0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u, 0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u,
        0x86D3D2D4u, 0xF1D4E242u, 0x68DDB3F8u, 0x1FDA836Eu, 0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
        0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu, 0x8F659EFFu, 0xF862AE69u, 0x616BFFD3u, 0x166CCF45u,
        0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u, 0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu,
        0xAED16A4Au, 0xD9D65ADCu, 0x40DF0B66u, 0x37D83BF0u, 0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
        0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u, 0xBAD03605u, 0xCDD70693u, 0x54DE5729u, 0x23D967BFu,
        0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u, 0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du
    };
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        crc = (crc >> 8) ^ kTable[(crc ^ data[i]) & 0xFFu];
    return ~crc;
}

bool IsKnownWuWaUIHash(uint32_t h) {
    for (uint32_t k : kWuWaUIShaderHashes) {
        if (k == h) return true;
    }
    return false;
}

bool IsKnownWuWaOutputHash(uint32_t h) {
    for (uint32_t k : kWuWaOutputShaderHashes) {
        if (k == h) return true;
    }
    return false;
}

#if WUWA_INCLUDE_EOTF
// Verified Wuthering Waves MediaPlayer video-decode pixel shader CRC32 hashes
// (2 native UE4 DXIL hashes + 2 RenoDX VideoPost replacement DXIL hashes; zero per-frame cost at OnInitPipeline).
constexpr uint32_t kWuWaVideoShaderHashes[] = {
    0x2065A2FCu, 0x44AEF13Du, // Native UE4 MediaPlayer video decode PS
    0x2E4C7D63u, 0x6288518Cu  // RenoDX VideoPost replacement DXIL
};

bool IsKnownWuWaVideoHash(uint32_t h) {
    for (uint32_t k : kWuWaVideoShaderHashes) {
        if (k == h) return true;
    }
    return false;
}
#endif

// ============================================================================
// Settings & Live Sync Structs
// ============================================================================

struct AddonSettings {
    // Stage 1: Built-in UE4 BloomCombinePS Patch (no extra render passes)
    int   native_ue4_glare_step = 4; // 0 = Off, 1 = 25%, 2 = 50%, 3 = 75%, 4 = 100%

    // Stage 2: Optional 5-Mip Extra HDR Glow Overlay (defaults Off -> 0 VRAM allocated)
    bool  enable_bloom = false;
    bool  strict_3d_only = true;

    // RenoDX Sync
    bool  sync_renodx = true;
    bool  auto_scale_from_paper_white = true;
    int   preset_mode = 0; // 0 = Auto, 1..3 = Preset #1..#3

    // Manual fallback / baseline brightness values (never overwritten by RenoDX auto-sync)
    float peak_nits = fo32_runtime::kMonitorDefaultRollOffNits; // 1000 nits
    float paper_white_nits = 203.0f;
    float ui_nits = 203.0f;
    int   pre_ui_gamma = 1; // 0 = sRGB, 1 = Gamma 2.2, 2 = Gamma 2.4
    float bloom_threshold_nits = 173.0f; // Manual cutoff (preserved across Auto-Scale toggles)

    float peak_shoulder_start = 0.92f;
    float bloom_intensity = 0.30f;
    float glare_blend = 0.60f;
    float ocular_psf_curve = 0.75f;
    float soft_knee = 0.50f;
    float glare_scatter_radius = 1.25f;
    float bloom_saturation = 1.00f;
    float firefly_suppression = 0.65f;
    float vfx_emissive_bleed = 0.15f;

    int   hotkey_bloom = 0;
};

constexpr AddonSettings kDefaults{};

using fo32_runtime::AtomicUpdateIniSections;
using fo32_runtime::CheckD3D12TypedUavLoadSupport;
using fo32_runtime::EnsureCollisionSafePresetBackup;
using fo32_runtime::FormatBoolIni;
using fo32_runtime::FormatFloatIni;
using fo32_runtime::FormatIntIni;
using fo32_runtime::GetPresetPathString;
using fo32_runtime::HasPresetPathChanged;
using fo32_runtime::IniSectionBlock;
using fo32_runtime::NormalizeColorViewFormat;
using fo32_runtime::ParseIniBool;
using fo32_runtime::ParseIniFloat;
using fo32_runtime::ParseIniInt;
using fo32_runtime::ReadIniSectionFromFile;
using fo32_runtime::TrimCopy;
using fo32_runtime::Utf8ToPath;

using fo32_prefg::D3D12HeapSnapshot;
using fo32_prefg::EmitSafeBarrier;
using fo32_prefg::EmitSafeBarrierPair;
using fo32_prefg::EmitSafeBarriers;
using fo32_prefg::IsD3D12DirectCommandList;
using fo32_prefg::RestoreD3D12DescriptorHeaps;
using fo32_prefg::SnapshotD3D12DescriptorHeaps;

#if WUWA_INCLUDE_EOTF
using fo32_runtime::ApplyEotfKeyValue;
using fo32_runtime::BuildEotfAddonCB;
using fo32_runtime::ComputeEotfNeed;
using fo32_runtime::DetectSwapchainInputMode;
using fo32_runtime::EotfAddonCB;
using fo32_runtime::EotfConfig;
using fo32_runtime::IsSwapchainHdrFormat;

constexpr EotfConfig kEotfDefaults{};
#endif // WUWA_INCLUDE_EOTF

struct PresetSnapshot {
    bool  valid = false;
    bool  has_peak = false;
    bool  has_paper_white = false;
    bool  has_ui_nits = false;
    bool  has_swapchain_gamma = false;
    bool  has_scene_gamma = false;
    float peak = fo32_runtime::kMonitorDefaultRollOffNits;
    float paper_white = 203.0f;
    float ui_nits = 203.0f;
    int   swapchain_gamma = 1;
    int   scene_gamma = 1;
    uint32_t extra_sig = 0; // Tracks other RenoDX slider changes so Auto preset switch notices edits
};

struct alignas(16) GlareCB {
    float    PeakNits;
    float    PaperWhiteNits;
    float    BloomThresholdNits;
    float    SoftKnee;

    float    BloomIntensity;
    float    GlareBlend;
    float    GlareScatterRadius;
    float    BloomSaturation;

    float    UINits;
    int32_t  SwapChainGamma;
    float    PeakShoulderStart;
    int32_t  ColorSpaceMode;

    uint32_t SrcWidth;
    uint32_t SrcHeight;
    uint32_t DstWidth;
    uint32_t DstHeight;

    float    FireflySuppression;
    float    VFXEmissiveBleed;
    float    OcularPSFCurve;
    int32_t  UpsampleLevel;

    uint32_t BaseWidth;
    float    UpsampleHiWeight;
    float    UpsampleUpWeight;
    float    ExtractSkipRawThresh;
};

static_assert(sizeof(GlareCB) == 96, "GlareCB must stay 96 bytes (24 DWORDs)");
static_assert((sizeof(GlareCB) % 16) == 0, "GlareCB must be 16-byte aligned");
static_assert((sizeof(GlareCB) / sizeof(uint32_t)) + 3 <= 64, "DX12 root signature 64-DWORD budget");

struct Tex2D {
    resource       res{ 0 };
    resource_view  srv{ 0 };
    resource_view  uav{ 0 };
    uint32_t       width = 0;
    uint32_t       height = 0;
    format         fmt = format::unknown;
    resource_usage state = resource_usage::undefined;
    bool           valid() const { return res.handle != 0; }
};

struct IoTexPair {
    uint32_t width = 0;
    uint32_t height = 0;
    format   fmt = format::unknown;
    Tex2D    src;
    Tex2D    out;
};

#if WUWA_INCLUDE_EOTF
struct EotfStageGpu {
    pipeline_layout layout{ 0 };
    pipeline        pipe{ 0 };
};

struct EotfIoRing {
    Tex2D    src[2];
    Tex2D    out_boost;
    Tex2D    shot_backup; // Lazy deferred-screenshot backup (Present-thread only; isolated from render-thread out_boost)
    uint32_t width = 0;
    uint32_t height = 0;
    format   fmt = format::unknown;

    int      last_captured_slot = -1;
    int      next_capture_slot = 0;
    uint64_t slot_fence_token[2] = { 0, 0 };
    uint64_t slot_fence_val[2] = { 0, 0 };
    bool     slot_valid[2] = { false, false };
};
#endif

struct QueueFenceState {
    device        *dev        = nullptr;
    command_queue *api_queue  = nullptr; // Live command_queue*; removed in OnDestroyCommandQueue
    uint64_t       native_key = 0;       // ID3D12CommandQueue* (or command_queue* fallback)
    uint64_t       token      = 0;       // Monotonic non-zero ID (prevents ABA pointer reuse)
    fence          f{ 0 };               // Per-queue ReShade fence (ID3D12Fence* on D3D12)
    uint64_t       next_val   = 0;       // Monotonic signal value strictly for this queue
    uint64_t       ts_freq    = 0;       // Cached timestamp frequency for this queue
};

struct RetiredFenceReq {
    uint64_t queue_token = 0; // Matches QueueFenceState::token (absent => queue drained & destroyed)
    uint64_t target_val  = 0;
};

struct RetiredGpuObject {
    resource                     res{ 0 };
    resource_view                srv{ 0 };
    resource_view                uav{ 0 };
    int                          grace_native_eofs_left = 2; // Native EOFs (not raw MFG Presents) before stamping fences
    bool                         fences_stamped         = false;
    std::vector<RetiredFenceReq> wait_fences;                // Must clear every active exec + present queue fence
};

struct GpuState {
    // Shared swapchain metadata & D3D12 zero-copy view caches (used by both Stage 2 Glare and Stage 3 EOTF)
    device               *dev = nullptr;
    std::atomic<uint32_t> bb_width{ 0 };
    std::atomic<uint32_t> bb_height{ 0 };
    std::atomic<uint32_t> bb_format{ 0 };
    std::atomic<int>      bb_color_space{ static_cast<int>(color_space::unknown) };
    std::atomic<bool>     bb_supports_srv{ false };
    std::atomic<bool>     bb_supports_uav{ false };
    bool                  d3d12_typed_uav_load = false;

    // Cached SRVs/UAVs for zero-copy normal-frame reads & D3D12 in-place typed-UAV writes
    static constexpr size_t kMaxFastTargetCache = 64;
    std::unordered_map<uint64_t, resource_view> target_srv_cache;
    std::unordered_map<uint64_t, resource_view> target_uav_cache;
    std::atomic<bool>     has_target_views{ false };
    std::atomic<uint32_t> target_cache_seq{ 0 };
    std::atomic<uint32_t> target_cache_count{ 0 };
    std::atomic<bool>     target_cache_overflow{ false };
    std::array<std::atomic<uint64_t>, kMaxFastTargetCache> target_cache_handles{};

    void RefreshTargetCacheFastLocked() {
        target_cache_seq.fetch_add(1, std::memory_order_release);
        uint32_t n = 0;
        bool overflow = false;
        auto push_h = [&](uint64_t h) {
            for (uint32_t i = 0; i < n; ++i)
                if (target_cache_handles[i].load(std::memory_order_relaxed) == h) return;
            if (n < kMaxFastTargetCache)
                target_cache_handles[n++].store(h, std::memory_order_relaxed);
            else
                overflow = true;
        };
        for (const auto &kv : target_srv_cache) push_h(kv.first);
        for (const auto &kv : target_uav_cache) push_h(kv.first);
        target_cache_overflow.store(overflow, std::memory_order_relaxed);
        target_cache_count.store(n, std::memory_order_relaxed);
        has_target_views.store(n > 0 || overflow, std::memory_order_relaxed);
        target_cache_seq.fetch_add(1, std::memory_order_release);
    }

    bool MayHaveTargetViewFast(uint64_t h) const {
        if (!h || !has_target_views.load(std::memory_order_relaxed))
            return false;
        const uint32_t s1 = target_cache_seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0 || target_cache_overflow.load(std::memory_order_relaxed))
            return true;
        const uint32_t n = target_cache_count.load(std::memory_order_relaxed);
        bool found = false;
        for (uint32_t i = 0; i < n && i < kMaxFastTargetCache; ++i) {
            if (target_cache_handles[i].load(std::memory_order_relaxed) == h) {
                found = true;
                break;
            }
        }
        const uint32_t s2 = target_cache_seq.load(std::memory_order_acquire);
        return found || (s1 != s2);
    }

    // Per-queue synchronization fences keyed by ID3D12CommandQueue* (prevents cross-queue fence aliasing)
    std::unordered_map<uint64_t, QueueFenceState> queue_fences;
    uint64_t next_queue_token          = 1;
    int      presents_since_retire_eof = 0;
    std::array<std::atomic<uint64_t>, 4> known_exec_queue_keys{};
    std::vector<RetiredGpuObject> retired_queue;

    bool IsKnownExecQueueKey(uint64_t key) const {
        if (key == 0) return false;
        for (const auto &slot : known_exec_queue_keys) {
            if (slot.load(std::memory_order_acquire) == key)
                return true;
        }
        return false;
    }

    void AddKnownExecQueueKey(uint64_t key) {
        if (key == 0) return;
        for (auto &slot : known_exec_queue_keys) {
            if (slot.load(std::memory_order_relaxed) == key)
                return;
        }
        for (auto &slot : known_exec_queue_keys) {
            uint64_t expected = 0;
            if (slot.compare_exchange_strong(expected, key, std::memory_order_release, std::memory_order_relaxed))
                return;
        }
    }

    void ClearKnownExecQueueKey(uint64_t key) {
        if (key == 0) return;
        for (auto &slot : known_exec_queue_keys) {
            if (slot.load(std::memory_order_relaxed) == key)
                slot.store(0, std::memory_order_release);
        }
    }

    void ClearAllKnownExecQueueKeys() {
        for (auto &slot : known_exec_queue_keys)
            slot.store(0, std::memory_order_release);
    }

    // Stage 2: 5-Mip Glare GPU state
    bool initialized = false;
    bool init_failed = false;
    std::string status_msg = "Standby (Off by default)";

    pipeline_layout layout{ 0 };
    sampler         linear_sampler{ 0 };
    pipeline        cs_bloom_extract{ 0 };
    pipeline        cs_bloom_down{ 0 };
    pipeline        cs_bloom_up{ 0 };
    pipeline        cs_composite{ 0 };
    pipeline        cs_composite_inplace{ 0 };

    uint32_t  mip_width = 0;
    uint32_t  mip_height = 0;
    IoTexPair io_cache[2];
    Tex2D     bloom_down[kBloomMips];
    Tex2D     bloom_up[kBloomMips - 1];

#if WUWA_INCLUDE_EOTF
    // Stage 3: Pre-FG FO32U2P (F06) EOTF GPU state
    static constexpr uint32_t kTsSlots = 8;

    bool         eotf_initialized = false;
    bool         eotf_init_failed = false;
    EotfStageGpu st_setup;
    EotfStageGpu st_build;
    EotfStageGpu st_solve;
    EotfStageGpu st_hl_h;
    EotfStageGpu st_hl_v;
    EotfStageGpu st_main;
    EotfStageGpu st_main_inplace;
    EotfStageGpu st_inv_shot;
    EotfStageGpu st_hud_apl;

    sampler      smp_point{ 0 };
    sampler      smp_linear{ 0 };

    // Optional D3D12 hardware timestamp telemetry (non-blocking ring, per-queue fenced)
    query_heap   ts_heap{ 0 };
    resource     ts_readback{ 0 };
    uint64_t     ts_fence_token[kTsSlots]{};
    uint64_t     ts_fence_val[kTsSlots]{};
    bool         ts_in_flight[kTsSlots]{};
    uint32_t     ts_next_slot      = 0;
    int          last_imm_src_slot = -1;
    int          last_imm_ts_slot  = -1;

    bool  eotf_persistent_ready = false;
    Tex2D tex_apl;
    Tex2D tex_boost_params;
    Tex2D tex_apl_instant;
    Tex2D tex_apl_prev;
    Tex2D tex_fast_pq_nits;
    Tex2D tex_pq_frame_nits;
    Tex2D tex_pq_frame_boost;
    Tex2D tex_apl_clock;
    Tex2D tex_neural_prev;
    Tex2D tex_neural_clock;
    Tex2D tex_neural_state;
    Tex2D tex_hud_apl;

    uint32_t eotf_res_w = 0;
    uint32_t eotf_res_h = 0;
    Tex2D    tex_row_hist_count;
    Tex2D    tex_row_hist_offset10;
    Tex2D    tex_row_hist_max_nits;
    Tex2D    tex_row_meta;
    Tex2D    tex_hlpq_a;
    Tex2D    tex_hlpq_b;

    EotfIoRing eotf_io;
    Tex2D      hud_measure_copy; // Lazy non-SRV copy fallback for RunHudAplMeasureOnTarget (never thrashes eotf_io)

    std::atomic<bool>     running_prefg{ false };
    std::atomic<bool>     running_preui_eotf{ false };
    std::atomic<uint32_t> boost_count_win{ 0 };
    std::atomic<uint32_t> present_count_win{ 0 };
    std::atomic<float>    ui_boosts_per_sec{ 0.0f };
    std::atomic<float>    ui_presents_per_sec{ 0.0f };
    std::atomic<float>    ui_gpu_pass_ms{ -1.0f };
    uint64_t              rate_window_start_ms = 0;
    std::chrono::steady_clock::time_point eotf_start_time = std::chrono::steady_clock::now();
#endif
};

// Zero-allocation per-command-list state stored in ReShade command_list private data
static_assert(kMaxTrackedConstDwords == 64, "PushedConstEntry::dirty_mask is 64 bits");
struct PushedConstEntry {
    uint32_t param      = 0;
    uint64_t dirty_mask = 0; // Bit i == 1 iff DWORD i (0..63) was written since last root-sig/reset
    std::array<uint32_t, kMaxTrackedConstDwords> values{};
};

struct RootDescEntry {
    uint32_t        param = 0;
    descriptor_type type  = descriptor_type::constant_buffer;
    buffer_range    range{};
    resource_view   view{ 0 };
};

struct __declspec(uuid("D9A17C4E-3B25-4F81-A612-8C4E91B20F37")) CmdTrack {
    bool tracked_from_reset = false;
    uint8_t cl_direct_state = 0; // 0=unknown, 1=non-direct, 2=direct (immutable per D3D12 command list)

    std::array<resource_view, kMaxTrackedRTVs> curr_rtvs{};
    std::array<uint64_t, kMaxTrackedRTVs>      curr_rtv_res{};
    uint32_t curr_rtv_count = 0;
    resource_view curr_dsv{ 0 };
    uint64_t curr_dsv_res = 0;
    resource curr_res0{ 0 };
    format curr_rtv_fmt = format::unknown;
    bool rtv_is_fullres_color = false;

    pipeline gfx_pipeline{ 0 };
    pipeline comp_pipeline{ 0 };
    pipeline rt_pipeline{ 0 };
    pipeline_stage last_bound_stage = static_cast<pipeline_stage>(0);

    static constexpr uint32_t kLocalCacheSlots = 8;
    std::array<uint64_t, kLocalCacheSlots> pipe_cache_key{};
    std::array<uint8_t, kLocalCacheSlots>  pipe_cache_flags{}; // bit 0=blended, 1=UI hash, 2=Output hash, 3=Compute PSO, 4=Video decode hash
    uint64_t pipe_cache_epoch = 0;

    bool     pending_post_tonemap = false;
    resource pending_tonemap_res{ 0 };
    format   pending_tonemap_fmt = format::unknown;

    bool     in_render_pass = false;
    bool     pending_deferred_preui = false;
    resource pending_deferred_res{ 0 };
    format   pending_deferred_fmt = format::unknown;
    int      pending_deferred_hook_id = 0;

    descriptor_table last_view_table{ 0 };
    uint64_t view_heap_handle = 0;
    uint64_t view_heap_gpu_beg = 0;
    uint64_t view_heap_gpu_end = 0;

    descriptor_table last_sampler_table{ 0 };
    uint64_t sampler_heap_handle = 0;
    uint64_t sampler_heap_gpu_beg = 0;
    uint64_t sampler_heap_gpu_end = 0;

    pipeline_layout gfx_root_layout{ 0 };
    std::array<descriptor_table, kMaxTrackedTableSlots> gfx_tables{};
    uint64_t gfx_table_mask = 0;
    std::array<PushedConstEntry, kMaxTrackedConstEntries> gfx_consts{};
    uint32_t gfx_const_count = 0;
    std::array<RootDescEntry, kMaxTrackedRootDescs> gfx_root_descs{};
    uint32_t gfx_root_desc_count = 0;

    pipeline_layout comp_root_layout{ 0 };
    std::array<descriptor_table, kMaxTrackedTableSlots> comp_tables{};
    uint64_t comp_table_mask = 0;
    std::array<PushedConstEntry, kMaxTrackedConstEntries> comp_consts{};
    uint32_t comp_const_count = 0;
    std::array<RootDescEntry, kMaxTrackedRootDescs> comp_root_descs{};
    uint32_t comp_root_desc_count = 0;

#if WUWA_INCLUDE_EOTF
    std::array<uint64_t, kLocalCacheSlots> view_cache_key{};
    std::array<uint64_t, kLocalCacheSlots> view_cache_res{};
    std::array<uint8_t, kLocalCacheSlots>  view_cache_hdr{};
    uint64_t view_cache_epoch = 0;

    std::array<uint64_t, 8> written_fullres_in_cmd{};
    uint32_t written_fullres_count = 0;
    std::array<uint64_t, 8> rtv_written_fullres_in_cmd{};
    uint32_t rtv_written_fullres_count = 0;
    std::array<uint64_t, 8> transitioned_fullres_in_cmd{};
    uint32_t transitioned_fullres_count = 0;
    int      pending_src_slot = -1;
    int      pending_ts_slot = -1;
    uint64_t preui_eotf_ran_on_res = 0;
    bool     preui_clean_shot_this_cl = false;
    bool     preui_boosted_this_cl = false;

    void MarkWritten(uint64_t res_handle) {
        if (!res_handle) return;
        for (uint32_t i = 0; i < written_fullres_count; ++i) {
            if (written_fullres_in_cmd[i] == res_handle) return;
        }
        if (written_fullres_count < static_cast<uint32_t>(written_fullres_in_cmd.size()))
            written_fullres_in_cmd[written_fullres_count++] = res_handle;
    }

    bool WasWritten(uint64_t res_handle) const {
        for (uint32_t i = 0; i < written_fullres_count; ++i) {
            if (written_fullres_in_cmd[i] == res_handle) return true;
        }
        return false;
    }

    void MarkRtvWritten(uint64_t res_handle) {
        if (!res_handle) return;
        for (uint32_t i = 0; i < rtv_written_fullres_count; ++i) {
            if (rtv_written_fullres_in_cmd[i] == res_handle) return;
        }
        if (rtv_written_fullres_count < static_cast<uint32_t>(rtv_written_fullres_in_cmd.size()))
            rtv_written_fullres_in_cmd[rtv_written_fullres_count++] = res_handle;
    }

    bool WasRtvWritten(uint64_t res_handle) const {
        for (uint32_t i = 0; i < rtv_written_fullres_count; ++i) {
            if (rtv_written_fullres_in_cmd[i] == res_handle) return true;
        }
        return false;
    }

    void MarkTransitioned(uint64_t res_handle) {
        if (!res_handle) return;
        for (uint32_t i = 0; i < transitioned_fullres_count; ++i) {
            if (transitioned_fullres_in_cmd[i] == res_handle) return;
        }
        if (transitioned_fullres_count < static_cast<uint32_t>(transitioned_fullres_in_cmd.size()))
            transitioned_fullres_in_cmd[transitioned_fullres_count++] = res_handle;
    }

    bool WasTransitioned(uint64_t res_handle) const {
        for (uint32_t i = 0; i < transitioned_fullres_count; ++i) {
            if (transitioned_fullres_in_cmd[i] == res_handle) return true;
        }
        return false;
    }
#endif

    bool IsRtvBound(uint64_t res_handle) const {
        if (!res_handle) return false;
        for (uint32_t i = 0; i < curr_rtv_count; ++i) {
            if (curr_rtv_res[i] == res_handle) return true;
        }
        return false;
    }

    void ClearDescriptorHeaps() {
        last_view_table = { 0 };
        view_heap_handle = 0;
        view_heap_gpu_beg = 0;
        view_heap_gpu_end = 0;
        last_sampler_table = { 0 };
        sampler_heap_handle = 0;
        sampler_heap_gpu_beg = 0;
        sampler_heap_gpu_end = 0;
    }

    void ResetForReuse(bool active_now) {
        tracked_from_reset = active_now;
        curr_rtv_count = 0;
        curr_dsv = { 0 };
        curr_dsv_res = 0;
        curr_res0 = { 0 };
        curr_rtv_fmt = format::unknown;
        rtv_is_fullres_color = false;
        gfx_pipeline = { 0 };
        comp_pipeline = { 0 };
        rt_pipeline = { 0 };
        last_bound_stage = static_cast<pipeline_stage>(0);
        pipe_cache_epoch = 0;
        pending_post_tonemap = false;
        pending_tonemap_res = { 0 };
        pending_tonemap_fmt = format::unknown;
        in_render_pass = false;
        pending_deferred_preui = false;
        pending_deferred_res = { 0 };
        pending_deferred_fmt = format::unknown;
        pending_deferred_hook_id = 0;
        ClearDescriptorHeaps();
        gfx_root_layout = { 0 };
        gfx_table_mask = 0;
        gfx_const_count = 0;
        gfx_root_desc_count = 0;
        comp_root_layout = { 0 };
        comp_table_mask = 0;
        comp_const_count = 0;
        comp_root_desc_count = 0;
#if WUWA_INCLUDE_EOTF
        view_cache_epoch = 0;
        written_fullres_count = 0;
        rtv_written_fullres_count = 0;
        transitioned_fullres_count = 0;
        pending_src_slot = -1;
        pending_ts_slot = -1;
        preui_eotf_ran_on_res = 0;
        preui_clean_shot_this_cl = false;
        preui_boosted_this_cl = false;
#endif
    }
};

std::mutex g_cfg_mutex;
std::mutex g_gpu_mutex;

AddonSettings g_cfg = kDefaults;
#if WUWA_INCLUDE_EOTF
EotfConfig    g_eotf_cfg = kEotfDefaults;
#endif
GpuState g_gpu;
std::string g_loaded_preset_path;

std::atomic<effect_runtime *> g_runtime{ nullptr };
std::atomic<device *>         g_device{ nullptr };
std::atomic<command_queue *>  g_queue{ nullptr };
std::atomic<void *>           g_main_hwnd{ nullptr };
HMODULE                       g_self_module = nullptr;

std::atomic<bool> g_bloom_active_fast{ false };
std::atomic<bool> g_strict_3d_only_fast{ true };
std::atomic<int>  g_native_glare_step_fast{ 4 };
std::atomic<bool> g_sync_renodx_fast{ true };
std::atomic<bool> g_sync_renodx_after_overlay_close{ false };

#if WUWA_INCLUDE_EOTF
constexpr uint32_t kVideoDecodeMaxIdleNativeFrames = 24u;    // Safety ceiling (also deterministic offline arena clearance)
constexpr uint32_t kVideoOver3dMinIdleNativeFrames = 4u;     // Bridges 24/30 FPS video cadence & Render/Present phase drift
constexpr uint64_t kVideoOver3dGraceMs             = 200ull; // Framerate-independent real-time hysteresis for UMG video over live 3D
constexpr uint64_t kVideoRecent3dWindowMs          = 250ull; // Treats video starting right after live 3D as over-3D until 2 pure non-3D video frames confirm a cutscene
std::atomic<bool> g_pause_eotf_for_standalone_addon{ false };
std::atomic<bool> g_eotf_active_fast{ true };
std::atomic<int>  g_eotf_hook_timing_fast{ 0 };
std::atomic<bool> g_ran_pre_ui_eotf_this_frame{ false };
std::atomic<bool> g_ran_fp16_preui_eotf_this_frame{ false };
std::atomic<int>  g_fp16_preui_boost_hold_frames{ 0 };
std::atomic<int>  g_preui_eotf_idle_presents{ 0 };
std::atomic<bool> g_need_postui_hud_measure{ false };
std::atomic<bool> g_hud_apl_cleared{ true };
std::atomic<bool>     g_video_mode_latched{ false };
std::atomic<bool>     g_saw_video_decode_this_frame{ false };
std::atomic<bool>     g_saw_3d_output_this_frame{ false };
std::atomic<bool>     g_video_over_3d_active{ false };
std::atomic<uint32_t> g_video_pure_frames{ 0 };
std::atomic<uint64_t> g_last_video_decode_ms{ 0 };
std::atomic<uint64_t> g_last_3d_output_ms{ 0 };
std::atomic<uint64_t> g_diag_video_logged_until_ms{ 0 };
std::atomic<uint32_t> g_video_frames_since_decode{ 0 };
#else
std::atomic<bool> g_yield_to_unified_addon{ false };
#endif
std::atomic<bool> g_renodx_module_loaded{ false };

struct NativeBloomClones {
    uint32_t ps_hash = 0;
    pipeline variants[4] = { { 0 }, { 0 }, { 0 }, { 0 } };
};

std::shared_mutex            g_pipe_mutex;
std::unordered_set<uint64_t> g_blended_pipelines;
std::unordered_set<uint64_t> g_ui_hash_pipelines;
std::unordered_set<uint64_t> g_output_hash_pipelines;
std::unordered_set<uint64_t> g_compute_pipelines;
#if WUWA_INCLUDE_EOTF
std::unordered_map<uint64_t, uint32_t> g_video_hash_pipelines;
#endif
std::atomic<uint64_t>        g_pipe_cache_epoch{ 1 };

std::shared_mutex                             g_native_bloom_mutex;
std::unordered_map<uint64_t, NativeBloomClones> g_native_bloom_psos;
std::atomic<uint64_t> g_native_bloom_fast_handle{ 0 };
std::atomic<uint32_t> g_native_bloom_last_hash{ 0 };
std::atomic<bool>     g_native_bloom_used_this_frame{ false };
std::atomic<bool>     g_native_bloom_used_display{ false };

std::atomic<bool>     g_ran_pre_ui_this_frame{ false };
std::atomic<bool>     g_ran_prefg_bloom_this_frame{ false };
std::atomic<bool>     g_saw_ui_this_frame{ false };
std::atomic<bool>     g_pre_ui_seen_in_session{ false };
std::atomic<int>      g_missed_pre_ui_presents{ 0 };
std::atomic<int>      g_native_bloom_idle_presents{ 0 };
std::atomic<uint64_t> g_frame_scene_res{ 0 };
std::atomic<uint32_t> g_frame_scene_fmt{ 0 };
std::atomic<int>      g_hook_path_id{ 0 }; // 0=Waiting, 1=Post-Tonemap, 2=Pre-UI UI Hash, 3=Pre-UI Blend, 4=Present, 5=Skipped

thread_local bool t_in_addon_dispatch = false;

struct ScopedAddonDispatch {
    bool prev;
    ScopedAddonDispatch() noexcept : prev(t_in_addon_dispatch) { t_in_addon_dispatch = true; }
    ~ScopedAddonDispatch() noexcept { t_in_addon_dispatch = prev; }
};

// RenoDX live sync state (protected by g_cfg_mutex; separated from user manual sliders)
PresetSnapshot g_prev_snapshots[3];
bool  g_snapshots_initialized = false;
int   g_active_preset_idx = 0;
char  g_active_section[64] = "renodx-preset1";
bool  g_found_renodx_keys = false;
bool  g_renodx_has_peak = false;
bool  g_renodx_has_paper_white = false;
bool  g_renodx_has_ui_nits = false;
bool  g_renodx_has_gamma = false;
float g_renodx_peak_nits = fo32_runtime::kMonitorDefaultRollOffNits;
float g_renodx_paper_white_nits = 203.0f;
float g_renodx_ui_nits = 203.0f;
int   g_renodx_preui_gamma = 1;
std::chrono::steady_clock::time_point g_last_sync_time{};

// Hotkey runtime state
std::chrono::steady_clock::time_point g_hotkey_active_until{};

// ============================================================================
// Module Cross-Lock & Active State Helpers
// ============================================================================

inline bool IsD3D12Device(device *dev) {
    return dev != nullptr && dev->get_api() == device_api::d3d12;
}

void RefreshModuleCrossLocks() {
    g_renodx_module_loaded.store(
        GetModuleHandleW(L"renodx-wutheringwaves.addon64") != nullptr,
        std::memory_order_relaxed);
#if WUWA_INCLUDE_EOTF
    const HMODULE mod = GetModuleHandleW(L"FO32U2P_EOTF_PreFG.addon64");
    const bool standalone_eotf_present = (mod != nullptr && mod != g_self_module);
    g_pause_eotf_for_standalone_addon.store(standalone_eotf_present, std::memory_order_release);
#else
    const HMODULE mod = GetModuleHandleW(L"WuWa_GlareBloom_EOTF.addon64");
    const bool unified_present = (mod != nullptr && mod != g_self_module);
    g_yield_to_unified_addon.store(unified_present, std::memory_order_release);
#endif
}

inline bool YieldedToUnified() {
#if WUWA_INCLUDE_EOTF
    return false;
#else
    return g_yield_to_unified_addon.load(std::memory_order_acquire);
#endif
}

inline bool ComputeBloomActive(const AddonSettings &cfg) {
    return cfg.enable_bloom &&
           (cfg.bloom_intensity > 0.0001f || cfg.vfx_emissive_bleed > 0.0001f);
}

#if WUWA_INCLUDE_EOTF
inline bool EotfPausedForStandalone() {
    return g_pause_eotf_for_standalone_addon.load(std::memory_order_acquire);
}

inline bool EotfActive() {
    return !EotfPausedForStandalone() && g_eotf_active_fast.load(std::memory_order_acquire);
}

inline bool EotfPreUIActive() {
    return EotfActive() && (g_eotf_hook_timing_fast.load(std::memory_order_acquire) == 2);
}
#endif

inline bool BloomActive() {
    return !YieldedToUnified() && g_bloom_active_fast.load(std::memory_order_acquire);
}

inline bool TrackingActive() {
    if (t_in_addon_dispatch || YieldedToUnified())
        return false;
#if WUWA_INCLUDE_EOTF
    if (g_bloom_active_fast.load(std::memory_order_acquire))
        return true;
    if (!EotfActive())
        return false;
    const int timing = g_eotf_hook_timing_fast.load(std::memory_order_acquire);
    return (timing == 0 || timing == 2);
#else
    return g_bloom_active_fast.load(std::memory_order_acquire);
#endif
}

void RefreshFastConfigAtomicsLocked() {
    g_bloom_active_fast.store(ComputeBloomActive(g_cfg), std::memory_order_release);
    g_strict_3d_only_fast.store(g_cfg.strict_3d_only, std::memory_order_release);
    g_native_glare_step_fast.store(g_cfg.native_ue4_glare_step, std::memory_order_release);
    g_sync_renodx_fast.store(g_cfg.sync_renodx, std::memory_order_release);
#if WUWA_INCLUDE_EOTF
    g_eotf_active_fast.store(ComputeEotfNeed(g_eotf_cfg), std::memory_order_release);
    g_eotf_hook_timing_fast.store(g_eotf_cfg.hook_timing, std::memory_order_release);
#endif
}

inline float EffectivePeakNitsLocked() {
    if (g_cfg.sync_renodx && g_renodx_has_peak)
        return g_renodx_peak_nits;
#if WUWA_INCLUDE_EOTF
    return std::clamp(g_eotf_cfg.boost_roll_off, 200.0f, fo32_runtime::kMonitorMaxNits);
#else
    return g_cfg.peak_nits;
#endif
}

inline float EffectivePaperWhiteNitsLocked() {
    return (g_cfg.sync_renodx && g_renodx_has_paper_white) ? g_renodx_paper_white_nits : g_cfg.paper_white_nits;
}

inline float EffectiveUINitsLocked() {
    return (g_cfg.sync_renodx && g_renodx_has_ui_nits) ? g_renodx_ui_nits : g_cfg.ui_nits;
}

inline int EffectivePreUIGammaLocked() {
    return (g_cfg.sync_renodx && g_renodx_has_gamma) ? g_renodx_preui_gamma : g_cfg.pre_ui_gamma;
}

inline float EffectiveBloomThresholdNitsLocked() {
    return g_cfg.auto_scale_from_paper_white
        ? (std::max)(EffectivePaperWhiteNitsLocked() * 0.85f, 1.0f)
        : (std::max)(g_cfg.bloom_threshold_nits, 1.0f);
}

#if WUWA_INCLUDE_EOTF
inline float EffectiveEotfRollOffNitsLocked() {
    if (g_cfg.sync_renodx && g_renodx_has_peak)
        return std::clamp(g_renodx_peak_nits, 0.0f, fo32_runtime::kMonitorMaxNits);
    return std::clamp(g_eotf_cfg.boost_roll_off, 0.0f, fo32_runtime::kMonitorMaxNits);
}
#endif

// ============================================================================
// Keyboard / Hotkey Helpers (GetKeyName & IsGameWindowFocused from fo32_runtime)
// ============================================================================

using fo32_runtime::GetKeyName;
using fo32_runtime::IsGameWindowFocused;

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

// ============================================================================
// Preset-First Atomic INI Persistence & RenoDX Sync (helpers from fo32_runtime)
// ============================================================================

std::vector<std::pair<std::string, std::string>> SerializeGlarePairs(const AddonSettings &c) {
    return {
        { "EnableBloom",             FormatBoolIni(c.enable_bloom) },
        { "Strict3DOnly",            FormatBoolIni(c.strict_3d_only) },
        { "SyncRenoDX",              FormatBoolIni(c.sync_renodx) },
        { "AutoScaleFromPaperWhite", FormatBoolIni(c.auto_scale_from_paper_white) },
        { "PresetMode",              FormatIntIni(c.preset_mode) },
        { "PeakNits",                FormatFloatIni(c.peak_nits) },
        { "PaperWhiteNits",          FormatFloatIni(c.paper_white_nits) },
        { "UINits",                  FormatFloatIni(c.ui_nits) },
        { "PreUIGamma",              FormatIntIni(c.pre_ui_gamma) },
        { "PeakShoulderStart",       FormatFloatIni(c.peak_shoulder_start) },
        { "BloomIntensity",          FormatFloatIni(c.bloom_intensity) },
        { "GlareBlend",              FormatFloatIni(c.glare_blend) },
        { "OcularPSFCurve",          FormatFloatIni(c.ocular_psf_curve) },
        { "BloomThresholdNits",      FormatFloatIni(c.bloom_threshold_nits) },
        { "SoftKnee",                FormatFloatIni(c.soft_knee) },
        { "GlareScatterRadius",      FormatFloatIni(c.glare_scatter_radius) },
        { "BloomSaturation",         FormatFloatIni(c.bloom_saturation) },
        { "FireflySuppression",      FormatFloatIni(c.firefly_suppression) },
        { "VFXEmissiveBleed",        FormatFloatIni(c.vfx_emissive_bleed) },
        { "NativeUE4GlareStep",      FormatIntIni(c.native_ue4_glare_step) },
        { "HotkeyBloom",             FormatIntIni(c.hotkey_bloom) }
    };
}

void ApplyGlareKeyValue(const std::string &key, const std::string &val, AddonSettings &c) {
    if      (key == "EnableBloom")             c.enable_bloom = ParseIniBool(val, c.enable_bloom);
    else if (key == "Strict3DOnly")            c.strict_3d_only = ParseIniBool(val, c.strict_3d_only);
    else if (key == "SyncRenoDX")              c.sync_renodx = ParseIniBool(val, c.sync_renodx);
    else if (key == "AutoScaleFromPaperWhite") c.auto_scale_from_paper_white = ParseIniBool(val, c.auto_scale_from_paper_white);
    else if (key == "PresetMode")              c.preset_mode = std::clamp(ParseIniInt(val, c.preset_mode), 0, 3);
    else if (key == "PeakNits")                c.peak_nits = std::clamp(ParseIniFloat(val, c.peak_nits), 200.0f, 4000.0f);
    else if (key == "PaperWhiteNits")          c.paper_white_nits = std::clamp(ParseIniFloat(val, c.paper_white_nits), 80.0f, 1000.0f);
    else if (key == "UINits")                  c.ui_nits = std::clamp(ParseIniFloat(val, c.ui_nits), 48.0f, 1000.0f);
    else if (key == "PreUIGamma")              c.pre_ui_gamma = std::clamp(ParseIniInt(val, c.pre_ui_gamma), 0, 2);
    else if (key == "PeakShoulderStart")       c.peak_shoulder_start = std::clamp(ParseIniFloat(val, c.peak_shoulder_start), 0.70f, 1.00f);
    else if (key == "BloomIntensity")          c.bloom_intensity = std::clamp(ParseIniFloat(val, c.bloom_intensity), 0.0f, 1.0f);
    else if (key == "GlareBlend")              c.glare_blend = std::clamp(ParseIniFloat(val, c.glare_blend), 0.0f, 1.0f);
    else if (key == "OcularPSFCurve")          c.ocular_psf_curve = std::clamp(ParseIniFloat(val, c.ocular_psf_curve), 0.0f, 1.0f);
    else if (key == "BloomThresholdNits")      c.bloom_threshold_nits = std::clamp(ParseIniFloat(val, c.bloom_threshold_nits), 50.0f, 2000.0f);
    else if (key == "SoftKnee")                c.soft_knee = std::clamp(ParseIniFloat(val, c.soft_knee), 0.0f, 1.0f);
    else if (key == "GlareScatterRadius")      c.glare_scatter_radius = std::clamp(ParseIniFloat(val, c.glare_scatter_radius), 0.50f, 3.00f);
    else if (key == "BloomSaturation")         c.bloom_saturation = std::clamp(ParseIniFloat(val, c.bloom_saturation), 0.0f, 2.0f);
    else if (key == "FireflySuppression")      c.firefly_suppression = std::clamp(ParseIniFloat(val, c.firefly_suppression), 0.0f, 1.0f);
    else if (key == "VFXEmissiveBleed")        c.vfx_emissive_bleed = std::clamp(ParseIniFloat(val, c.vfx_emissive_bleed), 0.0f, 1.0f);
    else if (key == "NativeUE4GlareStep")      c.native_ue4_glare_step = std::clamp(ParseIniInt(val, c.native_ue4_glare_step), 0, 4);
    else if (key == "HotkeyBloom")             c.hotkey_bloom = std::clamp(ParseIniInt(val, c.hotkey_bloom), 0, 255);
}

#if WUWA_INCLUDE_EOTF
std::vector<std::pair<std::string, std::string>> SerializeEotfPairs(const EotfConfig &c) {
    return fo32_runtime::SerializeEotfConfigPairs(c);
}
#endif // WUWA_INCLUDE_EOTF

void LoadSettings(effect_runtime *runtime) {
    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    AddonSettings glare_loaded = kDefaults;
    const auto glare_pairs = SerializeGlarePairs(kDefaults);
    for (const auto &kv : glare_pairs) {
        char buf[128] = {};
        size_t sz = sizeof(buf);
        if (reshade::get_config_value(nullptr, kConfigSection, kv.first.c_str(), buf, &sz))
            ApplyGlareKeyValue(kv.first, buf, glare_loaded);
    }

#if WUWA_INCLUDE_EOTF
    EotfConfig eotf_loaded = kEotfDefaults;
    bool loaded_boost_rolloff = false;
    const auto eotf_pairs = SerializeEotfPairs(kEotfDefaults);
    for (const auto &kv : eotf_pairs) {
        char buf[128] = {};
        size_t sz = sizeof(buf);
        if (reshade::get_config_value(nullptr, kEotfConfigSection, kv.first.c_str(), buf, &sz)) {
            if (kv.first == "BoostRollOff") loaded_boost_rolloff = true;
            ApplyEotfKeyValue(kv.first, buf, eotf_loaded);
        }
    }
#endif

    const std::string preset_path = GetPresetPathString(runtime);
    if (!preset_path.empty()) {
        const auto glare_map = ReadIniSectionFromFile(preset_path, kConfigSection);
        for (const auto &kv : glare_map)
            ApplyGlareKeyValue(kv.first, kv.second, glare_loaded);

#if WUWA_INCLUDE_EOTF
        const auto eotf_map = ReadIniSectionFromFile(preset_path, kEotfConfigSection);
        for (const auto &kv : eotf_map) {
            if (kv.first == "BoostRollOff") loaded_boost_rolloff = true;
            ApplyEotfKeyValue(kv.first, kv.second, eotf_loaded);
        }
#endif
        g_loaded_preset_path = preset_path;
    } else {
        g_loaded_preset_path.clear();
    }

#if WUWA_INCLUDE_EOTF
    if (!loaded_boost_rolloff && std::fabs(glare_loaded.peak_nits - kDefaults.peak_nits) > 1e-2f)
        eotf_loaded.boost_roll_off = glare_loaded.peak_nits;
    else
        glare_loaded.peak_nits = std::clamp(eotf_loaded.boost_roll_off, 200.0f, fo32_runtime::kMonitorMaxNits);
    g_eotf_cfg = eotf_loaded;
#endif
    g_cfg = glare_loaded;
    RefreshFastConfigAtomicsLocked();
}

void SaveSettingsLocked(effect_runtime *runtime) {
#if WUWA_INCLUDE_EOTF
    g_cfg.peak_nits = std::clamp(g_eotf_cfg.boost_roll_off, 200.0f, fo32_runtime::kMonitorMaxNits);
#endif
    std::vector<IniSectionBlock> blocks;
    blocks.push_back({ kConfigSection, SerializeGlarePairs(g_cfg) });
#if WUWA_INCLUDE_EOTF
    blocks.push_back({ kEotfConfigSection, SerializeEotfPairs(g_eotf_cfg) });
#endif

    const std::string preset_path = GetPresetPathString(runtime);
    bool wrote_preset = false;
    if (!preset_path.empty()) {
        fo32_runtime::FlushReShadePresetBeforeWrite(runtime);
        wrote_preset = AtomicUpdateIniSections(preset_path, blocks);
    }

    if (!wrote_preset) {
        for (const auto &blk : blocks) {
            for (const auto &kv : blk.pairs)
                reshade::set_config_value(nullptr, blk.name, kv.first.c_str(), kv.second.c_str());
        }
    }
    RefreshFastConfigAtomicsLocked();
}

template <typename T>
bool ReadGlobalIni(const char *section, const char *key, T &val) {
    return reshade::get_config_value(nullptr, section, key, val);
}

PresetSnapshot ReadPresetSection(const char *section) {
    PresetSnapshot s;
    s.has_peak = ReadGlobalIni(section, "ToneMapPeakNits", s.peak);
    s.has_paper_white = ReadGlobalIni(section, "ToneMapGameNits", s.paper_white);
    s.has_ui_nits = ReadGlobalIni(section, "ToneMapUINits", s.ui_nits);
    s.has_swapchain_gamma = ReadGlobalIni(section, "SwapChainGammaCorrection", s.swapchain_gamma);
    s.has_scene_gamma = ReadGlobalIni(section, "GammaCorrection", s.scene_gamma);

    // Fold additional common RenoDX controls into extra_sig so Auto preset mode detects edits cleanly
    uint32_t sig = 2166136261u;
    auto mix_float_key = [&](const char *k) {
        float v = 0.0f;
        if (ReadGlobalIni(section, k, v)) {
            uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof(bits));
            sig = (sig ^ (bits + 1u)) * 16777619u;
        }
    };
    mix_float_key("ToneMapType");
    mix_float_key("ToneMapVideoNits");
    mix_float_key("ColorGradeExposure");
    mix_float_key("ColorGradeHighlights");
    s.extra_sig = sig;
    s.valid = s.has_peak || s.has_paper_white || s.has_ui_nits || s.has_swapchain_gamma || s.has_scene_gamma;
    return s;
}

bool SnapshotChanged(const PresetSnapshot &a, const PresetSnapshot &b) {
    if (a.valid != b.valid ||
        a.has_peak != b.has_peak ||
        a.has_paper_white != b.has_paper_white ||
        a.has_ui_nits != b.has_ui_nits ||
        a.has_swapchain_gamma != b.has_swapchain_gamma ||
        a.has_scene_gamma != b.has_scene_gamma ||
        a.extra_sig != b.extra_sig)
        return true;
    if (!a.valid) return false;
    return (a.has_peak && std::fabs(a.peak - b.peak) > 0.01f) ||
           (a.has_paper_white && std::fabs(a.paper_white - b.paper_white) > 0.01f) ||
           (a.has_ui_nits && std::fabs(a.ui_nits - b.ui_nits) > 0.01f) ||
           (a.has_swapchain_gamma && a.swapchain_gamma != b.swapchain_gamma) ||
           (a.has_scene_gamma && a.scene_gamma != b.scene_gamma);
}

void UpdateRenoDXSyncLocked(bool force_now = false) {
    auto now = std::chrono::steady_clock::now();
    if (!force_now && g_snapshots_initialized) {
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - g_last_sync_time).count() < 100) {
            RefreshFastConfigAtomicsLocked();
            return;
        }
    }
    g_last_sync_time = now;

    PresetSnapshot chosen;
    const char *chosen_name = kPresetSections[0];

    if (g_cfg.preset_mode >= 1 && g_cfg.preset_mode <= 3) {
        g_active_preset_idx = g_cfg.preset_mode - 1;
        chosen_name = kPresetSections[g_active_preset_idx];
        chosen = ReadPresetSection(chosen_name);
        g_prev_snapshots[g_active_preset_idx] = chosen;
        g_snapshots_initialized = true;
    } else {
        PresetSnapshot curr[3];
        for (int i = 0; i < 3; ++i)
            curr[i] = ReadPresetSection(kPresetSections[i]);

        if (!g_snapshots_initialized) {
            for (int i = 0; i < 3; ++i) g_prev_snapshots[i] = curr[i];
            g_snapshots_initialized = true;
            g_active_preset_idx = 0;
            if (!curr[0].valid) {
                for (int i = 1; i < 3; ++i) {
                    if (curr[i].valid) { g_active_preset_idx = i; break; }
                }
            }
        } else {
            for (int i = 0; i < 3; ++i) {
                if (curr[i].valid && SnapshotChanged(curr[i], g_prev_snapshots[i]))
                    g_active_preset_idx = i;
                g_prev_snapshots[i] = curr[i];
            }
        }

        chosen = curr[g_active_preset_idx];
        chosen_name = kPresetSections[g_active_preset_idx];
        if (!chosen.valid) {
            for (int i = 0; i < 3; ++i) {
                if (curr[i].valid) { chosen = curr[i]; chosen_name = kPresetSections[i]; break; }
            }
        }
    }

    // Per-key fallback to global [renodx] section ONLY for missing keys (never silent hardcoded 1080/406/500!)
    const PresetSnapshot base_renodx = ReadPresetSection("renodx");
    if (!chosen.valid && base_renodx.valid) {
        chosen = base_renodx;
        chosen_name = "renodx";
    } else if (base_renodx.valid) {
        if (!chosen.has_peak && base_renodx.has_peak) { chosen.has_peak = true; chosen.peak = base_renodx.peak; }
        if (!chosen.has_paper_white && base_renodx.has_paper_white) { chosen.has_paper_white = true; chosen.paper_white = base_renodx.paper_white; }
        if (!chosen.has_ui_nits && base_renodx.has_ui_nits) { chosen.has_ui_nits = true; chosen.ui_nits = base_renodx.ui_nits; }
        if (!chosen.has_swapchain_gamma && base_renodx.has_swapchain_gamma) { chosen.has_swapchain_gamma = true; chosen.swapchain_gamma = base_renodx.swapchain_gamma; }
        if (!chosen.has_scene_gamma && base_renodx.has_scene_gamma) { chosen.has_scene_gamma = true; chosen.scene_gamma = base_renodx.scene_gamma; }
        chosen.valid = chosen.has_peak || chosen.has_paper_white || chosen.has_ui_nits || chosen.has_swapchain_gamma || chosen.has_scene_gamma;
    }

    g_found_renodx_keys = chosen.valid;
    g_renodx_has_peak = chosen.has_peak;
    g_renodx_has_paper_white = chosen.has_paper_white;
    g_renodx_has_ui_nits = chosen.has_ui_nits;
    g_renodx_has_gamma = chosen.has_swapchain_gamma || chosen.has_scene_gamma;
    std::snprintf(g_active_section, sizeof(g_active_section), "%s", chosen_name);

    if (chosen.has_peak)
        g_renodx_peak_nits = std::clamp(chosen.peak, 200.0f, fo32_runtime::kMonitorMaxNits);
    if (chosen.has_paper_white)
        g_renodx_paper_white_nits = std::clamp(chosen.paper_white, 80.0f, 1000.0f);
    if (chosen.has_ui_nits)
        g_renodx_ui_nits = std::clamp(chosen.ui_nits, 48.0f, 1000.0f);
    if (chosen.has_swapchain_gamma)
        g_renodx_preui_gamma = std::clamp(chosen.swapchain_gamma, 0, 2);
    else if (chosen.has_scene_gamma)
        g_renodx_preui_gamma = std::clamp(chosen.scene_gamma, 0, 2);

    RefreshFastConfigAtomicsLocked();
}

void UpdateRenoDXSync(bool force_now = false) {
    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    UpdateRenoDXSyncLocked(force_now);
}

void ProcessHotkeys(effect_runtime *runtime) {
    if (!runtime || YieldedToUnified()) return;
    if (std::chrono::steady_clock::now() < g_hotkey_active_until)
        return;

    int hk_bloom = 0;
#if WUWA_INCLUDE_EOTF
    int hk_eotf = 0;
#endif
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        hk_bloom = g_cfg.hotkey_bloom;
#if WUWA_INCLUDE_EOTF
        hk_eotf = g_eotf_cfg.hotkey_eotf;
#endif
    }

    const bool trig_bloom = (hk_bloom > 0 && hk_bloom < 256) &&
                            runtime->is_key_pressed(static_cast<uint32_t>(hk_bloom));
#if WUWA_INCLUDE_EOTF
    const bool trig_eotf = !EotfPausedForStandalone() &&
                           (hk_eotf > 0 && hk_eotf < 256) &&
                           runtime->is_key_pressed(static_cast<uint32_t>(hk_eotf));
#else
    constexpr bool trig_eotf = false;
#endif
    if (!trig_bloom && !trig_eotf)
        return;

    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    if (trig_bloom)
        g_cfg.enable_bloom = !g_cfg.enable_bloom;
#if WUWA_INCLUDE_EOTF
    if (trig_eotf)
        g_eotf_cfg.enable_eotf_boost = !g_eotf_cfg.enable_eotf_boost;
#endif
    SaveSettingsLocked(runtime);
}

// ============================================================================
// Common DX12 Resource Helpers
// ============================================================================

void DestroyTex(device *dev, Tex2D &t) {
    ScopedAddonDispatch guard;
    if (!dev) { t = {}; return; }
    if (t.srv.handle) dev->destroy_resource_view(t.srv);
    if (t.uav.handle) dev->destroy_resource_view(t.uav);
    if (t.res.handle) dev->destroy_resource(t.res);
    t = {};
}

bool CreateTex(device *dev, uint32_t w, uint32_t h, format fmt, resource_usage usage,
               resource_usage initial_state, bool need_srv, bool need_uav, Tex2D &out,
               const char *dbg_name = nullptr) {
    ScopedAddonDispatch guard;
    DestroyTex(dev, out);
    if (!dev || w == 0 || h == 0) return false;

    resource_desc desc(w, h, 1, 1, fmt, 1, memory_heap::default_, usage);
    if (!dev->create_resource(desc, nullptr, initial_state, &out.res))
        return false;
    if (dbg_name)
        dev->set_resource_name(out.res, dbg_name);

    if (need_srv) {
        if (!dev->create_resource_view(out.res, resource_usage::shader_resource, resource_view_desc(fmt), &out.srv)) {
            DestroyTex(dev, out);
            return false;
        }
    }
    if (need_uav) {
        if (!dev->create_resource_view(out.res, resource_usage::unordered_access, resource_view_desc(fmt), &out.uav)) {
            DestroyTex(dev, out);
            return false;
        }
    }
    out.width = w;
    out.height = h;
    out.fmt = fmt;
    out.state = initial_state;
    return true;
}

void TransitionTex(command_list *cmd, Tex2D &t, resource_usage new_state) {
    if (t.state == new_state) return;
    EmitSafeBarrier(cmd, t.res, t.state, new_state);
    t.state = new_state;
}

void TransitionPair(command_list *cmd, resource r0, resource_usage o0, resource_usage n0,
                    resource r1, resource_usage o1, resource_usage n1) {
    EmitSafeBarrierPair(cmd, r0, o0, n0, r1, o1, n1);
}

bool CreateComputePipelineFromDxil(device *dev, pipeline_layout layout, const uint8_t *dxil, size_t dxil_size,
                                   const char *debug_name, pipeline &out_pipe) {
    if (out_pipe.handle) {
        dev->destroy_pipeline(out_pipe);
        out_pipe = { 0 };
    }
    shader_desc cs_desc = {};
    cs_desc.code = dxil;
    cs_desc.code_size = dxil_size;

    pipeline_subobject subobj = {};
    subobj.type = pipeline_subobject_type::compute_shader;
    subobj.count = 1;
    subobj.data = &cs_desc;

    if (!dev->create_pipeline(layout, 1, &subobj, &out_pipe)) {
        reshade::log::message(reshade::log::level::error,
            (std::string("WuWa_GlareBloom: create_pipeline failed for ") + debug_name).c_str());
        return false;
    }
    return true;
}

// ============================================================================
// Per-Queue Fences & Native-EOF Multi-Queue Deferred Retirement
// ============================================================================

uint64_t GetQueueNativeKey(command_queue *queue) {
    if (!queue) return 0;
    const uint64_t nat = queue->get_native();
    return nat != 0 ? nat : reinterpret_cast<uint64_t>(queue);
}

QueueFenceState *FindQueueFenceByTokenLocked(uint64_t token) {
    if (token == 0) return nullptr;
    for (auto &kv : g_gpu.queue_fences) {
        if (kv.second.token == token)
            return &kv.second;
    }
    return nullptr;
}

QueueFenceState *GetOrCreateQueueFenceLocked(device *dev, command_queue *queue) {
    if (!dev || !queue || !IsD3D12Device(dev)) return nullptr;
    if (g_gpu.dev != nullptr && g_gpu.dev != dev) return nullptr;
    device *primary_dev = g_device.load(std::memory_order_acquire);
    if (primary_dev != nullptr && primary_dev != dev) return nullptr;
    if (queue->get_device() != dev) return nullptr;
    const uint64_t key = GetQueueNativeKey(queue);
    if (key == 0) return nullptr;

    auto it = g_gpu.queue_fences.find(key);
    if (it != g_gpu.queue_fences.end()) {
        it->second.api_queue = queue;
        if (!it->second.dev) it->second.dev = dev;
        g_gpu.AddKnownExecQueueKey(key);
        return &it->second;
    }

    ScopedAddonDispatch guard;
    fence new_fence{ 0 };
    if (!dev->create_fence(0, fence_flags::none, &new_fence) || !new_fence.handle)
        return nullptr;

    QueueFenceState qf{};
    qf.dev        = dev;
    qf.api_queue  = queue;
    qf.native_key = key;
    qf.token      = g_gpu.next_queue_token++;
    if (qf.token == 0) qf.token = g_gpu.next_queue_token++;
    qf.f          = new_fence;
    qf.next_val   = 0;
    qf.ts_freq    = 0;
    auto [ins_it, ok] = g_gpu.queue_fences.emplace(key, qf);
    (void)ok;
    g_gpu.AddKnownExecQueueKey(key);
    return &ins_it->second;
}

#if WUWA_INCLUDE_EOTF
bool SignalQueueFenceLocked(device *dev, command_queue *queue, uint64_t &out_token, uint64_t &out_val) {
    out_token = 0;
    out_val = 0;
    QueueFenceState *qf = GetOrCreateQueueFenceLocked(dev, queue);
    if (!qf || !qf->f.handle) return false;
    const uint64_t val = qf->next_val + 1ull;
    if (!queue->signal(qf->f, val))
        return false;
    qf->next_val = val;
    out_token = qf->token;
    out_val = val;
    return true;
}
#endif

bool IsQueueFenceCompletedLocked(device *dev, uint64_t token, uint64_t val) {
    if (token == 0 || val == 0) return true;
    QueueFenceState *qf = FindQueueFenceByTokenLocked(token);
    if (!qf || !qf->f.handle) return true; // Owning queue was already drained and removed
    device *fdev = dev ? dev : qf->dev;
    if (!fdev) return true;
    return fdev->get_completed_fence_value(qf->f) >= val;
}

#if WUWA_INCLUDE_EOTF
bool WaitQueueFenceLocked(device *dev, uint64_t token, uint64_t val, uint64_t timeout_ns) {
    if (token == 0 || val == 0) return true;
    QueueFenceState *qf = FindQueueFenceByTokenLocked(token);
    if (!qf || !qf->f.handle) return true;
    device *fdev = dev ? dev : qf->dev;
    if (!fdev) return true;
    if (fdev->get_completed_fence_value(qf->f) >= val)
        return true;
    fdev->wait(qf->f, val, timeout_ns);
    return fdev->get_completed_fence_value(qf->f) >= val;
}
#endif

void DrainAllQueueFencesLocked(device *dev, bool signal_live_queues) {
    if (!dev) return;
    ScopedAddonDispatch guard;
    for (auto &kv : g_gpu.queue_fences) {
        QueueFenceState &qf = kv.second;
        if (!qf.f.handle) continue;
        device *fdev = qf.dev ? qf.dev : dev;
        if (fdev != dev) continue;
        uint64_t wait_val = qf.next_val;
        if (signal_live_queues && qf.api_queue && qf.api_queue->get_device() == dev) {
            const uint64_t drain_val = qf.next_val + 1ull;
            if (qf.api_queue->signal(qf.f, drain_val)) {
                qf.next_val = drain_val;
                wait_val = drain_val;
            }
        }
        if (wait_val > 0 && dev->get_completed_fence_value(qf.f) < wait_val)
            dev->wait(qf.f, wait_val, 500000000ull);
    }
}

void DestroyQueueFencesLocked(device *dev) {
    if (!dev) return;
    DrainAllQueueFencesLocked(dev, true);
    ScopedAddonDispatch guard;
    for (auto it = g_gpu.queue_fences.begin(); it != g_gpu.queue_fences.end();) {
        if (!it->second.dev || it->second.dev == dev) {
            if (it->second.f.handle)
                dev->destroy_fence(it->second.f);
            g_gpu.ClearKnownExecQueueKey(it->second.native_key);
            it = g_gpu.queue_fences.erase(it);
        } else {
            ++it;
        }
    }
    if (g_gpu.queue_fences.empty())
        g_gpu.ClearAllKnownExecQueueKeys();
}

void RetireTexLocked(device *dev, Tex2D &t, bool defer = true) {
    if (!t.res.handle && !t.srv.handle && !t.uav.handle) {
        t = {};
        return;
    }
    if (defer && dev && IsD3D12Device(dev)) {
        RetiredGpuObject obj{};
        obj.res = t.res;
        obj.srv = t.srv;
        obj.uav = t.uav;
        obj.grace_native_eofs_left = 2;
        obj.fences_stamped = false;
        g_gpu.retired_queue.push_back(std::move(obj));
        t = {};
        return;
    }
    DestroyTex(dev, t);
}

void RetireResourceViewLocked(device *dev, resource_view &v, bool defer = true) {
    if (!v.handle) return;
    if (defer && dev && IsD3D12Device(dev)) {
        RetiredGpuObject obj{};
        obj.srv = v;
        obj.grace_native_eofs_left = 2;
        obj.fences_stamped = false;
        g_gpu.retired_queue.push_back(std::move(obj));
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
    if (dev && IsD3D12Device(dev))
        DrainAllQueueFencesLocked(dev, true);
    ScopedAddonDispatch guard;
    if (dev) {
        for (auto &r : g_gpu.retired_queue) {
            if (r.srv.handle) dev->destroy_resource_view(r.srv);
            if (r.uav.handle) dev->destroy_resource_view(r.uav);
            if (r.res.handle) dev->destroy_resource(r.res);
        }
    }
    g_gpu.retired_queue.clear();
    g_gpu.presents_since_retire_eof = 0;
}

void ReapRetiredGpuObjectsOnPresentLocked(command_queue *present_queue, device *dev, bool native_eof_tick) {
    if (dev && present_queue)
        GetOrCreateQueueFenceLocked(dev, present_queue);

    if (g_gpu.retired_queue.empty()) {
        g_gpu.presents_since_retire_eof = 0;
        return;
    }
    if (!dev) {
        g_gpu.retired_queue.clear();
        g_gpu.presents_since_retire_eof = 0;
        return;
    }
    if (!IsD3D12Device(dev)) {
        FlushAllRetiredGpuObjectsLocked(dev);
        return;
    }
    if (!present_queue)
        return;

    // Advance retirement grace strictly on native EOFs (ignoring 3x/4x MFG generated Presents),
    // with a 16-Present safety backstop so static/paused swapchains still reap cleanly.
    bool advance_grace = native_eof_tick;
    if (native_eof_tick) {
        g_gpu.presents_since_retire_eof = 0;
    } else {
        if (g_gpu.presents_since_retire_eof < 64)
            g_gpu.presents_since_retire_eof++;
        if (g_gpu.presents_since_retire_eof >= 16) {
            advance_grace = true;
            g_gpu.presents_since_retire_eof = 0;
        }
    }

    bool need_stamp = false;
    for (auto &r : g_gpu.retired_queue) {
        if (r.grace_native_eofs_left > 0) {
            if (advance_grace)
                --r.grace_native_eofs_left;
        } else if (!r.fences_stamped) {
            need_stamp = true;
        }
    }

    if (need_stamp) {
        std::vector<RetiredFenceReq> snapshot;
        snapshot.reserve(g_gpu.queue_fences.size());
        for (auto &kv : g_gpu.queue_fences) {
            QueueFenceState &qf = kv.second;
            if (!qf.api_queue || !qf.f.handle || (qf.dev && qf.dev != dev))
                continue;
            const uint64_t val = qf.next_val + 1ull;
            if (qf.api_queue->signal(qf.f, val)) {
                qf.next_val = val;
                snapshot.push_back(RetiredFenceReq{ qf.token, val });
            } else if (qf.next_val > 0) {
                snapshot.push_back(RetiredFenceReq{ qf.token, qf.next_val });
            }
        }
        if (!snapshot.empty()) {
            for (auto &r : g_gpu.retired_queue) {
                if (r.grace_native_eofs_left <= 0 && !r.fences_stamped) {
                    r.wait_fences = snapshot;
                    r.fences_stamped = true;
                }
            }
        }
    }

    ScopedAddonDispatch guard;
    size_t write_idx = 0;
    for (size_t i = 0; i < g_gpu.retired_queue.size(); ++i) {
        RetiredGpuObject &r = g_gpu.retired_queue[i];
        bool all_fences_cleared = (r.grace_native_eofs_left <= 0 && r.fences_stamped);
        if (all_fences_cleared) {
            for (const auto &req : r.wait_fences) {
                if (!IsQueueFenceCompletedLocked(dev, req.queue_token, req.target_val)) {
                    all_fences_cleared = false;
                    break;
                }
            }
        }
        if (all_fences_cleared) {
            if (r.srv.handle) dev->destroy_resource_view(r.srv);
            if (r.uav.handle) dev->destroy_resource_view(r.uav);
            if (r.res.handle) dev->destroy_resource(r.res);
        } else {
            if (write_idx != i)
                g_gpu.retired_queue[write_idx] = std::move(r);
            ++write_idx;
        }
    }
    g_gpu.retired_queue.resize(write_idx);
}

// ============================================================================
// Stage 2: 5-Mip Ocular Glare Compute Pipelines & Textures
// ============================================================================

void DestroyTargetSrvCacheLocked(device *dev, bool defer = true) {
    if (dev) {
        for (auto &kv : g_gpu.target_srv_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, defer);
        }
        for (auto &kv : g_gpu.target_uav_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, defer);
        }
    }
    g_gpu.target_srv_cache.clear();
    g_gpu.target_uav_cache.clear();
    g_gpu.RefreshTargetCacheFastLocked();
}

resource_view GetOrCreateTargetSrvLocked(device *dev, resource target_res, const resource_desc &tdesc, bool is_swapchain_bb) {
    if (!dev || !target_res.handle) return { 0 };
    if (is_swapchain_bb && !g_gpu.bb_supports_srv.load(std::memory_order_acquire))
        return { 0 };
    if ((tdesc.usage & resource_usage::shader_resource) == resource_usage::undefined)
        return { 0 };

    auto it = g_gpu.target_srv_cache.find(target_res.handle);
    if (it != g_gpu.target_srv_cache.end())
        return it->second;
    if (g_gpu.target_srv_cache.size() >= 32) {
        for (auto &kv : g_gpu.target_srv_cache) {
            if (kv.second.handle)
                RetireResourceViewLocked(dev, kv.second, true);
        }
        g_gpu.target_srv_cache.clear();
        g_gpu.RefreshTargetCacheFastLocked();
    }

    const format nf = NormalizeColorViewFormat(tdesc.texture.format);
    resource_view srv{ 0 };
    if (!dev->create_resource_view(target_res, resource_usage::shader_resource, resource_view_desc(nf), &srv))
        return { 0 };
    g_gpu.target_srv_cache[target_res.handle] = srv;
    g_gpu.RefreshTargetCacheFastLocked();
    return srv;
}

resource_view GetOrCreateTargetUavLocked(device *dev, resource target_res, const resource_desc &tdesc, bool is_swapchain_bb) {
    if (!dev || !target_res.handle || !g_gpu.d3d12_typed_uav_load)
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
        g_gpu.RefreshTargetCacheFastLocked();
    }
    resource_view uav{ 0 };
    if (!dev->create_resource_view(target_res, resource_usage::unordered_access, resource_view_desc(nf), &uav))
        return { 0 };
    g_gpu.target_uav_cache[target_res.handle] = uav;
    g_gpu.RefreshTargetCacheFastLocked();
    return uav;
}

void DestroyIoPair(device *dev, IoTexPair &io, bool defer = true) {
    RetireTexLocked(dev, io.src, defer);
    RetireTexLocked(dev, io.out, defer);
    io.width = 0;
    io.height = 0;
    io.fmt = format::unknown;
}

void DestroyGlareResolutionTexturesLocked(device *dev, bool defer = true) {
    DestroyTargetSrvCacheLocked(dev, defer);
    DestroyIoPair(dev, g_gpu.io_cache[0], defer);
    DestroyIoPair(dev, g_gpu.io_cache[1], defer);
    for (int i = 0; i < kBloomMips; ++i)
        RetireTexLocked(dev, g_gpu.bloom_down[i], defer);
    for (int i = 0; i < kBloomMips - 1; ++i)
        RetireTexLocked(dev, g_gpu.bloom_up[i], defer);
    g_gpu.mip_width = 0;
    g_gpu.mip_height = 0;
}

void DestroyGlareGpuLocked(device *dev) {
    if (!dev) return;
    DestroyGlareResolutionTexturesLocked(dev, false);

    auto kill_pipe = [&](pipeline &p) { if (p.handle) { dev->destroy_pipeline(p); p = { 0 }; } };
    kill_pipe(g_gpu.cs_bloom_extract);
    kill_pipe(g_gpu.cs_bloom_down);
    kill_pipe(g_gpu.cs_bloom_up);
    kill_pipe(g_gpu.cs_composite);
    kill_pipe(g_gpu.cs_composite_inplace);

    if (g_gpu.linear_sampler.handle) { dev->destroy_sampler(g_gpu.linear_sampler); g_gpu.linear_sampler = { 0 }; }
    if (g_gpu.layout.handle) { dev->destroy_pipeline_layout(g_gpu.layout); g_gpu.layout = { 0 }; }

    g_gpu.initialized = false;
    g_gpu.init_failed = false;
    g_gpu.d3d12_typed_uav_load = false;
    g_gpu.bb_supports_srv.store(false, std::memory_order_release);
    g_gpu.bb_supports_uav.store(false, std::memory_order_release);
}

bool EnsureGlarePipelinesLocked(device *dev) {
    if (g_gpu.initialized) return true;
    if (g_gpu.init_failed) return false;

    constant_range c_range = {};
    c_range.binding = 0;
    c_range.dx_register_index = 0;
    c_range.dx_register_space = 0;
    c_range.count = static_cast<uint32_t>(sizeof(GlareCB) / sizeof(uint32_t));
    c_range.visibility = shader_stage::compute;

    descriptor_range srv_range = {};
    srv_range.binding = 0;
    srv_range.dx_register_index = 0;
    srv_range.dx_register_space = 0;
    srv_range.count = 3;
    srv_range.array_size = 1;
    srv_range.type = descriptor_type::texture_shader_resource_view;
    srv_range.visibility = shader_stage::compute;

    descriptor_range uav_range = {};
    uav_range.binding = 0;
    uav_range.dx_register_index = 0;
    uav_range.dx_register_space = 0;
    uav_range.count = 1;
    uav_range.array_size = 1;
    uav_range.type = descriptor_type::texture_unordered_access_view;
    uav_range.visibility = shader_stage::compute;

    descriptor_range smp_range = {};
    smp_range.binding = 0;
    smp_range.dx_register_index = 0;
    smp_range.dx_register_space = 0;
    smp_range.count = 1;
    smp_range.array_size = 1;
    smp_range.type = descriptor_type::sampler;
    smp_range.visibility = shader_stage::compute;

    pipeline_layout_param params[4] = {
        pipeline_layout_param(c_range),
        pipeline_layout_param(srv_range),
        pipeline_layout_param(uav_range),
        pipeline_layout_param(smp_range)
    };

    if (!dev->create_pipeline_layout(4, params, &g_gpu.layout)) {
        g_gpu.init_failed = true;
        g_gpu.status_msg = "Failed to create glow pipeline layout";
        return false;
    }

    sampler_desc sdesc = {};
    sdesc.filter = filter_mode::min_mag_mip_linear;
    sdesc.address_u = texture_address_mode::clamp;
    sdesc.address_v = texture_address_mode::clamp;
    sdesc.address_w = texture_address_mode::clamp;
    if (!dev->create_sampler(sdesc, &g_gpu.linear_sampler)) {
        DestroyGlareGpuLocked(dev);
        g_gpu.init_failed = true;
        g_gpu.status_msg = "Failed to create glow sampler";
        return false;
    }

    const bool ok =
        CreateComputePipelineFromDxil(dev, g_gpu.layout, wu_glare_dxil::kExtractBlob.dxil, wu_glare_dxil::kExtractBlob.dxil_size, "CS_BloomExtract", g_gpu.cs_bloom_extract) &&
        CreateComputePipelineFromDxil(dev, g_gpu.layout, wu_glare_dxil::kDownBlob.dxil,    wu_glare_dxil::kDownBlob.dxil_size,    "CS_BloomDownsample", g_gpu.cs_bloom_down) &&
        CreateComputePipelineFromDxil(dev, g_gpu.layout, wu_glare_dxil::kUpBlob.dxil,      wu_glare_dxil::kUpBlob.dxil_size,      "CS_BloomUpsample", g_gpu.cs_bloom_up) &&
        CreateComputePipelineFromDxil(dev, g_gpu.layout, wu_glare_dxil::kCompBlob.dxil,    wu_glare_dxil::kCompBlob.dxil_size,    "CS_Composite", g_gpu.cs_composite);

    if (!ok) {
        DestroyGlareGpuLocked(dev);
        g_gpu.init_failed = true;
        g_gpu.status_msg = "Glow shader init failed";
        return false;
    }

    g_gpu.dev = dev;
    g_gpu.d3d12_typed_uav_load = CheckD3D12TypedUavLoadSupport(dev);
    if (g_gpu.d3d12_typed_uav_load) {
        if (!CreateComputePipelineFromDxil(dev, g_gpu.layout,
                                           wu_glare_dxil::kCompInPlaceBlob.dxil,
                                           wu_glare_dxil::kCompInPlaceBlob.dxil_size,
                                           "CS_CompositeInPlace", g_gpu.cs_composite_inplace))
            g_gpu.cs_composite_inplace = { 0 };
    }
    g_gpu.initialized = true;
    g_gpu.status_msg = "Active";
    return true;
}

bool EnsureGlareResolutionTexturesLocked(command_queue *queue, device *dev, uint32_t w, uint32_t h, format target_fmt, IoTexPair *&out_io) {
    (void)queue;
    const format norm_fmt = NormalizeColorViewFormat(target_fmt);
    const int slot = (norm_fmt == format::r16g16b16a16_float) ? 0 : 1;
    IoTexPair &io = g_gpu.io_cache[slot];

    if (g_gpu.mip_width != w || g_gpu.mip_height != h) {
        DestroyGlareResolutionTexturesLocked(dev, true);

        bool ok = true;
        for (int i = 0; i < kBloomMips && ok; ++i) {
            const uint32_t div = 1u << (i + 1);
            const uint32_t mw = (std::max)((w + div - 1u) / div, 1u);
            const uint32_t mh = (std::max)((h + div - 1u) / div, 1u);
            ok &= CreateTex(dev, mw, mh, format::r16g16b16a16_float,
                            resource_usage::shader_resource | resource_usage::unordered_access,
                            resource_usage::shader_resource, true, true, g_gpu.bloom_down[i], "WuWa_GlareDown");
            if (i < kBloomMips - 1) {
                ok &= CreateTex(dev, mw, mh, format::r16g16b16a16_float,
                                resource_usage::shader_resource | resource_usage::unordered_access,
                                resource_usage::shader_resource, true, true, g_gpu.bloom_up[i], "WuWa_GlareUp");
            }
        }
        if (!ok) {
            DestroyGlareResolutionTexturesLocked(dev, true);
            g_gpu.status_msg = "Failed to allocate glow textures";
            return false;
        }
        g_gpu.mip_width = w;
        g_gpu.mip_height = h;
    }

    if (io.width != w || io.height != h || io.fmt != norm_fmt) {
        DestroyIoPair(dev, io, true);

        bool ok = true;
        ok &= CreateTex(dev, w, h, norm_fmt,
                        resource_usage::shader_resource | resource_usage::copy_dest,
                        resource_usage::shader_resource, true, false, io.src, "WuWa_GlareSrc");
        ok &= CreateTex(dev, w, h, norm_fmt,
                        resource_usage::unordered_access | resource_usage::copy_source,
                        resource_usage::unordered_access, false, true, io.out, "WuWa_GlareOut");
        if (!ok) {
            DestroyIoPair(dev, io, true);
            g_gpu.status_msg = "Failed to allocate glow I/O textures";
            return false;
        }
        io.width = w;
        io.height = h;
        io.fmt = norm_fmt;
    }

    out_io = &io;
    return true;
}

void BindGlareSamplerOnce(command_list *cmd) {
    descriptor_table_update u_smp = {};
    u_smp.binding = 0;
    u_smp.count = 1;
    u_smp.type = descriptor_type::sampler;
    u_smp.descriptors = &g_gpu.linear_sampler;
    cmd->push_descriptors(shader_stage::compute, g_gpu.layout, 3, u_smp);
}

void ComputeUpsampleWeightsCpu(int level, float glare_blend, float ocular_psf_curve,
                               float &out_hi_weight, float &out_up_weight) {
    const float gm = std::clamp(glare_blend, 0.0f, 1.0f);
    const float h = 0.90f + (0.58f - 0.90f) * gm;
    const float u = 0.55f + (0.92f - 0.55f) * gm;
    const float wC0 = h;
    const float wC1 = u * h;
    const float wC2 = u * u * h;
    const float wC3 = u * u * u * h;
    const float wC4 = u * u * u * u;
    const float sumC = wC0 + wC1 + wC2 + wC3 + wC4;

    const float inv2ScSq = 1.0f / (2.0f * 0.065f * 0.065f);
    const float e1 = std::exp(-0.08f * 0.08f * inv2ScSq);
    const float e2 = std::exp(-0.16f * 0.16f * inv2ScSq);
    const float e3 = std::exp(-0.32f * 0.32f * inv2ScSq);
    const float c0 = (std::max)(1.0f - e1, 0.0f);
    const float c1 = (std::max)(e1 - e2, 0.0f);
    const float c2 = (std::max)(e2 - e3, 0.0f);
    const float c3 = (std::max)(e3, 0.0f);
    const float c4 = 0.0f;

    const float tvSq = 0.18f * 0.18f;
    const float q0 = 1.0f / std::sqrt(tvSq);
    const float q1 = 1.0f / std::sqrt(0.08f * 0.08f + tvSq);
    const float q2 = 1.0f / std::sqrt(0.16f * 0.16f + tvSq);
    const float q3 = 1.0f / std::sqrt(0.32f * 0.32f + tvSq);
    const float q4 = 1.0f / std::sqrt(0.64f * 0.64f + tvSq);
    const float q5 = 1.0f / std::sqrt(1.28f * 1.28f + tvSq);
    const float v0 = (std::max)(q0 - q1, 0.0f);
    const float v1 = (std::max)(q1 - q2, 0.0f);
    const float v2 = (std::max)(q2 - q3, 0.0f);
    const float v3 = (std::max)(q3 - q4, 0.0f);
    const float v4 = (std::max)(q4 - q5, 0.0f);
    const float invSumVeil = 1.0f / (std::max)(q0 - q5, 1e-6f);

    const float veilFrac = 0.12f + (0.72f - 0.12f) * gm;
    const float g0 = (c0 + (v0 * invSumVeil - c0) * veilFrac) * sumC;
    const float g1 = (c1 + (v1 * invSumVeil - c1) * veilFrac) * sumC;
    const float g2 = (c2 + (v2 * invSumVeil - c2) * veilFrac) * sumC;
    const float g3 = (c3 + (v3 * invSumVeil - c3) * veilFrac) * sumC;
    const float g4 = (c4 + (v4 * invSumVeil - c4) * veilFrac) * sumC;

    const float psfBlend = std::clamp(ocular_psf_curve, 0.0f, 1.0f);
    const float w0 = wC0 + (g0 - wC0) * psfBlend;
    const float w1 = wC1 + (g1 - wC1) * psfBlend;
    const float w2 = wC2 + (g2 - wC2) * psfBlend;
    const float w3 = wC3 + (g3 - wC3) * psfBlend;
    const float w4 = wC4 + (g4 - wC4) * psfBlend;

    const float r3w = (std::max)(w3 + w4, 1e-6f);
    const float s3 = (std::max)(h + u, 1e-6f);
    if (level == 3) {
        out_hi_weight = (w3 / r3w) * s3;
        out_up_weight = (w4 / r3w) * s3;
    } else if (level == 2) {
        out_hi_weight = w2;
        out_up_weight = r3w / s3;
    } else if (level == 1) {
        out_hi_weight = w1;
        out_up_weight = 1.0f;
    } else {
        out_hi_weight = w0;
        out_up_weight = 1.0f;
    }
}

float ComputeExtractSkipRawThreshCpu(int32_t cs_mode, float bloom_thresh, float soft_knee,
                                     float firefly_str, float paper_white) {
    const float scene_thresh = (std::max)(bloom_thresh, 1.0f);
    const float soft_floor = scene_thresh * (1.0f - std::clamp(soft_knee, 0.0f, 1.0f));
    const float ff_str = std::clamp(firefly_str, 0.0f, 1.0f);
    float safe_nits = soft_floor;
    if (ff_str > 0.001f) {
        const float ff_floor = (std::max)(scene_thresh, (std::max)(paper_white, 80.0f) * 0.85f) * (3.0f + (1.35f - 3.0f) * ff_str);
        const float ff_mult  = 4.0f + (1.5f - 4.0f) * ff_str;
        safe_nits = (std::min)(safe_nits, ff_floor / (std::max)(ff_mult, 1.0f));
    }
    safe_nits *= 0.995f;
    if (safe_nits <= 0.01f) return 0.0f;
    if (cs_mode == 1) {
        constexpr double m1 = 2610.0 / 16384.0;
        constexpr double m2 = 2523.0 / 32.0;
        constexpr double c1 = 3424.0 / 4096.0;
        constexpr double c2 = 2413.0 / 128.0;
        constexpr double c3 = 2392.0 / 128.0;
        const double y = std::pow(std::clamp(static_cast<double>(safe_nits) / 10000.0, 0.0, 1.0), m1);
        return static_cast<float>(std::pow((c1 + c2 * y) / (1.0 + c3 * y), m2));
    }
    if (cs_mode == 2)
        return safe_nits / 80.0f;
    return 0.0f;
}

void DispatchGlarePass(command_list *cmd, pipeline pipe, const GlareCB &params,
                       const resource_view *srvs, uint32_t srv_count,
                       resource_view uav, uint32_t dst_w, uint32_t dst_h,
                       uint32_t tg_x = 16u, uint32_t tg_y = 16u) {
    cmd->bind_pipeline(pipeline_stage::all_compute, pipe);
    cmd->push_constants(shader_stage::compute, g_gpu.layout, 0, 0, sizeof(GlareCB) / sizeof(uint32_t), &params);

    if (srv_count > 0) {
        descriptor_table_update u_srv = {};
        u_srv.binding = 0;
        u_srv.count = srv_count;
        u_srv.type = descriptor_type::texture_shader_resource_view;
        u_srv.descriptors = srvs;
        cmd->push_descriptors(shader_stage::compute, g_gpu.layout, 1, u_srv);
    }

    descriptor_table_update u_uav = {};
    u_uav.binding = 0;
    u_uav.count = 1;
    u_uav.type = descriptor_type::texture_unordered_access_view;
    u_uav.descriptors = &uav;
    cmd->push_descriptors(shader_stage::compute, g_gpu.layout, 2, u_uav);

    cmd->dispatch((dst_w + tg_x - 1u) / tg_x, (dst_h + tg_y - 1u) / tg_y, 1);
}

#if WUWA_INCLUDE_EOTF
bool IsTrackedSwapchainBackbuffer(uint64_t rh);
#endif

bool RunBloomOnTarget(command_list *cmd, command_queue *queue_for_wait, device *dev,
                      resource target_res, format target_fmt,
                      resource_usage target_state, bool is_pre_ui,
                      bool is_renodx_preui_intermediate = false) {
    if (!cmd || !IsD3D12Device(dev) || !BloomActive())
        return false;

    AddonSettings cfg;
    float eff_peak = fo32_runtime::kMonitorDefaultRollOffNits;
    float eff_pw = 203.0f;
    float eff_ui = 203.0f;
    float eff_thresh = 173.0f;
    bool found_renodx = false;
    int sc_gamma = 1;
    {
        std::lock_guard<std::mutex> clock(g_cfg_mutex);
        cfg = g_cfg;
        eff_peak = EffectivePeakNitsLocked();
        eff_pw = EffectivePaperWhiteNitsLocked();
        eff_ui = EffectiveUINitsLocked();
        eff_thresh = EffectiveBloomThresholdNitsLocked();
        found_renodx = g_found_renodx_keys;
        sc_gamma = EffectivePreUIGammaLocked();
    }
    if (!ComputeBloomActive(cfg))
        return false;

    const resource_desc tdesc = dev->get_resource_desc(target_res);
    if (tdesc.texture.width < 64 || tdesc.texture.height < 64) return false;

    const format norm_fmt = NormalizeColorViewFormat(target_fmt != format::unknown ? target_fmt : tdesc.texture.format);

#if WUWA_INCLUDE_EOTF
    const bool is_swapchain_bb = !is_pre_ui && IsTrackedSwapchainBackbuffer(target_res.handle);
#else
    const bool is_swapchain_bb = !is_pre_ui;
#endif

    std::lock_guard<std::mutex> glock(g_gpu_mutex);

    if (!EnsureGlarePipelinesLocked(dev))
        return false;

    IoTexPair *io = nullptr;
    if (!EnsureGlareResolutionTexturesLocked(queue_for_wait, dev, tdesc.texture.width, tdesc.texture.height, norm_fmt, io))
        return false;

    const bool is_fp16 = (norm_fmt == format::r16g16b16a16_float);
    const bool has_renodx_preui = found_renodx || g_renodx_module_loaded.load(std::memory_order_relaxed);
    const int32_t cs_mode = (is_renodx_preui_intermediate && is_fp16 && has_renodx_preui) ? 4 : (is_fp16 ? 2 : 1);

    GlareCB cb = {};
    cb.PeakNits = eff_peak;
    cb.PaperWhiteNits = eff_pw;
    cb.BloomThresholdNits = eff_thresh;
    cb.SoftKnee = cfg.soft_knee;
    cb.BloomIntensity = cfg.bloom_intensity;
    cb.GlareBlend = cfg.glare_blend;
    cb.GlareScatterRadius = cfg.glare_scatter_radius;
    cb.BloomSaturation = cfg.bloom_saturation;
    cb.UINits = eff_ui;
    cb.SwapChainGamma = sc_gamma;
    cb.PeakShoulderStart = cfg.peak_shoulder_start;
    cb.ColorSpaceMode = cs_mode;
    cb.FireflySuppression = cfg.firefly_suppression;
    cb.VFXEmissiveBleed = cfg.vfx_emissive_bleed;
    cb.OcularPSFCurve = cfg.ocular_psf_curve;
    cb.BaseWidth = g_gpu.mip_width;
    cb.ExtractSkipRawThresh = ComputeExtractSkipRawThreshCpu(cs_mode, eff_thresh, cfg.soft_knee, cfg.firefly_suppression, eff_pw);

    if (is_pre_ui && target_state == resource_usage::render_target)
        cmd->bind_render_targets_and_depth_stencil(0, nullptr, { 0 });

    const resource_view direct_srv = GetOrCreateTargetSrvLocked(dev, target_res, tdesc, is_swapchain_bb);
    const bool use_direct_srv = (direct_srv.handle != 0);
    const resource_view direct_uav = (use_direct_srv && g_gpu.cs_composite_inplace.handle != 0)
        ? GetOrCreateTargetUavLocked(dev, target_res, tdesc, is_swapchain_bb)
        : resource_view{ 0 };
    const bool use_inplace_comp = (direct_uav.handle != 0);

    resource_view active_src_srv = direct_srv;
    resource_usage target_cur_st = target_state;
    if (use_direct_srv) {
        if (target_state != resource_usage::shader_resource) {
            EmitSafeBarrier(cmd, target_res, target_state, resource_usage::shader_resource);
            target_cur_st = resource_usage::shader_resource;
        }
    } else {
        if (target_state == resource_usage::copy_source) {
            TransitionTex(cmd, io->src, resource_usage::copy_dest);
        } else {
            TransitionPair(cmd, target_res, target_state, resource_usage::copy_source,
                           io->src.res, io->src.state, resource_usage::copy_dest);
            io->src.state = resource_usage::copy_dest;
        }
        cmd->copy_resource(target_res, io->src.res);
        TransitionTex(cmd, io->src, resource_usage::shader_resource);
        active_src_srv = io->src.srv;
        target_cur_st = resource_usage::copy_source;
    }

    BindGlareSamplerOnce(cmd);

    TransitionTex(cmd, g_gpu.bloom_down[0], resource_usage::unordered_access);
    cb.SrcWidth = g_gpu.mip_width;
    cb.SrcHeight = g_gpu.mip_height;
    cb.DstWidth = g_gpu.bloom_down[0].width;
    cb.DstHeight = g_gpu.bloom_down[0].height;
    resource_view srvs_be[1] = { active_src_srv };
    DispatchGlarePass(cmd, g_gpu.cs_bloom_extract, cb, srvs_be, 1, g_gpu.bloom_down[0].uav, cb.DstWidth, cb.DstHeight, 16u, 16u);

    for (int i = 1; i < kBloomMips; ++i) {
        TransitionPair(cmd,
                       g_gpu.bloom_down[i - 1].res, g_gpu.bloom_down[i - 1].state, resource_usage::shader_resource,
                       g_gpu.bloom_down[i].res,     g_gpu.bloom_down[i].state,     resource_usage::unordered_access);
        g_gpu.bloom_down[i - 1].state = resource_usage::shader_resource;
        g_gpu.bloom_down[i].state     = resource_usage::unordered_access;
        cb.SrcWidth = g_gpu.bloom_down[i - 1].width;
        cb.SrcHeight = g_gpu.bloom_down[i - 1].height;
        cb.DstWidth = g_gpu.bloom_down[i].width;
        cb.DstHeight = g_gpu.bloom_down[i].height;
        resource_view srvs_bd[1] = { g_gpu.bloom_down[i - 1].srv };
        DispatchGlarePass(cmd, g_gpu.cs_bloom_down, cb, srvs_bd, 1, g_gpu.bloom_down[i].uav, cb.DstWidth, cb.DstHeight, 16u, 16u);
    }

    for (int i = kBloomMips - 2; i >= 0; --i) {
        Tex2D &low_tex = (i == kBloomMips - 2) ? g_gpu.bloom_down[i + 1] : g_gpu.bloom_up[i + 1];
        TransitionPair(cmd,
                       low_tex.res,          low_tex.state,          resource_usage::shader_resource,
                       g_gpu.bloom_up[i].res, g_gpu.bloom_up[i].state, resource_usage::unordered_access);
        low_tex.state          = resource_usage::shader_resource;
        g_gpu.bloom_up[i].state = resource_usage::unordered_access;

        cb.SrcWidth = low_tex.width;
        cb.SrcHeight = low_tex.height;
        cb.DstWidth = g_gpu.bloom_up[i].width;
        cb.DstHeight = g_gpu.bloom_up[i].height;
        cb.UpsampleLevel = i;
        ComputeUpsampleWeightsCpu(i, cfg.glare_blend, cfg.ocular_psf_curve, cb.UpsampleHiWeight, cb.UpsampleUpWeight);
        resource_view srvs_bu[2] = { low_tex.srv, g_gpu.bloom_down[i].srv };
        DispatchGlarePass(cmd, g_gpu.cs_bloom_up, cb, srvs_bu, 2, g_gpu.bloom_up[i].uav, cb.DstWidth, cb.DstHeight, 16u, 16u);
    }

    cb.SrcWidth = g_gpu.mip_width;
    cb.SrcHeight = g_gpu.mip_height;
    cb.DstWidth = g_gpu.mip_width;
    cb.DstHeight = g_gpu.mip_height;
    if (use_inplace_comp) {
        TransitionPair(cmd,
                       g_gpu.bloom_up[0].res, g_gpu.bloom_up[0].state, resource_usage::shader_resource,
                       target_res,            target_cur_st,           resource_usage::unordered_access);
        g_gpu.bloom_up[0].state = resource_usage::shader_resource;
        resource_view srvs_ip[2] = { g_gpu.bloom_up[0].srv, g_gpu.bloom_up[kBloomMips - 2].srv };
        DispatchGlarePass(cmd, g_gpu.cs_composite_inplace, cb, srvs_ip, 2, direct_uav, cb.DstWidth, cb.DstHeight, 16u, 8u);
        if (target_state != resource_usage::unordered_access)
            EmitSafeBarrier(cmd, target_res, resource_usage::unordered_access, target_state);
    } else {
        TransitionPair(cmd,
                       g_gpu.bloom_up[0].res, g_gpu.bloom_up[0].state, resource_usage::shader_resource,
                       io->out.res,           io->out.state,           resource_usage::unordered_access);
        g_gpu.bloom_up[0].state = resource_usage::shader_resource;
        io->out.state           = resource_usage::unordered_access;
        resource_view srvs_comp[3] = { active_src_srv, g_gpu.bloom_up[0].srv, g_gpu.bloom_up[kBloomMips - 2].srv };
        DispatchGlarePass(cmd, g_gpu.cs_composite, cb, srvs_comp, 3, io->out.uav, cb.DstWidth, cb.DstHeight, 16u, 8u);

        TransitionPair(cmd, io->out.res, resource_usage::unordered_access, resource_usage::copy_source,
                       target_res, target_cur_st, resource_usage::copy_dest);
        cmd->copy_resource(io->out.res, target_res);
        TransitionPair(cmd, io->out.res, resource_usage::copy_source, resource_usage::unordered_access,
                       target_res, resource_usage::copy_dest, target_state);
        io->out.state = resource_usage::unordered_access;
    }
    return true;
}

// ============================================================================
// Stage 3 (WUWA_INCLUDE_EOTF): Pre-FG Proxy Detector, EOTF Pipeline & Screenshot Ring
// ============================================================================

#if WUWA_INCLUDE_EOTF

std::shared_mutex g_res_mutex;
struct FullResInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    format   fmt = format::unknown;
};
struct CachedViewInfo {
    uint64_t res = 0;
    bool     is_hdr_2d = false;
};
std::unordered_map<uint64_t, FullResInfo>           g_fullres_resources;
std::unordered_map<uint64_t, CachedViewInfo>        g_rtv_to_res;
std::unordered_map<uint64_t, std::vector<uint64_t>> g_res_to_views;
std::unordered_set<uint64_t>                        g_swapchain_backbuffers;
std::atomic<uint64_t>                               g_view_cache_epoch{ 1 };

bool IsTrackedSwapchainBackbuffer(uint64_t rh) {
    if (!rh) return false;
    std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
    return g_swapchain_backbuffers.find(rh) != g_swapchain_backbuffers.end();
}

void UpsertViewMappingLocked(uint64_t view_handle, const CachedViewInfo &next_info) {
    if (g_rtv_to_res.size() >= 65536u) {
        g_rtv_to_res.clear();
        g_res_to_views.clear();
        g_view_cache_epoch.fetch_add(1, std::memory_order_release);
    }
    auto existing = g_rtv_to_res.find(view_handle);
    if (existing != g_rtv_to_res.end()) {
        if (existing->second.res != next_info.res) {
            auto rvit = g_res_to_views.find(existing->second.res);
            if (rvit != g_res_to_views.end()) {
                auto &vec = rvit->second;
                vec.erase(std::remove(vec.begin(), vec.end(), view_handle), vec.end());
                if (vec.empty())
                    g_res_to_views.erase(rvit);
            }
            if (next_info.res != 0)
                g_res_to_views[next_info.res].push_back(view_handle);
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        } else if (existing->second.is_hdr_2d != next_info.is_hdr_2d) {
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        }
        existing->second = next_info;
    } else {
        g_rtv_to_res[view_handle] = next_info;
        if (next_info.res != 0)
            g_res_to_views[next_info.res].push_back(view_handle);
    }
}

void EraseViewMappingLocked(uint64_t view_handle) {
    auto it = g_rtv_to_res.find(view_handle);
    if (it == g_rtv_to_res.end()) return;
    auto rvit = g_res_to_views.find(it->second.res);
    if (rvit != g_res_to_views.end()) {
        auto &vec = rvit->second;
        vec.erase(std::remove(vec.begin(), vec.end(), view_handle), vec.end());
        if (vec.empty())
            g_res_to_views.erase(rvit);
    }
    g_rtv_to_res.erase(it);
    g_view_cache_epoch.fetch_add(1, std::memory_order_release);
}

using fo32_prefg::CandidateScore;
using fo32_prefg::DerivedReplayTarget;
using fo32_prefg::HudlessLeafDiag;
using fo32_prefg::HudlessReplayStats;
using fo32_prefg::IsFullSubresourceCopy;
using fo32_prefg::ProxyDetectorState;

ProxyDetectorState g_det;
std::atomic<uint64_t> g_diag_log_until_ms{ 0 };

uint64_t GetEotfSteadyNowMs() {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - g_gpu.eotf_start_time).count();
    return static_cast<uint64_t>(ms < 0 ? 0 : ms) + 1ull;
}

struct EotfFlightEvent {
    uint64_t steady_ms = 0;
    char     text[184] = {};
};
constexpr size_t kEotfFlightCap = 32u;
std::mutex      g_flight_mutex;
EotfFlightEvent g_flight_ring[kEotfFlightCap]{};
uint64_t        g_flight_seq = 0;
std::atomic<int>      g_flight_last_bh_mode{ -1 }; // 0=3D, 1=2DMenu, 2=VideoPostUI, 3=StdCatchup, 4=FP16PreUI
std::atomic<uint64_t> g_flight_last_split_ms{ 0 };

void RecordEotfFlightEvent(const char *fmt, ...) {
    EotfFlightEvent ev{};
    ev.steady_ms = GetEotfSteadyNowMs();
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(ev.text, sizeof(ev.text), fmt, args);
    va_end(args);
    std::lock_guard<std::mutex> lock(g_flight_mutex);
    g_flight_ring[g_flight_seq % kEotfFlightCap] = ev;
    g_flight_seq++;
}

void NoteBeforeHudFlightMode(int new_mode, const char *detail) {
    const int prev = g_flight_last_bh_mode.load(std::memory_order_relaxed);
    if (prev == new_mode) return;
    if (g_flight_last_bh_mode.exchange(new_mode, std::memory_order_acq_rel) == new_mode) return;
    static constexpr const char *kModeNames[5] = { "3D_PreUI", "2D_Menu", "Video_PostUI", "Std_Catchup", "FP16_PreUI" };
    const char *p_str = (prev >= 0 && prev < 5) ? kModeNames[prev] : "Init";
    const char *n_str = (new_mode >= 0 && new_mode < 5) ? kModeNames[new_mode] : "Unknown";
    RecordEotfFlightEvent("Before-HUD mode %s -> %s (%s)", p_str, n_str, detail ? detail : "");
}

void DumpEotfFlightRecorder() {
    EotfFlightEvent snap[kEotfFlightCap]{};
    size_t count = 0;
    const uint64_t now_ms = GetEotfSteadyNowMs();
    {
        std::lock_guard<std::mutex> lock(g_flight_mutex);
        const uint64_t total = g_flight_seq;
        count = static_cast<size_t>((std::min)(total, static_cast<uint64_t>(kEotfFlightCap)));
        const uint64_t start = total - count;
        for (size_t i = 0; i < count; ++i)
            snap[i] = g_flight_ring[(start + i) % kEotfFlightCap];
    }
    char msg[256] = {};
    std::snprintf(msg, sizeof(msg),
        "WuWa_GlareBloom_EOTF [flight]: Dumping %zu recent transition event(s) prior to capture:", count);
    reshade::log::message(reshade::log::level::info, msg);
    for (size_t i = 0; i < count; ++i) {
        const double age_s = (now_ms >= snap[i].steady_ms)
            ? static_cast<double>(now_ms - snap[i].steady_ms) * 0.001
            : 0.0;
        std::snprintf(msg, sizeof(msg),
            "WuWa_GlareBloom_EOTF [flight]:   [T-%.2fs] %s", age_s, snap[i].text);
        reshade::log::message(reshade::log::level::info, msg);
    }
}

bool IsEotfDiagLogActive() {
    const uint64_t until_ms = g_diag_log_until_ms.load(std::memory_order_relaxed);
    if (until_ms == 0) return false;
    if (GetEotfSteadyNowMs() <= until_ms) return true;
    g_diag_log_until_ms.store(0, std::memory_order_relaxed);
    return false;
}

inline bool IsVideoPlaybackActive() {
    return g_video_mode_latched.load(std::memory_order_acquire);
}

inline void AdvanceVideoPlaybackFrameCounter() {
    const bool saw_vid = g_saw_video_decode_this_frame.exchange(false, std::memory_order_acq_rel);
    const bool saw_3d  = g_saw_3d_output_this_frame.exchange(false, std::memory_order_acq_rel);
    const uint64_t now_ms = GetEotfSteadyNowMs();
    if (saw_vid) {
        g_video_mode_latched.store(true, std::memory_order_release);
        g_video_frames_since_decode.store(0, std::memory_order_relaxed);
        if (saw_3d) {
            g_video_over_3d_active.store(true, std::memory_order_release);
            g_video_pure_frames.store(0, std::memory_order_relaxed);
        } else {
            const uint32_t pure = g_video_pure_frames.fetch_add(1, std::memory_order_acq_rel) + 1u;
            if (pure >= 2u)
                g_video_over_3d_active.store(false, std::memory_order_release);
        }
    } else if (g_video_mode_latched.load(std::memory_order_acquire)) {
        if (saw_3d)
            g_video_pure_frames.store(0, std::memory_order_relaxed);
        const uint32_t idle = g_video_frames_since_decode.fetch_add(1, std::memory_order_acq_rel) + 1u;
        const uint64_t last_vid_ms = g_last_video_decode_ms.load(std::memory_order_acquire);
        const uint64_t elapsed_ms = (last_vid_ms != 0 && now_ms >= last_vid_ms) ? (now_ms - last_vid_ms) : 0ull;
        const bool over_3d = g_video_over_3d_active.load(std::memory_order_acquire);
        bool should_clear = false;
        if (saw_3d && !over_3d) {
            // Confirmed pure non-3D cutscene ended and 3D gameplay resumed -> instant 0-delay return.
            should_clear = true;
        } else if (saw_3d && over_3d) {
            // UMG MediaPlayer video over live 3D: framerate-independent real-time hysteresis bridges
            // 15-30 FPS video decode gaps & Render/Present phase split without strobing, with a
            // 24-native-frame ceiling for deterministic clearance on high-FPS / offline runs.
            should_clear = (idle >= kVideoOver3dMinIdleNativeFrames && elapsed_ms >= kVideoOver3dGraceMs) ||
                           (idle >= kVideoDecodeMaxIdleNativeFrames);
        } else {
            should_clear = (idle >= kVideoDecodeMaxIdleNativeFrames);
        }
        if (should_clear) {
            g_video_mode_latched.store(false, std::memory_order_release);
            g_video_over_3d_active.store(false, std::memory_order_release);
            g_video_pure_frames.store(0, std::memory_order_relaxed);
            g_video_frames_since_decode.store(0, std::memory_order_relaxed);
            RecordEotfFlightEvent("Video latch OFF (saw3d=%d over3d=%d idle=%u elapsed=%llums)",
                saw_3d ? 1 : 0, over_3d ? 1 : 0, idle, static_cast<unsigned long long>(elapsed_ms));
            if (IsEotfDiagLogActive()) {
                char msg[192] = {};
                std::snprintf(msg, sizeof(msg),
                    "WuWa_GlareBloom_EOTF [diag]: Video latch OFF (saw3d=%d over3d=%d idle=%u elapsed=%llums)",
                    saw_3d ? 1 : 0, over_3d ? 1 : 0, idle, static_cast<unsigned long long>(elapsed_ms));
                reshade::log::message(reshade::log::level::info, msg);
            }
        }
    }
}

fo32_runtime::DeferredScreenshotController g_shot_ctrl;
std::mutex                   g_preui_shot_mutex;
std::unordered_set<uint64_t> g_preui_clean_shot_bbs;
std::unordered_set<uint64_t> g_preui_boosted_bbs;
std::atomic<bool>            g_preui_recording_clean_frame{ false };
std::atomic<bool>            g_preui_clean_exec_ready{ false };

void OnSuppressScreenshotOverlay(effect_runtime *runtime);

void ResetPreUiShotTracking() {
    g_preui_recording_clean_frame.store(false, std::memory_order_release);
    g_preui_clean_exec_ready.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_preui_shot_mutex);
    g_preui_clean_shot_bbs.clear();
    g_preui_boosted_bbs.clear();
}

void RecordPreUiBoundSwapchainBackbuffer(uint64_t res_handle) {
    if (!res_handle || !EotfPreUIActive() || g_det.ring_owns_preui_eotf.load(std::memory_order_acquire))
        return;
    bool is_bb = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        is_bb = (g_swapchain_backbuffers.find(res_handle) != g_swapchain_backbuffers.end());
    }
    if (!is_bb) return;
    const bool recording_clean = g_preui_recording_clean_frame.load(std::memory_order_acquire);
    const bool ran_fp16 = g_ran_fp16_preui_eotf_this_frame.load(std::memory_order_acquire);
    if (!recording_clean && !ran_fp16)
        return;
    std::lock_guard<std::mutex> lock(g_preui_shot_mutex);
    if (recording_clean) {
        g_preui_clean_shot_bbs.insert(res_handle);
        g_preui_boosted_bbs.erase(res_handle);
    } else {
        g_preui_boosted_bbs.insert(res_handle);
        g_preui_clean_shot_bbs.erase(res_handle);
    }
}

bool IsOwnInternalTextureHandleLocked(uint64_t h) {
    if (!h) return false;
    for (int s = 0; s < 2; ++s) {
        if (h == g_gpu.io_cache[s].src.res.handle || h == g_gpu.io_cache[s].out.res.handle)
            return true;
    }
    for (int i = 0; i < kBloomMips; ++i) {
        if (h == g_gpu.bloom_down[i].res.handle) return true;
        if (i < kBloomMips - 1 && h == g_gpu.bloom_up[i].res.handle) return true;
    }
    if (h == g_gpu.eotf_io.src[0].res.handle ||
        h == g_gpu.eotf_io.src[1].res.handle ||
        h == g_gpu.eotf_io.out_boost.res.handle ||
        h == g_gpu.eotf_io.shot_backup.res.handle ||
        h == g_gpu.hud_measure_copy.res.handle ||
        h == g_gpu.ts_readback.handle ||
        h == g_gpu.tex_row_hist_count.res.handle ||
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
        h == g_gpu.tex_neural_state.res.handle ||
        h == g_gpu.tex_hud_apl.res.handle)
        return true;
    for (const auto &r : g_gpu.retired_queue) {
        if (r.res.handle == h)
            return true;
    }
    return false;
}

void DestroyEotfStage(device *dev, EotfStageGpu &st) {
    if (!dev) { st = {}; return; }
    if (st.pipe.handle) { dev->destroy_pipeline(st.pipe); st.pipe = { 0 }; }
    if (st.layout.handle) { dev->destroy_pipeline_layout(st.layout); st.layout = { 0 }; }
}

bool CreateEotfStage(device *dev, uint32_t srv_count, uint32_t uav_count, const fo32_eotf_dxil::ShaderBlob &blob,
                     const char *name, EotfStageGpu &out_st) {
    DestroyEotfStage(dev, out_st);

    constant_range c_range = {};
    c_range.binding = 0;
    c_range.dx_register_index = 0;
    c_range.dx_register_space = 0;
    c_range.count = static_cast<uint32_t>(sizeof(EotfAddonCB) / sizeof(uint32_t));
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
            (std::string("WuWa_GlareBloom_EOTF: create_pipeline_layout failed for ") + name).c_str());
        return false;
    }

    if (!CreateComputePipelineFromDxil(dev, out_st.layout, blob.dxil, blob.dxil_size, name, out_st.pipe)) {
        DestroyEotfStage(dev, out_st);
        return false;
    }
    return true;
}

void DestroyEotfResolutionTexturesLocked(device *dev, bool defer = true) {
    DestroyTargetSrvCacheLocked(dev, defer);
    RetireTexLocked(dev, g_gpu.eotf_io.src[0], defer);
    RetireTexLocked(dev, g_gpu.eotf_io.src[1], defer);
    RetireTexLocked(dev, g_gpu.eotf_io.out_boost, defer);
    RetireTexLocked(dev, g_gpu.eotf_io.shot_backup, defer);
    RetireTexLocked(dev, g_gpu.hud_measure_copy, defer);
    g_gpu.eotf_io.width = 0;
    g_gpu.eotf_io.height = 0;
    g_gpu.eotf_io.fmt = format::unknown;
    g_gpu.eotf_io.last_captured_slot = -1;
    g_gpu.eotf_io.next_capture_slot = 0;
    g_gpu.eotf_io.slot_fence_token[0] = 0;
    g_gpu.eotf_io.slot_fence_token[1] = 0;
    g_gpu.eotf_io.slot_fence_val[0] = 0;
    g_gpu.eotf_io.slot_fence_val[1] = 0;
    g_gpu.eotf_io.slot_valid[0] = false;
    g_gpu.eotf_io.slot_valid[1] = false;

    RetireTexLocked(dev, g_gpu.tex_row_hist_count, defer);
    RetireTexLocked(dev, g_gpu.tex_row_hist_offset10, defer);
    RetireTexLocked(dev, g_gpu.tex_row_hist_max_nits, defer);
    RetireTexLocked(dev, g_gpu.tex_row_meta, defer);
    RetireTexLocked(dev, g_gpu.tex_hlpq_a, defer);
    RetireTexLocked(dev, g_gpu.tex_hlpq_b, defer);
    g_gpu.eotf_res_w = 0;
    g_gpu.eotf_res_h = 0;
}

void DestroyEotfPersistentTexturesLocked(device *dev) {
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
    DestroyTex(dev, g_gpu.tex_hud_apl);
    g_gpu.eotf_persistent_ready = false;
}

void DestroyEotfGpuLocked(device *dev) {
    if (!dev) return;
    DestroyEotfResolutionTexturesLocked(dev, false);
    DestroyEotfPersistentTexturesLocked(dev);

    if (g_gpu.ts_readback.handle) { dev->destroy_resource(g_gpu.ts_readback); g_gpu.ts_readback = { 0 }; }
    if (g_gpu.ts_heap.handle)     { dev->destroy_query_heap(g_gpu.ts_heap);   g_gpu.ts_heap = { 0 }; }
    std::memset(g_gpu.ts_fence_token, 0, sizeof(g_gpu.ts_fence_token));
    std::memset(g_gpu.ts_fence_val, 0, sizeof(g_gpu.ts_fence_val));
    std::memset(g_gpu.ts_in_flight, 0, sizeof(g_gpu.ts_in_flight));
    g_gpu.ts_next_slot = 0;
    g_gpu.last_imm_src_slot = -1;
    g_gpu.last_imm_ts_slot = -1;

    g_gpu.bb_supports_srv.store(false, std::memory_order_release);
    g_gpu.boost_count_win.store(0, std::memory_order_release);
    g_gpu.present_count_win.store(0, std::memory_order_release);
    g_gpu.ui_boosts_per_sec.store(0.0f, std::memory_order_release);
    g_gpu.ui_presents_per_sec.store(0.0f, std::memory_order_release);
    g_gpu.ui_gpu_pass_ms.store(-1.0f, std::memory_order_release);
    g_gpu.rate_window_start_ms = 0;

    DestroyEotfStage(dev, g_gpu.st_setup);
    DestroyEotfStage(dev, g_gpu.st_build);
    DestroyEotfStage(dev, g_gpu.st_solve);
    DestroyEotfStage(dev, g_gpu.st_hl_h);
    DestroyEotfStage(dev, g_gpu.st_hl_v);
    DestroyEotfStage(dev, g_gpu.st_main);
    DestroyEotfStage(dev, g_gpu.st_main_inplace);
    DestroyEotfStage(dev, g_gpu.st_inv_shot);
    DestroyEotfStage(dev, g_gpu.st_hud_apl);

    if (g_gpu.smp_point.handle)  { dev->destroy_sampler(g_gpu.smp_point);  g_gpu.smp_point = { 0 }; }
    if (g_gpu.smp_linear.handle) { dev->destroy_sampler(g_gpu.smp_linear); g_gpu.smp_linear = { 0 }; }

    g_gpu.eotf_initialized = false;
    g_gpu.eotf_init_failed = false;
}

bool EnsureEotfPipelinesLocked(device *dev) {
    if (g_gpu.eotf_initialized) return true;
    if (g_gpu.eotf_init_failed) return false;

    sampler_desc pt_desc(filter_mode::min_mag_mip_point, texture_address_mode::clamp,
                         texture_address_mode::clamp, texture_address_mode::clamp);
    sampler_desc ln_desc(filter_mode::min_mag_linear_mip_point, texture_address_mode::clamp,
                         texture_address_mode::clamp, texture_address_mode::clamp);
    if (!dev->create_sampler(pt_desc, &g_gpu.smp_point) ||
        !dev->create_sampler(ln_desc, &g_gpu.smp_linear)) {
        DestroyEotfGpuLocked(dev);
        g_gpu.eotf_init_failed = true;
        return false;
    }

    if (!CreateEotfStage(dev, 2, 7, fo32_eotf_dxil::kSetupBlob, "CS_SetupAndClear", g_gpu.st_setup) ||
        !CreateEotfStage(dev, 3, 4, fo32_eotf_dxil::kBuildBlob, "CS_BuildRowHistogram", g_gpu.st_build) ||
        !CreateEotfStage(dev, 8, 8, fo32_eotf_dxil::kSolveBlob, "CS_SolveSmoothAndBuildLUT", g_gpu.st_solve) ||
        !CreateEotfStage(dev, 3, 1, fo32_eotf_dxil::kHlHBlob,   "CS_HL_ExtractAndBilateralH", g_gpu.st_hl_h) ||
        !CreateEotfStage(dev, 2, 1, fo32_eotf_dxil::kHlVBlob,     "CS_HL_BilateralV", g_gpu.st_hl_v) ||
        !CreateEotfStage(dev, 8, 1, fo32_eotf_dxil::kMainBlob,    "CS_MainBoost", g_gpu.st_main) ||
        !CreateEotfStage(dev, 4, 1, fo32_eotf_dxil::kInvShotBlob, "CS_InverseBoostForScreenshot", g_gpu.st_inv_shot) ||
        !CreateEotfStage(dev, 1, 1, fo32_eotf_dxil::kHudAplBlob,  "CS_MeasureHudAplDelta", g_gpu.st_hud_apl)) {
        DestroyEotfGpuLocked(dev);
        g_gpu.eotf_init_failed = true;
        return false;
    }

    g_gpu.d3d12_typed_uav_load = CheckD3D12TypedUavLoadSupport(dev);
    if (g_gpu.d3d12_typed_uav_load) {
        if (!CreateEotfStage(dev, 7, 1, fo32_eotf_dxil::kMainInPlaceBlob, "CS_MainBoostInPlace", g_gpu.st_main_inplace))
            g_gpu.st_main_inplace = {};
    }

    if (dev->check_capability(device_caps::copy_query_heap_results)) {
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

    g_gpu.dev = dev;
    g_gpu.eotf_initialized = true;
    return true;
}

bool EnsureEotfPersistentTexturesLocked(device *dev) {
    if (g_gpu.eotf_persistent_ready) return true;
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
        CreateTex(dev, 4,    1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_neural_state,   "FO32_NeuralState") &&
        CreateTex(dev, 4,    1,  format::r32_float,          rw_usage, init_uav, true, true, g_gpu.tex_hud_apl,        "FO32_HudAplState");

    if (!ok) {
        DestroyEotfPersistentTexturesLocked(dev);
        return false;
    }
    g_gpu.eotf_persistent_ready = true;
    return true;
}

bool EnsureEotfResolutionTexturesLocked(command_queue *queue, device *dev, uint32_t w, uint32_t h, format fmt) {
    (void)queue;
    const format norm_fmt = NormalizeColorViewFormat(fmt);
    if (w == 0 || h == 0 || norm_fmt == format::unknown) return false;

    if (g_gpu.eotf_res_w != w || g_gpu.eotf_res_h != h) {
        DestroyEotfResolutionTexturesLocked(dev, true);

        const uint32_t tile_y = (h + 31u) / 32u;
        const uint32_t row_tex_h = tile_y * 16u;
        const uint32_t half_w = (w + 1u) / 2u;
        const uint32_t half_h = (h + 1u) / 2u;
        constexpr auto rw_usage = resource_usage::shader_resource | resource_usage::unordered_access;
        constexpr auto init_uav = resource_usage::unordered_access;

        const bool ok =
            CreateTex(dev, 17, row_tex_h, format::r32_sint, rw_usage, init_uav, true, true, g_gpu.tex_row_hist_count,    "FO32_RowHistCount") &&
            CreateTex(dev, 16, row_tex_h, format::r32_sint, rw_usage, init_uav, true, true, g_gpu.tex_row_hist_offset10, "FO32_RowHistOffset10") &&
            CreateTex(dev, 16, row_tex_h, format::r32_sint, rw_usage, init_uav, true, true, g_gpu.tex_row_hist_max_nits, "FO32_RowHistMaxNits") &&
            CreateTex(dev, 1,  tile_y,    format::r32_sint, rw_usage, init_uav, true, true, g_gpu.tex_row_meta,          "FO32_RowMeta") &&
            CreateTex(dev, half_w, half_h, format::r16_float, rw_usage, init_uav, true, true, g_gpu.tex_hlpq_a,          "FO32_HLPQ_A") &&
            CreateTex(dev, half_w, half_h, format::r16_float, rw_usage, init_uav, true, true, g_gpu.tex_hlpq_b,          "FO32_HLPQ_B");

        if (!ok) {
            DestroyEotfResolutionTexturesLocked(dev, true);
            return false;
        }
        g_gpu.eotf_res_w = w;
        g_gpu.eotf_res_h = h;
    }

    if (g_gpu.eotf_io.width != w || g_gpu.eotf_io.height != h || g_gpu.eotf_io.fmt != norm_fmt ||
        !g_gpu.eotf_io.src[0].valid() || !g_gpu.eotf_io.src[1].valid() || !g_gpu.eotf_io.out_boost.valid()) {
        DestroyTargetSrvCacheLocked(dev, true);
        RetireTexLocked(dev, g_gpu.eotf_io.src[0], true);
        RetireTexLocked(dev, g_gpu.eotf_io.src[1], true);
        RetireTexLocked(dev, g_gpu.eotf_io.out_boost, true);
        RetireTexLocked(dev, g_gpu.eotf_io.shot_backup, true);

        for (int s = 0; s < 2; ++s) {
            if (!CreateTex(dev, w, h, norm_fmt,
                           resource_usage::shader_resource | resource_usage::copy_dest | resource_usage::copy_source,
                           resource_usage::shader_resource, true, false, g_gpu.eotf_io.src[s],
                           s == 0 ? "FO32_IoSrc0" : "FO32_IoSrc1")) {
                DestroyEotfResolutionTexturesLocked(dev, true);
                return false;
            }
        }
        if (!CreateTex(dev, w, h, norm_fmt,
                       resource_usage::shader_resource | resource_usage::unordered_access | resource_usage::copy_source | resource_usage::copy_dest,
                       resource_usage::unordered_access, true, true, g_gpu.eotf_io.out_boost, "FO32_OutBoost")) {
            DestroyEotfResolutionTexturesLocked(dev, true);
            return false;
        }
        g_gpu.eotf_io.width = w;
        g_gpu.eotf_io.height = h;
        g_gpu.eotf_io.fmt = norm_fmt;
        g_gpu.eotf_io.last_captured_slot = -1;
        g_gpu.eotf_io.next_capture_slot = 0;
        g_gpu.eotf_io.slot_fence_val[0] = 0;
        g_gpu.eotf_io.slot_fence_val[1] = 0;
        g_gpu.eotf_io.slot_valid[0] = false;
        g_gpu.eotf_io.slot_valid[1] = false;
    }

    return true;
}

void DispatchEotfStage(command_list *cmd, const EotfStageGpu &st, const EotfAddonCB &cb,
                       const resource_view *srvs, uint32_t srv_count,
                       const resource_view *uavs, uint32_t uav_count,
                       const sampler *smps,
                       uint32_t dx, uint32_t dy, uint32_t dz) {
    cmd->bind_pipeline(pipeline_stage::all_compute, st.pipe);
    cmd->push_constants(shader_stage::compute, st.layout, 0, 0,
                        static_cast<uint32_t>(sizeof(EotfAddonCB) / sizeof(uint32_t)), &cb);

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

void RecordFullResRtvDraw(CmdTrack *tr, uint64_t res_handle) {
    if (!res_handle || EotfPausedForStandalone()) return;
    const int eotf_timing = g_eotf_hook_timing_fast.load(std::memory_order_acquire);
    if (eotf_timing == 1 || !EotfActive()) return;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_swapchain_backbuffers.find(res_handle) != g_swapchain_backbuffers.end())
            return;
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
    if (g_det.MayBeBoostedFast(res_handle)) {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.NoteRtvDrawOnRingLocked(res_handle, tr && tr->WasTransitioned(res_handle));
    }
    if (tr) {
        tr->MarkWritten(res_handle);
        tr->MarkRtvWritten(res_handle);
        if (tr->transitioned_fullres_count == 0)
            return;
        bool has_earlier = false;
        for (uint32_t i = 0; i < tr->transitioned_fullres_count; ++i) {
            if (tr->transitioned_fullres_in_cmd[i] != res_handle) {
                has_earlier = true;
                break;
            }
        }
        if (!has_earlier) return;
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        uint32_t write_idx = 0;
        for (uint32_t i = 0; i < tr->transitioned_fullres_count; ++i) {
            const uint64_t earlier = tr->transitioned_fullres_in_cmd[i];
            if (earlier != res_handle) {
                g_det.DisqualifyEarlierLocked(earlier, /*allow_permanent_midframe=*/true);
                g_det.transitioned_this_frame.erase(earlier);
                g_det.executed_transitions_this_frame.erase(earlier);
            } else {
                tr->transitioned_fullres_in_cmd[write_idx++] = earlier;
            }
        }
        tr->transitioned_fullres_count = write_idx;
        return;
    }

    if (!g_det.has_transitioned_this_frame.load(std::memory_order_relaxed) &&
        !g_det.has_executed_transitions.load(std::memory_order_relaxed))
        return;
    std::lock_guard<std::mutex> dlock(g_det.mutex);
    g_det.NoteFullResActivityLocked(res_handle);
}

void RecordFullResCopyWrite(command_list *cmd, CmdTrack *tr, uint64_t source_handle, uint64_t dest_handle,
                            const subresource_box *src_box = nullptr, const subresource_box *dst_box = nullptr,
                            uint32_t src_subresource = 0u, uint32_t dst_subresource = 0u) {
    if (!dest_handle || EotfPausedForStandalone()) return;
    const int eotf_timing = g_eotf_hook_timing_fast.load(std::memory_order_acquire);
    if (eotf_timing == 1 || !EotfActive()) return;
    bool dest_fullres = false;
    uint32_t copy_bw = 0;
    uint32_t copy_bh = 0;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        if (g_swapchain_backbuffers.find(dest_handle) != g_swapchain_backbuffers.end()) {
            rlock.unlock();
            g_det.NoteBackbufferCopy(source_handle, dest_handle);
            return;
        }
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
    const bool is_full_copy = IsFullSubresourceCopy(src_box, dst_box, src_subresource, dst_subresource, copy_bw, copy_bh);
    const bool allow_derived = (eotf_timing == 0) ||
        (eotf_timing == 2 && g_det.any_slot_video_mode_fast.load(std::memory_order_acquire));
    if (g_det.HandleCopyWrite(cmd, source_handle, dest_handle, is_full_copy,
                              allow_derived, IsEotfDiagLogActive(), "WuWa_GlareBloom_EOTF"))
        return;

    if (tr)
        tr->MarkWritten(dest_handle);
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
    if (!IsD3D12Device(dev)) return {};
    const resource res = dev->get_resource_from_view(view);
    if (!res.handle) return {};
    const resource_desc desc = dev->get_resource_desc(res);
    bool is_hdr_2d = false;
    if (desc.type == resource_type::texture_2d && IsSwapchainHdrFormat(desc.texture.format)) {
        bool is_internal = false;
        {
            std::lock_guard<std::mutex> glock(g_gpu_mutex);
            is_internal = IsOwnInternalTextureHandleLocked(res.handle);
        }
        is_hdr_2d = !is_internal;
    }
    const CachedViewInfo info{ res.handle, is_hdr_2d };
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        if (is_hdr_2d)
            g_fullres_resources[res.handle] = { desc.texture.width, desc.texture.height, desc.texture.format };
        UpsertViewMappingLocked(view.handle, info);
    }
    if (tr && tr->view_cache_epoch == g_view_cache_epoch.load(std::memory_order_acquire)) {
        tr->view_cache_key[vslot] = view.handle;
        tr->view_cache_res[vslot] = info.res;
        tr->view_cache_hdr[vslot] = info.is_hdr_2d ? 1u : 0u;
    }
    return info;
}

uint64_t ResolveViewToRes(device *dev, resource_view view) {
    const CachedViewInfo info = ResolveViewInfo(dev, view);
    return info.is_hdr_2d ? info.res : 0ull;
}

void OnInitResource(device *dev, const resource_desc &desc, const subresource_data *, resource_usage, resource res) {
    if (t_in_addon_dispatch || !res.handle || !IsD3D12Device(dev)) return;
    if (desc.type != resource_type::texture_2d) return;
    if (desc.texture.width < 640 || desc.texture.height < 360) return;
    if (!IsSwapchainHdrFormat(desc.texture.format)) return;

    {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        if (IsOwnInternalTextureHandleLocked(res.handle))
            return;
    }

    std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
    g_fullres_resources[res.handle] = { desc.texture.width, desc.texture.height, desc.texture.format };
}

void OnDestroyResourceEotfCleanup(resource res) {
    if (!res.handle) return;
    const uint64_t rh = res.handle;
    bool in_fullres = false;
    bool in_views   = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        in_fullres = (g_fullres_resources.find(rh) != g_fullres_resources.end());
        in_views   = (g_res_to_views.find(rh) != g_res_to_views.end());
    }
    const bool maybe_det = in_fullres ||
                           g_det.MayBeLockedRingFast(rh) ||
                           g_det.MayBeBoostedFast(rh) ||
                           g_det.MayBeDerivedFast(rh);
    if (!in_fullres && !in_views && !maybe_det)
        return;

    if (in_fullres || in_views) {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_fullres_resources.erase(rh);
        auto rvit = g_res_to_views.find(rh);
        if (rvit != g_res_to_views.end()) {
            for (uint64_t vh : rvit->second) {
                auto vit = g_rtv_to_res.find(vh);
                if (vit != g_rtv_to_res.end() && vit->second.res == rh)
                    g_rtv_to_res.erase(vit);
            }
            g_res_to_views.erase(rvit);
            g_view_cache_epoch.fetch_add(1, std::memory_order_release);
        }
    }
    if (maybe_det) {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.OnDestroyResourceLocked(rh);
    }
}

void OnInitResourceView(device *dev, resource res, resource_usage usage, const resource_view_desc &, resource_view view) {
    if (t_in_addon_dispatch || !res.handle || !view.handle || !IsD3D12Device(dev)) return;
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
    if (!tracked && is_rt_or_ds) {
        const resource_desc desc = dev->get_resource_desc(res);
        if (desc.type == resource_type::texture_2d && desc.texture.width >= 640 &&
            desc.texture.height >= 360 && IsSwapchainHdrFormat(desc.texture.format)) {
            bool is_internal = false;
            {
                std::lock_guard<std::mutex> glock(g_gpu_mutex);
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
        UpsertViewMappingLocked(view.handle, CachedViewInfo{ res.handle, tracked });
    } else if (had_existing_view) {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        EraseViewMappingLocked(view.handle);
    }
}

bool RunEotfOnTarget(command_list *cmd, command_queue *queue_for_wait, device *dev,
                     resource target_res, resource_usage target_state,
                     bool is_immediate, bool capture_only,
                     bool is_before_hud = false,
                     bool is_renodx_preui_intermediate = false,
                     const std::vector<DerivedReplayTarget> *hudless_replays = nullptr,
                     HudlessReplayStats *out_hl_stats = nullptr,
                     bool force_clean_copy = false) {
    if (!cmd || !target_res.handle || !IsD3D12Device(dev))
        return false;

    const resource_desc tdesc = dev->get_resource_desc(target_res);
    if (tdesc.type != resource_type::texture_2d || !IsSwapchainHdrFormat(tdesc.texture.format))
        return false;

    bool is_swapchain_bb = false;
    if (!is_before_hud) {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        is_swapchain_bb = (g_swapchain_backbuffers.find(target_res.handle) != g_swapchain_backbuffers.end());
    }

    EotfConfig cfg_snap;
    float eff_rolloff = fo32_runtime::kMonitorDefaultRollOffNits;
    float eff_ui = 203.0f;
    int eff_gamma = 1;
    bool found_renodx = false;
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        cfg_snap = g_eotf_cfg;
        eff_rolloff = EffectiveEotfRollOffNitsLocked();
        eff_ui = EffectiveUINitsLocked();
        eff_gamma = EffectivePreUIGammaLocked();
        found_renodx = g_found_renodx_keys;
    }

    const format norm_fmt = NormalizeColorViewFormat(tdesc.texture.format);
    const bool has_renodx_preui = found_renodx || g_renodx_module_loaded.load(std::memory_order_relaxed);
    const int eff_mode = (is_renodx_preui_intermediate && norm_fmt == format::r16g16b16a16_float && has_renodx_preui)
        ? 4 // APL_MODE_RENODX_PREUI
        : DetectSwapchainInputMode(
              static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire)),
              tdesc.texture.format);

    // Under Before HUD (3D Only), simply leave the 3D scene un-boosted for the single claimed clean frame.
    if (is_before_hud && cfg_snap.exclude_from_screenshots && capture_only) {
        return true;
    }

    std::lock_guard<std::mutex> glock(g_gpu_mutex);
    if (!EnsureEotfPipelinesLocked(dev) ||
        !EnsureEotfPersistentTexturesLocked(dev) ||
        !EnsureEotfResolutionTexturesLocked(queue_for_wait, dev, tdesc.texture.width, tdesc.texture.height, tdesc.texture.format))
        return false;

    if (is_immediate) {
        g_gpu.last_imm_src_slot = -1;
        g_gpu.last_imm_ts_slot = -1;
    }

    if (is_before_hud && target_state == resource_usage::render_target)
        cmd->bind_render_targets_and_depth_stencil(0, nullptr, { 0 });

    const bool need_clean_shot_copy =
        !is_before_hud &&
        cfg_snap.exclude_from_screenshots && (capture_only || force_clean_copy);

    const resource_view direct_srv = (!need_clean_shot_copy)
        ? GetOrCreateTargetSrvLocked(dev, target_res, tdesc, is_swapchain_bb)
        : resource_view{ 0 };
    const bool use_direct_target_srv = (direct_srv.handle != 0);

    Tex2D &out_tex = g_gpu.eotf_io.out_boost;
    CmdTrack *tr = (!is_immediate) ? cmd->get_private_data<CmdTrack>() : nullptr;

    int captured_src_slot = -1;
    resource_view active_src_srv = direct_srv;
    if (!use_direct_target_srv) {
        const int slot = g_gpu.eotf_io.next_capture_slot & 1;
        g_gpu.eotf_io.next_capture_slot = slot ^ 1;
        Tex2D &src_tex = g_gpu.eotf_io.src[slot];

        // Capture un-boosted native frame (RenoDX + WuWa Glare + HUD) into eotf_io.src[slot]
        const resource bar_res[2] = { target_res, src_tex.res };
        const resource_usage old_st[2] = { target_state, resource_usage::shader_resource };
        const resource_usage new_st[2] = { resource_usage::copy_source, resource_usage::copy_dest };
        EmitSafeBarriers(cmd, 2, bar_res, old_st, new_st);
        cmd->copy_resource(target_res, src_tex.res);
        const resource_usage post_st[2] = { target_state, resource_usage::shader_resource };
        EmitSafeBarriers(cmd, 2, bar_res, new_st, post_st);

        active_src_srv = src_tex.srv;
        if (!is_before_hud) {
            captured_src_slot = slot;
            if (tr) {
                tr->pending_src_slot = slot;
            } else if (is_immediate && queue_for_wait) {
                g_gpu.eotf_io.last_captured_slot = slot;
                g_gpu.eotf_io.slot_valid[slot] = true;
                g_gpu.eotf_io.slot_fence_token[slot] = 0;
                g_gpu.eotf_io.slot_fence_val[slot] = 0;
                g_gpu.last_imm_src_slot = slot;
            }
        }
    } else if (!g_shot_ctrl.IsCaptureActive()) {
        // Normal zero-copy frame: do not expose stale eotf_io.src buffers from an older scene
        g_gpu.eotf_io.slot_valid[0] = false;
        g_gpu.eotf_io.slot_valid[1] = false;
        g_gpu.eotf_io.last_captured_slot = -1;
    }

    const bool any_work = ComputeEotfNeed(cfg_snap);
    const bool is_hdr_mode = (eff_mode == 0 || eff_mode == 1 || eff_mode == 4);
    if (!capture_only && any_work && (is_hdr_mode || cfg_snap.show_osd) && active_src_srv.handle) {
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

        if (use_direct_target_srv)
            EmitSafeBarrier(cmd, target_res, target_state, resource_usage::shader_resource);

        const auto elapsed_ms = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - g_gpu.eotf_start_time).count());
        const EotfAddonCB cb = BuildEotfAddonCB(tdesc.texture.width, tdesc.texture.height,
                                                cfg_snap, eff_rolloff, eff_mode, elapsed_ms,
                                                eff_ui, eff_gamma, 0u, is_before_hud ? 1u : 0u);
        const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };

        // Pass 1: CS_SetupAndClear
        {
            const resource bar_srv[2] = { g_gpu.tex_apl_instant.res, g_gpu.tex_apl.res };
            const resource_usage u_uav[2] = { resource_usage::unordered_access, resource_usage::unordered_access };
            const resource_usage u_srv[2] = { resource_usage::shader_resource, resource_usage::shader_resource };
            EmitSafeBarriers(cmd, 2, bar_srv, u_uav, u_srv);

            const resource_view srvs[2] = { g_gpu.tex_apl_instant.srv, g_gpu.tex_apl.srv };
            const resource_view uavs[7] = {
                g_gpu.tex_apl_clock.uav, g_gpu.tex_apl_prev.uav, g_gpu.tex_fast_pq_nits.uav,
                g_gpu.tex_row_hist_count.uav, g_gpu.tex_row_hist_offset10.uav,
                g_gpu.tex_row_hist_max_nits.uav, g_gpu.tex_row_meta.uav
            };
            DispatchEotfStage(cmd, g_gpu.st_setup, cb, srvs, 2, uavs, 7, smps, 1, 1, 1);
            EmitSafeBarriers(cmd, 2, bar_srv, u_srv, u_uav);
        }

        // Pass 2: CS_BuildRowHistogram
        {
            const resource bar_srv[2] = { g_gpu.tex_apl_prev.res, g_gpu.tex_fast_pq_nits.res };
            const resource_usage u_uav[2] = { resource_usage::unordered_access, resource_usage::unordered_access };
            const resource_usage u_srv[2] = { resource_usage::shader_resource, resource_usage::shader_resource };
            EmitSafeBarriers(cmd, 2, bar_srv, u_uav, u_srv);

            const resource bar_rw[4] = {
                g_gpu.tex_row_hist_count.res, g_gpu.tex_row_hist_offset10.res,
                g_gpu.tex_row_hist_max_nits.res, g_gpu.tex_row_meta.res
            };
            const resource_usage u_uav4[4] = {
                resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access
            };
            EmitSafeBarriers(cmd, 4, bar_rw, u_uav4, u_uav4);

            const resource_view srvs[3] = { active_src_srv, g_gpu.tex_apl_prev.srv, g_gpu.tex_fast_pq_nits.srv };
            const resource_view uavs[4] = {
                g_gpu.tex_row_hist_count.uav, g_gpu.tex_row_hist_offset10.uav,
                g_gpu.tex_row_hist_max_nits.uav, g_gpu.tex_row_meta.uav
            };
            DispatchEotfStage(cmd, g_gpu.st_build, cb, srvs, 3, uavs, 4, smps,
                              cb.TileCountX, cb.RollingRowSlots, 1);
            EmitSafeBarriers(cmd, 2, bar_srv, u_srv, u_uav);
        }

        // Pass 3: CS_SolveSmoothAndBuildLUT
        {
            const resource bar_srv[7] = {
                g_gpu.tex_apl_prev.res, g_gpu.tex_row_hist_count.res, g_gpu.tex_row_hist_offset10.res,
                g_gpu.tex_row_hist_max_nits.res, g_gpu.tex_row_meta.res, g_gpu.tex_apl_clock.res,
                g_gpu.tex_hud_apl.res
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
            EmitSafeBarriers(cmd, 7, bar_srv, u_uav, u_srv);

            const resource_view srvs[8] = {
                active_src_srv, g_gpu.tex_apl_prev.srv, g_gpu.tex_row_hist_count.srv,
                g_gpu.tex_row_hist_offset10.srv, g_gpu.tex_row_hist_max_nits.srv,
                g_gpu.tex_row_meta.srv, g_gpu.tex_apl_clock.srv,
                g_gpu.tex_hud_apl.srv
            };
            const resource_view uavs[8] = {
                g_gpu.tex_apl.uav, g_gpu.tex_boost_params.uav, g_gpu.tex_apl_instant.uav,
                g_gpu.tex_pq_frame_nits.uav, g_gpu.tex_pq_frame_boost.uav,
                g_gpu.tex_neural_prev.uav, g_gpu.tex_neural_clock.uav, g_gpu.tex_neural_state.uav
            };
            DispatchEotfStage(cmd, g_gpu.st_solve, cb, srvs, 8, uavs, 8, smps, 2, 1, 1);

            // Restore Pass-3 SRVs back to UAV AND emit explicit inter-frame UAV barriers on persistent
            // neural motion textures (`tex_neural_prev`, `tex_neural_clock`) that stay in UAV across frames.
            const resource bar_post_solve[9] = {
                g_gpu.tex_apl_prev.res, g_gpu.tex_row_hist_count.res, g_gpu.tex_row_hist_offset10.res,
                g_gpu.tex_row_hist_max_nits.res, g_gpu.tex_row_meta.res, g_gpu.tex_apl_clock.res,
                g_gpu.tex_hud_apl.res,
                g_gpu.tex_neural_prev.res, g_gpu.tex_neural_clock.res
            };
            const resource_usage post_solve_old[9] = {
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource,
                resource_usage::shader_resource,
                resource_usage::unordered_access, resource_usage::unordered_access
            };
            const resource_usage post_solve_new[9] = {
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access,
                resource_usage::unordered_access,
                resource_usage::unordered_access, resource_usage::unordered_access
            };
            EmitSafeBarriers(cmd, 9, bar_post_solve, post_solve_old, post_solve_new);
        }

        // Passes 4-6: Highlight Contrast + CS_MainBoost
        {
            const bool run_main_bilateral = (cfg_snap.boost_mode != 0 && cfg_snap.enable_eotf_boost &&
                                             cfg_snap.highlight_contrast_strength > 0.01f && eff_rolloff > 0.0f);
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
            EmitSafeBarriers(cmd, run_main_bilateral ? 6u : 7u, bar_main, u_uav, u_srv);

            if (run_main_bilateral) {
                const resource_view srvs_h[3] = { active_src_srv, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv };
                const resource_view uavs_h[1] = { g_gpu.tex_hlpq_b.uav };
                DispatchEotfStage(cmd, g_gpu.st_hl_h, cb, srvs_h, 3, uavs_h, 1, smps,
                                  (cb.HalfWidth + 31u) / 32u, (cb.HalfHeight + 3u) / 4u, 1);

                EmitSafeBarrier(cmd, g_gpu.tex_hlpq_b.res, resource_usage::unordered_access, resource_usage::shader_resource);
                const resource_view srvs_v[2] = { g_gpu.tex_hlpq_b.srv, g_gpu.tex_boost_params.srv };
                const resource_view uavs_v[1] = { g_gpu.tex_hlpq_a.uav };
                DispatchEotfStage(cmd, g_gpu.st_hl_v, cb, srvs_v, 2, uavs_v, 1, smps,
                                  (cb.HalfWidth + 15u) / 16u, (cb.HalfHeight + 127u) / 128u, 1);
                EmitSafeBarrierPair(cmd,
                    g_gpu.tex_hlpq_b.res, resource_usage::shader_resource, resource_usage::unordered_access,
                    g_gpu.tex_hlpq_a.res, resource_usage::unordered_access, resource_usage::shader_resource);
            }

            const resource_view direct_uav = (use_direct_target_srv && !need_clean_shot_copy &&
                                              !cfg_snap.enable_neural_sharpen && g_gpu.st_main_inplace.pipe.handle != 0)
                ? GetOrCreateTargetUavLocked(dev, target_res, tdesc, is_swapchain_bb)
                : resource_view{ 0 };
            if (out_hl_stats)
                out_hl_stats->main_used_uav = (direct_uav.handle != 0);
            if (direct_uav.handle != 0) {
                EmitSafeBarrier(cmd, target_res, resource_usage::shader_resource, resource_usage::unordered_access);
                const resource_view srvs_ip[7] = {
                    g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                    g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                    g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                };
                const resource_view uavs_ip[1] = { direct_uav };
                DispatchEotfStage(cmd, g_gpu.st_main_inplace, cb, srvs_ip, 7, uavs_ip, 1, smps,
                                  (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1);

                if (is_before_hud && g_gpu.st_hud_apl.pipe.handle != 0 && g_gpu.tex_hud_apl.uav.handle != 0) {
                    // Measure post-boost Pre-UI 3D APL (Pass 0) so Post-UI Pass 1 can isolate exact HUD APL delta
                    EmitSafeBarrier(cmd, target_res, resource_usage::unordered_access, resource_usage::shader_resource);
                    EotfAddonCB cb_hud = cb;
                    cb_hud.HudMeasurePass = 0u;
                    const resource_view srvs_hud[1] = { active_src_srv };
                    const resource_view uavs_hud[1] = { g_gpu.tex_hud_apl.uav };
                    DispatchEotfStage(cmd, g_gpu.st_hud_apl, cb_hud, srvs_hud, 1, uavs_hud, 1, smps, 1, 1, 1);
                    EmitSafeBarrier(cmd, g_gpu.tex_hud_apl.res, resource_usage::unordered_access, resource_usage::unordered_access);
                    EmitSafeBarrier(cmd, target_res, resource_usage::shader_resource, target_state);
                    g_need_postui_hud_measure.store(true, std::memory_order_release);
                    g_hud_apl_cleared.store(false, std::memory_order_release);
                } else {
                    EmitSafeBarrier(cmd, target_res, resource_usage::unordered_access, target_state);
                }
            } else {
                const resource_view srvs_m[8] = {
                    active_src_srv, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                    g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                    g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                };
                const resource_view uavs_m[1] = { out_tex.uav };
                DispatchEotfStage(cmd, g_gpu.st_main, cb, srvs_m, 8, uavs_m, 1, smps,
                                  (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1);

                const resource copy_res[2] = { out_tex.res, target_res };
                const resource_usage target_cur_st = use_direct_target_srv ? resource_usage::shader_resource : target_state;
                const resource_usage copy_old[2] = { resource_usage::unordered_access, target_cur_st };
                const resource_usage copy_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
                EmitSafeBarriers(cmd, 2, copy_res, copy_old, copy_mid);
                cmd->copy_resource(out_tex.res, target_res);
                if (is_before_hud && g_gpu.st_hud_apl.pipe.handle != 0 && g_gpu.tex_hud_apl.uav.handle != 0 && out_tex.srv.handle != 0) {
                    const resource_usage copy_done[2] = { resource_usage::shader_resource, target_state };
                    EmitSafeBarriers(cmd, 2, copy_res, copy_mid, copy_done);
                    EotfAddonCB cb_hud = cb;
                    cb_hud.HudMeasurePass = 0u;
                    const resource_view srvs_hud[1] = { out_tex.srv };
                    const resource_view uavs_hud[1] = { g_gpu.tex_hud_apl.uav };
                    DispatchEotfStage(cmd, g_gpu.st_hud_apl, cb_hud, srvs_hud, 1, uavs_hud, 1, smps, 1, 1, 1);
                    EmitSafeBarrierPair(cmd,
                        g_gpu.tex_hud_apl.res, resource_usage::unordered_access, resource_usage::unordered_access,
                        out_tex.res, resource_usage::shader_resource, resource_usage::unordered_access);
                    g_need_postui_hud_measure.store(true, std::memory_order_release);
                    g_hud_apl_cleared.store(false, std::memory_order_release);
                } else {
                    const resource_usage copy_done[2] = { resource_usage::unordered_access, target_state };
                    EmitSafeBarriers(cmd, 2, copy_res, copy_mid, copy_done);
                }
            }

            // Multi-handoff DLSS-G consistency: replay Pass 6 using the exact solved frame LUT onto
            // Streamline's pre-UI HUDLess leaf copies (rebuilding half-res bilateral base ONCE per unique
            // pre-UI snapshot, ordering UAV-capable primaries first, batching barriers, and DMA-copying
            // boosted output to pixel-identical sibling leaves).
            if (!is_before_hud && hudless_replays && !hudless_replays->empty()) {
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
                        EmitSafeBarrier(cmd, out_tex.res, resource_usage::copy_source, resource_usage::unordered_access);
                        out_tex_in_copy_source = false;
                    }
                    if (cached_hl_in_copy_source) {
                        EmitSafeBarrier(cmd, cached_hl_src, resource_usage::copy_source, cached_hl_orig_state);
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

                // Pick an eotf_io.src scratch slot that NEVER clobbers the Post-UI clean screenshot slot
                // captured for this frame (`captured_src_slot` / `tr->pending_src_slot`).
                const int hl_scratch_slot = (captured_src_slot == 0) ? 1 : 0;
                Tex2D &hl_scratch_tex = g_gpu.eotf_io.src[hl_scratch_slot];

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
                            EmitSafeBarrier(cmd, ht.res, ht.state, resource_usage::copy_dest);
                            cmd->copy_resource(out_tex.res, ht.res);
                            if (!has_next_matching_sibling) {
                                EmitSafeBarrierPair(cmd,
                                    out_tex.res, resource_usage::copy_source, resource_usage::unordered_access,
                                    ht.res, resource_usage::copy_dest, ht.state);
                                out_tex_in_copy_source = false;
                            } else {
                                EmitSafeBarrier(cmd, ht.res, resource_usage::copy_dest, ht.state);
                            }
                            if (out_hl_stats) out_hl_stats->dma_copies++;
                            record_leaf_diag(pe, 4u);
                            continue;
                        }
                        if (cached_hl_in_copy_source && cached_hl_src.handle != 0 && cached_hl_src.handle != ht.res.handle) {
                            EmitSafeBarrier(cmd, ht.res, ht.state, resource_usage::copy_dest);
                            cmd->copy_resource(cached_hl_src, ht.res);
                            if (!has_next_matching_sibling) {
                                EmitSafeBarrierPair(cmd,
                                    cached_hl_src, resource_usage::copy_source, cached_hl_orig_state,
                                    ht.res, resource_usage::copy_dest, ht.state);
                                cached_hl_in_copy_source = false;
                            } else {
                                EmitSafeBarrier(cmd, ht.res, resource_usage::copy_dest, ht.state);
                            }
                            if (out_hl_stats) out_hl_stats->dma_copies++;
                            record_leaf_diag(pe, 4u);
                            continue;
                        }
                    }

                    flush_held_copy_sources();

                    EotfAddonCB cb_h = cb;
                    cb_h.EffectiveInputMode = pe.h_mode;
                    cb_h.ShowOSD = 0u;
                    cb_h.UseHudAplDelta = 0u;

                    resource_usage cur_h_st = ht.state;
                    bool scratch_copied = false;
                    const auto copy_ht_to_scratch = [&]() -> bool {
                        if (scratch_copied) return true;
                        if (need_clean_shot_copy || g_shot_ctrl.IsCaptureActive() ||
                            !hl_scratch_tex.srv.handle || h_norm_fmt != g_gpu.eotf_io.fmt)
                            return false;
                        // Invalidate clean-screenshot state on the scratch slot so Pre-UI HUDLess pixels
                        // can never be served as a Post-UI clean screenshot on Present.
                        g_gpu.eotf_io.slot_valid[hl_scratch_slot] = false;
                        if (g_gpu.eotf_io.last_captured_slot == hl_scratch_slot)
                            g_gpu.eotf_io.last_captured_slot = (captured_src_slot >= 0) ? captured_src_slot : -1;
                        EmitSafeBarrierPair(cmd,
                            ht.res, cur_h_st, resource_usage::copy_source,
                            hl_scratch_tex.res, resource_usage::shader_resource, resource_usage::copy_dest);
                        cmd->copy_resource(ht.res, hl_scratch_tex.res);
                        EmitSafeBarrier(cmd, hl_scratch_tex.res, resource_usage::copy_dest, resource_usage::shader_resource);
                        cur_h_st = resource_usage::copy_source;
                        scratch_copied = true;
                        return true;
                    };

                    if (need_hl_bilateral && (ht.snapshot_key == 0 || hl_bilateral_snap_key != ht.snapshot_key)) {
                        resource_view hl_src = pe.srv;
                        if (hl_src.handle != 0) {
                            EmitSafeBarrier(cmd, ht.res, cur_h_st, resource_usage::shader_resource);
                            cur_h_st = resource_usage::shader_resource;
                        } else if (copy_ht_to_scratch()) {
                            hl_src = hl_scratch_tex.srv;
                        }
                        if (hl_src.handle != 0) {
                            EmitSafeBarrier(cmd, g_gpu.tex_hlpq_a.res, resource_usage::shader_resource, resource_usage::unordered_access);
                            const resource_view srvs_h[3] = { hl_src, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv };
                            const resource_view uavs_h[1] = { g_gpu.tex_hlpq_b.uav };
                            DispatchEotfStage(cmd, g_gpu.st_hl_h, cb_h, srvs_h, 3, uavs_h, 1, smps,
                                              (cb_h.HalfWidth + 31u) / 32u, (cb_h.HalfHeight + 3u) / 4u, 1);

                            EmitSafeBarrier(cmd, g_gpu.tex_hlpq_b.res, resource_usage::unordered_access, resource_usage::shader_resource);
                            const resource_view srvs_v[2] = { g_gpu.tex_hlpq_b.srv, g_gpu.tex_boost_params.srv };
                            const resource_view uavs_v[1] = { g_gpu.tex_hlpq_a.uav };
                            DispatchEotfStage(cmd, g_gpu.st_hl_v, cb_h, srvs_v, 2, uavs_v, 1, smps,
                                              (cb_h.HalfWidth + 15u) / 16u, (cb_h.HalfHeight + 127u) / 128u, 1);
                            EmitSafeBarrierPair(cmd,
                                g_gpu.tex_hlpq_b.res, resource_usage::shader_resource, resource_usage::unordered_access,
                                g_gpu.tex_hlpq_a.res, resource_usage::unordered_access, resource_usage::shader_resource);
                            hl_bilateral_snap_key = ht.snapshot_key;
                            if (out_hl_stats) out_hl_stats->bilateral_runs++;
                        }
                    }

                    if (pe.uav.handle != 0) {
                        EmitSafeBarrier(cmd, ht.res, cur_h_st, resource_usage::unordered_access);
                        const resource_view srvs_ip[7] = {
                            g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                            g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                            g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                        };
                        const resource_view uavs_ip[1] = { pe.uav };
                        DispatchEotfStage(cmd, g_gpu.st_main_inplace, cb_h, srvs_ip, 7, uavs_ip, 1, smps,
                                          (cb_h.BufferWidth + 15u) / 16u, (cb_h.BufferHeight + 15u) / 16u, 1);
                        if (out_hl_stats) out_hl_stats->uav_dispatches++;
                        record_leaf_diag(pe, 1u);
                        if (has_next_matching_sibling) {
                            EmitSafeBarrier(cmd, ht.res, resource_usage::unordered_access, resource_usage::copy_source);
                            cached_hl_snap_key = ht.snapshot_key;
                            cached_hl_norm_fmt = h_norm_fmt;
                            cached_hl_src = ht.res;
                            cached_hl_orig_state = ht.state;
                            cached_hl_in_copy_source = true;
                        } else {
                            EmitSafeBarrier(cmd, ht.res, resource_usage::unordered_access, ht.state);
                        }
                    } else if (h_norm_fmt == g_gpu.eotf_io.fmt && out_tex.uav.handle != 0) {
                        resource_view replay_src = pe.srv;
                        bool used_copy_in = false;
                        if (replay_src.handle != 0) {
                            EmitSafeBarrier(cmd, ht.res, cur_h_st, resource_usage::shader_resource);
                            cur_h_st = resource_usage::shader_resource;
                        } else if (copy_ht_to_scratch()) {
                            replay_src = hl_scratch_tex.srv;
                            used_copy_in = true;
                        }
                        if (replay_src.handle != 0) {
                            const resource_view srvs_m[8] = {
                                replay_src, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_apl_instant.srv,
                                g_gpu.tex_pq_frame_nits.srv, g_gpu.tex_pq_frame_boost.srv,
                                g_gpu.tex_hlpq_a.srv, g_gpu.tex_neural_state.srv
                            };
                            const resource_view uavs_m[1] = { out_tex.uav };
                            DispatchEotfStage(cmd, g_gpu.st_main, cb_h, srvs_m, 8, uavs_m, 1, smps,
                                              (cb_h.BufferWidth + 15u) / 16u, (cb_h.BufferHeight + 15u) / 16u, 1);
                            if (out_hl_stats) {
                                if (used_copy_in) out_hl_stats->copy_in_dispatches++;
                                else out_hl_stats->srv_out_dispatches++;
                            }
                            record_leaf_diag(pe, used_copy_in ? 3u : 2u);
                            EmitSafeBarrierPair(cmd,
                                out_tex.res, resource_usage::unordered_access, resource_usage::copy_source,
                                ht.res, cur_h_st, resource_usage::copy_dest);
                            cmd->copy_resource(out_tex.res, ht.res);
                            if (has_next_matching_sibling) {
                                EmitSafeBarrier(cmd, ht.res, resource_usage::copy_dest, ht.state);
                                cached_hl_snap_key = ht.snapshot_key;
                                cached_hl_norm_fmt = h_norm_fmt;
                                cached_hl_src = { 0 };
                                out_tex_in_copy_source = true;
                            } else {
                                EmitSafeBarrierPair(cmd,
                                    out_tex.res, resource_usage::copy_source, resource_usage::unordered_access,
                                    ht.res, resource_usage::copy_dest, ht.state);
                            }
                        } else {
                            EmitSafeBarrier(cmd, ht.res, cur_h_st, ht.state);
                            record_leaf_diag(pe, 0u);
                        }
                    } else {
                        EmitSafeBarrier(cmd, ht.res, cur_h_st, ht.state);
                        record_leaf_diag(pe, 0u);
                    }
                }
                flush_held_copy_sources();
            }

            EmitSafeBarriers(cmd, 7, bar_main, u_srv, u_uav);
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
            } else if (is_immediate && queue_for_wait) {
                g_gpu.ts_in_flight[ts_slot] = true;
                g_gpu.ts_fence_token[ts_slot] = 0;
                g_gpu.ts_fence_val[ts_slot] = 0;
                g_gpu.last_imm_ts_slot = ts_slot;
            }
        }
    }

    return true;
}

bool RunHudAplMeasureOnTarget(command_list *cmd, command_queue *queue_for_wait, device *dev,
                              resource target_res, resource_usage target_state, uint32_t measure_pass) {
    (void)queue_for_wait;
    if (!cmd || !IsD3D12Device(dev))
        return false;

    if (measure_pass >= 2u) {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        if (!g_gpu.eotf_initialized || !g_gpu.eotf_persistent_ready ||
            !g_gpu.st_hud_apl.pipe.handle || !g_gpu.tex_hud_apl.uav.handle || !g_gpu.tex_apl.srv.handle) {
            g_hud_apl_cleared.store(true, std::memory_order_release);
            g_need_postui_hud_measure.store(false, std::memory_order_release);
            return false;
        }
        EotfAddonCB cb = {};
        cb.HudMeasurePass = 2u;
        const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };
        EmitSafeBarrier(cmd, g_gpu.tex_apl.res, resource_usage::unordered_access, resource_usage::shader_resource);
        const resource_view srvs[1] = { g_gpu.tex_apl.srv };
        const resource_view uavs[1] = { g_gpu.tex_hud_apl.uav };
        DispatchEotfStage(cmd, g_gpu.st_hud_apl, cb, srvs, 1, uavs, 1, smps, 1, 1, 1);
        EmitSafeBarrierPair(cmd,
            g_gpu.tex_hud_apl.res, resource_usage::unordered_access, resource_usage::unordered_access,
            g_gpu.tex_apl.res, resource_usage::shader_resource, resource_usage::unordered_access);
        g_hud_apl_cleared.store(true, std::memory_order_release);
        g_need_postui_hud_measure.store(false, std::memory_order_release);
        return true;
    }

    if (!target_res.handle)
        return false;
    const resource_desc tdesc = dev->get_resource_desc(target_res);
    if (tdesc.type != resource_type::texture_2d || !IsSwapchainHdrFormat(tdesc.texture.format))
        return false;

    const int eff_mode = DetectSwapchainInputMode(
        static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire)),
        tdesc.texture.format);
    if (eff_mode != 0 && eff_mode != 1)
        return false;

    bool is_swapchain_bb = false;
    {
        std::shared_lock<std::shared_mutex> rlock(g_res_mutex);
        is_swapchain_bb = (g_swapchain_backbuffers.find(target_res.handle) != g_swapchain_backbuffers.end());
    }

    EotfConfig cfg_snap;
    float eff_rolloff = fo32_runtime::kMonitorDefaultRollOffNits;
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        cfg_snap = g_eotf_cfg;
        eff_rolloff = EffectiveEotfRollOffNitsLocked();
    }

    std::lock_guard<std::mutex> glock(g_gpu_mutex);
    if (!EnsureEotfPipelinesLocked(dev) || !EnsureEotfPersistentTexturesLocked(dev) ||
        !g_gpu.st_hud_apl.pipe.handle || !g_gpu.tex_hud_apl.uav.handle)
        return false;

    const EotfAddonCB cb = BuildEotfAddonCB(tdesc.texture.width, tdesc.texture.height,
                                            cfg_snap, eff_rolloff, eff_mode, 0u, 203.0f, 1, measure_pass);
    const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };
    const resource_view direct_srv = GetOrCreateTargetSrvLocked(dev, target_res, tdesc, is_swapchain_bb);

    if (direct_srv.handle != 0) {
        EmitSafeBarrier(cmd, target_res, target_state, resource_usage::shader_resource);
        const resource_view srvs[1] = { direct_srv };
        const resource_view uavs[1] = { g_gpu.tex_hud_apl.uav };
        DispatchEotfStage(cmd, g_gpu.st_hud_apl, cb, srvs, 1, uavs, 1, smps, 1, 1, 1);
        EmitSafeBarrierPair(cmd,
            g_gpu.tex_hud_apl.res, resource_usage::unordered_access, resource_usage::unordered_access,
            target_res, resource_usage::shader_resource, target_state);
    } else {
        const format norm_fmt = NormalizeColorViewFormat(tdesc.texture.format);
        if (!g_gpu.hud_measure_copy.valid() ||
            g_gpu.hud_measure_copy.width != tdesc.texture.width ||
            g_gpu.hud_measure_copy.height != tdesc.texture.height ||
            g_gpu.hud_measure_copy.fmt != norm_fmt ||
            !g_gpu.hud_measure_copy.srv.handle) {
            RetireTexLocked(dev, g_gpu.hud_measure_copy, true);
            if (!CreateTex(dev, tdesc.texture.width, tdesc.texture.height, norm_fmt,
                           resource_usage::shader_resource | resource_usage::copy_dest,
                           resource_usage::shader_resource, true, false,
                           g_gpu.hud_measure_copy, "FO32_HudMeasureCopy"))
                return false;
        }
        const resource copy_res[2] = { target_res, g_gpu.hud_measure_copy.res };
        const resource_usage old_u[2] = { target_state, resource_usage::shader_resource };
        const resource_usage mid_u[2] = { resource_usage::copy_source, resource_usage::copy_dest };
        const resource_usage done_u[2] = { target_state, resource_usage::shader_resource };
        EmitSafeBarriers(cmd, 2, copy_res, old_u, mid_u);
        cmd->copy_resource(target_res, g_gpu.hud_measure_copy.res);
        EmitSafeBarriers(cmd, 2, copy_res, mid_u, done_u);
        const resource_view srvs[1] = { g_gpu.hud_measure_copy.srv };
        const resource_view uavs[1] = { g_gpu.tex_hud_apl.uav };
        DispatchEotfStage(cmd, g_gpu.st_hud_apl, cb, srvs, 1, uavs, 1, smps, 1, 1, 1);
        EmitSafeBarrier(cmd, g_gpu.tex_hud_apl.res, resource_usage::unordered_access, resource_usage::unordered_access);
    }

    g_hud_apl_cleared.store(false, std::memory_order_release);
    return true;
}

#endif // WUWA_INCLUDE_EOTF

void OnDestroyResource(device *dev, resource res) {
    if (!res.handle) return;
    if (g_gpu.MayHaveTargetViewFast(res.handle)) {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        bool erased_cache = false;
        auto sit = g_gpu.target_srv_cache.find(res.handle);
        if (sit != g_gpu.target_srv_cache.end()) {
            if (sit->second.handle)
                RetireResourceViewLocked(dev, sit->second, true);
            g_gpu.target_srv_cache.erase(sit);
            erased_cache = true;
        }
        auto uit = g_gpu.target_uav_cache.find(res.handle);
        if (uit != g_gpu.target_uav_cache.end()) {
            if (uit->second.handle)
                RetireResourceViewLocked(dev, uit->second, true);
            g_gpu.target_uav_cache.erase(uit);
            erased_cache = true;
        }
        if (erased_cache)
            g_gpu.RefreshTargetCacheFastLocked();
    }
#if WUWA_INCLUDE_EOTF
    OnDestroyResourceEotfCleanup(res);
#endif
}

// ============================================================================
// Unified Lock-Free DX12 Command List Tracking & State Restoration
// ============================================================================

inline CmdTrack *GetOrCreateTrack(command_list *cmd) {
    if (!cmd || !IsD3D12Device(cmd->get_device()))
        return nullptr;
    CmdTrack *tr = cmd->get_private_data<CmdTrack>();
    if (!tr) {
        tr = cmd->create_private_data<CmdTrack>();
        if (tr)
            tr->tracked_from_reset = false;
    }
    return tr;
}

inline bool PreUIHookActive() {
    const bool need_pre_ui = BloomActive()
#if WUWA_INCLUDE_EOTF
        || (EotfPreUIActive() && !g_det.ring_owns_preui_eotf.load(std::memory_order_acquire))
#endif
        ;
    return !t_in_addon_dispatch &&
           !YieldedToUnified() &&
           g_gpu.bb_width.load(std::memory_order_relaxed) != 0 &&
           need_pre_ui &&
           !g_ran_pre_ui_this_frame.load(std::memory_order_relaxed);
}

void OnInitPipeline(device *dev, pipeline_layout layout, uint32_t subobject_count,
                    const pipeline_subobject *subobjects, pipeline pipe) {
    if (t_in_addon_dispatch || !IsD3D12Device(dev) || !subobjects || !pipe.handle) return;

    bool is_blended = false;
    bool is_ui_hash = false;
    bool is_output_hash = false;
    bool is_compute = false;
#if WUWA_INCLUDE_EOTF
    bool is_video_hash = false;
#endif
    int ps_idx = -1;
    uint32_t ps_hash = 0;

    for (uint32_t i = 0; i < subobject_count; ++i) {
        if (subobjects[i].type == pipeline_subobject_type::compute_shader && subobjects[i].data) {
            const auto *cs = static_cast<const shader_desc *>(subobjects[i].data);
            if (cs->code && cs->code_size > 0)
                is_compute = true;
        } else if (subobjects[i].type == pipeline_subobject_type::blend_state && subobjects[i].data) {
            const auto *bs = static_cast<const blend_desc *>(subobjects[i].data);
            if (bs->blend_enable[0])
                is_blended = true;
        } else if (subobjects[i].type == pipeline_subobject_type::pixel_shader && subobjects[i].data) {
            const auto *ps = static_cast<const shader_desc *>(subobjects[i].data);
            if (ps->code && ps->code_size > 0) {
                ps_idx = static_cast<int>(i);
                ps_hash = ComputeCRC32(static_cast<const uint8_t *>(ps->code), ps->code_size);
                if (IsKnownWuWaUIHash(ps_hash))
                    is_ui_hash = true;
                if (IsKnownWuWaOutputHash(ps_hash))
                    is_output_hash = true;
#if WUWA_INCLUDE_EOTF
                if (IsKnownWuWaVideoHash(ps_hash))
                    is_video_hash = true;
#endif
            }
        }
    }

    if (is_blended || is_ui_hash || is_output_hash || is_compute
#if WUWA_INCLUDE_EOTF
        || is_video_hash
#endif
        ) {
        std::unique_lock<std::shared_mutex> lock(g_pipe_mutex);
        if (is_blended) g_blended_pipelines.insert(pipe.handle);
        if (is_ui_hash) g_ui_hash_pipelines.insert(pipe.handle);
        if (is_output_hash) g_output_hash_pipelines.insert(pipe.handle);
        if (is_compute) g_compute_pipelines.insert(pipe.handle);
#if WUWA_INCLUDE_EOTF
        if (is_video_hash) g_video_hash_pipelines[pipe.handle] = ps_hash;
#endif
        g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
    }

    if (!YieldedToUnified() && layout.handle && ps_idx >= 0) {
        const bool match_live = (ps_hash == kWuWaBloomCombineHashLive);
        const bool match_legacy = (ps_hash == kWuWaBloomCombineHashLegacy);
        if (match_live || match_legacy) {
            const wu_bloom_dxil::BlobView *blobs = match_live
                ? wu_bloom_dxil::kVariantsShift1
                : wu_bloom_dxil::kVariantsShift0;

            NativeBloomClones entry;
            entry.ps_hash = ps_hash;
            std::vector<pipeline_subobject> cloned(subobjects, subobjects + subobject_count);
            bool all_ok = true;
            {
                ScopedAddonDispatch guard;
                for (int v = 0; v < 4; ++v) {
                    shader_desc ps_override = {};
                    ps_override.code = blobs[v].data;
                    ps_override.code_size = blobs[v].size;
                    cloned[ps_idx].data = &ps_override;
                    cloned[ps_idx].count = 1;
                    if (!dev->create_pipeline(layout, subobject_count, cloned.data(), &entry.variants[v]) || !entry.variants[v].handle) {
                        all_ok = false;
                        break;
                    }
                }
            }

            if (all_ok) {
                {
                    std::unique_lock<std::shared_mutex> nlock(g_native_bloom_mutex);
                    g_native_bloom_psos[pipe.handle] = entry;
                    const uint64_t fast = (g_native_bloom_psos.size() == 1) ? pipe.handle : 1ull;
                    g_native_bloom_fast_handle.store(fast, std::memory_order_release);
                }
                g_native_bloom_last_hash.store(ps_hash, std::memory_order_relaxed);
            } else {
                for (int v = 0; v < 4; ++v) {
                    if (entry.variants[v].handle)
                        dev->destroy_pipeline(entry.variants[v]);
                }
            }
        }
    }
}

void OnDestroyPipeline(device *dev, pipeline pipe) {
    if (!pipe.handle || !IsD3D12Device(dev)) return;
    {
        std::unique_lock<std::shared_mutex> lock(g_pipe_mutex);
        const bool removed_any =
            (g_blended_pipelines.erase(pipe.handle) > 0) |
            (g_ui_hash_pipelines.erase(pipe.handle) > 0) |
            (g_output_hash_pipelines.erase(pipe.handle) > 0) |
            (g_compute_pipelines.erase(pipe.handle) > 0)
#if WUWA_INCLUDE_EOTF
            | (g_video_hash_pipelines.erase(pipe.handle) > 0)
#endif
            ;
        if (removed_any)
            g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
    }

    NativeBloomClones removed;
    bool had_clone = false;
    bool now_empty = false;
    {
        std::unique_lock<std::shared_mutex> nlock(g_native_bloom_mutex);
        auto it = g_native_bloom_psos.find(pipe.handle);
        if (it != g_native_bloom_psos.end()) {
            removed = it->second;
            g_native_bloom_psos.erase(it);
            had_clone = true;
            now_empty = g_native_bloom_psos.empty();
            const uint64_t fast = now_empty ? 0ull : (g_native_bloom_psos.size() == 1 ? g_native_bloom_psos.begin()->first : 1ull);
            g_native_bloom_fast_handle.store(fast, std::memory_order_release);
        }
    }
    if (now_empty) {
        g_native_bloom_last_hash.store(0, std::memory_order_relaxed);
        g_native_bloom_used_this_frame.store(false, std::memory_order_relaxed);
        g_native_bloom_used_display.store(false, std::memory_order_relaxed);
    }
    if (had_clone && dev) {
        for (int v = 0; v < 4; ++v) {
            if (removed.variants[v].handle)
                dev->destroy_pipeline(removed.variants[v]);
        }
    }
}

void OnInitCommandList(command_list *cmd) {
    if (!cmd || !IsD3D12Device(cmd->get_device())) return;
    if (CmdTrack *tr = cmd->create_private_data<CmdTrack>())
        tr->ResetForReuse(TrackingActive());
}

void OnResetCommandList(command_list *cmd) {
    if (!cmd) return;
    if (CmdTrack *tr = cmd->get_private_data<CmdTrack>())
        tr->ResetForReuse(TrackingActive());
}

void OnDestroyCommandList(command_list *cmd) {
    if (cmd && IsD3D12Device(cmd->get_device()))
        cmd->destroy_private_data<CmdTrack>();
}

void InvalidateTablesOutsideRange(uint64_t &mask,
                                  const std::array<descriptor_table, kMaxTrackedTableSlots> &tables,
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

void ReplayTrackedTableRuns(command_list *cmd, shader_stage stage, pipeline_layout layout,
                            uint64_t mask, const std::array<descriptor_table, kMaxTrackedTableSlots> &tables) {
    uint32_t slot = 0;
    while (slot < kMaxTrackedTableSlots) {
        if ((mask & (1ull << slot)) == 0) {
            ++slot;
            continue;
        }
        const uint32_t run_start = slot;
        while (slot < kMaxTrackedTableSlots && (mask & (1ull << slot)) != 0)
            ++slot;
        cmd->bind_descriptor_tables(stage, layout, run_start, slot - run_start, &tables[run_start]);
    }
}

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

uint64_t GetViewResourceHandleAny(device *dev, resource_view view, CmdTrack *tr = nullptr) {
    if (!view.handle) return 0;
#if WUWA_INCLUDE_EOTF
    return ResolveViewInfo(dev, view, tr).res;
#else
    (void)tr;
    return dev ? dev->get_resource_from_view(view).handle : 0;
#endif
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
                    tr->curr_res0 = { 0 };
                    tr->curr_rtv_fmt = format::unknown;
                    tr->rtv_is_fullres_color = false;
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

void ReplayTrackedRootDescs(command_list *cmd, ID3D12GraphicsCommandList *raw_cl,
                            shader_stage stage, pipeline_layout layout,
                            const std::array<RootDescEntry, kMaxTrackedRootDescs> &arr, uint32_t cnt) {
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

void ReplayTrackedConstants(command_list *cmd, shader_stage stage, pipeline_layout layout,
                            const std::array<PushedConstEntry, kMaxTrackedConstEntries> &arr, uint32_t cnt) {
    for (uint32_t i = 0; i < cnt; ++i) {
        const auto &c = arr[i];
        uint64_t m = c.dirty_mask;
        while (m != 0) {
            const uint32_t run_start = static_cast<uint32_t>(std::countr_zero(m));
            const uint64_t shifted   = m >> run_start;
            const uint32_t run_len   = static_cast<uint32_t>(std::countr_one(shifted));
            cmd->push_constants(stage, layout, c.param, run_start, run_len, c.values.data() + run_start);
            if (run_start + run_len >= 64u)
                break;
            m &= ~(((1ull << run_len) - 1ull) << run_start);
        }
    }
}

void RestoreGraphicsState(command_list *cmd, const CmdTrack &tr,
                          bool restore_rtvs = true, const D3D12HeapSnapshot *heap_snap = nullptr) {
    auto *raw_cl = cmd ? reinterpret_cast<ID3D12GraphicsCommandList *>(cmd->get_native()) : nullptr;

    descriptor_table heap_tables[2] = {};
    uint32_t heap_table_count = 0;
    if (tr.last_view_table.handle != 0)
        heap_tables[heap_table_count++] = tr.last_view_table;
    if (tr.last_sampler_table.handle != 0)
        heap_tables[heap_table_count++] = tr.last_sampler_table;
    RestoreD3D12DescriptorHeaps(cmd, heap_snap, heap_tables, heap_table_count);

    if (tr.gfx_root_layout.handle != 0) {
        if (tr.gfx_table_mask != 0)
            ReplayTrackedTableRuns(cmd, shader_stage::all_graphics, tr.gfx_root_layout, tr.gfx_table_mask, tr.gfx_tables);
        else
            cmd->bind_descriptor_tables(shader_stage::all_graphics, tr.gfx_root_layout, 0, 0, nullptr);

        ReplayTrackedConstants(cmd, shader_stage::all_graphics, tr.gfx_root_layout, tr.gfx_consts, tr.gfx_const_count);
        ReplayTrackedRootDescs(cmd, raw_cl, shader_stage::all_graphics, tr.gfx_root_layout,
                               tr.gfx_root_descs, tr.gfx_root_desc_count);
    }

    if (tr.comp_root_layout.handle != 0) {
        if (tr.comp_table_mask != 0)
            ReplayTrackedTableRuns(cmd, shader_stage::all_compute, tr.comp_root_layout, tr.comp_table_mask, tr.comp_tables);
        else
            cmd->bind_descriptor_tables(shader_stage::all_compute, tr.comp_root_layout, 0, 0, nullptr);

        ReplayTrackedConstants(cmd, shader_stage::all_compute, tr.comp_root_layout, tr.comp_consts, tr.comp_const_count);
        ReplayTrackedRootDescs(cmd, raw_cl, shader_stage::all_compute, tr.comp_root_layout,
                               tr.comp_root_descs, tr.comp_root_desc_count);
    }

    if (tr.last_bound_stage == pipeline_stage::all_compute && tr.comp_pipeline.handle != 0) {
        cmd->bind_pipeline(pipeline_stage::all_compute, tr.comp_pipeline);
    } else if (tr.last_bound_stage == pipeline_stage::all_ray_tracing && tr.rt_pipeline.handle != 0) {
        cmd->bind_pipeline(pipeline_stage::all_ray_tracing, tr.rt_pipeline);
    } else if (tr.gfx_pipeline.handle != 0) {
        cmd->bind_pipeline(pipeline_stage::all_graphics, tr.gfx_pipeline);
    }

    if (restore_rtvs && (tr.curr_rtv_count > 0 || tr.curr_dsv.handle != 0)) {
        uint32_t safe_rtv_count = tr.curr_rtv_count;
        while (safe_rtv_count > 0 && tr.curr_rtvs[safe_rtv_count - 1].handle == 0)
            --safe_rtv_count;
        if (safe_rtv_count > 0 || tr.curr_dsv.handle != 0) {
            cmd->bind_render_targets_and_depth_stencil(safe_rtv_count,
                                                       safe_rtv_count > 0 ? tr.curr_rtvs.data() : nullptr,
                                                       tr.curr_dsv);
        }
    }
}

uint8_t GetPipelineFlagsCached(CmdTrack *tr, pipeline pipe) {
    if (!pipe.handle) return 0;
    const uint64_t pepoch = g_pipe_cache_epoch.load(std::memory_order_acquire);
    const uint32_t slot = static_cast<uint32_t>((pipe.handle ^ (pipe.handle >> 6) ^ (pipe.handle >> 13)) & (CmdTrack::kLocalCacheSlots - 1u));
    if (tr->pipe_cache_epoch == pepoch) {
        if (tr->pipe_cache_key[slot] == pipe.handle)
            return tr->pipe_cache_flags[slot];
    } else {
        tr->pipe_cache_key.fill(0);
        tr->pipe_cache_epoch = pepoch;
    }

    uint8_t f = 0;
    {
        std::shared_lock<std::shared_mutex> lock(g_pipe_mutex);
        if (g_blended_pipelines.find(pipe.handle) != g_blended_pipelines.end()) f |= 1u;
        if (g_ui_hash_pipelines.find(pipe.handle) != g_ui_hash_pipelines.end()) f |= 2u;
        if (g_output_hash_pipelines.find(pipe.handle) != g_output_hash_pipelines.end()) f |= 4u;
        if (g_compute_pipelines.find(pipe.handle) != g_compute_pipelines.end()) f |= 8u;
#if WUWA_INCLUDE_EOTF
        if (g_video_hash_pipelines.find(pipe.handle) != g_video_hash_pipelines.end()) f |= 16u;
#endif
    }
    if (tr->pipe_cache_epoch == g_pipe_cache_epoch.load(std::memory_order_acquire)) {
        tr->pipe_cache_key[slot] = pipe.handle;
        tr->pipe_cache_flags[slot] = f;
    }
    return f;
}

bool ExecutePreUIPasses(command_list *cmd, device *dev, resource target_res, format target_fmt, resource_usage target_state) {
    command_queue *q = g_queue.load(std::memory_order_acquire);
    bool ran_any = false;
    const bool skip_bloom_for_video =
#if WUWA_INCLUDE_EOTF
        g_strict_3d_only_fast.load(std::memory_order_acquire) && IsVideoPlaybackActive();
#else
        false;
#endif
    if (BloomActive() && !skip_bloom_for_video) {
        if (RunBloomOnTarget(cmd, q, dev, target_res, target_fmt, target_state,
                             /*is_pre_ui=*/true, /*is_renodx_preui_intermediate=*/true))
            ran_any = true;
    }
#if WUWA_INCLUDE_EOTF
    if (EotfPreUIActive() && !g_det.ring_owns_preui_eotf.load(std::memory_order_acquire) && !IsVideoPlaybackActive()) {
        const bool claimed_clean = g_shot_ctrl.TryClaimCleanSlotCapture();
        if (RunEotfOnTarget(cmd, q, dev, target_res, target_state, /*is_immediate=*/false, claimed_clean,
                            /*is_before_hud=*/true, /*is_renodx_preui_intermediate=*/true)) {
            if (CmdTrack *tr = cmd ? cmd->get_private_data<CmdTrack>() : nullptr) {
                tr->preui_eotf_ran_on_res = target_res.handle;
                if (claimed_clean) tr->preui_clean_shot_this_cl = true;
                else               tr->preui_boosted_this_cl = true;
            }
            g_preui_recording_clean_frame.store(claimed_clean, std::memory_order_release);
            g_ran_pre_ui_eotf_this_frame.store(true, std::memory_order_release);
            g_ran_fp16_preui_eotf_this_frame.store(true, std::memory_order_release);
            if (!claimed_clean)
                g_fp16_preui_boost_hold_frames.store(2, std::memory_order_release);
            g_gpu.running_preui_eotf.store(true, std::memory_order_release);
            NoteBeforeHudFlightMode(4, "FP16 PreUI fallback");
            ran_any = true;
        } else if (claimed_clean) {
            g_shot_ctrl.ReleaseCleanSlotClaim();
        }
    }
#endif
    return ran_any;
}

void FlushPendingPreUI(command_list *cmd, CmdTrack *tr, resource_usage curr_state, bool allow_restore_rtvs = true) {
    if (!tr || tr->in_render_pass || (!tr->pending_post_tonemap && !tr->pending_deferred_preui))
        return;

    const bool from_tonemap = tr->pending_post_tonemap;
    const resource pending_res = from_tonemap ? tr->pending_tonemap_res : tr->pending_deferred_res;
    const format pending_fmt   = from_tonemap ? tr->pending_tonemap_fmt : tr->pending_deferred_fmt;
    const int hook_id          = from_tonemap ? 1 : (tr->pending_deferred_hook_id > 0 ? tr->pending_deferred_hook_id : 2);
    tr->pending_post_tonemap     = false;
    tr->pending_tonemap_res      = { 0 };
    tr->pending_tonemap_fmt      = format::unknown;
    tr->pending_deferred_preui   = false;
    tr->pending_deferred_res     = { 0 };
    tr->pending_deferred_fmt     = format::unknown;
    tr->pending_deferred_hook_id = 0;

    device *dev = cmd ? cmd->get_device() : g_device.load(std::memory_order_acquire);
    if (!pending_res.handle || !IsD3D12Device(dev) || !IsD3D12DirectCommandList(cmd) ||
        !tr->tracked_from_reset || YieldedToUnified())
        return;

    if (g_ran_pre_ui_this_frame.exchange(true, std::memory_order_acq_rel))
        return;

    const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
        cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
    ScopedAddonDispatch guard;
    if (ExecutePreUIPasses(cmd, dev, pending_res, pending_fmt, curr_state)) {
        const bool can_restore_rtvs = allow_restore_rtvs &&
                                      (((curr_state & resource_usage::render_target) != resource_usage::undefined) ||
                                       (tr->curr_res0.handle != pending_res.handle));
        RestoreGraphicsState(cmd, *tr, can_restore_rtvs, &heap_snap);
        g_hook_path_id.store(hook_id, std::memory_order_relaxed);
    } else {
        g_ran_pre_ui_this_frame.store(false, std::memory_order_release);
    }
}

bool TryTriggerExactUIHash(command_list *cmd, CmdTrack *tr) {
    if (!tr || !tr->tracked_from_reset || !tr->rtv_is_fullres_color || !tr->curr_res0.handle || !tr->gfx_pipeline.handle)
        return false;
    if ((GetPipelineFlagsCached(tr, tr->gfx_pipeline) & 2u) == 0)
        return false;

    g_saw_ui_this_frame.store(true, std::memory_order_relaxed);
    const bool eotf_preui =
#if WUWA_INCLUDE_EOTF
        EotfPreUIActive();
#else
        false;
#endif
    if (g_strict_3d_only_fast.load(std::memory_order_acquire) && !eotf_preui)
        return false;
    if (!PreUIHookActive())
        return false;

    const uint64_t scene_handle = g_frame_scene_res.load(std::memory_order_acquire);
    if (scene_handle == 0 || tr->curr_res0.handle != scene_handle)
        return false;

    // Never emit ResourceBarrier/Dispatch/OMSetRenderTargets inside a D3D12 render pass;
    // defer cleanly until EndRenderPass / post-render-pass barrier.
    if (tr->in_render_pass) {
        tr->pending_deferred_preui   = true;
        tr->pending_deferred_res     = tr->curr_res0;
        tr->pending_deferred_fmt     = tr->curr_rtv_fmt;
        tr->pending_deferred_hook_id = 2;
        return true;
    }

    if (g_ran_pre_ui_this_frame.exchange(true, std::memory_order_acq_rel))
        return true;

    device *dev = cmd ? cmd->get_device() : g_device.load(std::memory_order_acquire);
    if (IsD3D12Device(dev) && IsD3D12DirectCommandList(cmd)) {
        const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
            cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
        ScopedAddonDispatch guard;
        if (ExecutePreUIPasses(cmd, dev, tr->curr_res0, tr->curr_rtv_fmt, resource_usage::render_target)) {
            RestoreGraphicsState(cmd, *tr, true, &heap_snap);
            g_hook_path_id.store(2, std::memory_order_relaxed);
        } else {
            g_ran_pre_ui_this_frame.store(false, std::memory_order_release);
        }
    } else {
        g_ran_pre_ui_this_frame.store(false, std::memory_order_release);
    }
    return true;
}

void OnBarrier(command_list *cmd, uint32_t count, const resource *resources,
               const resource_usage *old_states, const resource_usage *new_states) {
    if (t_in_addon_dispatch || !cmd || count == 0 || !resources || !new_states) return;
    device *dev = cmd->get_device();
    if (YieldedToUnified() || !IsD3D12Device(dev)) return;

    CmdTrack *tr = cmd->get_private_data<CmdTrack>();
    if (!IsCmdDirectCached(cmd, tr))
        return;

    if (tr)
        InvalidateTransitionedRenderTargets(dev, tr, count, resources, new_states);

    if (tr && !tr->in_render_pass && (tr->pending_post_tonemap || tr->pending_deferred_preui) && PreUIHookActive()) {
        const uint64_t target_h = tr->pending_post_tonemap
            ? tr->pending_tonemap_res.handle
            : tr->pending_deferred_res.handle;
        for (uint32_t i = 0; i < count; ++i) {
            if (resources[i].handle == target_h) {
                FlushPendingPreUI(cmd, tr, new_states[i]);
                break;
            }
        }
    }

#if WUWA_INCLUDE_EOTF
    const int eotf_timing = g_eotf_hook_timing_fast.load(std::memory_order_acquire);
    if (!old_states || !EotfActive() || (eotf_timing != 0 && eotf_timing != 2))
        return;

    const bool track_prefg_copies = (eotf_timing == 0) ||
        (eotf_timing == 2 && g_det.any_slot_video_mode_fast.load(std::memory_order_acquire));
    if (track_prefg_copies) {
        g_det.TrackWriteStateBarriers(count, resources, old_states, new_states,
                                      IsEotfDiagLogActive(), "WuWa_GlareBloom_EOTF");
        g_det.UpdateDerivedBarriers(count, resources, old_states, new_states,
                                    [tr](uint64_t root_rh) { return tr && tr->IsRtvBound(root_rh); });
    }

    if (!tr || !tr->tracked_from_reset || tr->in_render_pass)
        return;

    const uint32_t bw  = g_gpu.bb_width.load(std::memory_order_acquire);
    const uint32_t bh  = g_gpu.bb_height.load(std::memory_order_acquire);
    const format   bbf = NormalizeColorViewFormat(static_cast<format>(g_gpu.bb_format.load(std::memory_order_acquire)));
    if (bw == 0 || bh == 0 || bbf == format::unknown) return;

    auto restore_after_barrier_dispatch = [&](resource_usage n, uint64_t rh, const D3D12HeapSnapshot &heap_snap) {
        if (tr && tr->tracked_from_reset) {
            const bool can_restore_rtvs = ((n & resource_usage::render_target) != resource_usage::undefined);
            bool target_was_bound_rtv = false;
            if (!can_restore_rtvs && tr->curr_rtv_count > 0) {
                for (uint32_t r = 0; r < tr->curr_rtv_count; ++r) {
                    if (tr->curr_rtv_res[r] == rh) {
                        target_was_bound_rtv = true;
                        break;
                    }
                }
            }
            RestoreGraphicsState(cmd, *tr, !target_was_bound_rtv, &heap_snap);
        }
    };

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

        enum class BarrierAction { None, PreFgFinalBoost, BeforeHudPreUiBoost, BeforeHud2dMenuBoost, BeforeHudPostUiMeasure };
        BarrierAction action = BarrierAction::None;
        const bool diag_on = IsEotfDiagLogActive();
        bool diag_skip_boosted = false;
        bool diag_skip_non_rtv = false;
        bool diag_wait_final = false;
        bool diag_video_boost = false;
        bool postui_capture_clean_slot = false;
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

            const bool in_ring = (g_det.locked_ring.find(rh) != g_det.locked_ring.end());
            bool active_ring_continuation = false;
            if (in_ring && !rtv_ok) {
                auto sit = g_det.ring_slots.find(rh);
                if (sit != g_det.ring_slots.end() && sit->second.handoff_idx > 0 &&
                    !g_det.IsSlotReadyForNewFrameLocked(sit->second)) {
                    active_ring_continuation = true;
                }
            }
            if (g_det.locked_ring_rtv_only && !rtv_ok && !active_ring_continuation) {
                diag_skip_non_rtv = diag_on;
            } else if (in_ring) {
                // Only trigger on buffers verified in OnPresent (never speculatively insert mid-frame RTs here)
                {
                    const bool vid_active = (eotf_timing == 2) && IsVideoPlaybackActive();
                    const bool vid_decoded = vid_active && g_saw_video_decode_this_frame.load(std::memory_order_acquire);
                    auto &slot = g_det.BeginOrAdvanceRingSlotLocked(rh, vid_active, diag_promoted_n, vid_decoded);
                    diag_h_idx = slot.handoff_idx;
                    diag_h_target = g_det.EffectiveSlotTargetLocked(slot);

                    const bool already_boosted =
                        slot.boosted ||
                        (g_det.boosted_resources.find(rh) != g_det.boosted_resources.end());
                    const bool gate_ok = g_det.locked_ring_rtv_only
                        ? !already_boosted
                        : (!g_det.boosted_this_native_frame && !already_boosted);

                    const bool before_hud_video = (eotf_timing == 2) && slot.video_mode && (diag_h_target >= 2u);
                    if (eotf_timing == 2 && !before_hud_video) {
                        if (diag_h_idx == 1u && gate_ok) {
                            slot.boosted = true;
                            g_det.boosted_this_native_frame = true;
                            g_det.last_boost_was_fullframe = (diag_h_target < 2u);
                            g_det.boosted_resources[rh] = g_det.present_seq;
                            g_det.RefreshBoostedFastLocked();
                            g_det.presents_without_prefg = 0;
                            g_det.native_eofs_without_prefg = 0;
                            g_det.last_prefg_boost_ms = GetEotfSteadyNowMs();
                            g_det.allow_standard_fallback = false;
                            action = (diag_h_target >= 2u)
                                ? BarrierAction::BeforeHudPreUiBoost
                                : BarrierAction::BeforeHud2dMenuBoost;
                        } else if (diag_h_target >= 2u && diag_h_idx >= diag_h_target) {
                            action = BarrierAction::BeforeHudPostUiMeasure;
                            if (slot.clean_for_screenshot) {
                                postui_capture_clean_slot = true;
                                slot.clean_for_screenshot = false;
                            }
                        }
                    } else {
                        if (gate_ok && diag_h_idx >= diag_h_target) {
                            slot.boosted = true;
                            g_det.boosted_this_native_frame = true;
                            g_det.last_boost_was_fullframe = true;
                            g_det.boosted_resources[rh] = g_det.present_seq;
                            g_det.presents_without_prefg = 0;
                            g_det.native_eofs_without_prefg = 0;
                            g_det.last_prefg_boost_ms = GetEotfSteadyNowMs();
                            g_det.allow_standard_fallback = false;
                            action = BarrierAction::PreFgFinalBoost;
                            diag_video_boost = before_hud_video;
                            diag_pruned_consumed = g_det.CollectHudlessReplaysLocked(
                                rh, cmd, diag_h_idx, slot.last_handoff_epoch, diag_on, hudless_replays, pruned_leaves);
                            g_det.RefreshBoostedFastLocked();
                        } else if (gate_ok && diag_h_idx < diag_h_target) {
                            diag_wait_final = diag_on;
                        } else if (already_boosted) {
                            diag_skip_boosted = diag_on;
                        }
                    }
                }
            }
        }

        if (diag_promoted_n != 0) {
            RecordEotfFlightEvent("Learned handoffs_per_frame=%u (timing=%d)", diag_promoted_n, eotf_timing);
        }
        if (diag_on && diag_promoted_n != 0) {
            char msg[192] = {};
            std::snprintf(msg, sizeof(msg),
                "WuWa_GlareBloom_EOTF [diag]: Learned multi-handoff count=%u per native frame",
                diag_promoted_n);
            reshade::log::message(reshade::log::level::info, msg);
        }

        if (diag_skip_non_rtv || diag_skip_boosted || diag_wait_final) {
            char msg[192] = {};
            if (diag_wait_final) {
                std::snprintf(msg, sizeof(msg),
                    "WuWa_GlareBloom_EOTF [diag]: Waiting for final Post-UI handoff res=0x%llX old=0x%X new=0x%X (%u/%u)",
                    static_cast<unsigned long long>(rh),
                    static_cast<unsigned int>(o),
                    static_cast<unsigned int>(n),
                    diag_h_idx, diag_h_target);
            } else {
                std::snprintf(msg, sizeof(msg),
                    "WuWa_GlareBloom_EOTF [diag]: Skipped barrier res=0x%llX old=0x%X new=0x%X reason=%s",
                    static_cast<unsigned long long>(rh),
                    static_cast<unsigned int>(o),
                    static_cast<unsigned int>(n),
                    diag_skip_boosted ? "already_boosted" : "non_rtv_handoff");
            }
            reshade::log::message(reshade::log::level::info, msg);
        }

        auto maybe_run_prefg_fallback_bloom = [&](command_queue *q, bool is_before_hud_stage,
                                                  const std::vector<DerivedReplayTarget> *replays) -> bool {
            if (!BloomActive()) return false;
            if (g_ran_pre_ui_this_frame.load(std::memory_order_acquire)) return false;
            if (g_saw_ui_this_frame.load(std::memory_order_acquire)) return false;
            if (g_pre_ui_seen_in_session.load(std::memory_order_relaxed) &&
                g_missed_pre_ui_presents.load(std::memory_order_relaxed) < kPresentFallbackDebounceFrames)
                return false;
            if (g_strict_3d_only_fast.load(std::memory_order_acquire) &&
                (!is_before_hud_stage || IsVideoPlaybackActive())) {
                g_hook_path_id.store(5, std::memory_order_relaxed);
                return false;
            }
            // Dispatch Stage 2 Glare strictly BEFORE Stage 3 EOTF on the proxy ring (1x per native frame),
            // decoding the post-output linear scRGB/PQ swapchain proxy ring accurately (never gamma-2.2 Pre-UI),
            // preserving physical Glare -> EOTF order, avoiding 3x/4x FG Present waste, and keeping Glare
            // inside clean screenshots when EOTF captures eotf_io.src immediately afterward.
            if (RunBloomOnTarget(cmd, q, dev, resources[i], res_norm_fmt, n,
                                 /*is_pre_ui=*/is_before_hud_stage, /*is_renodx_preui_intermediate=*/false)) {
                g_ran_prefg_bloom_this_frame.store(true, std::memory_order_release);
                g_hook_path_id.store(is_before_hud_stage ? 6 : 7, std::memory_order_relaxed);
                if (replays && !replays->empty()) {
                    for (size_t ri = 0; ri < replays->size(); ++ri) {
                        const auto &hl = (*replays)[ri];
                        if (!hl.res.handle || hl.res.handle == rh) continue;
                        bool dup = false;
                        for (size_t pj = 0; pj < ri; ++pj) {
                            if ((*replays)[pj].res.handle == hl.res.handle) { dup = true; break; }
                        }
                        if (!dup)
                            RunBloomOnTarget(cmd, q, dev, hl.res, format::unknown, hl.state,
                                             /*is_pre_ui=*/false, /*is_renodx_preui_intermediate=*/false);
                    }
                }
                return true;
            }
            return false;
        };

        if (action == BarrierAction::BeforeHudPreUiBoost || action == BarrierAction::BeforeHud2dMenuBoost) {
            const bool is_2d_menu = (action == BarrierAction::BeforeHud2dMenuBoost);
            if (!EotfActive()) {
                {
                    std::lock_guard<std::mutex> dlock(g_det.mutex);
                    auto sit = g_det.ring_slots.find(rh);
                    if (sit != g_det.ring_slots.end()) sit->second.boosted = false;
                    g_det.boosted_resources.erase(rh);
                    g_det.RefreshBoostedFastLocked();
                }
                g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                break;
            }
            // Guard against 1-frame startup/re-lock or 2D->3D transition overlap if ExecutePreUIPasses already boosted FP16 this frame
            // (including Split-CL frames where Frame N-1 OnPresent cleared g_ran_fp16_preui_eotf_this_frame before CL_2 arrived).
            if ((tr && tr->preui_eotf_ran_on_res != 0) ||
                g_ran_fp16_preui_eotf_this_frame.exchange(false, std::memory_order_acq_rel) ||
                g_fp16_preui_boost_hold_frames.exchange(0, std::memory_order_acq_rel) > 0) {
                {
                    std::lock_guard<std::mutex> dlock(g_det.mutex);
                    auto sit = g_det.ring_slots.find(rh);
                    if (sit != g_det.ring_slots.end()) sit->second.boosted = false;
                    g_det.boosted_resources.erase(rh);
                    g_det.RefreshBoostedFastLocked();
                }
                g_ran_pre_ui_eotf_this_frame.store(true, std::memory_order_release);
                g_gpu.running_preui_eotf.store(true, std::memory_order_release);
                break;
            }
            const bool claimed_clean = g_shot_ctrl.TryClaimCleanSlotCapture();
            const bool capture_only = is_2d_menu
                ? (claimed_clean && g_shot_ctrl.IsImmediateFallback())
                : claimed_clean;
            const bool force_clean_copy = is_2d_menu && claimed_clean;
            const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
                cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
            ScopedAddonDispatch guard;
            command_queue *q = g_queue.load(std::memory_order_acquire);
            const bool ran_bloom = maybe_run_prefg_fallback_bloom(q, /*is_before_hud_stage=*/!is_2d_menu, nullptr);
            const bool ran_eotf = RunEotfOnTarget(cmd, q, dev, resources[i], n,
                                /*is_immediate=*/false, capture_only,
                                /*is_before_hud=*/!is_2d_menu, /*is_renodx_preui_intermediate=*/false,
                                nullptr, nullptr, force_clean_copy);
            if (ran_eotf) {
                if (is_2d_menu) {
                    g_need_postui_hud_measure.store(false, std::memory_order_release);
                    if (!g_hud_apl_cleared.load(std::memory_order_acquire))
                        RunHudAplMeasureOnTarget(cmd, q, dev, resources[i], n, 2u);
                } else {
                    std::lock_guard<std::mutex> dlock(g_det.mutex);
                    auto sit = g_det.ring_slots.find(rh);
                    if (sit != g_det.ring_slots.end())
                        sit->second.clean_for_screenshot = claimed_clean;
                }
                restore_after_barrier_dispatch(n, rh, heap_snap);
                g_ran_pre_ui_eotf_this_frame.store(true, std::memory_order_release);
                g_gpu.running_preui_eotf.store(true, std::memory_order_release);
                g_gpu.running_prefg.store(false, std::memory_order_release);
                NoteBeforeHudFlightMode(is_2d_menu ? 1 : 0, is_2d_menu ? "1/1 2D menu" : "1/N 3D PreUI");
                if (diag_on) {
                    char msg[224] = {};
                    std::snprintf(msg, sizeof(msg),
                        is_2d_menu
                            ? "WuWa_GlareBloom_EOTF [diag]: Triggered Before-HUD 2D menu boost res=0x%llX old=0x%X new=0x%X handoff=%u/%u capture_only=%d"
                            : "WuWa_GlareBloom_EOTF [diag]: Triggered Before-HUD 3D boost res=0x%llX old=0x%X new=0x%X handoff=%u/%u capture_only=%d",
                        static_cast<unsigned long long>(rh),
                        static_cast<unsigned int>(o),
                        static_cast<unsigned int>(n),
                        diag_h_idx, diag_h_target,
                        capture_only ? 1 : 0);
                    reshade::log::message(reshade::log::level::info, msg);
                }
            } else {
                if (claimed_clean)
                    g_shot_ctrl.ReleaseCleanSlotClaim();
                if (ran_bloom)
                    restore_after_barrier_dispatch(n, rh, heap_snap);
                std::lock_guard<std::mutex> dlock(g_det.mutex);
                auto sit = g_det.ring_slots.find(rh);
                if (sit != g_det.ring_slots.end()) {
                    sit->second.boosted = false;
                    sit->second.clean_for_screenshot = false;
                }
                g_det.boosted_resources.erase(rh);
                g_det.RefreshBoostedFastLocked();
            }
            break;
        }

        if (action == BarrierAction::BeforeHudPostUiMeasure) {
            if (EotfActive()) {
                const bool capture_clean_postui =
                    postui_capture_clean_slot && g_shot_ctrl.IsCaptureActive();
                if (capture_clean_postui) {
                    ScopedAddonDispatch guard;
                    command_queue *q = g_queue.load(std::memory_order_acquire);
                    if (RunEotfOnTarget(cmd, q, dev, resources[i], n,
                                        /*is_immediate=*/false, /*capture_only=*/true,
                                        /*is_before_hud=*/false, /*is_renodx_preui_intermediate=*/false,
                                        nullptr, nullptr, /*force_clean_copy=*/true)) {
                        if (diag_on) {
                            char msg[192] = {};
                            std::snprintf(msg, sizeof(msg),
                                "WuWa_GlareBloom_EOTF [diag]: Captured clean Before-HUD Post-UI screenshot res=0x%llX handoff=%u/%u",
                                static_cast<unsigned long long>(rh),
                                diag_h_idx, diag_h_target);
                            reshade::log::message(reshade::log::level::info, msg);
                        }
                    }
                } else if (g_need_postui_hud_measure.exchange(false, std::memory_order_acq_rel)) {
                    const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
                        cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
                    ScopedAddonDispatch guard;
                    if (RunHudAplMeasureOnTarget(cmd, g_queue.load(std::memory_order_acquire), dev, resources[i], n, 1u)) {
                        restore_after_barrier_dispatch(n, rh, heap_snap);
                        if (diag_on) {
                            char msg[192] = {};
                            std::snprintf(msg, sizeof(msg),
                                "WuWa_GlareBloom_EOTF [diag]: Measured Post-UI HUD APL delta res=0x%llX handoff=%u/%u",
                                static_cast<unsigned long long>(rh),
                                diag_h_idx, diag_h_target);
                            reshade::log::message(reshade::log::level::info, msg);
                        }
                    }
                }
            }
            break;
        }

        if (action == BarrierAction::PreFgFinalBoost) {
            if (!EotfActive()) {
                {
                    std::lock_guard<std::mutex> dlock(g_det.mutex);
                    auto sit = g_det.ring_slots.find(rh);
                    if (sit != g_det.ring_slots.end()) sit->second.boosted = false;
                    g_det.boosted_resources.erase(rh);
                    g_det.RefreshBoostedFastLocked();
                }
                g_gpu.running_prefg.store(false, std::memory_order_release);
                if (diag_video_boost)
                    g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                break;
            }
            const bool claimed_clean = g_shot_ctrl.TryClaimCleanSlotCapture();
            const bool capture_only = claimed_clean && g_shot_ctrl.IsImmediateFallback();
            const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
                cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
            ScopedAddonDispatch guard;
            HudlessReplayStats hl_stats{};
            hl_stats.pruned_consumed = diag_pruned_consumed;
            command_queue *q = g_queue.load(std::memory_order_acquire);
            const bool ran_bloom = maybe_run_prefg_fallback_bloom(q, /*is_before_hud_stage=*/false,
                                           hudless_replays.empty() ? nullptr : &hudless_replays);
            const bool ran_eotf = RunEotfOnTarget(cmd, q, dev, resources[i], n,
                                /*is_immediate=*/false, capture_only,
                                /*is_before_hud=*/false, /*is_renodx_preui_intermediate=*/false,
                                hudless_replays.empty() ? nullptr : &hudless_replays,
                                diag_on ? &hl_stats : nullptr,
                                /*force_clean_copy=*/claimed_clean);
            if (ran_eotf) {
                if (diag_video_boost) {
                    g_need_postui_hud_measure.store(false, std::memory_order_release);
                    if (!g_hud_apl_cleared.load(std::memory_order_acquire))
                        RunHudAplMeasureOnTarget(cmd, q, dev, resources[i], n, 2u);
                    restore_after_barrier_dispatch(n, rh, heap_snap);
                    g_ran_pre_ui_eotf_this_frame.store(true, std::memory_order_release);
                    g_gpu.running_preui_eotf.store(true, std::memory_order_release);
                    g_gpu.running_prefg.store(false, std::memory_order_release);
                    NoteBeforeHudFlightMode(2, "Video Post-UI");
                } else {
                    restore_after_barrier_dispatch(n, rh, heap_snap);
                    g_gpu.running_prefg.store(true, std::memory_order_release);
                }
                if (diag_on) {
                    char msg[320] = {};
                    std::snprintf(msg, sizeof(msg),
                        diag_video_boost
                            ? "WuWa_GlareBloom_EOTF [diag]: Triggered Before-HUD Video Post-UI boost res=0x%llX old=0x%X new=0x%X handoff=%u/%u hudless_replays=%zu (uav=%u srv_out=%u copy_in=%u dma=%u bilat=%u pruned=%u) main_uav=%d capture_only=%d"
                            : "WuWa_GlareBloom_EOTF [diag]: Triggered Pre-FG boost res=0x%llX old=0x%X new=0x%X handoff=%u/%u hudless_replays=%zu (uav=%u srv_out=%u copy_in=%u dma=%u bilat=%u pruned=%u) main_uav=%d capture_only=%d",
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
                            "WuWa_GlareBloom_EOTF [diag]:   HUDless leaf[%u]: res=0x%llX fmt=%u usage=0x%X state=0x%X first=0x%X bar=%u full=%u snap=0x%llX uav=%u srv=%u path=%s",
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
                            "WuWa_GlareBloom_EOTF [diag]:   HUDless leaf[pruned]: res=0x%llX state=0x%X first=0x%X bar=%u full=%u snap=0x%llX reason=%s",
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
                if (claimed_clean)
                    g_shot_ctrl.ReleaseCleanSlotClaim();
                if (ran_bloom)
                    restore_after_barrier_dispatch(n, rh, heap_snap);
                std::lock_guard<std::mutex> dlock(g_det.mutex);
                auto sit = g_det.ring_slots.find(rh);
                if (sit != g_det.ring_slots.end()) sit->second.boosted = false;
                g_det.boosted_resources.erase(rh);
                g_det.RefreshBoostedFastLocked();
            }
            break;
        }
    }
#else
    (void)old_states;
#endif
}

void OnBindRenderTargets(command_list *cmd, uint32_t count, const resource_view *rtvs, resource_view dsv) {
    if (!cmd || !TrackingActive()) return;
    device *dev = cmd->get_device();
    if (!IsD3D12Device(dev)) return;

    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    tr->curr_rtv_count = 0;
    tr->curr_dsv = dsv;
    tr->curr_dsv_res = (dsv.handle != 0) ? GetViewResourceHandleAny(dev, dsv, tr) : 0ull;
    tr->curr_res0 = { 0 };
    tr->curr_rtv_fmt = format::unknown;
    tr->rtv_is_fullres_color = false;

    const bool pre_ui_active = PreUIHookActive();

    if (count > 0 && rtvs) {
        uint32_t n = (std::min)(count, kMaxTrackedRTVs);
        for (uint32_t i = 0; i < n; ++i) {
            tr->curr_rtvs[i] = rtvs[i];
#if WUWA_INCLUDE_EOTF
            if (rtvs[i].handle != 0) {
                const CachedViewInfo vi = ResolveViewInfo(dev, rtvs[i], tr);
                tr->curr_rtv_res[i] = vi.res;
                if (vi.is_hdr_2d && !EotfPausedForStandalone())
                    RecordFullResRtvDraw(tr, vi.res);
            } else {
                tr->curr_rtv_res[i] = 0;
            }
#else
            tr->curr_rtv_res[i] = (rtvs[i].handle != 0) ? GetViewResourceHandleAny(dev, rtvs[i], tr) : 0ull;
#endif
        }
        // Trim trailing {0} null RTV handles (e.g. ClearState() passing 8 null RTVs),
        // and clamp to contiguous non-null prefix so OMSetRenderTargets never sees .ptr == 0.
        while (n > 0 && tr->curr_rtvs[n - 1].handle == 0)
            --n;
        uint32_t valid_n = 0;
        while (valid_n < n && tr->curr_rtvs[valid_n].handle != 0)
            ++valid_n;
        tr->curr_rtv_count = valid_n;
#if WUWA_INCLUDE_EOTF
        if (tr->curr_rtv_count > 0 && tr->curr_rtv_res[0] != 0)
            RecordPreUiBoundSwapchainBackbuffer(tr->curr_rtv_res[0]);
#endif

        if (pre_ui_active && tr->curr_rtv_count > 0 && tr->curr_rtvs[0].handle) {
            const resource res{ tr->curr_rtv_res[0] ? tr->curr_rtv_res[0] : dev->get_resource_from_view(tr->curr_rtvs[0]).handle };
            if (res.handle) {
                resource_desc rdesc = dev->get_resource_desc(res);
                if (rdesc.texture.width == g_gpu.bb_width.load(std::memory_order_relaxed) &&
                    rdesc.texture.height == g_gpu.bb_height.load(std::memory_order_relaxed)) {
                    resource_view_desc vdesc = dev->get_resource_view_desc(tr->curr_rtvs[0]);
                    format fmt = NormalizeColorViewFormat(vdesc.format != format::unknown ? vdesc.format : rdesc.texture.format);
                    if (fmt == format::r16g16b16a16_float || fmt == format::r10g10b10a2_unorm) {
                        tr->curr_res0 = res;
                        tr->curr_rtv_fmt = fmt;
                        tr->rtv_is_fullres_color = true;
                    }
                }
            }
        }
    }

    if (!pre_ui_active || !tr->tracked_from_reset || tr->in_render_pass)
        return;

    if (tr->pending_post_tonemap || tr->pending_deferred_preui) {
        FlushPendingPreUI(cmd, tr, resource_usage::render_target);
        return;
    }

    if (tr->rtv_is_fullres_color)
        TryTriggerExactUIHash(cmd, tr);
}

bool OnBeginRenderPass(command_list *cmd, uint32_t count, const render_pass_render_target_desc *rts,
                       const render_pass_depth_stencil_desc *ds, render_pass_flags) {
    if (!cmd || t_in_addon_dispatch || !IsD3D12Device(cmd->get_device()))
        return false;
    if (!TrackingActive()) {
        if (CmdTrack *tr = cmd->get_private_data<CmdTrack>())
            tr->in_render_pass = true;
        return false;
    }
    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return false;

    // addon_event::begin_render_pass fires BEFORE _orig->BeginRenderPass(); flush any deferred Pre-UI
    // compute work legally outside the new render pass before marking in_render_pass = true.
    if (!tr->in_render_pass && tr->tracked_from_reset &&
        (tr->pending_post_tonemap || tr->pending_deferred_preui) && PreUIHookActive()) {
        FlushPendingPreUI(cmd, tr, resource_usage::render_target, /*allow_restore_rtvs=*/false);
    }

    tr->in_render_pass = true;
    device *dev = cmd->get_device();
    tr->curr_rtv_count = 0;
    tr->curr_res0 = { 0 };
    tr->curr_rtv_fmt = format::unknown;
    tr->rtv_is_fullres_color = false;
    uint32_t n = rts ? (std::min)(count, kMaxTrackedRTVs) : 0u;
    for (uint32_t i = 0; i < n; ++i) {
        tr->curr_rtvs[i] = rts[i].view;
#if WUWA_INCLUDE_EOTF
        if (rts[i].view.handle != 0) {
            const CachedViewInfo vi = ResolveViewInfo(dev, rts[i].view, tr);
            tr->curr_rtv_res[i] = vi.res;
            if (vi.is_hdr_2d && !EotfPausedForStandalone())
                RecordFullResRtvDraw(tr, vi.res);
        } else {
            tr->curr_rtv_res[i] = 0;
        }
#else
        tr->curr_rtv_res[i] = (rts[i].view.handle != 0) ? GetViewResourceHandleAny(dev, rts[i].view, tr) : 0ull;
#endif
    }
    while (n > 0 && tr->curr_rtvs[n - 1].handle == 0)
        --n;
    uint32_t valid_n = 0;
    while (valid_n < n && tr->curr_rtvs[valid_n].handle != 0)
        ++valid_n;
    tr->curr_rtv_count = valid_n;
#if WUWA_INCLUDE_EOTF
    if (tr->curr_rtv_count > 0 && tr->curr_rtv_res[0] != 0)
        RecordPreUiBoundSwapchainBackbuffer(tr->curr_rtv_res[0]);
#endif
    tr->curr_dsv = (ds && ds->view.handle) ? ds->view : resource_view{ 0 };
    tr->curr_dsv_res = (tr->curr_dsv.handle != 0) ? GetViewResourceHandleAny(dev, tr->curr_dsv, tr) : 0ull;
    if (PreUIHookActive() && tr->curr_rtv_count > 0 && tr->curr_rtvs[0].handle) {
        const resource res{ tr->curr_rtv_res[0] ? tr->curr_rtv_res[0] : dev->get_resource_from_view(tr->curr_rtvs[0]).handle };
        if (res.handle) {
            resource_desc rdesc = dev->get_resource_desc(res);
            if (rdesc.texture.width == g_gpu.bb_width.load(std::memory_order_relaxed) &&
                rdesc.texture.height == g_gpu.bb_height.load(std::memory_order_relaxed)) {
                resource_view_desc vdesc = dev->get_resource_view_desc(tr->curr_rtvs[0]);
                format fmt = NormalizeColorViewFormat(vdesc.format != format::unknown ? vdesc.format : rdesc.texture.format);
                if (fmt == format::r16g16b16a16_float || fmt == format::r10g10b10a2_unorm) {
                    tr->curr_res0 = res;
                    tr->curr_rtv_fmt = fmt;
                    tr->rtv_is_fullres_color = true;
                }
            }
        }
    }
    return false;
}

bool OnEndRenderPass(command_list *cmd) {
    if (!cmd || t_in_addon_dispatch || !IsD3D12Device(cmd->get_device()))
        return false;
    CmdTrack *tr = cmd->get_private_data<CmdTrack>();
    if (!tr)
        return false;

    const bool has_deferred =
        tr->in_render_pass && tr->tracked_from_reset &&
        (tr->pending_post_tonemap || tr->pending_deferred_preui) &&
        PreUIHookActive() && IsCmdDirectCached(cmd, tr);

    tr->in_render_pass = false;
    tr->curr_rtv_count = 0;
    tr->curr_dsv = { 0 };
    tr->curr_dsv_res = 0;
    tr->curr_res0 = { 0 };
    tr->curr_rtv_fmt = format::unknown;
    tr->rtv_is_fullres_color = false;

    if (!has_deferred)
        return false;

    // ReShade's end_render_pass event fires BEFORE _orig->EndRenderPass(). Close the D3D12 render pass
    // first, flush the deferred Pre-UI compute injection legally outside the render pass, and return
    // true so ReShade does not invoke _orig->EndRenderPass() a second time.
    {
        ScopedAddonDispatch guard;
        cmd->end_render_pass();
    }
    FlushPendingPreUI(cmd, tr, resource_usage::render_target, /*allow_restore_rtvs=*/false);
    return true;
}

void OnBindPipeline(command_list *cmd, pipeline_stage stages, pipeline pipe) {
    if (!cmd || t_in_addon_dispatch || YieldedToUnified()) return;
    if (!IsD3D12Device(cmd->get_device())) return;

    if (stages == pipeline_stage::all_ray_tracing) {
        if (TrackingActive()) {
            if (CmdTrack *tr = GetOrCreateTrack(cmd)) {
                if (IsCmdDirectCached(cmd, tr)) {
                    tr->rt_pipeline = pipe;
                    if (pipe.handle)
                        tr->last_bound_stage = pipeline_stage::all_ray_tracing;
                }
            }
        }
        return;
    }

    if ((stages & pipeline_stage::all_graphics) == 0) {
        if ((stages & pipeline_stage::all_compute) != 0 && TrackingActive()) {
            if (CmdTrack *tr = GetOrCreateTrack(cmd)) {
                if (IsCmdDirectCached(cmd, tr)) {
                    tr->comp_pipeline = pipe;
                    if (pipe.handle)
                        tr->last_bound_stage = pipeline_stage::all_compute;
                }
            }
        }
        return;
    }

    pipeline effective_pipe = pipe;

    // Stage 1: Zero-cost native UE4 BloomCombinePS swap
    const int native_step = g_native_glare_step_fast.load(std::memory_order_acquire);
    const uint64_t fast = g_native_bloom_fast_handle.load(std::memory_order_acquire);
    if (native_step >= 1 && native_step <= 4 && pipe.handle != 0 && fast != 0 && (fast == 1ull || fast == pipe.handle)) {
        pipeline rep = { 0 };
        {
            std::shared_lock<std::shared_mutex> nlock(g_native_bloom_mutex);
            auto it = g_native_bloom_psos.find(pipe.handle);
            if (it != g_native_bloom_psos.end())
                rep = it->second.variants[native_step - 1];
        }
        if (rep.handle != 0) {
            ScopedAddonDispatch guard;
            cmd->bind_pipeline(stages, rep);
            effective_pipe = rep;
            g_native_bloom_used_this_frame.store(true, std::memory_order_relaxed);
#if WUWA_INCLUDE_EOTF
            g_saw_3d_output_this_frame.store(true, std::memory_order_release);
            g_last_3d_output_ms.store(GetEotfSteadyNowMs(), std::memory_order_release);
#endif
        }
    }

    if (!TrackingActive()) return;
    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    if (!effective_pipe.handle) {
        tr->gfx_pipeline = { 0 };
        tr->comp_pipeline = { 0 };
        tr->rt_pipeline = { 0 };
        tr->last_bound_stage = static_cast<pipeline_stage>(0);
        return;
    }

    const uint8_t pflags = GetPipelineFlagsCached(tr, effective_pipe);
    if ((pflags & 8u) != 0) {
        tr->comp_pipeline = effective_pipe;
        tr->last_bound_stage = pipeline_stage::all_compute;
        return;
    }

    tr->gfx_pipeline = effective_pipe;
    tr->last_bound_stage = pipeline_stage::all_graphics;

#if WUWA_INCLUDE_EOTF
    if ((pflags & 16u) != 0) {
        const uint64_t now_ms = GetEotfSteadyNowMs();
        const bool prev_latched = g_video_mode_latched.exchange(true, std::memory_order_acq_rel);
        g_saw_video_decode_this_frame.store(true, std::memory_order_release);
        g_last_video_decode_ms.store(now_ms, std::memory_order_release);
        g_video_frames_since_decode.store(0, std::memory_order_relaxed);
        const bool saw_3d_now = g_saw_3d_output_this_frame.load(std::memory_order_acquire);
        const uint64_t last_3d_ms = g_last_3d_output_ms.load(std::memory_order_acquire);
        const bool recent_3d = (last_3d_ms != 0 && now_ms >= last_3d_ms && (now_ms - last_3d_ms) <= kVideoRecent3dWindowMs);
        if (saw_3d_now || (!prev_latched && recent_3d)) {
            g_video_over_3d_active.store(true, std::memory_order_release);
            if (saw_3d_now)
                g_video_pure_frames.store(0, std::memory_order_relaxed);
        }
        const bool diag_active_now = IsEotfDiagLogActive();
        const uint64_t until_ms = diag_active_now ? g_diag_log_until_ms.load(std::memory_order_relaxed) : 0ull;
        const bool first_in_diag_window = diag_active_now &&
            (until_ms != 0 && g_diag_video_logged_until_ms.exchange(until_ms, std::memory_order_acq_rel) != until_ms);
        if (!prev_latched || first_in_diag_window) {
            uint32_t rtv_w = 0, rtv_h = 0, vid_ps_hash = 0;
            const uint64_t rtv0_handle = tr->curr_res0.handle
                ? tr->curr_res0.handle
                : ((tr->curr_rtv_count > 0) ? tr->curr_rtv_res[0] : 0ull);
            if (rtv0_handle) {
                if (device *dev = cmd->get_device()) {
                    const resource_desc rd = dev->get_resource_desc(resource{ rtv0_handle });
                    rtv_w = rd.texture.width;
                    rtv_h = rd.texture.height;
                }
            }
            {
                std::shared_lock<std::shared_mutex> plock(g_pipe_mutex);
                auto vit = g_video_hash_pipelines.find(effective_pipe.handle);
                if (vit != g_video_hash_pipelines.end())
                    vid_ps_hash = vit->second;
            }
            if (!prev_latched) {
                RecordEotfFlightEvent(
                    "Video latch ON (hash=0x%08X saw3d=%d recent3d=%d rtv=%ux%u fullres=%d)",
                    vid_ps_hash, saw_3d_now ? 1 : 0, recent_3d ? 1 : 0,
                    rtv_w, rtv_h, tr->rtv_is_fullres_color ? 1 : 0);
            }
            if (diag_active_now) {
                char msg[224] = {};
                std::snprintf(msg, sizeof(msg),
                    "WuWa_GlareBloom_EOTF [diag]: Video latch %s (hash=0x%08X saw3d=%d recent3d=%d rtv=%ux%u fullres=%d)",
                    prev_latched ? "ACTIVE" : "ON", vid_ps_hash, saw_3d_now ? 1 : 0, recent_3d ? 1 : 0,
                    rtv_w, rtv_h, tr->rtv_is_fullres_color ? 1 : 0);
                reshade::log::message(reshade::log::level::info, msg);
            }
        }
    } else if ((pflags & 4u) != 0) {
        // Record 3D Output/Tonemapper PSO presence and steady timestamp for over-3D hysteresis.
        g_saw_3d_output_this_frame.store(true, std::memory_order_release);
        g_last_3d_output_ms.store(GetEotfSteadyNowMs(), std::memory_order_release);
    }
#endif

    if (!PreUIHookActive() || !tr->tracked_from_reset)
        return;

    if (!tr->in_render_pass && (tr->pending_post_tonemap || tr->pending_deferred_preui)) {
        FlushPendingPreUI(cmd, tr, resource_usage::render_target);
        return;
    }

    if ((pflags & 2u) != 0) {
        g_saw_ui_this_frame.store(true, std::memory_order_relaxed);
        if (tr->rtv_is_fullres_color)
            TryTriggerExactUIHash(cmd, tr);
    }
}

void RecordPushedConstants(std::array<PushedConstEntry, kMaxTrackedConstEntries> &arr,
                           uint32_t &arr_count,
                           uint32_t layout_param, uint32_t first, uint32_t count, const void *values) {
    if (!values || count == 0 || first >= kMaxTrackedConstDwords) return;
    const uint32_t end = (std::min)(first + count, kMaxTrackedConstDwords);
    const uint32_t copy_count = end - first;
    const uint64_t span_mask = (copy_count >= 64u)
        ? ~0ull
        : (((1ull << copy_count) - 1ull) << first);

    PushedConstEntry *slot = nullptr;
    for (uint32_t i = 0; i < arr_count; ++i) {
        if (arr[i].param == layout_param) {
            slot = &arr[i];
            break;
        }
    }
    if (!slot) {
        if (arr_count >= kMaxTrackedConstEntries) return;
        slot = &arr[arr_count++];
        slot->param      = layout_param;
        slot->dirty_mask = span_mask;
    } else {
        slot->dirty_mask |= span_mask;
    }
    std::memcpy(slot->values.data() + first, values, copy_count * sizeof(uint32_t));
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

void RecordRootDesc(std::array<RootDescEntry, kMaxTrackedRootDescs> &arr,
                    uint32_t &arr_count,
                    uint32_t layout_param, const descriptor_table_update &update) {
    RootDescEntry entry{};
    entry.param = layout_param;
    if (update.type == descriptor_type::constant_buffer ||
        update.type == descriptor_type::shader_storage_buffer) {
        entry.type = descriptor_type::constant_buffer;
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

    for (uint32_t i = 0; i < arr_count; ++i) {
        if (arr[i].param == layout_param) {
            arr[i] = entry;
            return;
        }
    }
    if (arr_count < kMaxTrackedRootDescs)
        arr[arr_count++] = entry;
}

void OnBindDescriptorTables(command_list *cmd, shader_stage stages, pipeline_layout layout,
                            uint32_t first, uint32_t count, const descriptor_table *tables,
                            uint32_t, const uint32_t *) {
    if (!cmd || !TrackingActive()) return;
    device *dev = cmd->get_device();
    if (!IsD3D12Device(dev)) return;

    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    if (!layout.handle) {
        if (count > 0 && tables) {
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
            tr->gfx_root_layout = { 0 };
            tr->gfx_table_mask = 0;
            tr->gfx_const_count = 0;
            tr->gfx_root_desc_count = 0;
            tr->comp_root_layout = { 0 };
            tr->comp_table_mask = 0;
            tr->comp_const_count = 0;
            tr->comp_root_desc_count = 0;
        }
        return;
    }

    if (count > 0 && tables) {
        for (uint32_t i = 0; i < count; ++i)
            TrackDescriptorTableHeap(dev, tr, tables[i]);
    }

    if ((stages & shader_stage::all_graphics) != 0) {
        if (count == 0 || tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout = layout;
            tr->gfx_table_mask = 0;
            tr->gfx_const_count = 0;
            tr->gfx_root_desc_count = 0;
        }
        if (count > 0 && tables) {
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t slot = first + i;
                if (slot < kMaxTrackedTableSlots) {
                    tr->gfx_tables[slot] = tables[i];
                    tr->gfx_table_mask |= (1ull << slot);
                }
            }
        }
    }

    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != 0) {
        if (count == 0 || tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout = layout;
            tr->comp_table_mask = 0;
            tr->comp_const_count = 0;
            tr->comp_root_desc_count = 0;
        }
        if (count > 0 && tables) {
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t slot = first + i;
                if (slot < kMaxTrackedTableSlots) {
                    tr->comp_tables[slot] = tables[i];
                    tr->comp_table_mask |= (1ull << slot);
                }
            }
        }
    }
}

void OnPushConstants(command_list *cmd, shader_stage stages, pipeline_layout layout,
                     uint32_t layout_param, uint32_t first, uint32_t count, const void *values) {
    if (!cmd || !TrackingActive() || !layout.handle || !values || count == 0) return;
    if (!IsD3D12Device(cmd->get_device())) return;

    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    if ((stages & shader_stage::all_graphics) != 0) {
        if (tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout = layout;
            tr->gfx_table_mask = 0;
            tr->gfx_const_count = 0;
            tr->gfx_root_desc_count = 0;
        }
        RecordPushedConstants(tr->gfx_consts, tr->gfx_const_count, layout_param, first, count, values);
    }

    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != 0) {
        if (tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout = layout;
            tr->comp_table_mask = 0;
            tr->comp_const_count = 0;
            tr->comp_root_desc_count = 0;
        }
        RecordPushedConstants(tr->comp_consts, tr->comp_const_count, layout_param, first, count, values);
    }
}

void OnPushDescriptors(command_list *cmd, shader_stage stages, pipeline_layout layout,
                       uint32_t layout_param, const descriptor_table_update &update) {
    if (!cmd || !TrackingActive() || !layout.handle) return;
    if (!IsD3D12Device(cmd->get_device())) return;

    CmdTrack *tr = GetOrCreateTrack(cmd);
    if (!tr || !IsCmdDirectCached(cmd, tr)) return;

    const bool is_inline = IsInlineRootDescriptorUpdate(update);

    if ((stages & shader_stage::all_graphics) != 0) {
        if (tr->gfx_root_layout.handle != layout.handle) {
            tr->gfx_root_layout = layout;
            tr->gfx_table_mask = 0;
            tr->gfx_const_count = 0;
            tr->gfx_root_desc_count = 0;
        }
        if (is_inline)
            RecordRootDesc(tr->gfx_root_descs, tr->gfx_root_desc_count, layout_param, update);
    }

    if ((stages & (shader_stage::all_compute | shader_stage::all_ray_tracing)) != 0) {
        if (tr->comp_root_layout.handle != layout.handle) {
            tr->comp_root_layout = layout;
            tr->comp_table_mask = 0;
            tr->comp_const_count = 0;
            tr->comp_root_desc_count = 0;
        }
        if (is_inline)
            RecordRootDesc(tr->comp_root_descs, tr->comp_root_desc_count, layout_param, update);
    }
}

void CheckPreUITrigger(command_list *cmd, uint32_t vert_or_idx_count, uint32_t instance_count) {
    if (!cmd || !PreUIHookActive()) return;
    device *dev = cmd->get_device();
    if (!IsD3D12Device(dev)) return;

    CmdTrack *tr = cmd->get_private_data<CmdTrack>();
    if (!tr || !tr->tracked_from_reset)
        return;

    if (!tr->in_render_pass && (tr->pending_post_tonemap || tr->pending_deferred_preui)) {
        FlushPendingPreUI(cmd, tr, resource_usage::render_target);
        return;
    }
    if (tr->in_render_pass && tr->pending_post_tonemap)
        return;

    if (!tr->rtv_is_fullres_color) return;

    const uint8_t pflags = GetPipelineFlagsCached(tr, tr->gfx_pipeline);

    if ((pflags & 4u) != 0) {
        tr->pending_post_tonemap = true;
        tr->pending_tonemap_res = tr->curr_res0;
        tr->pending_tonemap_fmt = tr->curr_rtv_fmt;
        return;
    }

    if ((pflags & 2u) != 0) {
        g_saw_ui_this_frame.store(true, std::memory_order_relaxed);
        TryTriggerExactUIHash(cmd, tr);
        return;
    }

    if (g_strict_3d_only_fast.load(std::memory_order_acquire) &&
#if WUWA_INCLUDE_EOTF
        !EotfPreUIActive()
#else
        true
#endif
        )
        return;

    const bool is_blended = (pflags & 1u) != 0;
    if (!is_blended) {
        if (tr->curr_dsv.handle == 0 && vert_or_idx_count <= 6 && instance_count == 1) {
            g_frame_scene_res.store(tr->curr_res0.handle, std::memory_order_release);
            g_frame_scene_fmt.store(static_cast<uint32_t>(tr->curr_rtv_fmt), std::memory_order_release);
        }
        return;
    }

    const uint64_t scene_handle = g_frame_scene_res.load(std::memory_order_acquire);
    if (scene_handle != 0 && tr->curr_res0.handle == scene_handle && IsD3D12DirectCommandList(cmd)) {
        const format scene_fmt = static_cast<format>(g_frame_scene_fmt.load(std::memory_order_acquire));
        if (tr->in_render_pass) {
            tr->pending_deferred_preui   = true;
            tr->pending_deferred_res     = resource{ scene_handle };
            tr->pending_deferred_fmt     = scene_fmt;
            tr->pending_deferred_hook_id = 3;
            return;
        }
        if (g_ran_pre_ui_this_frame.exchange(true, std::memory_order_acq_rel))
            return;

        const D3D12HeapSnapshot heap_snap = SnapshotD3D12DescriptorHeaps(
            cmd, tr->gfx_root_layout.handle, tr->comp_root_layout.handle);
        ScopedAddonDispatch guard;
        if (ExecutePreUIPasses(cmd, dev, resource{ scene_handle }, scene_fmt, resource_usage::render_target)) {
            RestoreGraphicsState(cmd, *tr, true, &heap_snap);
            g_hook_path_id.store(3, std::memory_order_relaxed);
        } else {
            g_ran_pre_ui_this_frame.store(false, std::memory_order_release);
        }
    }
}

bool OnDraw(command_list *cmd, uint32_t vertex_count, uint32_t instance_count, uint32_t, uint32_t) {
    CheckPreUITrigger(cmd, vertex_count, instance_count);
    return false;
}

bool OnDrawIndexed(command_list *cmd, uint32_t index_count, uint32_t instance_count, uint32_t, int32_t, uint32_t) {
    CheckPreUITrigger(cmd, index_count, instance_count);
    return false;
}

#if WUWA_INCLUDE_EOTF
bool OnCopyResource(command_list *cmd, resource source, resource dest) {
    if (t_in_addon_dispatch || !cmd || !TrackingActive() || !dest.handle) return false;
    if (IsD3D12Device(cmd->get_device()))
        RecordFullResCopyWrite(cmd, cmd->get_private_data<CmdTrack>(), source.handle, dest.handle);
    return false;
}

bool OnCopyTextureRegion(command_list *cmd, resource source, uint32_t src_subresource, const subresource_box *src_box,
                         resource dest, uint32_t dst_subresource, const subresource_box *dst_box, filter_mode) {
    if (t_in_addon_dispatch || !cmd || !TrackingActive() || !dest.handle) return false;
    if (IsD3D12Device(cmd->get_device()))
        RecordFullResCopyWrite(cmd, cmd->get_private_data<CmdTrack>(), source.handle, dest.handle,
                               src_box, dst_box, src_subresource, dst_subresource);
    return false;
}
#endif // WUWA_INCLUDE_EOTF

void OnExecuteCommandList(command_queue *queue, command_list *cmd) {
    if (!queue || !cmd) return;
    device *qdev = queue->get_device();
    if (!IsD3D12Device(qdev)) return;
    device *primary_dev = g_device.load(std::memory_order_acquire);
    if (primary_dev != nullptr && primary_dev != qdev) return;

    const bool is_gfx_queue = (static_cast<uint32_t>(queue->get_type() & command_queue_type::graphics) != 0);
    if (is_gfx_queue)
        g_queue.store(queue, std::memory_order_release);

    CmdTrack *tr = cmd->get_private_data<CmdTrack>();
    const uint64_t qkey = GetQueueNativeKey(queue);
    const bool need_reg_queue = (is_gfx_queue || tr != nullptr) &&
                                !g_gpu.IsKnownExecQueueKey(qkey);

    if (!tr) {
        if (need_reg_queue) {
            std::lock_guard<std::mutex> glock(g_gpu_mutex);
            GetOrCreateQueueFenceLocked(qdev, queue);
        }
        return;
    }

#if WUWA_INCLUDE_EOTF
    g_det.ProcessExecuteCommandList(
        tr->written_fullres_in_cmd.data(), tr->written_fullres_count,
        tr->rtv_written_fullres_in_cmd.data(), tr->rtv_written_fullres_count,
        tr->transitioned_fullres_in_cmd.data(), tr->transitioned_fullres_count);
    tr->written_fullres_count = 0;
    tr->rtv_written_fullres_count = 0;
    tr->transitioned_fullres_count = 0;

    if (tr->preui_clean_shot_this_cl) {
        tr->preui_clean_shot_this_cl = false;
        g_preui_clean_exec_ready.store(true, std::memory_order_release);
    }
    tr->preui_boosted_this_cl = false;

    const int src_slot = tr->pending_src_slot;
    const int ts_slot  = tr->pending_ts_slot;
    tr->pending_src_slot = -1;
    tr->pending_ts_slot  = -1;
    if (src_slot < 0 && ts_slot < 0) {
        if (need_reg_queue) {
            std::lock_guard<std::mutex> glock(g_gpu_mutex);
            GetOrCreateQueueFenceLocked(qdev, queue);
        }
        return;
    }

    std::lock_guard<std::mutex> glock(g_gpu_mutex);
    uint64_t f_tok = 0;
    uint64_t f_val = 0;
    if (SignalQueueFenceLocked(qdev, queue, f_tok, f_val)) {
        if (src_slot >= 0 && src_slot < 2) {
            g_gpu.eotf_io.slot_fence_token[src_slot] = f_tok;
            g_gpu.eotf_io.slot_fence_val[src_slot]   = f_val;
            g_gpu.eotf_io.slot_valid[src_slot]       = true;
            g_gpu.eotf_io.last_captured_slot         = src_slot;
        }
        if (ts_slot >= 0 && ts_slot < static_cast<int>(GpuState::kTsSlots)) {
            g_gpu.ts_fence_token[ts_slot] = f_tok;
            g_gpu.ts_fence_val[ts_slot]   = f_val;
        }
    } else if (ts_slot >= 0 && ts_slot < static_cast<int>(GpuState::kTsSlots)) {
        g_gpu.ts_in_flight[ts_slot]   = false;
        g_gpu.ts_fence_token[ts_slot] = 0;
        g_gpu.ts_fence_val[ts_slot]   = 0;
    }
#else
    if (need_reg_queue) {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        GetOrCreateQueueFenceLocked(qdev, queue);
    }
#endif
}

// ============================================================================
// Runtime, Swapchain & Present Lifecycle
// ============================================================================

void UpdateBackbufferInfoFromSwapchain(swapchain *sc) {
    if (!sc) return;
    device *dev = sc->get_device();
    if (!IsD3D12Device(dev) || sc->get_back_buffer_count() == 0) return;

    g_gpu.bb_color_space.store(static_cast<int>(sc->get_color_space()), std::memory_order_release);

    const uint32_t prev_w = g_gpu.bb_width.load(std::memory_order_relaxed);
    const uint32_t prev_h = g_gpu.bb_height.load(std::memory_order_relaxed);
    const uint32_t prev_f = g_gpu.bb_format.load(std::memory_order_relaxed);
    bool meta_changed = (prev_w == 0 || prev_h == 0 || prev_f == 0);

    const resource bb = sc->get_current_back_buffer();
    const resource target_bb = bb.handle ? bb : sc->get_back_buffer(0);
    if (target_bb.handle) {
        const resource_desc bb_desc = dev->get_resource_desc(target_bb);
        if (bb_desc.texture.width >= 64 && bb_desc.texture.height >= 64) {
            if (bb_desc.texture.width != prev_w ||
                bb_desc.texture.height != prev_h ||
                static_cast<uint32_t>(bb_desc.texture.format) != prev_f) {
                g_gpu.bb_width.store(bb_desc.texture.width, std::memory_order_release);
                g_gpu.bb_height.store(bb_desc.texture.height, std::memory_order_release);
                g_gpu.bb_format.store(static_cast<uint32_t>(bb_desc.texture.format), std::memory_order_release);
                meta_changed = true;
            }
        }
    }

#if WUWA_INCLUDE_EOTF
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
#endif

    if (meta_changed) {
        bool supports_srv = false;
        bool supports_uav = false;
        if (const uint64_t nat = sc->get_native()) {
            DXGI_SWAP_CHAIN_DESC scd = {};
            if (SUCCEEDED(reinterpret_cast<IDXGISwapChain *>(nat)->GetDesc(&scd))) {
                supports_srv = ((scd.BufferUsage & DXGI_USAGE_SHADER_INPUT) != 0);
                supports_uav = ((scd.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) != 0);
            }
        }
        g_gpu.bb_supports_srv.store(supports_srv, std::memory_order_release);
        g_gpu.bb_supports_uav.store(supports_uav, std::memory_order_release);
    }
}

void OnInitSwapchain(swapchain *sc, bool) {
    RefreshModuleCrossLocks();
    if (!sc) return;
    device *dev = sc->get_device();
    if (!IsD3D12Device(dev)) return;

    void *sc_hwnd = sc->get_hwnd();
    if (sc_hwnd != nullptr) {
        void *expected = nullptr;
        g_main_hwnd.compare_exchange_strong(expected, sc_hwnd, std::memory_order_acq_rel);
    }
    void *main_hwnd = g_main_hwnd.load(std::memory_order_acquire);
    if (main_hwnd != nullptr && sc_hwnd != nullptr && sc_hwnd != main_hwnd)
        return;

    g_device.store(dev, std::memory_order_release);
    UpdateBackbufferInfoFromSwapchain(sc);
}

void OnDestroySwapchain(swapchain *sc, bool resize) {
    if (!sc) return;
    device *dev = sc->get_device();
    if (!IsD3D12Device(dev)) return;

    void *sc_hwnd = sc->get_hwnd();
    void *main_hwnd = g_main_hwnd.load(std::memory_order_acquire);
    if (main_hwnd != nullptr && sc_hwnd != nullptr && sc_hwnd != main_hwnd)
        return;

    g_gpu.bb_width.store(0, std::memory_order_relaxed);
    g_gpu.bb_height.store(0, std::memory_order_relaxed);
    g_gpu.bb_format.store(0, std::memory_order_relaxed);
    g_frame_scene_res.store(0, std::memory_order_release);
    g_ran_pre_ui_this_frame.store(false, std::memory_order_release);
    g_ran_prefg_bloom_this_frame.store(false, std::memory_order_release);
    g_saw_ui_this_frame.store(false, std::memory_order_release);
#if WUWA_INCLUDE_EOTF
    g_ran_pre_ui_eotf_this_frame.store(false, std::memory_order_release);
    g_ran_fp16_preui_eotf_this_frame.store(false, std::memory_order_release);
    g_fp16_preui_boost_hold_frames.store(0, std::memory_order_release);
    g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
    g_need_postui_hud_measure.store(false, std::memory_order_release);
    g_hud_apl_cleared.store(true, std::memory_order_release);
    g_video_mode_latched.store(false, std::memory_order_release);
    g_saw_video_decode_this_frame.store(false, std::memory_order_release);
    g_saw_3d_output_this_frame.store(false, std::memory_order_release);
    g_video_over_3d_active.store(false, std::memory_order_release);
    g_video_pure_frames.store(0, std::memory_order_relaxed);
    g_last_video_decode_ms.store(0, std::memory_order_release);
    g_last_3d_output_ms.store(0, std::memory_order_release);
    g_diag_video_logged_until_ms.store(0, std::memory_order_release);
    g_flight_last_bh_mode.store(-1, std::memory_order_release);
    g_video_frames_since_decode.store(0, std::memory_order_relaxed);
    RecordEotfFlightEvent("Swapchain/Device reset");
    ResetPreUiShotTracking();
    g_gpu.running_preui_eotf.store(false, std::memory_order_release);
#endif

    {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        const bool has_glare_res = (g_gpu.mip_width != 0 || g_gpu.io_cache[0].width != 0 || g_gpu.io_cache[1].width != 0);
#if WUWA_INCLUDE_EOTF
        const bool has_eotf_res = (g_gpu.eotf_res_w != 0 || g_gpu.eotf_io.width != 0 ||
                                   g_gpu.eotf_io.shot_backup.valid() || g_gpu.hud_measure_copy.valid());
#else
        constexpr bool has_eotf_res = false;
#endif
        if (has_glare_res || has_eotf_res) {
            DestroyGlareResolutionTexturesLocked(dev, true);
#if WUWA_INCLUDE_EOTF
            DestroyEotfResolutionTexturesLocked(dev, true);
#endif
        }
    }

#if WUWA_INCLUDE_EOTF
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_swapchain_backbuffers.clear();
    }
    {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.ResetAllLocked();
    }
#endif

    if (!resize && sc_hwnd != nullptr && sc_hwnd == main_hwnd)
        g_main_hwnd.store(nullptr, std::memory_order_release);
}

void OnInitEffectRuntime(effect_runtime *runtime) {
    RefreshModuleCrossLocks();
    if (!runtime) return;
    device *dev = runtime->get_device();
    if (!IsD3D12Device(dev)) return;

    g_runtime.store(runtime, std::memory_order_release);
    g_device.store(dev, std::memory_order_release);
    if (command_queue *q = runtime->get_command_queue())
        g_queue.store(q, std::memory_order_release);
    if (void *hwnd = runtime->get_hwnd())
        g_main_hwnd.store(hwnd, std::memory_order_release);

#if WUWA_INCLUDE_EOTF
    g_shot_ctrl.InvalidateHotkeyCache();
#endif
    LoadSettings(runtime);
    if (g_sync_renodx_fast.load(std::memory_order_acquire))
        UpdateRenoDXSync(true);
}

void OnDestroyEffectRuntime(effect_runtime *runtime) {
    effect_runtime *expected = runtime;
    if (g_runtime.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel)) {
#if WUWA_INCLUDE_EOTF
        g_shot_ctrl.CancelAndUnregister(OnSuppressScreenshotOverlay);
#endif
    }
}

void OnDestroyCommandQueue(command_queue *queue) {
    if (!queue) return;
    command_queue *expected = queue;
    g_queue.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);

    const uint64_t key = GetQueueNativeKey(queue);
    std::lock_guard<std::mutex> glock(g_gpu_mutex);
    auto it = g_gpu.queue_fences.find(key);
    if (it == g_gpu.queue_fences.end()) {
        for (auto scan = g_gpu.queue_fences.begin(); scan != g_gpu.queue_fences.end(); ++scan) {
            if (scan->second.api_queue == queue) {
                it = scan;
                break;
            }
        }
    }
    if (it == g_gpu.queue_fences.end())
        return;

    QueueFenceState qf = it->second;
    g_gpu.queue_fences.erase(it);
    g_gpu.ClearKnownExecQueueKey(qf.native_key);

    device *dev = qf.dev ? qf.dev : (g_gpu.dev ? g_gpu.dev : queue->get_device());
    bool drained = false;
    if (dev && qf.f.handle) {
        ScopedAddonDispatch guard;
        const uint64_t drain_val = qf.next_val + 1ull;
        uint64_t wait_val = qf.next_val;
        if (queue->signal(qf.f, drain_val))
            wait_val = drain_val;
        if (wait_val > 0) {
            if (dev->get_completed_fence_value(qf.f) < wait_val)
                dev->wait(qf.f, wait_val, 500000000ull);
            drained = (dev->get_completed_fence_value(qf.f) >= wait_val);
        } else {
            drained = true;
        }
        dev->destroy_fence(qf.f);
    }

#if WUWA_INCLUDE_EOTF
    for (int s = 0; s < 2; ++s) {
        if (g_gpu.eotf_io.slot_fence_token[s] == qf.token) {
            g_gpu.eotf_io.slot_fence_token[s] = 0;
            g_gpu.eotf_io.slot_fence_val[s] = 0;
            if (!drained)
                g_gpu.eotf_io.slot_valid[s] = false;
        }
    }
    for (uint32_t s = 0; s < GpuState::kTsSlots; ++s) {
        if (g_gpu.ts_fence_token[s] == qf.token) {
            g_gpu.ts_in_flight[s] = false;
            g_gpu.ts_fence_token[s] = 0;
            g_gpu.ts_fence_val[s] = 0;
        }
    }
#else
    (void)drained;
#endif
}

void OnDestroyDevice(device *dev) {
    if (!IsD3D12Device(dev)) return;
    device *tracked_dev = g_device.load(std::memory_order_acquire);
    if (tracked_dev != nullptr && tracked_dev != dev) {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        DestroyQueueFencesLocked(dev);
        return;
    }

    {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        if (g_gpu.dev != nullptr && g_gpu.dev != dev) {
            DestroyQueueFencesLocked(dev);
            return;
        }
        if (command_queue *q = g_queue.load(std::memory_order_acquire)) {
            if (q->get_device() == dev) {
                q->wait_idle();
                g_queue.compare_exchange_strong(q, nullptr, std::memory_order_acq_rel);
            }
        }
        // Drain GPU work across all tracked queues BEFORE destroying active, persistent, or retired resources.
        DrainAllQueueFencesLocked(dev, true);
        FlushAllRetiredGpuObjectsLocked(dev);
        DestroyGlareGpuLocked(dev);
#if WUWA_INCLUDE_EOTF
        DestroyEotfGpuLocked(dev);
#endif
        DestroyQueueFencesLocked(dev);
        g_gpu.dev = nullptr;
    }

    device *expected_dev = dev;
    if (g_device.compare_exchange_strong(expected_dev, nullptr, std::memory_order_acq_rel)) {
        g_queue.store(nullptr, std::memory_order_release);
        g_main_hwnd.store(nullptr, std::memory_order_release);
    }

    g_pre_ui_seen_in_session.store(false, std::memory_order_relaxed);
    g_saw_ui_this_frame.store(false, std::memory_order_relaxed);
    g_ran_pre_ui_this_frame.store(false, std::memory_order_relaxed);
    g_ran_prefg_bloom_this_frame.store(false, std::memory_order_relaxed);
    g_missed_pre_ui_presents.store(0, std::memory_order_relaxed);
#if WUWA_INCLUDE_EOTF
    g_ran_pre_ui_eotf_this_frame.store(false, std::memory_order_release);
    g_ran_fp16_preui_eotf_this_frame.store(false, std::memory_order_release);
    g_fp16_preui_boost_hold_frames.store(0, std::memory_order_release);
    g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
    g_need_postui_hud_measure.store(false, std::memory_order_release);
    g_hud_apl_cleared.store(true, std::memory_order_release);
    g_video_mode_latched.store(false, std::memory_order_release);
    g_saw_video_decode_this_frame.store(false, std::memory_order_release);
    g_saw_3d_output_this_frame.store(false, std::memory_order_release);
    g_video_over_3d_active.store(false, std::memory_order_release);
    g_video_pure_frames.store(0, std::memory_order_relaxed);
    g_last_video_decode_ms.store(0, std::memory_order_release);
    g_last_3d_output_ms.store(0, std::memory_order_release);
    g_diag_video_logged_until_ms.store(0, std::memory_order_release);
    g_flight_last_bh_mode.store(-1, std::memory_order_release);
    g_video_frames_since_decode.store(0, std::memory_order_relaxed);
    RecordEotfFlightEvent("Swapchain/Device reset");
    ResetPreUiShotTracking();
    g_gpu.running_preui_eotf.store(false, std::memory_order_release);
#endif

    {
        std::unique_lock<std::shared_mutex> lock(g_pipe_mutex);
        g_blended_pipelines.clear();
        g_ui_hash_pipelines.clear();
        g_output_hash_pipelines.clear();
        g_compute_pipelines.clear();
#if WUWA_INCLUDE_EOTF
        g_video_hash_pipelines.clear();
#endif
        g_pipe_cache_epoch.fetch_add(1, std::memory_order_release);
    }

#if WUWA_INCLUDE_EOTF
    {
        std::unique_lock<std::shared_mutex> rlock(g_res_mutex);
        g_fullres_resources.clear();
        g_rtv_to_res.clear();
        g_res_to_views.clear();
        g_swapchain_backbuffers.clear();
        g_view_cache_epoch.fetch_add(1, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        g_det.ResetAllLocked();
    }
#endif

    std::unordered_map<uint64_t, NativeBloomClones> old_native;
    {
        std::unique_lock<std::shared_mutex> nlock(g_native_bloom_mutex);
        old_native.swap(g_native_bloom_psos);
        g_native_bloom_fast_handle.store(0, std::memory_order_release);
    }
    g_native_bloom_idle_presents.store(0, std::memory_order_relaxed);
    g_native_bloom_last_hash.store(0, std::memory_order_relaxed);
    g_native_bloom_used_this_frame.store(false, std::memory_order_relaxed);
    g_native_bloom_used_display.store(false, std::memory_order_relaxed);
    for (const auto &kv : old_native) {
        for (int v = 0; v < 4; ++v) {
            if (kv.second.variants[v].handle)
                dev->destroy_pipeline(kv.second.variants[v]);
        }
    }
}

void ReleaseIdleResolutionTexturesIfNeeded(command_queue *queue, device *dev) {
    (void)queue;
    const bool need_glare = BloomActive();
#if WUWA_INCLUDE_EOTF
    const bool need_eotf = EotfActive();
#endif
    std::lock_guard<std::mutex> glock(g_gpu_mutex);
    const bool has_glare = (g_gpu.mip_width != 0 || g_gpu.io_cache[0].width != 0 || g_gpu.io_cache[1].width != 0);
    if (!need_glare && has_glare) {
        DestroyGlareResolutionTexturesLocked(dev, true);
    }
#if WUWA_INCLUDE_EOTF
    const bool has_eotf = (g_gpu.eotf_res_w != 0 || g_gpu.eotf_io.width != 0 ||
                           g_gpu.eotf_io.shot_backup.valid() || g_gpu.hud_measure_copy.valid());
    if (!need_eotf && has_eotf) {
        DestroyEotfResolutionTexturesLocked(dev, true);
    }
#endif
}

#if WUWA_INCLUDE_EOTF
void PollEotfTelemetryOnPresentLocked(command_queue *queue, device *dev, bool native_eof_tick) {
    ReapRetiredGpuObjectsOnPresentLocked(queue, dev, native_eof_tick);

    const uint64_t now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - g_gpu.eotf_start_time).count());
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

    if (g_gpu.ts_heap.handle && g_gpu.ts_readback.handle && dev && queue) {
        uint64_t fallback_freq = 0;
        for (uint32_t s = 0; s < GpuState::kTsSlots; ++s) {
            if (!g_gpu.ts_in_flight[s] || g_gpu.ts_fence_val[s] == 0)
                continue;
            if (!IsQueueFenceCompletedLocked(dev, g_gpu.ts_fence_token[s], g_gpu.ts_fence_val[s]))
                continue;
            uint64_t freq = 0;
            if (QueueFenceState *qf = FindQueueFenceByTokenLocked(g_gpu.ts_fence_token[s])) {
                if (qf->ts_freq == 0 && qf->api_queue)
                    qf->ts_freq = qf->api_queue->get_timestamp_frequency();
                freq = qf->ts_freq;
            }
            if (freq == 0) {
                if (fallback_freq == 0)
                    fallback_freq = queue->get_timestamp_frequency();
                freq = fallback_freq;
            }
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
            g_gpu.ts_fence_token[s] = 0;
            g_gpu.ts_fence_val[s] = 0;
        }
    }
}
#endif

void OnPresent(command_queue *queue, swapchain *sc, const rect *, const rect *, uint32_t, const rect *) {
    if (!queue || !sc) return;
    device *dev = sc->get_device();
    if (!IsD3D12Device(dev)) return;

    effect_runtime *rt = g_runtime.load(std::memory_order_acquire);
    if (rt && sc->get_hwnd() != rt->get_hwnd()) return;
    void *main_hwnd = g_main_hwnd.load(std::memory_order_acquire);
    if (!rt && main_hwnd && sc->get_hwnd() && sc->get_hwnd() != main_hwnd) return;

    g_device.store(dev, std::memory_order_release);
    g_queue.store(queue, std::memory_order_release);

    UpdateBackbufferInfoFromSwapchain(sc);
    ReleaseIdleResolutionTexturesIfNeeded(queue, dev);

    if (YieldedToUnified()) {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        ReapRetiredGpuObjectsOnPresentLocked(queue, dev, true);
        return;
    }

    const resource bb = sc->get_current_back_buffer();
    const format bb_fmt = static_cast<format>(g_gpu.bb_format.load(std::memory_order_relaxed));

    // ---- Stage 2 Present fallback bookkeeping & execution ----
    g_frame_scene_res.store(0, std::memory_order_release);
    if (g_native_bloom_used_this_frame.exchange(false, std::memory_order_relaxed)) {
        g_native_bloom_idle_presents.store(0, std::memory_order_relaxed);
        g_native_bloom_used_display.store(true, std::memory_order_relaxed);
    } else {
        int idle = g_native_bloom_idle_presents.load(std::memory_order_relaxed);
        if (idle < 1000)
            g_native_bloom_idle_presents.store(++idle, std::memory_order_relaxed);
        if (idle >= kPresentFallbackDebounceFrames)
            g_native_bloom_used_display.store(false, std::memory_order_relaxed);
    }

    const bool ran_pre_ui = g_ran_pre_ui_this_frame.exchange(false, std::memory_order_acq_rel);
    const bool ran_prefg_bloom = g_ran_prefg_bloom_this_frame.exchange(false, std::memory_order_acq_rel);
    const bool saw_ui     = g_saw_ui_this_frame.exchange(false, std::memory_order_acq_rel);

    bool stage2_fallback_eligible = false;
    if (ran_pre_ui) {
        g_pre_ui_seen_in_session.store(true, std::memory_order_relaxed);
        g_missed_pre_ui_presents.store(0, std::memory_order_relaxed);
    } else if (BloomActive()) {
        if (saw_ui) {
            g_missed_pre_ui_presents.store(0, std::memory_order_relaxed);
            g_hook_path_id.store(5, std::memory_order_relaxed);
        } else {
            bool debounce_ok = true;
            if (g_pre_ui_seen_in_session.load(std::memory_order_relaxed)) {
                int missed = g_missed_pre_ui_presents.load(std::memory_order_relaxed);
                if (missed < 1000)
                    g_missed_pre_ui_presents.store(++missed, std::memory_order_relaxed);
                debounce_ok = (missed >= kPresentFallbackDebounceFrames);
            } else {
                g_missed_pre_ui_presents.store(0, std::memory_order_relaxed);
            }
            if (debounce_ok) {
                if (g_strict_3d_only_fast.load(std::memory_order_acquire))
                    g_hook_path_id.store(5, std::memory_order_relaxed);
                else
                    stage2_fallback_eligible = true;
            }
        }
    }

#if !WUWA_INCLUDE_EOTF
    (void)ran_prefg_bloom;
    {
        const bool native_eof_tick = ran_pre_ui || !BloomActive() || !g_pre_ui_seen_in_session.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        ReapRetiredGpuObjectsOnPresentLocked(queue, dev, native_eof_tick);
    }
    if (stage2_fallback_eligible && bb.handle) {
        if (command_list *cmd = queue->get_immediate_command_list()) {
            ScopedAddonDispatch guard;
            if (RunBloomOnTarget(cmd, queue, dev, bb, bb_fmt, resource_usage::present,
                                 /*is_pre_ui=*/false, /*is_renodx_preui_intermediate=*/false)) {
                queue->flush_immediate_command_list();
                g_hook_path_id.store(4, std::memory_order_relaxed);
            }
        }
    }
#else
    g_gpu.present_count_win.fetch_add(1, std::memory_order_relaxed);

    // ---- Stage 3 Pre-FG detector frame advance, Stage 2 Present fallback, clean screenshot restore & Standard fallback ----
    const int timing = g_eotf_hook_timing_fast.load(std::memory_order_acquire);
    const bool diag_on = IsEotfDiagLogActive();
    const bool eotf_paused = EotfPausedForStandalone();
    bool use_standard = false;
    bool was_prefg = false;
    bool was_fullframe_boost = false;
    bool need_postui_bb_measure = false;
    bool need_hud_apl_clear = false;
    bool native_eof_tick = true;
    uint32_t diag_promoted_n = 0;
    {
        std::lock_guard<std::mutex> dlock(g_det.mutex);
        const auto adv = g_det.AdvanceOnPresentLocked(
            /*use_executed_set=*/true,
            timing,
            GetEotfSteadyNowMs(),
            diag_on,
            "WuWa_GlareBloom_EOTF",
            bb.handle);
        diag_promoted_n = adv.promoted_handoffs_n;
        if (diag_promoted_n != 0)
            RecordEotfFlightEvent("OnPresent learned handoffs_per_frame=%u (timing=%d)", diag_promoted_n, timing);
        if (adv.split_cl_boosted_partial) {
            const uint64_t now_s = GetEotfSteadyNowMs();
            const uint64_t prev_s = g_flight_last_split_ms.load(std::memory_order_relaxed);
            if (prev_s == 0 || (now_s >= prev_s && (now_s - prev_s) >= 250ull)) {
                g_flight_last_split_ms.store(now_s, std::memory_order_relaxed);
                RecordEotfFlightEvent("Split-CL partial boosted slot guarded (timing=%d)", timing);
            }
        }
        was_fullframe_boost = g_det.last_boost_was_fullframe;

        if (eotf_paused) {
            g_gpu.running_prefg.store(false, std::memory_order_release);
            g_gpu.running_preui_eotf.store(false, std::memory_order_release);
            g_ran_pre_ui_eotf_this_frame.store(false, std::memory_order_release);
            g_ran_fp16_preui_eotf_this_frame.store(false, std::memory_order_release);
            g_fp16_preui_boost_hold_frames.store(0, std::memory_order_release);
            g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
            g_need_postui_hud_measure.store(false, std::memory_order_release);
        } else {
            const bool ran_preui_eotf = g_ran_pre_ui_eotf_this_frame.exchange(false, std::memory_order_acq_rel);
            g_ran_fp16_preui_eotf_this_frame.store(false, std::memory_order_release);
            if (timing == 2) {
                // Before HUD (3D World Only): EOTF Boost runs on the 3D buffer while 1/1 menus and
                // full-screen pre-rendered videos auto-boost Post-UI (via Handoff #N with FG, or Standard Present catch-up/without FG).
                use_standard = false;
                was_prefg = false;
                g_det.allow_standard_fallback = false;
                g_gpu.running_prefg.store(false, std::memory_order_release);
                const bool ring_owns = g_det.ring_owns_preui_eotf.load(std::memory_order_acquire);
                if (!EotfActive()) {
                    g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
                    g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                    g_need_postui_hud_measure.store(false, std::memory_order_release);
                    need_hud_apl_clear = !g_hud_apl_cleared.load(std::memory_order_acquire);
                } else if (ran_preui_eotf) {
                    g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
                    g_gpu.running_preui_eotf.store(true, std::memory_order_release);
                    if (!ring_owns &&
                        g_need_postui_hud_measure.exchange(false, std::memory_order_acq_rel))
                        need_postui_bb_measure = true;
                } else if (adv.catchup_boost_this_present || (!ring_owns && IsVideoPlaybackActive())) {
                    use_standard = true;
                    NoteBeforeHudFlightMode(3, adv.catchup_boost_this_present ? "Present catchup" : "No-ring video");
                    g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
                    g_gpu.running_preui_eotf.store(true, std::memory_order_release);
                    g_need_postui_hud_measure.store(false, std::memory_order_release);
                    need_hud_apl_clear = !g_hud_apl_cleared.load(std::memory_order_acquire);
                } else {
                    int idle = g_preui_eotf_idle_presents.load(std::memory_order_relaxed);
                    if (idle < 1000)
                        g_preui_eotf_idle_presents.store(++idle, std::memory_order_relaxed);
                    if (idle >= 24) {
                        g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                        g_need_postui_hud_measure.store(false, std::memory_order_release);
                        need_hud_apl_clear = !g_hud_apl_cleared.load(std::memory_order_acquire);
                    } else if (!ring_owns &&
                               g_need_postui_hud_measure.exchange(false, std::memory_order_acq_rel)) {
                        need_postui_bb_measure = true;
                    }
                }
            } else if (timing == 1) {
                use_standard = true;
                was_prefg = false;
                g_det.allow_standard_fallback = true;
                g_gpu.running_prefg.store(false, std::memory_order_release);
                g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                g_fp16_preui_boost_hold_frames.store(0, std::memory_order_release);
                g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
                g_need_postui_hud_measure.store(false, std::memory_order_release);
                need_hud_apl_clear = !g_hud_apl_cleared.load(std::memory_order_acquire);
                if (!g_det.boosted_resources.empty() || !g_det.ring_slots.empty()) {
                    g_det.boosted_resources.clear();
                    g_det.RefreshBoostedFastLocked();
                    g_det.ResetMultiHandoffLocked(true);
                }
            } else {
                g_gpu.running_preui_eotf.store(false, std::memory_order_release);
                g_fp16_preui_boost_hold_frames.store(0, std::memory_order_release);
                g_preui_eotf_idle_presents.store(0, std::memory_order_relaxed);
                g_need_postui_hud_measure.store(false, std::memory_order_release);
                need_hud_apl_clear = !g_hud_apl_cleared.load(std::memory_order_acquire);
                if (adv.should_fallback_standard) {
                    g_det.allow_standard_fallback = true;
                    g_gpu.running_prefg.store(false, std::memory_order_release);
                    use_standard = true;
                } else if (adv.catchup_boost_this_present) {
                    use_standard = true;
                    was_prefg = false;
                } else {
                    was_prefg = g_gpu.running_prefg.load(std::memory_order_acquire);
                }
            }
        }

        const bool prefg_active_ring = !eotf_paused && EotfActive() && (timing == 0 || timing == 2) &&
                                       !use_standard && !g_det.locked_ring.empty();
        native_eof_tick = !prefg_active_ring || adv.native_eof_observed;
    }

    if (native_eof_tick) {
        AdvanceVideoPlaybackFrameCounter();
        if (!eotf_paused) {
            int hold = g_fp16_preui_boost_hold_frames.load(std::memory_order_acquire);
            while (hold > 0 && !g_fp16_preui_boost_hold_frames.compare_exchange_weak(
                       hold, hold - 1, std::memory_order_acq_rel, std::memory_order_acquire)) {}
        }
    }

    {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        PollEotfTelemetryOnPresentLocked(queue, dev, native_eof_tick);
    }

    // Only run OnPresent Stage 2 fallback when Pre-FG / Before-HUD OnBarrier is NOT owning
    // this frame (prevents inverted EOTF->Glare over-bloom and 3x/4x FG generated-frame waste).
    const bool prefg_owns_stage2 =
        !eotf_paused && EotfActive() &&
        (ran_prefg_bloom || was_prefg ||
         g_gpu.running_prefg.load(std::memory_order_acquire) ||
         (timing == 2 && !use_standard && g_gpu.running_preui_eotf.load(std::memory_order_acquire)));
    if (stage2_fallback_eligible && !prefg_owns_stage2 && bb.handle) {
        if (command_list *cmd = queue->get_immediate_command_list()) {
            ScopedAddonDispatch guard;
            if (RunBloomOnTarget(cmd, queue, dev, bb, bb_fmt, resource_usage::present,
                                 /*is_pre_ui=*/false, /*is_renodx_preui_intermediate=*/false)) {
                queue->flush_immediate_command_list();
                g_hook_path_id.store(4, std::memory_order_relaxed);
            }
        }
    }
    if (eotf_paused)
        return;
    if (diag_on && diag_promoted_n != 0) {
        char msg[192] = {};
        std::snprintf(msg, sizeof(msg),
            "WuWa_GlareBloom_EOTF [diag]: Learned multi-handoff count=%u per native frame",
            diag_promoted_n);
        reshade::log::message(reshade::log::level::info, msg);
    }

    if (!bb.handle) return;

    // Clean ReShade screenshot capture: keeps RenoDX + WuWa glare + HUD, strips EOTF boost.
    // Detects KeyScreenshot on Present P_a BEFORE runtime::on_present() runs so Pre-FG / Before-HUD
    // modes suppress ReShade's immediate boosted P_b capture and save an untouched native frame on P_clean.
    const bool before_hud_3d_active =
        (timing == 2) && !was_fullframe_boost && !use_standard && EotfActive() &&
        g_gpu.running_preui_eotf.load(std::memory_order_acquire);
    const bool ring_owns_now = g_det.ring_owns_preui_eotf.load(std::memory_order_acquire);
    bool armed_this_present = false;

    if (rt && g_shot_ctrl.CanArmNewCapture() && EotfActive()) {
        bool excl_shot = true;
        {
            std::lock_guard<std::mutex> lock(g_cfg_mutex);
            excl_shot = g_eotf_cfg.exclude_from_screenshots;
        }
        if (excl_shot && g_shot_ctrl.IsHotkeyPressedCached(rt)) {
            armed_this_present = true;
            const bool defer_eligible =
                !use_standard && (was_prefg || timing == 2);
            if (defer_eligible) {
                {
                    std::lock_guard<std::mutex> glock(g_gpu_mutex);
                    g_gpu.eotf_io.slot_valid[0] = false;
                    g_gpu.eotf_io.slot_valid[1] = false;
                    g_gpu.eotf_io.last_captured_slot = -1;
                }
                {
                    std::lock_guard<std::mutex> dlock(g_det.mutex);
                    for (auto &kv : g_det.ring_slots)
                        kv.second.clean_for_screenshot = false;
                }
                g_preui_recording_clean_frame.store(false, std::memory_order_release);
                g_preui_clean_exec_ready.store(false, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> plock(g_preui_shot_mutex);
                    g_preui_clean_shot_bbs.clear();
                }
                g_shot_ctrl.ArmDeferred(OnSuppressScreenshotOverlay);
            } else {
                g_shot_ctrl.ArmImmediateStandardChecked(OnSuppressScreenshotOverlay);
            }
        }
    }

    auto find_clean_slot_locked = [&](const resource_desc &bb_desc) -> int {
        const format bb_norm = NormalizeColorViewFormat(bb_desc.texture.format);
        if (g_gpu.eotf_io.width != bb_desc.texture.width ||
            g_gpu.eotf_io.height != bb_desc.texture.height ||
            g_gpu.eotf_io.fmt != bb_norm)
            return -1;
        const int newest = g_gpu.eotf_io.last_captured_slot;
        if (newest != 0 && newest != 1)
            return -1;
        const int older = newest ^ 1;
        if (g_gpu.eotf_io.slot_valid[newest] &&
            IsQueueFenceCompletedLocked(dev, g_gpu.eotf_io.slot_fence_token[newest], g_gpu.eotf_io.slot_fence_val[newest]))
            return newest;
        if (g_gpu.eotf_io.slot_valid[older] &&
            IsQueueFenceCompletedLocked(dev, g_gpu.eotf_io.slot_fence_token[older], g_gpu.eotf_io.slot_fence_val[older]))
            return older;
        if (g_gpu.eotf_io.slot_valid[newest] &&
            WaitQueueFenceLocked(dev, g_gpu.eotf_io.slot_fence_token[newest], g_gpu.eotf_io.slot_fence_val[newest], 5000000ull))
            return newest;
        return -1;
    };

    auto run_inverse_strip_locked = [&](command_queue *target_q, const resource_desc &bb_desc,
                                        const EotfConfig &cfg_snap, float eff_rolloff) -> bool {
        if (!cfg_snap.enable_eotf_boost ||
            !g_gpu.st_inv_shot.pipe.handle ||
            !g_gpu.tex_apl.res.handle ||
            !g_gpu.tex_boost_params.res.handle ||
            !g_gpu.tex_pq_frame_nits.res.handle ||
            !g_gpu.eotf_io.src[0].res.handle ||
            !g_gpu.eotf_io.out_boost.res.handle)
            return false;
        const format bb_norm = NormalizeColorViewFormat(bb_desc.texture.format);
        if (g_gpu.eotf_io.width != bb_desc.texture.width ||
            g_gpu.eotf_io.height != bb_desc.texture.height ||
            g_gpu.eotf_io.fmt != bb_norm)
            return false;
        const int eff_mode = DetectSwapchainInputMode(
            static_cast<color_space>(g_gpu.bb_color_space.load(std::memory_order_acquire)),
            bb_desc.texture.format);
        if (eff_mode >= 2)
            return false;
        command_list *imm = target_q ? target_q->get_immediate_command_list() : nullptr;
        if (!imm)
            return false;
        ScopedAddonDispatch guard;
        const resource in_res[2] = { bb, g_gpu.eotf_io.src[0].res };
        const resource_usage in_old[2] = { resource_usage::present, resource_usage::shader_resource };
        const resource_usage in_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
        EmitSafeBarriers(imm, 2, in_res, in_old, in_mid);
        imm->copy_resource(bb, g_gpu.eotf_io.src[0].res);
        const resource_usage in_done[2] = { resource_usage::present, resource_usage::shader_resource };
        EmitSafeBarriers(imm, 2, in_res, in_mid, in_done);

        const resource meta_res[3] = {
            g_gpu.tex_apl.res, g_gpu.tex_boost_params.res, g_gpu.tex_pq_frame_nits.res
        };
        const resource_usage u_uav[3] = {
            resource_usage::unordered_access, resource_usage::unordered_access, resource_usage::unordered_access
        };
        const resource_usage u_srv[3] = {
            resource_usage::shader_resource, resource_usage::shader_resource, resource_usage::shader_resource
        };
        EmitSafeBarriers(imm, 3, meta_res, u_uav, u_srv);

        const auto elapsed_ms = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - g_gpu.eotf_start_time).count());
        const EotfAddonCB cb = BuildEotfAddonCB(bb_desc.texture.width, bb_desc.texture.height,
                                                cfg_snap, eff_rolloff, eff_mode, elapsed_ms);
        const sampler smps[2] = { g_gpu.smp_point, g_gpu.smp_linear };
        const resource_view srvs[4] = {
            g_gpu.eotf_io.src[0].srv, g_gpu.tex_apl.srv, g_gpu.tex_boost_params.srv, g_gpu.tex_pq_frame_nits.srv
        };
        const resource_view uavs[1] = { g_gpu.eotf_io.out_boost.uav };
        DispatchEotfStage(imm, g_gpu.st_inv_shot, cb, srvs, 4, uavs, 1, smps,
                          (cb.BufferWidth + 15u) / 16u, (cb.BufferHeight + 15u) / 16u, 1);

        EmitSafeBarriers(imm, 3, meta_res, u_srv, u_uav);

        const resource out_res[2] = { g_gpu.eotf_io.out_boost.res, bb };
        const resource_usage out_old[2] = { resource_usage::unordered_access, resource_usage::present };
        const resource_usage out_mid[2] = { resource_usage::copy_source, resource_usage::copy_dest };
        EmitSafeBarriers(imm, 2, out_res, out_old, out_mid);
        imm->copy_resource(g_gpu.eotf_io.out_boost.res, bb);
        const resource_usage out_done[2] = { resource_usage::unordered_access, resource_usage::present };
        EmitSafeBarriers(imm, 2, out_res, out_mid, out_done);

        target_q->flush_immediate_command_list();
        return true;
    };

    // Prune presented swapchain backbuffers from g_preui_boosted_bbs on every non-waiting Present
    // so recycled backbuffers never linger as stale boosted handles across swapchain cycles.
    if (armed_this_present || !g_shot_ctrl.IsWaitingForClean()) {
        if (!g_shot_ctrl.IsCaptureActive())
            g_preui_recording_clean_frame.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> plock(g_preui_shot_mutex);
        g_preui_boosted_bbs.erase(bb.handle);
        if (!g_shot_ctrl.IsCaptureActive())
            g_preui_clean_shot_bbs.erase(bb.handle);
    }

    if (!armed_this_present && g_shot_ctrl.IsWaitingForClean()) {
        if (!rt) {
            g_preui_recording_clean_frame.store(false, std::memory_order_release);
            g_preui_clean_exec_ready.store(false, std::memory_order_release);
            {
                std::lock_guard<std::mutex> plock(g_preui_shot_mutex);
                g_preui_clean_shot_bbs.clear();
            }
            g_shot_ctrl.CompleteCapture();
        } else {
            EotfConfig cfg_snap;
            float eff_rolloff = fo32_runtime::kMonitorDefaultRollOffNits;
            {
                std::lock_guard<std::mutex> lock(g_cfg_mutex);
                cfg_snap = g_eotf_cfg;
                eff_rolloff = EffectiveEotfRollOffNitsLocked();
            }
            const resource_desc bb_desc = dev->get_resource_desc(bb);
            int chosen_slot = -1;
            {
                std::lock_guard<std::mutex> glock(g_gpu_mutex);
                chosen_slot = find_clean_slot_locked(bb_desc);
            }

            // 1x Native FP16 PreUI fallback (when no Pre-FG ring owns Before HUD):
            // verify this exact swapchain backbuffer is NOT a pipelined boosted frame from Frame N.
            bool clean_fp16_bb_ready = false;
            if (chosen_slot < 0 && before_hud_3d_active && !ring_owns_now) {
                std::lock_guard<std::mutex> plock(g_preui_shot_mutex);
                if (g_preui_boosted_bbs.erase(bb.handle) > 0) {
                    clean_fp16_bb_ready = false;
                } else if (g_preui_clean_shot_bbs.erase(bb.handle) > 0) {
                    clean_fp16_bb_ready = true;
                    g_preui_clean_exec_ready.store(false, std::memory_order_release);
                    g_preui_recording_clean_frame.store(false, std::memory_order_release);
                } else if (g_preui_clean_exec_ready.exchange(false, std::memory_order_acq_rel)) {
                    clean_fp16_bb_ready = true;
                    g_preui_recording_clean_frame.store(false, std::memory_order_release);
                }
            }

            const int waited = g_shot_ctrl.wait_presents.fetch_add(1, std::memory_order_acq_rel) + 1;
            const bool timed_out = (waited >= fo32_runtime::DeferredScreenshotController::kMaxWaitPresents);

            if (chosen_slot >= 0 || clean_fp16_bb_ready || timed_out || use_standard) {
                command_queue *shot_q = rt->get_command_queue() ? rt->get_command_queue() : queue;
                const bool any_fx = fo32_runtime::HasActiveFxTechniques(rt);
                const bool save_before = fo32_runtime::ReadReShadeScreenshotBool(rt, "SaveBeforeShot", false);
                const bool save_overlay = fo32_runtime::ReadReShadeScreenshotBool(rt, "SaveOverlayShot", false);
                const bool want_overlay = save_overlay && g_shot_ctrl.overlay_open.load(std::memory_order_acquire);
                const format bb_norm = NormalizeColorViewFormat(bb_desc.texture.format);
                bool backed_up_boosted = false;

                if (chosen_slot >= 0) {
                    std::lock_guard<std::mutex> glock(g_gpu_mutex);
                    if (command_list *imm = shot_q ? shot_q->get_immediate_command_list() : nullptr) {
                        ScopedAddonDispatch guard;
                        // Isolate boosted backup in a Present-thread-only texture so render-thread OnBarrier
                        // can never clobber it, and never overwrite cur_bb after draw_gui() when want_overlay.
                        bool can_backup = !any_fx && !want_overlay;
                        if (can_backup &&
                            (!g_gpu.eotf_io.shot_backup.valid() ||
                             g_gpu.eotf_io.shot_backup.width != bb_desc.texture.width ||
                             g_gpu.eotf_io.shot_backup.height != bb_desc.texture.height ||
                             g_gpu.eotf_io.shot_backup.fmt != bb_norm)) {
                            RetireTexLocked(dev, g_gpu.eotf_io.shot_backup, true);
                            can_backup = CreateTex(
                                dev, bb_desc.texture.width, bb_desc.texture.height, bb_norm,
                                resource_usage::copy_dest | resource_usage::copy_source,
                                resource_usage::copy_source, false, false,
                                g_gpu.eotf_io.shot_backup, "FO32_ShotBackup");
                        }
                        if (can_backup && g_gpu.eotf_io.shot_backup.valid()) {
                            EmitSafeBarrierPair(imm,
                                bb, resource_usage::present, resource_usage::copy_source,
                                g_gpu.eotf_io.shot_backup.res, resource_usage::copy_source, resource_usage::copy_dest);
                            imm->copy_resource(bb, g_gpu.eotf_io.shot_backup.res);
                            const resource b_res[3] = {
                                bb, g_gpu.eotf_io.shot_backup.res, g_gpu.eotf_io.src[chosen_slot].res
                            };
                            const resource_usage b_old[3] = {
                                resource_usage::copy_source, resource_usage::copy_dest, resource_usage::shader_resource
                            };
                            const resource_usage b_new[3] = {
                                resource_usage::copy_dest, resource_usage::copy_source, resource_usage::copy_source
                            };
                            EmitSafeBarriers(imm, 3, b_res, b_old, b_new);
                            backed_up_boosted = true;
                        } else {
                            EmitSafeBarrierPair(imm,
                                g_gpu.eotf_io.src[chosen_slot].res, resource_usage::shader_resource, resource_usage::copy_source,
                                bb, resource_usage::present, resource_usage::copy_dest);
                        }
                        imm->copy_resource(g_gpu.eotf_io.src[chosen_slot].res, bb);
                        EmitSafeBarrierPair(imm,
                            g_gpu.eotf_io.src[chosen_slot].res, resource_usage::copy_source, resource_usage::shader_resource,
                            bb, resource_usage::copy_dest, resource_usage::present);
                        shot_q->flush_immediate_command_list();
                    }
                    g_gpu.eotf_io.slot_valid[0] = false;
                    g_gpu.eotf_io.slot_valid[1] = false;
                    g_gpu.eotf_io.last_captured_slot = -1;
                } else if (!clean_fp16_bb_ready && !use_standard && !before_hud_3d_active) {
                    // Timeout fallback in full-frame mode only (never darken unboosted HUD in Before-HUD 3D mode)
                    std::lock_guard<std::mutex> glock(g_gpu_mutex);
                    run_inverse_strip_locked(shot_q, bb_desc, cfg_snap, eff_rolloff);
                }

                g_shot_ctrl.BeginShotSequence(rt);
                char post_buf[48] = {};
                if (!any_fx) {
                    {
                        ScopedAddonDispatch guard;
                        rt->save_screenshot(g_shot_ctrl.FormatDeferredPostfix(nullptr, post_buf, sizeof(post_buf)));
                    }
                    if (want_overlay) {
                        g_shot_ctrl.pending_overlay_shot.store(true, std::memory_order_release);
                    } else if (backed_up_boosted) {
                        std::lock_guard<std::mutex> glock(g_gpu_mutex);
                        if (g_gpu.eotf_io.shot_backup.valid() &&
                            g_gpu.eotf_io.shot_backup.width == bb_desc.texture.width &&
                            g_gpu.eotf_io.shot_backup.height == bb_desc.texture.height &&
                            g_gpu.eotf_io.shot_backup.fmt == bb_norm) {
                            if (command_list *imm = shot_q ? shot_q->get_immediate_command_list() : nullptr) {
                                ScopedAddonDispatch guard;
                                EmitSafeBarrier(imm, bb, resource_usage::present, resource_usage::copy_dest);
                                imm->copy_resource(g_gpu.eotf_io.shot_backup.res, bb);
                                EmitSafeBarrier(imm, bb, resource_usage::copy_dest, resource_usage::present);
                                shot_q->flush_immediate_command_list();
                            }
                        }
                    }
                } else {
                    g_shot_ctrl.pending_before_fx_shot.store(save_before, std::memory_order_release);
                    g_shot_ctrl.pending_after_fx_save_before.store(save_before, std::memory_order_release);
                    g_shot_ctrl.pending_after_fx_shot.store(true, std::memory_order_release);
                    g_shot_ctrl.pending_overlay_shot.store(want_overlay, std::memory_order_release);
                }
                g_preui_recording_clean_frame.store(false, std::memory_order_release);
                g_preui_clean_exec_ready.store(false, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> plock(g_preui_shot_mutex);
                    g_preui_clean_shot_bbs.clear();
                }
                g_shot_ctrl.CompleteCapture();
                return;
            }
            // Still waiting on a generated FG frame or pipelined boosted frame: leave backbuffer untouched (0 flicker).
        }
    } else if (!armed_this_present && g_shot_ctrl.IsImmediateFallback()) {
        g_shot_ctrl.active_this_present_pb.store(true, std::memory_order_release);

        if (was_prefg || (timing == 2 && was_fullframe_boost) || before_hud_3d_active) {
            EotfConfig cfg_snap;
            float eff_rolloff = fo32_runtime::kMonitorDefaultRollOffNits;
            {
                std::lock_guard<std::mutex> lock(g_cfg_mutex);
                cfg_snap = g_eotf_cfg;
                eff_rolloff = EffectiveEotfRollOffNitsLocked();
            }
            std::lock_guard<std::mutex> glock(g_gpu_mutex);
            const resource_desc bb_desc = dev->get_resource_desc(bb);
            const int chosen_slot = find_clean_slot_locked(bb_desc);
            if (chosen_slot >= 0) {
                if (command_list *imm = queue->get_immediate_command_list()) {
                    ScopedAddonDispatch guard;
                    EmitSafeBarrierPair(imm,
                        g_gpu.eotf_io.src[chosen_slot].res, resource_usage::shader_resource, resource_usage::copy_source,
                        bb, resource_usage::present, resource_usage::copy_dest);
                    imm->copy_resource(g_gpu.eotf_io.src[chosen_slot].res, bb);
                    EmitSafeBarrierPair(imm,
                        g_gpu.eotf_io.src[chosen_slot].res, resource_usage::copy_source, resource_usage::shader_resource,
                        bb, resource_usage::copy_dest, resource_usage::present);
                    queue->flush_immediate_command_list();
                }
            } else if (!before_hud_3d_active) {
                run_inverse_strip_locked(queue, bb_desc, cfg_snap, eff_rolloff);
            }
        }
        return;
    }

    if (need_postui_bb_measure && bb.handle) {
        if (command_list *imm = queue->get_immediate_command_list()) {
            ScopedAddonDispatch guard;
            if (RunHudAplMeasureOnTarget(imm, queue, dev, bb, resource_usage::present, 1u))
                queue->flush_immediate_command_list();
        }
    } else if (need_hud_apl_clear) {
        if (command_list *imm = queue->get_immediate_command_list()) {
            ScopedAddonDispatch guard;
            if (RunHudAplMeasureOnTarget(imm, queue, dev, { 0 }, resource_usage::undefined, 2u))
                queue->flush_immediate_command_list();
        }
    }

    if (use_standard && EotfActive()) {
        if (command_list *imm = queue->get_immediate_command_list()) {
            ScopedAddonDispatch guard;
            if (RunEotfOnTarget(imm, queue, dev, bb, resource_usage::present, true, false)) {
                queue->flush_immediate_command_list();
                std::lock_guard<std::mutex> glock(g_gpu_mutex);
                const int imm_src = g_gpu.last_imm_src_slot;
                const int imm_ts  = g_gpu.last_imm_ts_slot;
                g_gpu.last_imm_src_slot = -1;
                g_gpu.last_imm_ts_slot  = -1;
                if (imm_src >= 0 || imm_ts >= 0) {
                    uint64_t f_tok = 0;
                    uint64_t f_val = 0;
                    if (SignalQueueFenceLocked(dev, queue, f_tok, f_val)) {
                        if (imm_src >= 0 && imm_src < 2) {
                            g_gpu.eotf_io.slot_fence_token[imm_src] = f_tok;
                            g_gpu.eotf_io.slot_fence_val[imm_src]   = f_val;
                        }
                        if (imm_ts >= 0 && imm_ts < static_cast<int>(GpuState::kTsSlots)) {
                            g_gpu.ts_fence_token[imm_ts] = f_tok;
                            g_gpu.ts_fence_val[imm_ts]   = f_val;
                        }
                    } else {
                        if (imm_src >= 0 && imm_src < 2)
                            g_gpu.eotf_io.slot_valid[imm_src] = false;
                        if (imm_ts >= 0 && imm_ts < static_cast<int>(GpuState::kTsSlots)) {
                            g_gpu.ts_in_flight[imm_ts]   = false;
                            g_gpu.ts_fence_token[imm_ts] = 0;
                            g_gpu.ts_fence_val[imm_ts]   = 0;
                        }
                    }
                }
            }
        }
    }
#endif // WUWA_INCLUDE_EOTF
}

#if WUWA_INCLUDE_EOTF
void OnSuppressScreenshotOverlay(effect_runtime *runtime) {
    if (!runtime) return;
    if (effect_runtime *primary_rt = g_runtime.load(std::memory_order_acquire)) {
        if (runtime != primary_rt)
            return;
    }
    g_shot_ctrl.OnOverlayTick();
}

void OnReShadeBeginEffects(effect_runtime *runtime, command_list *cmd_list, resource_view rtv, resource_view) {
    if (!g_shot_ctrl.pending_before_fx_shot.load(std::memory_order_acquire))
        return;
    if (!runtime || !IsD3D12Device(runtime->get_device()))
        return;
    if (effect_runtime *primary_rt = g_runtime.load(std::memory_order_acquire)) {
        if (runtime != primary_rt)
            return;
    }
    if (!g_shot_ctrl.pending_before_fx_shot.exchange(false, std::memory_order_acq_rel))
        return;

    device *dev = runtime->get_device();
    const resource cur_bb = runtime->get_current_back_buffer();
    const resource rtv_res = (dev && rtv.handle) ? dev->get_resource_from_view(rtv) : resource{ 0 };
    const bool transition_bb = (cmd_list != nullptr && cur_bb.handle != 0 && rtv_res.handle == cur_bb.handle);

    ScopedAddonDispatch guard;
    if (transition_bb)
        EmitSafeBarrier(cmd_list, cur_bb, resource_usage::render_target, resource_usage::present);
    char post_buf[48] = {};
    runtime->save_screenshot(g_shot_ctrl.FormatDeferredPostfix("Before", post_buf, sizeof(post_buf)));
    if (transition_bb)
        EmitSafeBarrier(cmd_list, cur_bb, resource_usage::present, resource_usage::render_target);
}

void OnReShadeFinishEffects(effect_runtime *runtime, command_list *cmd_list, resource_view rtv, resource_view) {
    if (!g_shot_ctrl.pending_after_fx_shot.load(std::memory_order_acquire))
        return;
    if (!runtime || !IsD3D12Device(runtime->get_device()))
        return;
    if (effect_runtime *primary_rt = g_runtime.load(std::memory_order_acquire)) {
        if (runtime != primary_rt)
            return;
    }
    if (!g_shot_ctrl.pending_after_fx_shot.exchange(false, std::memory_order_acq_rel))
        return;

    device *dev = runtime->get_device();
    const resource cur_bb = runtime->get_current_back_buffer();
    const resource rtv_res = (dev && rtv.handle) ? dev->get_resource_from_view(rtv) : resource{ 0 };
    const bool transition_bb = (cmd_list != nullptr && cur_bb.handle != 0 && rtv_res.handle == cur_bb.handle);
    const bool save_before = g_shot_ctrl.pending_after_fx_save_before.exchange(false, std::memory_order_acq_rel);

    ScopedAddonDispatch guard;
    if (transition_bb)
        EmitSafeBarrier(cmd_list, cur_bb, resource_usage::render_target, resource_usage::present);
    char post_buf[48] = {};
    runtime->save_screenshot(
        g_shot_ctrl.FormatDeferredPostfix(save_before ? "After" : nullptr, post_buf, sizeof(post_buf)));
    if (transition_bb)
        EmitSafeBarrier(cmd_list, cur_bb, resource_usage::present, resource_usage::render_target);
}
#endif

bool OnReShadeOpenOverlay(effect_runtime *runtime, bool open, input_source) {
    RefreshModuleCrossLocks();
#if WUWA_INCLUDE_EOTF
    if (effect_runtime *primary_rt = g_runtime.load(std::memory_order_acquire); !primary_rt || runtime == primary_rt) {
        g_shot_ctrl.overlay_open.store(open, std::memory_order_release);
        if (!open)
            g_shot_ctrl.InvalidateHotkeyCache();
    }
#else
    (void)runtime;
#endif
    if (g_sync_renodx_fast.load(std::memory_order_acquire)) {
        UpdateRenoDXSync(true);
        if (!open)
            g_sync_renodx_after_overlay_close.store(true, std::memory_order_release);
    }
    return false;
}

void OnReShadePresent(effect_runtime *runtime) {
    if (!runtime || !IsD3D12Device(runtime->get_device())) return;

    if (g_sync_renodx_after_overlay_close.exchange(false, std::memory_order_acq_rel) &&
        g_sync_renodx_fast.load(std::memory_order_acquire)) {
        UpdateRenoDXSync(true);
    }

#if WUWA_INCLUDE_EOTF
    if (effect_runtime *primary_rt = g_runtime.load(std::memory_order_acquire); !primary_rt || runtime == primary_rt) {
        if (g_shot_ctrl.pending_before_fx_shot.exchange(false, std::memory_order_acq_rel)) {
            char post_buf[48] = {};
            ScopedAddonDispatch guard;
            runtime->save_screenshot(g_shot_ctrl.FormatDeferredPostfix("Before", post_buf, sizeof(post_buf)));
        }

        if (g_shot_ctrl.pending_after_fx_shot.exchange(false, std::memory_order_acq_rel)) {
            const bool save_before = g_shot_ctrl.pending_after_fx_save_before.exchange(false, std::memory_order_acq_rel);
            char post_buf[48] = {};
            ScopedAddonDispatch guard;
            runtime->save_screenshot(
                g_shot_ctrl.FormatDeferredPostfix(save_before ? "After" : nullptr, post_buf, sizeof(post_buf)));
        }

        if (g_shot_ctrl.pending_overlay_shot.exchange(false, std::memory_order_acq_rel)) {
            char post_buf[48] = {};
            ScopedAddonDispatch guard;
            runtime->save_screenshot(g_shot_ctrl.FormatDeferredPostfix("Overlay", post_buf, sizeof(post_buf)));
        }

        g_shot_ctrl.OnReShadePresentEnd(OnSuppressScreenshotOverlay);
    }
#endif

    // Allocation-free preset path change check; reloads only when user switches ReShade presets
    bool preset_changed = false;
    {
        std::lock_guard<std::mutex> lock(g_cfg_mutex);
        preset_changed = HasPresetPathChanged(runtime, g_loaded_preset_path);
    }
    if (preset_changed) {
        LoadSettings(runtime);
        if (g_sync_renodx_fast.load(std::memory_order_acquire))
            UpdateRenoDXSync(true);
    }

    ProcessHotkeys(runtime);
}

// ============================================================================
// Plain-English ImGui Overlay UI
// ============================================================================

void HelpTooltip(const char *text) {
    const char *loc = Tr(text);
    if (loc && loc[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextUnformatted(loc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

float ComputeSliderWidth(const char *label = nullptr) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float btn_w = ImGui::GetFrameHeight() + st.ItemSpacing.x;
    float w = (avail - btn_w) * 0.54f;
    if (label && label[0]) {
        const float label_w = ImGui::CalcTextSize(label, nullptr, true).x;
        if (label_w > 0.0f) {
            const float max_for_label = avail - btn_w - st.ItemInnerSpacing.x - label_w - 4.0f;
            if (max_for_label < w)
                w = max_for_label;
        }
    }
    return (std::max)(110.0f, w);
}

bool ResetIconButton(const char *id, bool is_default) {
    const float size = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(is_default);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    const bool hovered = !is_default && ImGui::IsItemHovered();
    const bool active = !is_default && ImGui::IsItemActive();
    ImGui::EndDisabled();

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 bg_col = ImGui::GetColorU32(
        active ? ImGuiCol_ButtonActive : (hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button),
        is_default ? 0.35f : 1.0f);
    const ImU32 fg_col = ImGui::GetColorU32(ImGuiCol_Text, is_default ? 0.38f : 0.92f);
    dl->AddRectFilled(p0, p1, bg_col, size * 0.5f, 0);

    const ImVec2 center((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
    const float r = size * 0.27f;
    const float thick = (std::max)(1.6f, size * 0.11f);
    constexpr int kSegs = 14;
    constexpr float a_start = 2.35619449f;
    constexpr float a_end = -2.35619449f;
    ImVec2 pts[kSegs + 1];
    for (int i = 0; i <= kSegs; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSegs);
        const float a = a_start + (a_end - a_start) * t;
        pts[i] = ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r);
    }
    for (int i = 0; i < kSegs; ++i)
        dl->AddLine(pts[i], pts[i + 1], fg_col, thick);

    const ImVec2 tip_base = pts[kSegs];
    const float ah = size * 0.17f;
    const ImVec2 dir(-0.70710678f, 0.70710678f);
    const ImVec2 nrm(-dir.y, dir.x);
    dl->AddTriangleFilled(
        ImVec2(tip_base.x + dir.x * (ah * 0.65f), tip_base.y + dir.y * (ah * 0.65f)),
        ImVec2(tip_base.x - dir.x * (ah * 0.45f) + nrm.x * (ah * 0.85f), tip_base.y - dir.y * (ah * 0.45f) + nrm.y * (ah * 0.85f)),
        ImVec2(tip_base.x - dir.x * (ah * 0.45f) - nrm.x * (ah * 0.85f), tip_base.y - dir.y * (ah * 0.45f) - nrm.y * (ah * 0.85f)),
        fg_col);
    return clicked;
}

bool SliderFloatWithReset(const char *label, float &val, float default_val,
                          float min_v, float max_v, const char *fmt, const char *tooltip) {
    bool changed = false;
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###val", disp);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    changed |= ImGui::SliderFloat(wlabel, &val, min_v, max_v, fmt);
    HelpTooltip(tooltip);

    ImGui::SameLine();
    const bool is_default = std::fabs(val - default_val) < 1e-4f;
    if (ResetIconButton("##reset", is_default)) {
        val = default_val;
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        char val_buf[32] = {};
        std::snprintf(val_buf, sizeof(val_buf), fmt, default_val);
        ImGui::SetTooltip(Tr("Reset to default (%s)"), val_buf);
    }
    ImGui::PopID();
    return changed;
}

bool SliderIntWithReset(const char *label, int &val, int default_val,
                        int min_v, int max_v, const char *tooltip) {
    bool changed = false;
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###val", disp);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(ComputeSliderWidth(disp));
    changed |= ImGui::SliderInt(wlabel, &val, min_v, max_v);
    HelpTooltip(tooltip);

    ImGui::SameLine();
    const bool is_default = (val == default_val);
    if (ResetIconButton("##reset", is_default)) {
        val = default_val;
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(Tr("Reset to default (%d)"), default_val);
    ImGui::PopID();
    return changed;
}

bool HotkeyPicker(const char *label, int &vk_code, const char *tooltip, bool &any_active) {
    static ImGuiID s_active_id = 0;
    static int s_last_key_held = 0;
    bool changed = false;
    const char *disp = Tr(label);
    const char *hint = Tr("Click & press key...");
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###hk", disp);
    ImGui::PushID(label);
    const ImGuiID item_id = ImGui::GetID(wlabel);

    const char *key_name = Tr(GetKeyName(vk_code));
    char buf[64] = {};
    if (key_name && key_name[0] != '\0')
        std::snprintf(buf, sizeof(buf), "%s", key_name);

    const float hint_w = ImGui::CalcTextSize(hint).x +
                         ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
    ImGui::SetNextItemWidth((std::max)(180.0f, hint_w));
    ImGui::InputTextWithHint(
        wlabel, hint, buf, sizeof(buf),
        ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_NoHorizontalScroll);

    if (ImGui::IsItemActive()) {
        if (s_active_id != item_id) {
            s_active_id = item_id;
            s_last_key_held = 0;
        }
        any_active = true;
        int pressed = GetLastKeyPressedImGui();
        if (pressed != 0 && pressed != s_last_key_held) {
            if (pressed == VK_BACK || pressed == VK_DELETE) {
                vk_code = 0;
                changed = true;
            } else if (pressed != VK_ESCAPE) {
                vk_code = pressed;
                changed = true;
            }
            s_last_key_held = pressed;
        } else if (pressed == 0) {
            s_last_key_held = 0;
        }
    } else if (s_active_id == item_id) {
        s_active_id = 0;
        s_last_key_held = 0;
    }
    HelpTooltip(tooltip);

    if (vk_code != 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("X")) {
            vk_code = 0;
            changed = true;
        }
        HelpTooltip("Clear this shortcut key.");
    }

    ImGui::PopID();
    return changed;
}

bool CheckboxWithReset(const char *label, bool &val, bool def_val, const char *tooltip) {
    const char *disp = Tr(label);
    char wlabel[256] = {};
    std::snprintf(wlabel, sizeof(wlabel), "%s###chk", disp);
    ImGui::PushID(label);
    bool ch = ImGui::Checkbox(wlabel, &val);
    HelpTooltip(tooltip);
    if (val != def_val) {
        ImGui::SameLine();
        if (ResetIconButton("##chk_reset", false)) {
            val = def_val;
            ch = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(Tr("Reset to default (%s)"), Tr(def_val ? "Checked" : "Unchecked"));
    }
    ImGui::PopID();
    return ch;
}

bool ComboWithReset(const char *label, int &val, int def_val,
                    const char *const items[], int count, const char *tooltip) {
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

    ImGui::SameLine();
    const bool is_default = (val == def_val);
    if (ResetIconButton("##reset", is_default)) {
        val = def_val;
        ch = true;
    }
    if (ImGui::IsItemHovered() && def_val >= 0 && def_val < safe_count)
        ImGui::SetTooltip(Tr("Reset to default (%s)"), loc_items[def_val]);
    ImGui::PopID();
    return ch;
}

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
        HelpTooltip("Right-click section header or click here to restore this section to defaults.");
    }
    ImGui::PopID();
    return open;
}

bool IsNativeGlareSectionModified(const AddonSettings &c) {
    return c.native_ue4_glare_step != kDefaults.native_ue4_glare_step;
}

void ResetNativeGlareSection(AddonSettings &c) {
    c.native_ue4_glare_step = kDefaults.native_ue4_glare_step;
}

bool IsExtraGlowSectionModified(const AddonSettings &c) {
    // Preserves hotkey_bloom intentionally
    return c.enable_bloom != kDefaults.enable_bloom ||
           std::fabs(c.bloom_intensity - kDefaults.bloom_intensity) > 1e-4f ||
           std::fabs(c.bloom_saturation - kDefaults.bloom_saturation) > 1e-4f ||
           std::fabs(c.glare_blend - kDefaults.glare_blend) > 1e-4f ||
           std::fabs(c.glare_scatter_radius - kDefaults.glare_scatter_radius) > 1e-4f ||
           std::fabs(c.vfx_emissive_bleed - kDefaults.vfx_emissive_bleed) > 1e-4f;
}

void ResetExtraGlowSection(AddonSettings &c) {
    c.enable_bloom         = kDefaults.enable_bloom;
    c.bloom_intensity      = kDefaults.bloom_intensity;
    c.bloom_saturation     = kDefaults.bloom_saturation;
    c.glare_blend          = kDefaults.glare_blend;
    c.glare_scatter_radius = kDefaults.glare_scatter_radius;
    c.vfx_emissive_bleed   = kDefaults.vfx_emissive_bleed;
}

bool IsAdvancedGlowSectionModified(const AddonSettings &c) {
    return c.strict_3d_only != kDefaults.strict_3d_only ||
           c.auto_scale_from_paper_white != kDefaults.auto_scale_from_paper_white ||
           std::fabs(c.bloom_threshold_nits - kDefaults.bloom_threshold_nits) > 1e-2f ||
           std::fabs(c.soft_knee - kDefaults.soft_knee) > 1e-4f ||
           std::fabs(c.ocular_psf_curve - kDefaults.ocular_psf_curve) > 1e-4f ||
           std::fabs(c.firefly_suppression - kDefaults.firefly_suppression) > 1e-4f ||
           std::fabs(c.peak_shoulder_start - kDefaults.peak_shoulder_start) > 1e-4f;
}

void ResetAdvancedGlowSection(AddonSettings &c) {
    c.strict_3d_only              = kDefaults.strict_3d_only;
    c.auto_scale_from_paper_white = kDefaults.auto_scale_from_paper_white;
    c.bloom_threshold_nits        = kDefaults.bloom_threshold_nits;
    c.soft_knee                   = kDefaults.soft_knee;
    c.ocular_psf_curve            = kDefaults.ocular_psf_curve;
    c.firefly_suppression         = kDefaults.firefly_suppression;
    c.peak_shoulder_start         = kDefaults.peak_shoulder_start;
}

bool IsDisplayBrightnessSectionModified(const AddonSettings &c
#if WUWA_INCLUDE_EOTF
    , const EotfConfig &ec
#endif
) {
    return c.sync_renodx != kDefaults.sync_renodx ||
           c.preset_mode != kDefaults.preset_mode ||
#if WUWA_INCLUDE_EOTF
           std::fabs(ec.boost_roll_off - kEotfDefaults.boost_roll_off) > 1e-2f ||
#else
           std::fabs(c.peak_nits - kDefaults.peak_nits) > 1e-2f ||
#endif
           std::fabs(c.paper_white_nits - kDefaults.paper_white_nits) > 1e-2f ||
           std::fabs(c.ui_nits - kDefaults.ui_nits) > 1e-2f ||
           c.pre_ui_gamma != kDefaults.pre_ui_gamma;
}

void ResetDisplayBrightnessSection(AddonSettings &c
#if WUWA_INCLUDE_EOTF
    , EotfConfig &ec
#endif
) {
    c.sync_renodx      = kDefaults.sync_renodx;
    c.preset_mode      = kDefaults.preset_mode;
    c.peak_nits        = kDefaults.peak_nits;
#if WUWA_INCLUDE_EOTF
    ec.boost_roll_off  = kEotfDefaults.boost_roll_off;
#endif
    c.paper_white_nits = kDefaults.paper_white_nits;
    c.ui_nits          = kDefaults.ui_nits;
    c.pre_ui_gamma     = kDefaults.pre_ui_gamma;
}

#if WUWA_INCLUDE_EOTF
bool IsEotfMainSectionModified(const EotfConfig &c) {
    return c.enable_eotf_boost != kEotfDefaults.enable_eotf_boost ||
           c.boost_mode != kEotfDefaults.boost_mode ||
           c.hook_timing != kEotfDefaults.hook_timing ||
           c.exclude_from_screenshots != kEotfDefaults.exclude_from_screenshots ||
           std::fabs(c.max_apl_boost_strength - kEotfDefaults.max_apl_boost_strength) > 1e-4f ||
           std::fabs(c.highlight_contrast_strength - kEotfDefaults.highlight_contrast_strength) > 1e-2f ||
           c.enable_shadow_protection != kEotfDefaults.enable_shadow_protection ||
           std::fabs(c.shadow_protect_nits - kEotfDefaults.shadow_protect_nits) > 1e-4f ||
           c.enable_near_black_lift != kEotfDefaults.enable_near_black_lift ||
           std::fabs(c.near_black_lift_nits - kEotfDefaults.near_black_lift_nits) > 1e-4f ||
           c.enable_color_preserve != kEotfDefaults.enable_color_preserve ||
           std::fabs(c.color_preserving_boost_pct - kEotfDefaults.color_preserving_boost_pct) > 1e-2f;
}

void ResetEotfMainSection(EotfConfig &c) {
    c.enable_eotf_boost           = kEotfDefaults.enable_eotf_boost;
    c.boost_mode                  = kEotfDefaults.boost_mode;
    c.hook_timing                 = kEotfDefaults.hook_timing;
    c.exclude_from_screenshots    = kEotfDefaults.exclude_from_screenshots;
    c.max_apl_boost_strength      = kEotfDefaults.max_apl_boost_strength;
    c.highlight_contrast_strength = kEotfDefaults.highlight_contrast_strength;
    c.enable_shadow_protection    = kEotfDefaults.enable_shadow_protection;
    c.shadow_protect_nits         = kEotfDefaults.shadow_protect_nits;
    c.enable_near_black_lift      = kEotfDefaults.enable_near_black_lift;
    c.near_black_lift_nits        = kEotfDefaults.near_black_lift_nits;
    c.enable_color_preserve       = kEotfDefaults.enable_color_preserve;
    c.color_preserving_boost_pct  = kEotfDefaults.color_preserving_boost_pct;
}

bool IsPerAplSectionModified(const EotfConfig &c)        { return fo32_runtime::IsEotfPerAplModified(c); }
void ResetPerAplSection(EotfConfig &c)                   { fo32_runtime::ResetEotfPerApl(c); }
bool IsSharpenSectionModified(const EotfConfig &c)       { return fo32_runtime::IsEotfSharpenModified(c); }
void ResetSharpenSection(EotfConfig &c)                  { fo32_runtime::ResetEotfSharpen(c); }
bool IsToolsSectionModified(const EotfConfig &c)         { return fo32_runtime::IsEotfToolsModified(c); }
void ResetToolsSection(EotfConfig &c)                    { fo32_runtime::ResetEotfTools(c); }
bool IsAdvancedBoostSectionModified(const EotfConfig &c) { return fo32_runtime::IsEotfAdvModified(c); }
void ResetAdvancedBoostSection(EotfConfig &c)            { fo32_runtime::ResetEotfAdv(c); }
#endif // WUWA_INCLUDE_EOTF

void DrawSettingsOverlay(effect_runtime *runtime) {
    RefreshModuleCrossLocks();
    fo32_i18n::DrawLanguageSwitchRow();
    ImGui::Separator();

    if (runtime && !IsD3D12Device(runtime->get_device())) {
        ImGui::TextUnformatted(Tr("WuWa Ocular Glare Bloom: Inactive (Requires DirectX 12)."));
        return;
    }

#if !WUWA_INCLUDE_EOTF
    if (YieldedToUnified()) {
        ImGui::TextColored(ImVec4(1.00f, 0.85f, 0.25f, 1.0f),
            "%s", Tr("Paused: WuWa_GlareBloom_EOTF.addon64 is loaded and handling Eye-Glare + HDR Boost."));
        return;
    }
#endif

    std::string gpu_status_copy;
    {
        std::lock_guard<std::mutex> glock(g_gpu_mutex);
        gpu_status_copy = g_gpu.status_msg;
    }

    std::lock_guard<std::mutex> clock(g_cfg_mutex);
    if (g_cfg.sync_renodx)
        UpdateRenoDXSyncLocked(true);

    bool changed = false;
    bool any_hotkey_active = false;

    const bool nb_used = g_native_bloom_used_display.load(std::memory_order_relaxed);
    const float eff_peak = EffectivePeakNitsLocked();
    const float eff_pw = EffectivePaperWhiteNitsLocked();
    const float eff_ui = EffectiveUINitsLocked();
    const float eff_thresh = EffectiveBloomThresholdNitsLocked();

    // Plain-English / Localized top status lines
#if WUWA_INCLUDE_EOTF
    if (EotfPausedForStandalone()) {
        ImGui::TextColored(ImVec4(1.00f, 0.85f, 0.25f, 1.0f),
            "%s", Tr("HDR Brightness Boost Paused: standalone FO32U2P_EOTF_PreFG.addon64 is also loaded."));
    } else if (!ComputeEotfNeed(g_eotf_cfg)) {
        ImGui::TextUnformatted(Tr("FO32U2P Boost Status: Off"));
    } else if (g_eotf_cfg.hook_timing == 2) {
        if (g_gpu.running_preui_eotf.load(std::memory_order_acquire)) {
            ImGui::TextColored(ImVec4(0.30f, 1.00f, 0.35f, 1.0f),
                "%s", Tr("FO32U2P Boost Status: Running Before HUD (3D World Only)"));
        } else {
            ImGui::TextColored(ImVec4(1.00f, 0.85f, 0.25f, 1.0f),
                "%s", Tr("FO32U2P Boost Status: Standby (Before HUD - 2D Menu / Waiting for 3D)"));
        }
    } else {
        const bool prefg = g_gpu.running_prefg.load(std::memory_order_acquire) && (g_eotf_cfg.hook_timing == 0);
        if (prefg) {
            ImGui::TextColored(ImVec4(0.30f, 1.00f, 0.35f, 1.0f),
                "%s", Tr("FO32U2P Boost Status: Running Before Frame Generation (1x per Native Frame)"));
        } else {
            ImGui::TextColored(ImVec4(1.00f, 0.85f, 0.25f, 1.0f),
                "%s", Tr("FO32U2P Boost Status: Running After Frame Generation (Standard)"));
        }
    }
#endif

    if (g_cfg.native_ue4_glare_step == 0) {
        ImGui::TextUnformatted(Tr("Eye-Glare Patch: Off (Using Original Game Bloom)"));
    } else {
        ImGui::Text(Tr("Eye-Glare Patch: %s (%d%% Strength)"),
                    Tr(nb_used ? "Active" : "Ready (Waiting for Bright Scene)"),
                    g_cfg.native_ue4_glare_step * 25);
    }

    if (ComputeBloomActive(g_cfg)) {
        ImGui::Text(Tr("Extra HDR Glow: %s  |  RenoDX Sync: %s"),
                    Tr(gpu_status_copy.c_str()),
                    Tr((g_cfg.sync_renodx && g_found_renodx_keys) ? "On" : "Manual"));
    } else {
        ImGui::Text(Tr("Extra HDR Glow: Off  |  RenoDX Sync: %s"),
                    Tr((g_cfg.sync_renodx && g_found_renodx_keys) ? "On" : "Manual"));
    }

    ImGui::Separator();

    // ---- Section 1: Display Brightness & RenoDX Sync (Open by default) ----
    bool reset_disp = false;
    const bool disp_mod = IsDisplayBrightnessSectionModified(g_cfg
#if WUWA_INCLUDE_EOTF
        , g_eotf_cfg
#endif
    );
    if (BeginSectionWithReset("1. Display Brightness & RenoDX Sync", true, disp_mod, reset_disp)) {
        const bool prev_sync = g_cfg.sync_renodx;
        if (CheckboxWithReset("Sync Brightness Levels from RenoDX", g_cfg.sync_renodx, kDefaults.sync_renodx,
                "Reads Peak Brightness, Game Brightness, and Pre-UI calibration scale from RenoDX.\n"
                "Unchecking copies your last synced values into the manual sliders below and stops background polling completely.")) {
            changed = true;
            if (prev_sync && !g_cfg.sync_renodx) {
                if (g_renodx_has_peak) {
                    g_cfg.peak_nits = std::clamp(g_renodx_peak_nits, 200.0f, fo32_runtime::kMonitorMaxNits);
#if WUWA_INCLUDE_EOTF
                    g_eotf_cfg.boost_roll_off = std::clamp(g_renodx_peak_nits, 0.0f, fo32_runtime::kMonitorMaxNits);
#endif
                }
                if (g_renodx_has_paper_white)
                    g_cfg.paper_white_nits = std::clamp(g_renodx_paper_white_nits, 80.0f, 1000.0f);
                if (g_renodx_has_ui_nits)
                    g_cfg.ui_nits = std::clamp(g_renodx_ui_nits, 48.0f, 1000.0f);
                if (g_renodx_has_gamma)
                    g_cfg.pre_ui_gamma = std::clamp(g_renodx_preui_gamma, 0, 2);
            } else if (!prev_sync && g_cfg.sync_renodx) {
                UpdateRenoDXSyncLocked(true);
            }
        }

        if (g_cfg.sync_renodx) {
            static const char *kPresetLabels[] = {
                "Auto (Follow Last Changed Preset)",
                "Preset #1",
                "Preset #2",
                "Preset #3"
            };
            if (ComboWithReset("RenoDX Preset Source", g_cfg.preset_mode, kDefaults.preset_mode,
                               kPresetLabels, 4,
                               "RenoDX does not save an active preset index to disk. Auto follows whichever preset you edited most recently; pick Preset #1, #2, or #3 to lock to one slot.")) {
                changed = true;
                UpdateRenoDXSyncLocked(true);
            }
            ImGui::Text(Tr("Active Brightness: Peak %.0f (%s)  |  Game %.0f (%s)  |  Pre-UI Scale %.0f nits"),
                        EffectivePeakNitsLocked(), Tr(g_renodx_has_peak ? "RenoDX" : "Manual"),
                        EffectivePaperWhiteNitsLocked(), Tr(g_renodx_has_paper_white ? "RenoDX" : "Manual"),
                        EffectiveUINitsLocked());
        }

        if (!(g_cfg.sync_renodx && g_renodx_has_peak)) {
#if WUWA_INCLUDE_EOTF
            changed |= SliderFloatWithReset("Peak Brightness Limit (Nits)", g_eotf_cfg.boost_roll_off,
                kEotfDefaults.boost_roll_off, 0.0f, fo32_runtime::kMonitorMaxNits, "%.0f",
                "Shared display peak limit (in nits) for both HDR Brightness Boost roll-off and Extra HDR Glow highlight protection (1000 default).");
#else
            changed |= SliderFloatWithReset("Peak Brightness Limit (Nits)", g_cfg.peak_nits,
                kDefaults.peak_nits, 200.0f, fo32_runtime::kMonitorMaxNits, "%.0f",
                "Manual display peak brightness limit in nits (1000 default).");
#endif
        }
        if (!(g_cfg.sync_renodx && g_renodx_has_paper_white)) {
            changed |= SliderFloatWithReset("Game Brightness / Paper White (Nits)", g_cfg.paper_white_nits,
                kDefaults.paper_white_nits, 80.0f, 1000.0f, "%.0f",
                "Manual diffuse game brightness in nits (203 default).");
        }
        if (!(g_cfg.sync_renodx && g_renodx_has_ui_nits)) {
            changed |= SliderFloatWithReset("Pre-UI Calibration Scale (Nits)", g_cfg.ui_nits,
                kDefaults.ui_nits, 48.0f, 1000.0f, "%.0f",
                "Calibration value only (does NOT adjust HUD brightness).\n"
                "Matches your HDR UI white level so Before HUD 3D Boost and Pre-UI Glow decode to accurate nits when RenoDX sync is off (203 nits default).");
        }
        if (!(g_cfg.sync_renodx && g_renodx_has_gamma)) {
            static const char *kPreUiGammaLabels[] = {
                "sRGB",
                "Gamma 2.2",
                "Gamma 2.4"
            };
            changed |= ComboWithReset("Pre-UI Gamma Curve", g_cfg.pre_ui_gamma, kDefaults.pre_ui_gamma,
                kPreUiGammaLabels, 3,
                "Gamma transfer curve used when decoding WuWa's Pre-UI FP16 buffer while RenoDX Sync is turned off (match RenoDX SwapChainGammaCorrection).");
        }
    }
    if (reset_disp) {
        ResetDisplayBrightnessSection(g_cfg
#if WUWA_INCLUDE_EOTF
            , g_eotf_cfg
#endif
        );
        if (g_cfg.sync_renodx)
            UpdateRenoDXSyncLocked(true);
        changed = true;
    }

#if WUWA_INCLUDE_EOTF
    // ---- Section 2: FO32U2P HDR Brightness Boost (Open by default) ----
    bool reset_eotf_main = false;
    if (BeginSectionWithReset("2. FO32U2P HDR Brightness Boost", true,
                              !EotfPausedForStandalone() && IsEotfMainSectionModified(g_eotf_cfg), reset_eotf_main)) {
        if (EotfPausedForStandalone()) {
            ImGui::TextWrapped("%s", Tr("Remove FO32U2P_EOTF_PreFG.addon64 from the game folder if you want this unified add-on to control HDR Brightness Boost."));
        } else {
            changed |= CheckboxWithReset("Enable HDR Brightness Boost", g_eotf_cfg.enable_eotf_boost, kEotfDefaults.enable_eotf_boost,
                "Compensates for the FO32U2P (F06) monitor dimming curve in medium and bright HDR scenes.");

            changed |= HotkeyPicker("Toggle Brightness Boost Hotkey", g_eotf_cfg.hotkey_eotf,
                "Click this box and press any key to toggle HDR Brightness Boost in-game (Backspace/Delete clears).",
                any_hotkey_active);

            static const char *kBoostModes[] = {
                "Fast - Best FPS (Skips Highlight Contrast)",
                "Full - Extra Highlight Contrast"
            };
            changed |= ComboWithReset("Boost Quality Mode", g_eotf_cfg.boost_mode, kEotfDefaults.boost_mode,
                                      kBoostModes, 2,
                                      "Full preserves extra local detail inside bright clouds, fire, and reflections. Fast skips those passes for maximum frame rate.");

            static const char *kTimingModes[] = {
                "Automatic (Before Frame Gen)",
                "Before HUD (3D World Only - Fastest)",
                "Force Standard (After Frame Gen)"
            };
            // Preserve saved INI values (0=Automatic, 1=Force Standard, 2=Before HUD) while ordering
            // the menu as Automatic (default), Before HUD (fastest), Force Standard (slowest fallback).
            int timing_ui_idx = (g_eotf_cfg.hook_timing == 2) ? 1 : ((g_eotf_cfg.hook_timing == 1) ? 2 : 0);
            const int def_timing_ui_idx = (kEotfDefaults.hook_timing == 2) ? 1 : ((kEotfDefaults.hook_timing == 1) ? 2 : 0);
            if (ComboWithReset("Hook Timing", timing_ui_idx, def_timing_ui_idx,
                               kTimingModes, 3,
                               "Performance order (fastest to slowest):\n"
                               "1. Before HUD (3D World Only) - Fastest (1 pass per native frame). Boosts the 3D world while keeping the gameplay HUD unboosted (gives 3D more panel ABL headroom with full ABL awareness), and automatically boosts full-screen 2D menus and pre-rendered videos.\n"
                               "2. Automatic (Before Frame Gen) - Default. Boosts 3D + HUD + menus once per native frame before DLSS Frame Gen (2 in-place passes; much faster than After Frame Gen at 3x/4x FG, with automatic Standard fallback when FG is off).\n"
                               "3. Force Standard (After Frame Gen) - Slowest fallback. Runs after Frame Gen on every displayed frame (3-4 passes per native frame at 3x/4x FG).")) {
                g_eotf_cfg.hook_timing = (timing_ui_idx == 1) ? 2 : ((timing_ui_idx == 2) ? 1 : 0);
                changed = true;
            }

            changed |= CheckboxWithReset("Hide Boost in ReShade Screenshots", g_eotf_cfg.exclude_from_screenshots, kEotfDefaults.exclude_from_screenshots,
                "Keeps RenoDX and eye-glare in your ReShade screenshots while leaving out monitor brightness boost so Before/After shots look natural on other displays.");

            changed |= SliderFloatWithReset("Overall Boost Strength (Master)", g_eotf_cfg.max_apl_boost_strength,
                kEotfDefaults.max_apl_boost_strength, 0.0f, 2.0f, "%.2f",
                "Overall brightness boost multiplier (1.00 = recommended FO32U2P F06 calibration).");

            if (g_eotf_cfg.boost_mode != 0) {
                changed |= SliderFloatWithReset("Highlight Contrast Strength (%)", g_eotf_cfg.highlight_contrast_strength,
                    kEotfDefaults.highlight_contrast_strength, 0.0f, 150.0f, "%.0f",
                    "Controls how much fine detail is brought back inside bright highlights when Boost Quality Mode is Full.");
            }

            changed |= CheckboxWithReset("Protect Deep Shadows", g_eotf_cfg.enable_shadow_protection, kEotfDefaults.enable_shadow_protection,
                "Leaves near-black details untouched so pure black stays at 0.000 nits on QD-OLED.");

            if (g_eotf_cfg.enable_shadow_protection) {
                changed |= SliderFloatWithReset("Shadow Protection Cutoff (Nits)", g_eotf_cfg.shadow_protect_nits,
                    kEotfDefaults.shadow_protect_nits, 0.0f, 15.0f, "%.2f",
                    "Shadows darker than this level skip brightness boosting and smoothly blend into boost above it.");
            }

            changed |= CheckboxWithReset("Lift Very Dark Shadows", g_eotf_cfg.enable_near_black_lift, kEotfDefaults.enable_near_black_lift,
                "Gently raises barely-visible shadow detail just above pure black without raising 0.000-nit black.");

            if (g_eotf_cfg.enable_near_black_lift) {
                changed |= SliderFloatWithReset("Dark Shadow Lift Amount", g_eotf_cfg.near_black_lift_nits,
                    kEotfDefaults.near_black_lift_nits, 0.0f, 5.0f, "%.2f",
                    "How much gentle lift to add to faint shadows just above pure black.");
            }

            changed |= CheckboxWithReset("Protect Rich Colors in Highlights", g_eotf_cfg.enable_color_preserve, kEotfDefaults.enable_color_preserve,
                "Holds back boost on deeply saturated bright colors so reds, oranges, and blues do not wash out.");

            if (g_eotf_cfg.enable_color_preserve) {
                changed |= SliderFloatWithReset("Highlight Color Protection Strength (%)", g_eotf_cfg.color_preserving_boost_pct,
                    kEotfDefaults.color_preserving_boost_pct, 0.0f, 100.0f, "%.0f",
                    "How strongly vivid highlight colors are protected from washing out (100% = full protection).");
            }

            bool reset_per_apl = false;
            if (BeginSectionWithReset("Per-Brightness-Level Fine Tuning", false, IsPerAplSectionModified(g_eotf_cfg), reset_per_apl)) {
                changed |= CheckboxWithReset("Use Per-Level Brightness Curve", g_eotf_cfg.enable_per_apl_boost_strength, kEotfDefaults.enable_per_apl_boost_strength,
                    "Uses custom boost multipliers tuned for each overall scene brightness level.");
                changed |= SliderFloatWithReset("Boost at 3% Brightness",   g_eotf_cfg.per_apl_03,  kEotfDefaults.per_apl_03,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 3% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 5% Brightness",   g_eotf_cfg.per_apl_05,  kEotfDefaults.per_apl_05,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 5% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 7% Brightness",   g_eotf_cfg.per_apl_07,  kEotfDefaults.per_apl_07,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 7% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 10% Brightness",  g_eotf_cfg.per_apl_10,  kEotfDefaults.per_apl_10,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 10% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 14% Brightness",  g_eotf_cfg.per_apl_14,  kEotfDefaults.per_apl_14,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 14% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 18% Brightness",  g_eotf_cfg.per_apl_18,  kEotfDefaults.per_apl_18,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 18% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 22% Brightness",  g_eotf_cfg.per_apl_22,  kEotfDefaults.per_apl_22,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 22% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 25% Brightness",  g_eotf_cfg.per_apl_25,  kEotfDefaults.per_apl_25,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 25% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 35% Brightness",  g_eotf_cfg.per_apl_35,  kEotfDefaults.per_apl_35,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 35% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 50% Brightness",  g_eotf_cfg.per_apl_50,  kEotfDefaults.per_apl_50,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 50% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 75% Brightness",  g_eotf_cfg.per_apl_75,  kEotfDefaults.per_apl_75,  0.0f, 2.0f, "%.2f", "Boost multiplier when about 75% of the screen is bright.");
                changed |= SliderFloatWithReset("Boost at 100% Brightness", g_eotf_cfg.per_apl_100, kEotfDefaults.per_apl_100, 0.0f, 2.0f, "%.2f", "Boost multiplier when the screen is bright full-field.");
            }
            if (reset_per_apl) {
                ResetPerAplSection(g_eotf_cfg);
                changed = true;
            }

            bool reset_sharpen = false;
            if (BeginSectionWithReset("Optional HDR Sharpening", false, IsSharpenSectionModified(g_eotf_cfg), reset_sharpen)) {
                changed |= CheckboxWithReset("Enable HDR Image Sharpening", g_eotf_cfg.enable_neural_sharpen, kEotfDefaults.enable_neural_sharpen,
                    "Adds subtle HDR texture crispness before brightness boosting.");
                if (g_eotf_cfg.enable_neural_sharpen) {
                    changed |= SliderFloatWithReset("Stationary Sharpening Amount", g_eotf_cfg.neural_sharpen_intensity,
                        kEotfDefaults.neural_sharpen_intensity, 0.0f, 2.0f, "%.2f",
                        "Sharpening strength when the camera is still.");
                    changed |= SliderFloatWithReset("Extra Sharpening During Camera Pans", g_eotf_cfg.neural_sharpen_motion_boost,
                        kEotfDefaults.neural_sharpen_motion_boost, 0.0f, 2.0f, "%.2f",
                        "Adds extra crispness during fast camera movement at a steady real-time rate across all framerates.");
                }
            }
            if (reset_sharpen) {
                ResetSharpenSection(g_eotf_cfg);
                changed = true;
            }

            bool reset_tools = false;
            if (BeginSectionWithReset("Compare & Stats Tools", false, IsToolsSectionModified(g_eotf_cfg), reset_tools)) {
                changed |= CheckboxWithReset("Split-Screen Before / After", g_eotf_cfg.enable_split_screen_compare, kEotfDefaults.enable_split_screen_compare,
                    "Shows the unboosted image on the left and the boosted image on the right.");
                if (g_eotf_cfg.enable_split_screen_compare) {
                    changed |= SliderFloatWithReset("Split-Screen Divider Position", g_eotf_cfg.split_screen_position,
                        kEotfDefaults.split_screen_position, 0.0f, 1.0f, "%.2f",
                        "Moves the vertical Before / After line across the screen.");
                }
                changed |= CheckboxWithReset("Show On-Screen Brightness Stats", g_eotf_cfg.show_osd, kEotfDefaults.show_osd,
                    "Displays live scene brightness, boosted brightness, peak nits, and HDR signal mode.");
                if (g_eotf_cfg.show_osd) {
                    changed |= SliderFloatWithReset("Stats Text Brightness", g_eotf_cfg.osd_brightness,
                        kEotfDefaults.osd_brightness, 0.05f, 1.0f, "%.2f",
                        "Adjusts how bright the on-screen stats text appears.");
                }
            }
            if (reset_tools) {
                ResetToolsSection(g_eotf_cfg);
                changed = true;
            }

            bool reset_adv_boost = false;
            if (BeginSectionWithReset("Advanced Boost Settings", false, IsAdvancedBoostSectionModified(g_eotf_cfg), reset_adv_boost)) {
                {
                    const bool adv_prefg = g_gpu.running_prefg.load(std::memory_order_acquire) && (g_eotf_cfg.hook_timing == 0);
                    const bool adv_preui = g_gpu.running_preui_eotf.load(std::memory_order_acquire) && (g_eotf_cfg.hook_timing == 2);
                    const char *stage_label = (g_eotf_cfg.hook_timing == 2)
                        ? (adv_preui ? "Before HUD 3D" : "Standby (Before HUD)")
                        : (adv_prefg ? "Pre-FG 1x" : "Post-FG");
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
                                        Tr(stage_label),
                                        static_cast<double>(bps),
                                        static_cast<double>(pps),
                                        gpu_buf);
                    if (ImGui::SmallButton(Tr("Log 2s Pre-FG Diagnostics"))) {
                        g_diag_log_until_ms.store(GetEotfSteadyNowMs() + 2000ull, std::memory_order_release);
                        reshade::log::message(reshade::log::level::info,
                            "WuWa_GlareBloom_EOTF: Started 2-second Pre-FG diagnostic capture.");
                        DumpEotfFlightRecorder();
                    }
                    HelpTooltip("Writes 2 seconds of Pre-FG barrier, copy, and ring-lock events to ReShade.log for troubleshooting Frame Generation.");
                }

                changed |= SliderFloatWithReset("Dark Shadow Lift Fade Range (Nits)", g_eotf_cfg.near_black_lift_range_nits,
                    kEotfDefaults.near_black_lift_range_nits, 0.5f, 50.0f, "%.1f",
                    "Brightness range where Dark Shadow Lift smoothly fades back to normal.");
                changed |= SliderFloatWithReset("Highlight Color Protection Onset", g_eotf_cfg.color_preserving_boost_knee,
                    kEotfDefaults.color_preserving_boost_knee, 0.50f, 0.98f, "%.2f",
                    "Controls how close to maximum brightness color protection starts holding back boost.");
                changed |= SliderFloatWithReset("Peak Roll-Off Softness", g_eotf_cfg.boost_roll_off_shape,
                    kEotfDefaults.boost_roll_off_shape, 0.25f, 4.0f, "%.2f",
                    "Controls how early highlights taper toward your Peak Brightness Limit.");
                changed |= SliderFloatWithReset("Brightness Transition Time (Seconds)", g_eotf_cfg.transition_speed,
                    kEotfDefaults.transition_speed, 0.0f, 2.0f, "%.2f",
                    "Smoothness time in real-world seconds so brightness adapts naturally at any framerate (0 = instant).");
                changed |= SliderFloatWithReset("Bright-to-Dark Speedup Scale", g_eotf_cfg.transition_fall_scale,
                    kEotfDefaults.transition_fall_scale, 0.1f, 2.0f, "%.2f",
                    "Speeds up fade-out when entering a dark scene.");
                changed |= SliderIntWithReset("Screen Scan Speed (Updates/Sec)", g_eotf_cfg.apl_measurement_rate,
                    kEotfDefaults.apl_measurement_rate, 30, 360,
                    "Screen bands measured per real-world second regardless of FPS (120 = full refresh every 50 ms).");
                changed |= SliderFloatWithReset("Hold Boost Above Scene Brightness (%)", g_eotf_cfg.compensation_freeze_apl_pct,
                    kEotfDefaults.compensation_freeze_apl_pct, 0.0f, 95.0f, "%.1f",
                    "Freezes the boost curve above this overall scene brightness percentage (0 = off).");
                changed |= SliderFloatWithReset("Panel Reference White for APL Meter (Nits)", g_eotf_cfg.apl_reference_white_nits,
                    kEotfDefaults.apl_reference_white_nits, 10.0f, fo32_runtime::kMonitorMaxNits, "%.0f",
                    "Brightness level (in nits) treated as 100% APL by the panel dimming table and saturated-highlight ceiling (1000 default for Peak 1000 OLEDs).");
            }
            if (reset_adv_boost) {
                ResetAdvancedBoostSection(g_eotf_cfg);
                changed = true;
            }
        }
    }
    if (reset_eotf_main) {
        ResetEotfMainSection(g_eotf_cfg);
        changed = true;
    }
#endif // WUWA_INCLUDE_EOTF

    // ---- Section 3 (or 2 in Glare-Only): Wuthering Waves Eye-Glare & Extra Glow ----
    bool reset_glare_sec = false;
#if WUWA_INCLUDE_EOTF
    const char *glare_sec_title = "3. Wuthering Waves Eye-Glare & Extra Glow";
#else
    const char *glare_sec_title = "2. Wuthering Waves Eye-Glare & Extra Glow";
#endif
    if (BeginSectionWithReset(glare_sec_title, true, IsNativeGlareSectionModified(g_cfg), reset_glare_sec)) {
        static const char *kNativeGlareLabels[] = {
            "Off (Original Game Bloom)",
            "25% Eye-Glare",
            "50% Eye-Glare",
            "75% Eye-Glare",
            "100% Eye-Glare (Recommended)"
        };
        changed |= ComboWithReset("Eye-Glare Strength", g_cfg.native_ue4_glare_step, kDefaults.native_ue4_glare_step,
                                  kNativeGlareLabels, 5,
                                  "Upgrades the game's built-in bloom to a smoother, more natural eye-glare halo in-place with no extra render passes.\n"
                                  "Use the game's or HDR mod's Bloom slider to adjust overall intensity.");

        bool reset_extra_glow = false;
        if (BeginSectionWithReset("Extra HDR Glow Overlay (Optional)", g_cfg.enable_bloom, IsExtraGlowSectionModified(g_cfg), reset_extra_glow)) {
            changed |= CheckboxWithReset("Enable Extra HDR Glow Overlay", g_cfg.enable_bloom, kDefaults.enable_bloom,
                "Adds an optional wide HDR glow on top of the game's bloom.\n"
                "Off by default (allocates zero extra GPU memory when unchecked).");
            changed |= HotkeyPicker("Toggle Extra Glow Hotkey", g_cfg.hotkey_bloom,
                "Click this box and press any key to toggle Extra HDR Glow in-game (Backspace/Delete clears).",
                any_hotkey_active);

            if (g_cfg.enable_bloom) {
                changed |= SliderFloatWithReset("Extra Glow Strength", g_cfg.bloom_intensity, kDefaults.bloom_intensity, 0.0f, 1.0f, "%.2f",
                    "Controls how strong the added glow appears around bright lights and glowing effects.");
                changed |= SliderFloatWithReset("Glow Color Richness", g_cfg.bloom_saturation, kDefaults.bloom_saturation, 0.0f, 2.0f, "%.2f",
                    "Lower values make glow cleaner and whiter; higher values create richer neon color.");
                changed |= SliderFloatWithReset("Tight Halo vs. Wide Glow", g_cfg.glare_blend, kDefaults.glare_blend, 0.0f, 1.0f, "%.2f",
                    "0.00 keeps glow tight around bright sources; 1.00 spreads a wider atmospheric haze.");
                changed |= SliderFloatWithReset("Glow Spread Width", g_cfg.glare_scatter_radius, kDefaults.glare_scatter_radius, 0.5f, 3.0f, "%.2f",
                    "Controls how far out the glow halo reaches across the screen.");
                changed |= SliderFloatWithReset("Combat & Neon Color Spill", g_cfg.vfx_emissive_bleed, kDefaults.vfx_emissive_bleed, 0.0f, 1.0f, "%.2f",
                    "Lets bright combat effects and glowing accents cast soft colored light onto nearby surfaces without raising pure blacks.");

                bool reset_adv_glow = false;
                if (BeginSectionWithReset("Advanced Glow Controls", false, IsAdvancedGlowSectionModified(g_cfg), reset_adv_glow)) {
                    changed |= CheckboxWithReset("Skip Videos & Cutscenes (3D Scenes Only)", g_cfg.strict_3d_only, kDefaults.strict_3d_only,
                        "When checked, extra glow runs only during 3D gameplay and skips pre-rendered videos and 2D screens.");

                    changed |= CheckboxWithReset("Match Glow Cutoff to Game Brightness (85%)", g_cfg.auto_scale_from_paper_white, kDefaults.auto_scale_from_paper_white,
                        "Automatically sets the glow cutoff to 85% of your Game Brightness / Paper White.\n"
                        "Uncheck to use your saved manual cutoff below.");

                    if (g_cfg.auto_scale_from_paper_white) {
                        ImGui::Text(Tr("Active Glow Cutoff (Auto): %.0f nits"), eff_thresh);
                    } else {
                        changed |= SliderFloatWithReset("Glow Brightness Cutoff (Nits)", g_cfg.bloom_threshold_nits, kDefaults.bloom_threshold_nits, 50.0f, 2000.0f, "%.0f",
                            "Minimum pixel brightness (in nits) needed before it starts glowing.");
                    }

                    changed |= SliderFloatWithReset("Glow Fade-In Smoothness", g_cfg.soft_knee, kDefaults.soft_knee, 0.0f, 1.0f, "%.2f",
                        "Softens the transition where bright areas begin to glow so edges stay smooth.");
                    changed |= SliderFloatWithReset("Natural Eye-Glare Falloff", g_cfg.ocular_psf_curve, kDefaults.ocular_psf_curve, 0.0f, 1.0f, "%.2f",
                        "0.00 = uniform fade; 1.00 = mimics how human eyes naturally scatter bright light.");
                    changed |= SliderFloatWithReset("Ray-Tracing Sparkle Filter", g_cfg.firefly_suppression, kDefaults.firefly_suppression, 0.0f, 1.0f, "%.2f",
                        "Smooths out single-pixel ray-tracing sparkles so they do not flicker while keeping stars and tiny point lights intact.");
                    changed |= SliderFloatWithReset("Highlight Clipping Protection", g_cfg.peak_shoulder_start, kDefaults.peak_shoulder_start, 0.70f, 1.00f, "%.2f",
                        "Gently softens added glow near your Peak Brightness so bright highlights keep detail (1.00 turns protection off).");
                }
                if (reset_adv_glow) {
                    ResetAdvancedGlowSection(g_cfg);
                    changed = true;
                }
            }
        }
        if (reset_extra_glow) {
            ResetExtraGlowSection(g_cfg);
            changed = true;
        }
    }
    if (reset_glare_sec) {
        ResetNativeGlareSection(g_cfg);
        changed = true;
    }

    // ---- Compact Diagnostics (Collapsed by default) ----
    {
        char diag_hdr[128] = {};
        std::snprintf(diag_hdr, sizeof(diag_hdr), "%s###diag", Tr("Diagnostics"));
        if (ImGui::CollapsingHeader(diag_hdr, 0)) {
            static const char *const kHookLabels[8] = {
                "Waiting",
                "Before HUD (After Tonemap)",
                "Before HUD (UI Match)",
                "Before HUD (Blend Fallback)",
                "After HUD (Present Fallback)",
                "Skipped (2D Menu)",
                "Before HUD (Pre-UI Ring)",
                "After HUD (Pre-FG 1x)"
            };
            const int hook_id = std::clamp(g_hook_path_id.load(std::memory_order_relaxed), 0, 7);
            ImGui::Text(Tr("Active Brightness: Peak %.0f (%s)  |  Game %.0f (%s)  |  Pre-UI Scale %.0f nits"),
                        eff_peak, Tr((g_cfg.sync_renodx && g_renodx_has_peak) ? "RenoDX" : "Manual"),
                        eff_pw,   Tr((g_cfg.sync_renodx && g_renodx_has_paper_white) ? "RenoDX" : "Manual"),
                        eff_ui);
            const char *renodx_src_disp = (g_cfg.sync_renodx && g_found_renodx_keys)
                ? g_active_section
                : Tr("Manual");
            ImGui::Text(Tr("RenoDX Source: [%s]  |  Glow Timing: %s  |  Bloom Hash: 0x%08X"),
                        renodx_src_disp, Tr(kHookLabels[hook_id]), g_native_bloom_last_hash.load(std::memory_order_relaxed));
        }
    }

    ImGui::Separator();
    if (ImGui::Button(Tr("Reset All Settings to Defaults"))) {
        const int saved_bloom_hk = g_cfg.hotkey_bloom;
        g_cfg = kDefaults;
        g_cfg.hotkey_bloom = saved_bloom_hk;
#if WUWA_INCLUDE_EOTF
        const int saved_eotf_hk = g_eotf_cfg.hotkey_eotf;
        g_eotf_cfg = kEotfDefaults;
        g_eotf_cfg.hotkey_eotf = saved_eotf_hk;
#endif
        if (g_cfg.sync_renodx)
            UpdateRenoDXSyncLocked(true);
        changed = true;
    }
    HelpTooltip("Resets all add-on settings to recommended defaults while preserving your keyboard hotkeys.");

    if (any_hotkey_active)
        g_hotkey_active_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);

    if (changed) {
        SaveSettingsLocked(runtime);
    }
}

} // namespace wuwa_glare_internal

using namespace wuwa_glare_internal;

// ============================================================================
// DLL Entry Point
// ============================================================================

BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID) {
    switch (fdwReason) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        g_self_module = hModule;
        if (!reshade::register_addon(hModule))
            return FALSE;
        RefreshModuleCrossLocks();
        reshade::register_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
        reshade::register_event<reshade::addon_event::destroy_swapchain>(OnDestroySwapchain);
        reshade::register_event<reshade::addon_event::init_effect_runtime>(OnInitEffectRuntime);
        reshade::register_event<reshade::addon_event::destroy_effect_runtime>(OnDestroyEffectRuntime);
        reshade::register_event<reshade::addon_event::destroy_command_queue>(OnDestroyCommandQueue);
        reshade::register_event<reshade::addon_event::destroy_device>(OnDestroyDevice);
        reshade::register_event<reshade::addon_event::destroy_resource>(OnDestroyResource);
#if WUWA_INCLUDE_EOTF
        reshade::register_event<reshade::addon_event::init_resource>(OnInitResource);
        reshade::register_event<reshade::addon_event::init_resource_view>(OnInitResourceView);
#endif
        reshade::register_event<reshade::addon_event::init_pipeline>(OnInitPipeline);
        reshade::register_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);
        reshade::register_event<reshade::addon_event::init_command_list>(OnInitCommandList);
        reshade::register_event<reshade::addon_event::reset_command_list>(OnResetCommandList);
        reshade::register_event<reshade::addon_event::destroy_command_list>(OnDestroyCommandList);
        reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargets);
        reshade::register_event<reshade::addon_event::begin_render_pass>(OnBeginRenderPass);
        reshade::register_event<reshade::addon_event::end_render_pass>(OnEndRenderPass);
        reshade::register_event<reshade::addon_event::bind_pipeline>(OnBindPipeline);
        reshade::register_event<reshade::addon_event::bind_descriptor_tables>(OnBindDescriptorTables);
        reshade::register_event<reshade::addon_event::push_constants>(OnPushConstants);
        reshade::register_event<reshade::addon_event::push_descriptors>(OnPushDescriptors);
        reshade::register_event<reshade::addon_event::barrier>(OnBarrier);
        reshade::register_event<reshade::addon_event::draw>(OnDraw);
        reshade::register_event<reshade::addon_event::draw_indexed>(OnDrawIndexed);
#if WUWA_INCLUDE_EOTF
        reshade::register_event<reshade::addon_event::copy_resource>(OnCopyResource);
        reshade::register_event<reshade::addon_event::copy_texture_region>(OnCopyTextureRegion);
#endif
        reshade::register_event<reshade::addon_event::execute_command_list>(OnExecuteCommandList);
        reshade::register_event<reshade::addon_event::present>(OnPresent);
#if WUWA_INCLUDE_EOTF
        reshade::register_event<reshade::addon_event::reshade_begin_effects>(OnReShadeBeginEffects);
        reshade::register_event<reshade::addon_event::reshade_finish_effects>(OnReShadeFinishEffects);
#endif
        reshade::register_event<reshade::addon_event::reshade_present>(OnReShadePresent);
        reshade::register_event<reshade::addon_event::reshade_open_overlay>(OnReShadeOpenOverlay);
        reshade::register_overlay(kOverlayTitle, DrawSettingsOverlay);
        break;

    case DLL_PROCESS_DETACH:
#if WUWA_INCLUDE_EOTF
        g_shot_ctrl.CancelAndUnregister(OnSuppressScreenshotOverlay);
#endif
        reshade::unregister_overlay(kOverlayTitle, DrawSettingsOverlay);
        reshade::unregister_event<reshade::addon_event::reshade_open_overlay>(OnReShadeOpenOverlay);
        reshade::unregister_event<reshade::addon_event::reshade_present>(OnReShadePresent);
#if WUWA_INCLUDE_EOTF
        reshade::unregister_event<reshade::addon_event::reshade_finish_effects>(OnReShadeFinishEffects);
        reshade::unregister_event<reshade::addon_event::reshade_begin_effects>(OnReShadeBeginEffects);
#endif
        reshade::unregister_event<reshade::addon_event::present>(OnPresent);
        reshade::unregister_event<reshade::addon_event::execute_command_list>(OnExecuteCommandList);
#if WUWA_INCLUDE_EOTF
        reshade::unregister_event<reshade::addon_event::copy_texture_region>(OnCopyTextureRegion);
        reshade::unregister_event<reshade::addon_event::copy_resource>(OnCopyResource);
#endif
        reshade::unregister_event<reshade::addon_event::draw_indexed>(OnDrawIndexed);
        reshade::unregister_event<reshade::addon_event::draw>(OnDraw);
        reshade::unregister_event<reshade::addon_event::barrier>(OnBarrier);
        reshade::unregister_event<reshade::addon_event::push_descriptors>(OnPushDescriptors);
        reshade::unregister_event<reshade::addon_event::push_constants>(OnPushConstants);
        reshade::unregister_event<reshade::addon_event::bind_descriptor_tables>(OnBindDescriptorTables);
        reshade::unregister_event<reshade::addon_event::bind_pipeline>(OnBindPipeline);
        reshade::unregister_event<reshade::addon_event::end_render_pass>(OnEndRenderPass);
        reshade::unregister_event<reshade::addon_event::begin_render_pass>(OnBeginRenderPass);
        reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargets);
        reshade::unregister_event<reshade::addon_event::destroy_command_list>(OnDestroyCommandList);
        reshade::unregister_event<reshade::addon_event::reset_command_list>(OnResetCommandList);
        reshade::unregister_event<reshade::addon_event::init_command_list>(OnInitCommandList);
        reshade::unregister_event<reshade::addon_event::destroy_pipeline>(OnDestroyPipeline);
        reshade::unregister_event<reshade::addon_event::init_pipeline>(OnInitPipeline);
#if WUWA_INCLUDE_EOTF
        reshade::unregister_event<reshade::addon_event::init_resource_view>(OnInitResourceView);
        reshade::unregister_event<reshade::addon_event::init_resource>(OnInitResource);
#endif
        reshade::unregister_event<reshade::addon_event::destroy_resource>(OnDestroyResource);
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
