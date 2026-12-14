#include "water_engine.h"
#include "hooks.h"
#include "main.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// Verified GTA VI Xbox Series 1.0.2.1 (PE timestamp 1794606036) RVAs.
constexpr uint32_t kExpectedGameTimestamp = 1794606036u;

constexpr uint32_t kRvaWaterMgrPtr        = 0x092DB3B0u;
constexpr uint32_t kRvaOceanWaveMaskUv    = 0x0A91D74Cu; // float[4]: (scaleX, scaleY, offsetX, offsetY)
constexpr uint32_t kWaterMgrGridOffset    = 0x138u; // 312
constexpr int      kWaterGridCellCount    = 4080;   // 0xFF0
constexpr int      kWaterQuadStride       = 44;

// Call sites and expected callees for water culling & ocean texture bounds.
constexpr uint32_t kSiteWaterQuadCull       = 0x02921600u;
constexpr uint32_t kCalleeWaterQuadCull     = 0x054A2A60u;

constexpr uint32_t kSiteCullCtxInitTiles    = 0x04E5F7D4u;
constexpr uint32_t kSiteCullCtxInitDraw     = 0x02920F0Fu;
constexpr uint32_t kSiteCullCtxInitUnder    = 0x00C4AD7Fu;
constexpr uint32_t kCalleeCullCtxInit       = 0x00046740u;

constexpr uint32_t kSiteTileVis512m         = 0x04E60273u;
constexpr uint32_t kSiteTileVisQuad         = 0x04E604ADu;
constexpr uint32_t kCalleeTileVis           = 0x000461F0u;

constexpr uint32_t kSiteGpuBounds           = 0x0089D8FDu;
constexpr uint32_t kCalleeGpuBounds         = 0x0089DB00u;

constexpr uint32_t kSiteOceanTex2Bounds     = 0x00EE5431u;
constexpr uint32_t kCalleeOceanTex2Bounds   = 0x00EE5630u;

constexpr uint32_t kSiteOceanTex3Bounds     = 0x00EE5457u;
constexpr uint32_t kCalleeOceanTex3Bounds   = 0x00EE56E0u;

#pragma pack(push, 1)
struct WaterGridCell {
    float    minZ;
    float    maxZ;
    uint16_t count;
    uint16_t firstQuad;
};
static_assert(sizeof(WaterGridCell) == 12, "WaterGridCell must be 12 bytes");
#pragma pack(pop)

// Original function pointers.
using FnWaterQuadCull  = int(__fastcall*)(void* ctx, const float* min4, const float* max4, void* r9, uint8_t flag);
using FnWaterCullCtx   = void(__fastcall*)(void* ctx, void* a2, void* a3, void* a4, void* a5, void* a6);
using FnWaterTileVis   = int(__fastcall*)(void* ctx, const float* min4, const float* max4);
using FnWaterGpuBounds = void(__fastcall*)(float* minMaxZ);
using FnOceanTexBounds = void(__fastcall*)(float* bounds4);

FnWaterQuadCull  g_origWaterQuadCull  = nullptr;
FnWaterCullCtx   g_origWaterCullCtx   = nullptr;
FnWaterTileVis   g_origWaterTileVis   = nullptr;
FnWaterGpuBounds g_origWaterGpuBounds = nullptr;
FnOceanTexBounds g_origOceanTex2      = nullptr;
FnOceanTexBounds g_origOceanTex3      = nullptr;

CallSiteHook g_hooks[9]{};

std::atomic<bool>  g_bypassHooks{true};
std::atomic<bool>  g_uniformWaves{true};
std::atomic<float> g_padZ{64.0f};
std::atomic<float> g_padXY{64.0f};

// WaterMgr snapshot state.
uintptr_t                  g_gameBase = 0;
bool                       g_versionOk = false;
bool                       g_hooksInit = false;
int                        g_hooksActive = 0;

void*                      g_waterMgr = nullptr;
uint8_t*                   g_quadsPtr = nullptr;
uint16_t                   g_quadCount = 0;
int                        g_oceanQuadIdx = -1;
int16_t                    g_origOceanBounds[4] = {};
std::vector<WaterGridCell> g_origGrid;
std::vector<uint8_t>       g_origQuadFlags;
WaterMode                  g_activeMode = WaterMode::Normal;
bool                       g_uniformFlagsApplied = false;
bool                       g_origWaveMaskCaptured = false;
bool                       g_waveMaskApplied = false;
float                      g_origWaveMaskUv[4] = {};

inline bool isFiniteFloat(float v) {
    return std::isfinite(v);
}

inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Compute squared XY distance from camera (cx, cy) to AABB [minXY, maxXY].
inline float distSq2DToAabb(float cx, float cy, const float* min4, const float* max4) {
    float dx = 0.0f;
    if (cx < min4[0]) dx = min4[0] - cx;
    else if (cx > max4[0]) dx = cx - max4[0];

    float dy = 0.0f;
    if (cy < min4[1]) dy = min4[1] - cy;
    else if (cy > max4[1]) dy = cy - max4[1];

    return dx * dx + dy * dy;
}

int __fastcall detourWaterQuadCull(void* ctx, const float* min4, const float* max4, void* r9, uint8_t flag) {
    if (!g_origWaterQuadCull) return 0;
    if (!min4 || !max4 || g_bypassHooks.load(std::memory_order_relaxed)) {
        return g_origWaterQuadCull(ctx, min4, max4, r9, flag);
    }

    const float padZ  = g_padZ.load(std::memory_order_relaxed);
    const float padXY = g_padXY.load(std::memory_order_relaxed);

    float expMin[4] = { min4[0] - padXY, min4[1] - padXY, min4[2] - padZ, min4[3] };
    float expMax[4] = { max4[0] + padXY, max4[1] + padXY, max4[2] + padZ, max4[3] };

    int res = g_origWaterQuadCull(ctx, expMin, expMax, r9, flag);
    if (res < 3 && ctx) {
        const float* ctxF = static_cast<const float*>(ctx);
        float radius = clampf(padXY + 512.0f, 768.0f, 16384.0f);
        if (distSq2DToAabb(ctxF[2], ctxF[3], min4, max4) <= radius * radius) {
            return 3;
        }
    }
    return res;
}

void __fastcall detourWaterCullCtxInit(void* ctx, void* a2, void* a3, void* a4, void* a5, void* a6) {
    if (g_origWaterCullCtx) {
        g_origWaterCullCtx(ctx, a2, a3, a4, a5, a6);
    }
    if (!ctx || g_bypassHooks.load(std::memory_order_relaxed)) return;

    const float padZ = g_padZ.load(std::memory_order_relaxed);
    uint8_t* bytes = static_cast<uint8_t*>(ctx);

    auto expandMax = [&](size_t off) {
        float& v = *reinterpret_cast<float*>(bytes + off);
        if (!isFiniteFloat(v) || v < padZ) v = padZ;
    };
    auto expandMin = [&](size_t off) {
        float& v = *reinterpret_cast<float*>(bytes + off);
        if (!isFiniteFloat(v) || v > -padZ) v = -padZ;
    };

    expandMax(560);
    expandMax(564);
    expandMin(572);
    expandMax(576);
    expandMin(580);
}

int __fastcall detourWaterTileVis(void* ctx, const float* min4, const float* max4) {
    if (!g_origWaterTileVis) return 0;
    if (!ctx || !min4 || !max4 || g_bypassHooks.load(std::memory_order_relaxed)) {
        return g_origWaterTileVis(ctx, min4, max4);
    }

    const float padZ  = g_padZ.load(std::memory_order_relaxed);
    const float padXY = g_padXY.load(std::memory_order_relaxed);

    const float* ctxF = static_cast<const float*>(ctx);
    float radius = clampf(padXY + 512.0f, 768.0f, 16384.0f);
    if (distSq2DToAabb(ctxF[2], ctxF[3], min4, max4) <= radius * radius) {
        return 1;
    }

    float expMin[4] = { min4[0] - padXY, min4[1] - padXY, min4[2] - padZ, min4[3] };
    float expMax[4] = { max4[0] + padXY, max4[1] + padXY, max4[2] + padZ, max4[3] };
    return g_origWaterTileVis(ctx, expMin, expMax);
}

void __fastcall detourWaterGpuBounds(float* minMaxZ) {
    if (g_origWaterGpuBounds) {
        g_origWaterGpuBounds(minMaxZ);
    }
    if (!minMaxZ || g_bypassHooks.load(std::memory_order_relaxed)) return;

    if (isFiniteFloat(minMaxZ[0]) && isFiniteFloat(minMaxZ[1]) && minMaxZ[0] <= minMaxZ[1]) {
        const float padZ = g_padZ.load(std::memory_order_relaxed);
        minMaxZ[0] -= padZ;
        minMaxZ[1] += padZ;
    }
}

void applyWorldOceanTexBounds(float* bounds4) {
    if (!bounds4) return;
    if (g_bypassHooks.load(std::memory_order_relaxed) || !g_uniformWaves.load(std::memory_order_relaxed)) {
        return;
    }
    bounds4[0] = -960000000.0f;
    bounds4[1] =  -50000000.0f;
    bounds4[2] = 1000000000.0f;
    bounds4[3] = 1000000000.0f;
}

void __fastcall detourOceanTex2(float* bounds4) {
    if (g_origOceanTex2) g_origOceanTex2(bounds4);
    applyWorldOceanTexBounds(bounds4);
}

void __fastcall detourOceanTex3(float* bounds4) {
    if (g_origOceanTex3) g_origOceanTex3(bounds4);
    applyWorldOceanTexBounds(bounds4);
}

void applyUniformQuadFlags(bool enable) {
    if (!g_quadsPtr || g_quadCount == 0 || g_origQuadFlags.size() != g_quadCount) return;
    if (enable == g_uniformFlagsApplied) return;
    if (!isReadableWritable(g_quadsPtr, static_cast<size_t>(g_quadCount) * kWaterQuadStride)) return;

    for (uint16_t i = 0; i < g_quadCount; ++i) {
        uint8_t* flagByte = g_quadsPtr + static_cast<size_t>(i) * kWaterQuadStride + 28;
        *flagByte = enable ? 0 : g_origQuadFlags[i];
    }
    g_uniformFlagsApplied = enable;
}

void applyOceanWaveMaskUv(bool enable) {
    if (!g_versionOk || !g_gameBase) return;
    float* uvAddr = reinterpret_cast<float*>(g_gameBase + kRvaOceanWaveMaskUv);

    if (enable) {
        if (!g_origWaveMaskCaptured) {
            float cur[4] = {};
            if (!safeReadBytes(uvAddr, cur, sizeof(cur))) return;
            if (!isFiniteFloat(cur[0]) || cur[0] <= 1e-7f) return;
            std::memcpy(g_origWaveMaskUv, cur, sizeof(cur));
            g_origWaveMaskCaptured = true;
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                          "[TsunamiMod] Captured original ocean wave-mask UV: (%.6g, %.6g, %.4f, %.4f)",
                          cur[0], cur[1], cur[2], cur[3]);
            logLine(buf);
        }
        if (!isReadableWritable(uvAddr, 16)) return;
        // Lock wave-mask UV to a deep-ocean sample (0.96, 0.95) so land tiles get full ocean texture/waves.
        constexpr float kOceanUv[4] = { 1e-9f, -1e-9f, 0.96f, 0.95f };
        std::memcpy(uvAddr, kOceanUv, sizeof(kOceanUv));
        if (!g_waveMaskApplied) {
            g_waveMaskApplied = true;
            logLine("[TsunamiMod] Applied uniform ocean wave-mask UV across full world.");
        }
    } else if (g_waveMaskApplied) {
        if (g_origWaveMaskCaptured && isReadableWritable(uvAddr, 16)) {
            std::memcpy(uvAddr, g_origWaveMaskUv, sizeof(g_origWaveMaskUv));
        }
        g_waveMaskApplied = false;
        logLine("[TsunamiMod] Restored original ocean wave-mask UV.");
    }
}

} // namespace

namespace water_engine {

bool init() {
    if (g_hooksInit) return g_hooksActive > 0;

    g_gameBase = reinterpret_cast<uintptr_t>(getGameBase());
    uint32_t ver = getGameVersion();
    g_versionOk = (g_gameBase != 0 && ver == kExpectedGameTimestamp);

    char buf[192];
    std::snprintf(buf, sizeof(buf), "[TsunamiMod] Game base=0x%llX version=%u (expected %u)",
                  static_cast<unsigned long long>(g_gameBase), ver, kExpectedGameTimestamp);
    logLine(buf);

    if (!g_versionOk) {
        logLine("[TsunamiMod] Game version mismatch; skipping native WaterMgr hooks.");
        return false;
    }

    g_origWaterQuadCull  = reinterpret_cast<FnWaterQuadCull>(g_gameBase + kCalleeWaterQuadCull);
    g_origWaterCullCtx   = reinterpret_cast<FnWaterCullCtx>(g_gameBase + kCalleeCullCtxInit);
    g_origWaterTileVis   = reinterpret_cast<FnWaterTileVis>(g_gameBase + kCalleeTileVis);
    g_origWaterGpuBounds = reinterpret_cast<FnWaterGpuBounds>(g_gameBase + kCalleeGpuBounds);
    g_origOceanTex2      = reinterpret_cast<FnOceanTexBounds>(g_gameBase + kCalleeOceanTex2Bounds);
    g_origOceanTex3      = reinterpret_cast<FnOceanTexBounds>(g_gameBase + kCalleeOceanTex3Bounds);

    struct Spec {
        uint32_t    site;
        uint32_t    callee;
        void*       detour;
        const char* name;
    };
    const Spec specs[9] = {
        { kSiteWaterQuadCull,    kCalleeWaterQuadCull,   reinterpret_cast<void*>(&detourWaterQuadCull),    "WaterQuadCull" },
        { kSiteCullCtxInitTiles, kCalleeCullCtxInit,     reinterpret_cast<void*>(&detourWaterCullCtxInit), "WaterCullCtxInit[Tiles]" },
        { kSiteCullCtxInitDraw,  kCalleeCullCtxInit,     reinterpret_cast<void*>(&detourWaterCullCtxInit), "WaterCullCtxInit[Draw]" },
        { kSiteCullCtxInitUnder, kCalleeCullCtxInit,     reinterpret_cast<void*>(&detourWaterCullCtxInit), "WaterCullCtxInit[Underwater]" },
        { kSiteTileVis512m,      kCalleeTileVis,         reinterpret_cast<void*>(&detourWaterTileVis),     "WaterTileVis[512m]" },
        { kSiteTileVisQuad,      kCalleeTileVis,         reinterpret_cast<void*>(&detourWaterTileVis),     "WaterTileVis[Quad]" },
        { kSiteGpuBounds,        kCalleeGpuBounds,       reinterpret_cast<void*>(&detourWaterGpuBounds),   "WaterGpuBounds" },
        { kSiteOceanTex2Bounds,  kCalleeOceanTex2Bounds, reinterpret_cast<void*>(&detourOceanTex2),        "OceanTex2Bounds" },
        { kSiteOceanTex3Bounds,  kCalleeOceanTex3Bounds, reinterpret_cast<void*>(&detourOceanTex3),        "OceanTex3Bounds" },
    };

    g_hooksActive = 0;
    for (int i = 0; i < 9; ++i) {
        if (installCallSiteHook(g_hooks[i], g_gameBase, specs[i].site, specs[i].callee, specs[i].detour, specs[i].name)) {
            ++g_hooksActive;
        }
    }
    g_hooksInit = true;

    std::snprintf(buf, sizeof(buf), "[TsunamiMod] Installed %d/9 water culling/bounds hooks.", g_hooksActive);
    logLine(buf);
    return g_hooksActive > 0;
}

bool ensureSnapshot() {
    if (!g_versionOk || !g_gameBase) return false;

    void* mgr = nullptr;
    if (!safeReadBytes(reinterpret_cast<const void*>(g_gameBase + kRvaWaterMgrPtr), &mgr, sizeof(mgr)) || !mgr) {
        return false;
    }

    uint8_t* quads = nullptr;
    uint16_t quadCount = 0;
    if (!safeReadBytes(mgr, &quads, sizeof(quads)) || !quads) return false;
    if (!safeReadBytes(static_cast<const uint8_t*>(mgr) + 8, &quadCount, sizeof(quadCount))) return false;
    if (quadCount == 0 || quadCount > 16384) return false;

    // Already snapshotted this exact WaterMgr instance?
    if (g_waterMgr == mgr && g_quadsPtr == quads && g_quadCount == quadCount &&
        g_oceanQuadIdx >= 0 && g_origGrid.size() == kWaterGridCellCount) {
        return true;
    }

    const uint8_t* gridSrc = static_cast<const uint8_t*>(mgr) + kWaterMgrGridOffset;
    std::vector<WaterGridCell> gridCopy(kWaterGridCellCount);
    if (!safeReadBytes(gridSrc, gridCopy.data(), gridCopy.size() * sizeof(WaterGridCell))) {
        return false;
    }

    std::vector<uint8_t> quadBuf(static_cast<size_t>(quadCount) * kWaterQuadStride);
    if (!safeReadBytes(quads, quadBuf.data(), quadBuf.size())) {
        return false;
    }

    // Pick the largest ocean quad (flag byte at +28 == 0 preferred; fallback to largest overall).
    int bestOcean = -1;
    int64_t bestOceanArea = -1;
    int bestAny = -1;
    int64_t bestAnyArea = -1;

    for (uint16_t i = 0; i < quadCount; ++i) {
        const uint8_t* q = quadBuf.data() + static_cast<size_t>(i) * kWaterQuadStride;
        int16_t minX = 0, minY = 0, maxX = 0, maxY = 0;
        std::memcpy(&minX, q + 0, 2);
        std::memcpy(&minY, q + 2, 2);
        std::memcpy(&maxX, q + 4, 2);
        std::memcpy(&maxY, q + 6, 2);
        int64_t w = static_cast<int64_t>(maxX) - static_cast<int64_t>(minX);
        int64_t h = static_cast<int64_t>(maxY) - static_cast<int64_t>(minY);
        if (w <= 0 || h <= 0) continue;
        int64_t area = w * h;
        uint8_t flags = q[28];

        if (area > bestAnyArea) {
            bestAnyArea = area;
            bestAny = i;
        }
        if (flags == 0 && area > bestOceanArea) {
            bestOceanArea = area;
            bestOcean = i;
        }
    }

    int chosen = (bestOcean >= 0) ? bestOcean : bestAny;
    if (chosen < 0) return false;

    const uint8_t* oq = quadBuf.data() + static_cast<size_t>(chosen) * kWaterQuadStride;
    std::memcpy(&g_origOceanBounds[0], oq + 0, 2);
    std::memcpy(&g_origOceanBounds[1], oq + 2, 2);
    std::memcpy(&g_origOceanBounds[2], oq + 4, 2);
    std::memcpy(&g_origOceanBounds[3], oq + 6, 2);

    g_origQuadFlags.resize(quadCount);
    for (uint16_t i = 0; i < quadCount; ++i) {
        g_origQuadFlags[i] = quadBuf[static_cast<size_t>(i) * kWaterQuadStride + 28];
    }

    g_waterMgr            = mgr;
    g_quadsPtr            = quads;
    g_quadCount           = quadCount;
    g_oceanQuadIdx        = chosen;
    g_origGrid            = std::move(gridCopy);
    g_activeMode          = WaterMode::Normal;
    g_uniformFlagsApplied = false;

    char buf[224];
    std::snprintf(buf, sizeof(buf),
                  "[TsunamiMod] WaterMgr snapshot: mgr=0x%llX quads=%u oceanIdx=%d bounds=(%d,%d)-(%d,%d)",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(mgr)),
                  quadCount, chosen,
                  g_origOceanBounds[0], g_origOceanBounds[1],
                  g_origOceanBounds[2], g_origOceanBounds[3]);
    logLine(buf);
    return true;
}

bool setMode(WaterMode mode) {
    if (!ensureSnapshot()) return false;
    if (g_activeMode == mode) return true;

    WaterGridCell* grid = reinterpret_cast<WaterGridCell*>(
        static_cast<uint8_t*>(g_waterMgr) + kWaterMgrGridOffset
    );
    uint8_t* oceanQuad = g_quadsPtr + static_cast<size_t>(g_oceanQuadIdx) * kWaterQuadStride;

    if (!isReadableWritable(grid, kWaterGridCellCount * sizeof(WaterGridCell)) ||
        !isReadableWritable(oceanQuad, 8)) {
        logLine("[TsunamiMod] WaterMgr grid/quad memory not writable.");
        return false;
    }

    if (mode == WaterMode::FullWorld) {
        // Expand the ocean quad to cover the entire world [-20480, +20480].
        const int16_t kMin = -20480;
        const int16_t kMax =  20480;
        std::memcpy(oceanQuad + 0, &kMin, 2);
        std::memcpy(oceanQuad + 2, &kMin, 2);
        std::memcpy(oceanQuad + 4, &kMax, 2);
        std::memcpy(oceanQuad + 6, &kMax, 2);

        const uint16_t oceanIdx16 = static_cast<uint16_t>(g_oceanQuadIdx);
        for (int i = 0; i < kWaterGridCellCount; ++i) {
            grid[i].count     = 0;
            grid[i].minZ      = -1000.0f;
            grid[i].maxZ      =  1000.0f;
            grid[i].firstQuad = oceanIdx16;
            grid[i].count     = 1;
        }
        g_bypassHooks.store(false, std::memory_order_relaxed);
        const bool uni = g_uniformWaves.load(std::memory_order_relaxed);
        applyUniformQuadFlags(uni);
        applyOceanWaveMaskUv(uni);
        g_activeMode = WaterMode::FullWorld;
        logLine("[TsunamiMod] Water mode -> FULL WORLD (4080 cells mapped to ocean quad).");
        return true;
    }

    if (mode == WaterMode::NoWater) {
        for (int i = 0; i < kWaterGridCellCount; ++i) {
            grid[i].count = 0;
        }
        applyOceanWaveMaskUv(false);
        g_bypassHooks.store(true, std::memory_order_relaxed);
        g_activeMode = WaterMode::NoWater;
        logLine("[TsunamiMod] Water mode -> NO WATER.");
        return true;
    }

    // Normal mode: restore original 4080 grid cells & ocean quad bounds.
    for (int i = 0; i < kWaterGridCellCount; ++i) {
        grid[i].count     = 0;
        grid[i].minZ      = g_origGrid[i].minZ;
        grid[i].maxZ      = g_origGrid[i].maxZ;
        grid[i].firstQuad = g_origGrid[i].firstQuad;
        grid[i].count     = g_origGrid[i].count;
    }
    std::memcpy(oceanQuad + 0, &g_origOceanBounds[0], 2);
    std::memcpy(oceanQuad + 2, &g_origOceanBounds[1], 2);
    std::memcpy(oceanQuad + 4, &g_origOceanBounds[2], 2);
    std::memcpy(oceanQuad + 6, &g_origOceanBounds[3], 2);

    applyUniformQuadFlags(false);
    applyOceanWaveMaskUv(false);
    g_bypassHooks.store(true, std::memory_order_relaxed);
    g_activeMode = WaterMode::Normal;
    logLine("[TsunamiMod] Water mode -> NORMAL (restored original grid).");
    return true;
}

void setUniformWaves(bool enable) {
    g_uniformWaves.store(enable, std::memory_order_relaxed);
    if (g_activeMode == WaterMode::FullWorld) {
        applyUniformQuadFlags(enable);
        applyOceanWaveMaskUv(enable);
    } else {
        applyOceanWaveMaskUv(false);
    }
}

void updateCullPadding(float waterHeightOffset, float waveStrength) {
    float z = std::max(64.0f, std::fabs(waterHeightOffset) + std::max(0.0f, waveStrength) * 8.0f + 64.0f);
    float xy = std::max(64.0f, std::fabs(waterHeightOffset) * 2.0f + 128.0f);
    g_padZ.store(clampf(z, 64.0f, 4096.0f), std::memory_order_relaxed);
    g_padXY.store(clampf(xy, 64.0f, 4096.0f), std::memory_order_relaxed);

    // Keep ocean wave-mask UV locked every frame in Full World + Uniform Waves mode
    // (the engine can rewrite it when streaming zones/weather).
    if (g_activeMode == WaterMode::FullWorld && g_uniformWaves.load(std::memory_order_relaxed)) {
        applyOceanWaveMaskUv(true);
    }
}

void shutdown() {
    applyOceanWaveMaskUv(false);
    if (g_activeMode != WaterMode::Normal) {
        setMode(WaterMode::Normal);
    }
    g_bypassHooks.store(true, std::memory_order_relaxed);
    for (auto& h : g_hooks) {
        uninstallCallSiteHook(h);
    }
    g_hooksActive = 0;
    g_hooksInit = false;
    shutdownHookRelays();
}

WaterEngineStatus getStatus() {
    WaterEngineStatus st{};
    st.gameVersionOk    = g_versionOk;
    st.hooksInstalled   = g_hooksInit && g_hooksActive > 0;
    st.hooksActiveCount = g_hooksActive;
    st.gridReady        = (g_waterMgr != nullptr && g_origGrid.size() == kWaterGridCellCount);
    st.quadCount        = g_quadCount;
    st.oceanQuadIndex   = g_oceanQuadIdx;
    st.activeMode       = g_activeMode;
    return st;
}

} // namespace water_engine
