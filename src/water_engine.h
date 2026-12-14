#pragma once
#include <cstdint>

enum class WaterMode : int {
    Normal    = 0,
    FullWorld = 1,
    NoWater   = 2,
};

struct WaterEngineStatus {
    bool      gameVersionOk = false;
    bool      hooksInstalled = false;
    int       hooksActiveCount = 0;
    bool      gridReady = false;
    uint16_t  quadCount = 0;
    int       oceanQuadIndex = -1;
    WaterMode activeMode = WaterMode::Normal;
};

namespace water_engine {

// Initialize hooks (call once after ViceHook is up and gameBase is valid).
bool init();

// Ensure WaterMgr snapshot is captured (safe to call every frame until ready,
// and re-captures if the game reloads/recreates WaterMgr).
bool ensureSnapshot();

// Apply Normal / FullWorld / NoWater mode to the 4080-cell WaterMgr grid and ocean quad.
bool setMode(WaterMode mode);

// Enable/disable uniform 3D ocean waves across lakes and city tiles.
void setUniformWaves(bool enable);

// Update culling/bounds padding based on current water height & wave scale.
void updateCullPadding(float waterHeightOffset, float waveStrength);

// Restore WaterMgr to Normal, restore quad flags, and uninstall all hooks.
void shutdown();

WaterEngineStatus getStatus();

} // namespace water_engine
