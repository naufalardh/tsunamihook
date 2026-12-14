#include "main.h"
#include "natives.h"
#include "water_engine.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifndef VK_GAMEPAD_A
#define VK_GAMEPAD_A          0xC3
#define VK_GAMEPAD_B          0xC4
#define VK_GAMEPAD_DPAD_UP    0xCB
#define VK_GAMEPAD_DPAD_DOWN  0xCC
#define VK_GAMEPAD_DPAD_LEFT  0xCD
#define VK_GAMEPAD_DPAD_RIGHT 0xCE
#endif

namespace {

// ---- Config & state -------------------------------------------------------
enum class MotionMode : int {
    Paused   = 0,
    Rising   = 1,
    Lowering = 2,
    Surge    = 3,
};

struct Config {
    WaterMode  waterMode       = WaterMode::FullWorld;
    MotionMode motion          = MotionMode::Paused;
    float      heightOffset    = 0.0f;
    float      targetHeight    = 100.0f;
    float      riseSpeed       = 1.0f;
    bool       uniformWaves    = true;
    int        beaufort        = 12;    // -1 = Auto, 0..12
    float      waveScale       = 2.5f;  // 0.5..5.0
    bool       forceStorm      = false;
    bool       lightning       = true;
    bool       unlimitedBreath  = true;
    bool       protectCompanion = true;
    bool       resetOnDeath     = false;
    bool       blockMenuInput   = true;
};

HMODULE g_module = nullptr;
wchar_t g_iniPath[MAX_PATH] = {};
Config  g_cfg{};

bool  g_menuOpen      = false;
int   g_selected      = 0;
int   g_surgeDir      = 1;
bool  g_wasDead       = false;
DWORD g_lastTick      = 0;
DWORD g_lastLightning = 0;
DWORD g_lastWeather   = 0;

// Queued UI actions from keyboardHandler (executed on script fiber).
enum class UiAction { None, Up, Down, Left, Right, Enter, Back, ToggleMenu, QuickToggle };
UiAction g_pendingAction = UiAction::None;

constexpr uint32_t kHashThunderstorm = 0x36A83D84u; // JOAAT("THUNDER") / fallback storm

uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 32);
        h += c;
        h += (h << 10);
        h ^= (h >> 6);
    }
    h += (h << 3);
    h ^= (h >> 11);
    h += (h << 15);
    return h;
}

float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// ---- INI persistence ------------------------------------------------------
void buildIniPath(HMODULE mod) {
    wchar_t path[MAX_PATH] = {};
    if (GetModuleFileNameW(mod, path, MAX_PATH) == 0) return;
    wchar_t* dot = wcsrchr(path, L'.');
    if (dot) *dot = L'\0';
    wcscat_s(path, MAX_PATH, L".ini");
    wcscpy_s(g_iniPath, MAX_PATH, path);
}

float readIniFloat(const wchar_t* key, float defVal) {
    wchar_t buf[64] = {};
    wchar_t defStr[64] = {};
    swprintf(defStr, 64, L"%.2f", defVal);
    GetPrivateProfileStringW(L"tsunami", key, defStr, buf, 64, g_iniPath);
    return static_cast<float>(_wtof(buf));
}

int readIniInt(const wchar_t* key, int defVal) {
    return static_cast<int>(GetPrivateProfileIntW(L"tsunami", key, defVal, g_iniPath));
}

void writeIniFloat(const wchar_t* key, float val) {
    wchar_t buf[64] = {};
    swprintf(buf, 64, L"%.2f", val);
    WritePrivateProfileStringW(L"tsunami", key, buf, g_iniPath);
}

void writeIniInt(const wchar_t* key, int val) {
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"%d", val);
    WritePrivateProfileStringW(L"tsunami", key, buf, g_iniPath);
}

void loadConfig() {
    if (!g_iniPath[0]) return;
    int wm = readIniInt(L"water_mode", static_cast<int>(WaterMode::FullWorld));
    if (wm < 0 || wm > 2) wm = 1;
    g_cfg.waterMode = static_cast<WaterMode>(wm);

    int mm = readIniInt(L"water_motion", static_cast<int>(MotionMode::Paused));
    if (mm < 0 || mm > 3) mm = 0;
    g_cfg.motion = static_cast<MotionMode>(mm);

    g_cfg.heightOffset    = clampf(readIniFloat(L"start_height_offset", 0.0f), -50.0f, 250.0f);
    g_cfg.targetHeight    = clampf(readIniFloat(L"target_height_offset", 100.0f), 10.0f, 250.0f);
    g_cfg.riseSpeed       = clampf(readIniFloat(L"rise_speed", 1.0f), 0.25f, 20.0f);
    g_cfg.uniformWaves    = readIniInt(L"uniform_waves", 1) != 0;
    g_cfg.beaufort        = std::max(-1, std::min(12, readIniInt(L"beaufort", 12)));
    g_cfg.waveScale       = clampf(readIniFloat(L"wave_scale", 2.5f), 0.5f, 5.0f);
    g_cfg.forceStorm      = readIniInt(L"force_storm_weather", 0) != 0;
    g_cfg.lightning       = readIniInt(L"lightning", 1) != 0;
    g_cfg.unlimitedBreath  = readIniInt(L"unlimited_breath", 1) != 0;
    g_cfg.protectCompanion = readIniInt(L"protect_companion", 1) != 0;
    g_cfg.resetOnDeath     = readIniInt(L"reset_on_death", 0) != 0;
    g_cfg.blockMenuInput   = readIniInt(L"block_menu_input", 1) != 0;
}

void saveConfig() {
    if (!g_iniPath[0]) return;
    writeIniInt(L"water_mode", static_cast<int>(g_cfg.waterMode));
    writeIniInt(L"water_motion", static_cast<int>(g_cfg.motion));
    writeIniFloat(L"start_height_offset", g_cfg.heightOffset);
    writeIniFloat(L"target_height_offset", g_cfg.targetHeight);
    writeIniFloat(L"rise_speed", g_cfg.riseSpeed);
    writeIniInt(L"uniform_waves", g_cfg.uniformWaves ? 1 : 0);
    writeIniInt(L"beaufort", g_cfg.beaufort);
    writeIniFloat(L"wave_scale", g_cfg.waveScale);
    writeIniInt(L"force_storm_weather", g_cfg.forceStorm ? 1 : 0);
    writeIniInt(L"lightning", g_cfg.lightning ? 1 : 0);
    writeIniInt(L"unlimited_breath", g_cfg.unlimitedBreath ? 1 : 0);
    writeIniInt(L"protect_companion", g_cfg.protectCompanion ? 1 : 0);
    writeIniInt(L"reset_on_death", g_cfg.resetOnDeath ? 1 : 0);
    writeIniInt(L"block_menu_input", g_cfg.blockMenuInput ? 1 : 0);
    showNotification("TsunamiMod: saved settings to TsunamiMod.ini");
}

// ---- Native water/weather helpers -----------------------------------------
void applyWaterNatives() {
    // Global water height offset native.
    if (nativeExists(0x0E6AB09603F21411ull)) {
        VEHICLE::_0x0E6AB09603F21411(g_cfg.heightOffset);
    }

    // Ocean Beaufort override native.
    if (nativeExists(0x077EC09603F21411ull)) {
        if (g_cfg.beaufort >= 0) {
            _UNNAMED::_0x077EC09603F21411(g_cfg.beaufort, TRUE);
        } else {
            _UNNAMED::_0x077EC09603F21411(0, FALSE);
        }
    }

    // Wave height scaler.
    if (nativeExists(0x72311B09CC69CACFull)) {
        WATER::SET_CALMED_WAVE_HEIGHT_SCALER(g_cfg.waveScale);
    }

    water_engine::updateCullPadding(g_cfg.heightOffset, g_cfg.waveScale * 4.0f);
}

void applyStormWeather(DWORD now) {
    if (!g_cfg.forceStorm) return;
    if (now - g_lastWeather >= 4000) {
        g_lastWeather = now;
        if (nativeExists(0x01F6A4A5A6E8B0E5ull)) {
            uint32_t stormHash = joaat("THUNDER");
            MISC::SET_WEATHER_TYPE(stormHash ? stormHash : kHashThunderstorm, TRUE, TRUE, TRUE, 0.0f, FALSE, FALSE);
        }
    }
    if (g_cfg.lightning && now - g_lastLightning >= 7000) {
        g_lastLightning = now;
        if (nativeExists(0xAEF05F7FC9624A4Dull)) {
            MISC::FORCE_LIGHTNING_FLASH();
        }
    }
}

void protectPedFromWater(Entity target, bool makeInvincible) {
    if (!target.valid()) return;
    if (nativeExists(0xD7261ADD945BD73Aull)) {
        PED::SET_PED_MAX_TIME_UNDERWATER(target, 9999.0f);
    }
    if (nativeExists(0xF99DEEC2BC37AE96ull)) {
        PED::SET_PED_MAX_TIME_IN_WATER(target, 9999.0f);
    }
    if (makeInvincible && nativeExists(0x3BD903475A3C78C9ull)) {
        ENTITY::SET_ENTITY_INVINCIBLE(target, TRUE);
    }
}

void applyCompanionProtection(Entity playerPed) {
    if (!g_cfg.protectCompanion) return;

    // 1. Protect everyone in the player's group (e.g. Lucia when playing as Jason, or Jason as Lucia).
    if (nativeExists(0x4B18598A0E9D1ECCull)) {
        Entity grp = PED::GET_PED_GROUP_INDEX(playerPed);
        if (grp.valid()) {
            if (nativeExists(0x2A016C13A3319724ull)) {
                Entity leader = PED::GET_PED_AS_GROUP_LEADER(grp);
                if (leader.valid() && leader != playerPed) {
                    protectPedFromWater(leader, true);
                }
            }
            if (nativeExists(0x30DC1268AEBAAB7Cull)) {
                for (int i = 0; i < 8; ++i) {
                    Entity member = PED::GET_PED_AS_GROUP_MEMBER(grp, i);
                    if (member.valid() && member != playerPed) {
                        protectPedFromWater(member, true);
                    }
                }
            }
        }
    }

    // 2. Also protect the closest mission/story ped within 250 m (in case companion isn't in the group).
    if (nativeExists(0x6C660BB25792A0F9ull) &&
        nativeExists(0x58807E9B3CC54789ull) &&
        nativeExists(0xB24B442EEC7E6F09ull)) {
        Vector3 pos = ENTITY::GET_ENTITY_COORDS(playerPed, TRUE);
        Entity closest{};
        if (PED::GET_CLOSEST_PED(pos, 250.0f, TRUE, TRUE,
                                 reinterpret_cast<Any>(&closest),
                                 TRUE, TRUE, FALSE, -1)) {
            if (closest.valid() && closest != playerPed &&
                ENTITY::IS_ENTITY_A_MISSION_ENTITY(closest)) {
                protectPedFromWater(closest, true);
            }
        }
    }
}

void applyPlayerHelpers() {
    if (!nativeExists(0x6471F11FF69D8A77ull)) return;
    Entity ped = PLAYER::PLAYER_PED_ID();
    if (!ped.valid()) return;

    if (g_cfg.unlimitedBreath) {
        protectPedFromWater(ped, false);
    }

    applyCompanionProtection(ped);

    if (g_cfg.resetOnDeath && nativeExists(0x18AFB44582A4E077ull)) {
        bool dead = ENTITY::IS_ENTITY_DEAD(ped) != FALSE;
        if (dead && !g_wasDead) {
            g_cfg.heightOffset = 0.0f;
            g_cfg.motion = MotionMode::Paused;
            showNotification("TsunamiMod: reset water height on death");
        }
        g_wasDead = dead;
    }
}

// ---- Presets --------------------------------------------------------------
void startTsunamiPreset() {
    g_cfg.waterMode    = WaterMode::FullWorld;
    g_cfg.motion       = MotionMode::Rising;
    g_cfg.targetHeight = std::max(g_cfg.targetHeight, 100.0f);
    g_cfg.uniformWaves = true;
    g_cfg.beaufort     = 12;
    g_cfg.waveScale    = 3.0f;
    g_cfg.forceStorm   = true;
    g_cfg.lightning    = true;
    water_engine::setUniformWaves(true);
    water_engine::setMode(WaterMode::FullWorld);
    showNotification("TsunamiMod: FULL WORLD Tsunami started!");
}

void instantFloodPreset(float meters) {
    g_cfg.waterMode    = WaterMode::FullWorld;
    g_cfg.motion       = MotionMode::Paused;
    g_cfg.heightOffset = meters;
    g_cfg.uniformWaves = true;
    water_engine::setUniformWaves(true);
    water_engine::setMode(WaterMode::FullWorld);
    applyWaterNatives();
    char buf[96];
    std::snprintf(buf, sizeof(buf), "TsunamiMod: Full World flood at +%.0f m", meters);
    showNotification(buf);
}

void drainResetPreset() {
    g_cfg.motion       = MotionMode::Paused;
    g_cfg.heightOffset = 0.0f;
    g_cfg.forceStorm   = false;
    g_cfg.beaufort     = -1;
    g_cfg.waveScale    = 1.0f;
    g_cfg.waterMode    = WaterMode::Normal;
    water_engine::setMode(WaterMode::Normal);
    if (nativeExists(0xECE1B51627A201A3ull)) {
        MISC::CLEAR_WEATHER_TYPE_PERSIST();
    }
    applyWaterNatives();
    showNotification("TsunamiMod: drained & restored Normal water grid");
}

// ---- Menu definition ------------------------------------------------------
constexpr int kMenuCount = 17;

const char* waterModeName(WaterMode m) {
    switch (m) {
        case WaterMode::Normal:    return "Normal";
        case WaterMode::FullWorld: return "Full World (No Wall)";
        case WaterMode::NoWater:   return "No Water";
    }
    return "Normal";
}

const char* motionModeName(MotionMode m) {
    switch (m) {
        case MotionMode::Paused:   return "Paused";
        case MotionMode::Rising:   return "Rising";
        case MotionMode::Lowering: return "Lowering";
        case MotionMode::Surge:    return "Surge (Up/Down)";
    }
    return "Paused";
}

void handleMenuAdjust(int dir) {
    switch (g_selected) {
        case 0: {
            int v = (static_cast<int>(g_cfg.waterMode) + dir + 3) % 3;
            g_cfg.waterMode = static_cast<WaterMode>(v);
            water_engine::setMode(g_cfg.waterMode);
            break;
        }
        case 5: {
            int v = (static_cast<int>(g_cfg.motion) + dir + 4) % 4;
            g_cfg.motion = static_cast<MotionMode>(v);
            break;
        }
        case 6:
            g_cfg.heightOffset = clampf(g_cfg.heightOffset + dir * 5.0f, -50.0f, 250.0f);
            break;
        case 7:
            g_cfg.targetHeight = clampf(g_cfg.targetHeight + dir * 10.0f, 10.0f, 250.0f);
            break;
        case 8:
            g_cfg.riseSpeed = clampf(g_cfg.riseSpeed + dir * 0.25f, 0.25f, 20.0f);
            break;
        case 9:
            g_cfg.uniformWaves = !g_cfg.uniformWaves;
            water_engine::setUniformWaves(g_cfg.uniformWaves);
            break;
        case 10:
            g_cfg.beaufort += dir;
            if (g_cfg.beaufort > 12) g_cfg.beaufort = -1;
            if (g_cfg.beaufort < -1) g_cfg.beaufort = 12;
            break;
        case 11:
            g_cfg.waveScale = clampf(g_cfg.waveScale + dir * 0.5f, 0.5f, 5.0f);
            break;
        case 12:
            g_cfg.forceStorm = !g_cfg.forceStorm;
            if (!g_cfg.forceStorm && nativeExists(0xECE1B51627A201A3ull)) {
                MISC::CLEAR_WEATHER_TYPE_PERSIST();
            }
            break;
        case 13:
            g_cfg.unlimitedBreath = !g_cfg.unlimitedBreath;
            break;
        case 14:
            g_cfg.protectCompanion = !g_cfg.protectCompanion;
            break;
        case 15:
            g_cfg.resetOnDeath = !g_cfg.resetOnDeath;
            break;
        default:
            break;
    }
}

void handleMenuEnter() {
    switch (g_selected) {
        case 1: startTsunamiPreset(); break;
        case 2: instantFloodPreset(30.0f); break;
        case 3: instantFloodPreset(80.0f); break;
        case 4: drainResetPreset(); break;
        case 16: saveConfig(); break;
        default: handleMenuAdjust(1); break;
    }
}

void drawMenu() {
    if (!g_menuOpen) return;

    const float x = 0.025f;
    const float y = 0.06f;
    const float w = 0.27f;
    const float headerH = 0.052f;
    const float subH = 0.026f;
    const float rowH = 0.030f;

    // Header
    drawRect(x, y, w, headerH, 0x0A3D62EE);
    drawText("TSUNAMI MOD  [Full World]", x + 0.01f, y + 0.013f, 0.024f, 0xFFFFFFFF, 0);

    // Status bar
    WaterEngineStatus st = water_engine::getStatus();
    char statusLine[128];
    std::snprintf(statusLine, sizeof(statusLine), "Hooks %d/9 | Grid %s | %.1f m",
                  st.hooksActiveCount, st.gridReady ? "OK" : "Wait...", g_cfg.heightOffset);
    drawRect(x, y + headerH, w, subH, 0x062034E8);
    drawText(statusLine, x + 0.01f, y + headerH + 0.005f, 0.015f, 0xA8E6FFFF, 0);

    float curY = y + headerH + subH;
    for (int i = 0; i < kMenuCount; ++i) {
        bool sel = (i == g_selected);
        drawRect(x, curY, w, rowH, sel ? 0x1E90FFE8 : 0x0B141ED8);

        const char* label = "";
        char val[64] = "";

        switch (i) {
            case 0:  label = "Water Mode";           std::snprintf(val, sizeof(val), "< %s >", waterModeName(g_cfg.waterMode)); break;
            case 1:  label = "Start Tsunami!";       std::snprintf(val, sizeof(val), "[Enter]"); break;
            case 2:  label = "Quick Flood (+30 m)";  std::snprintf(val, sizeof(val), "[Enter]"); break;
            case 3:  label = "Mega Tsunami (+80 m)"; std::snprintf(val, sizeof(val), "[Enter]"); break;
            case 4:  label = "Drain / Reset (0 m)";  std::snprintf(val, sizeof(val), "[Enter]"); break;
            case 5:  label = "Water Motion";         std::snprintf(val, sizeof(val), "< %s >", motionModeName(g_cfg.motion)); break;
            case 6:  label = "Water Height";         std::snprintf(val, sizeof(val), "< %.1f m >", g_cfg.heightOffset); break;
            case 7:  label = "Target Height";        std::snprintf(val, sizeof(val), "< %.0f m >", g_cfg.targetHeight); break;
            case 8:  label = "Rise Speed";           std::snprintf(val, sizeof(val), "< %.2f m/s >", g_cfg.riseSpeed); break;
            case 9:  label = "Uniform 3D Waves";     std::snprintf(val, sizeof(val), "< %s >", g_cfg.uniformWaves ? "ON" : "OFF"); break;
            case 10: label = "Wave Beaufort";
                     if (g_cfg.beaufort < 0) std::snprintf(val, sizeof(val), "< Auto >");
                     else std::snprintf(val, sizeof(val), "< %d >", g_cfg.beaufort);
                     break;
            case 11: label = "Wave Height Scale";    std::snprintf(val, sizeof(val), "< %.1fx >", g_cfg.waveScale); break;
            case 12: label = "Force Storm Weather";  std::snprintf(val, sizeof(val), "< %s >", g_cfg.forceStorm ? "ON" : "OFF"); break;
            case 13: label = "Unlimited Breath";     std::snprintf(val, sizeof(val), "< %s >", g_cfg.unlimitedBreath ? "ON" : "OFF"); break;
            case 14: label = "Protect Companion";    std::snprintf(val, sizeof(val), "< %s >", g_cfg.protectCompanion ? "ON" : "OFF"); break;
            case 15: label = "Reset on Death";       std::snprintf(val, sizeof(val), "< %s >", g_cfg.resetOnDeath ? "ON" : "OFF"); break;
            case 16: label = "Save Settings (INI)";  std::snprintf(val, sizeof(val), "[Enter]"); break;
        }

        uint32_t textCol = sel ? 0xFFFFFFFF : 0xDCE6F2FF;
        uint32_t valCol  = sel ? 0xFFF2A6FF : 0x8ED6FFFF;
        drawText(label, x + 0.010f, curY + 0.006f, 0.017f, textCol, 0);
        drawText(val,   x + w - 0.010f, curY + 0.006f, 0.017f, valCol, 2);
        curY += rowH;
    }

    // Footer hint
    drawRect(x, curY, w, 0.025f, 0x062034E8);
    drawText("F6 Menu | F5/PgUp Rise | Arrows/Enter", x + 0.010f, curY + 0.005f, 0.014f, 0x9BB5C9FF, 0);
}

// ---- Keyboard / Pad input -------------------------------------------------
void onKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow) return;

    if (!wasDownBefore && key == VK_F6) {
        g_pendingAction = UiAction::ToggleMenu;
        return;
    }
    if (!wasDownBefore && (key == VK_F5 || key == VK_PRIOR)) {
        g_pendingAction = UiAction::QuickToggle;
        return;
    }

    // Controller LB + D-Pad Down toggles menu.
    if (!wasDownBefore && key == VK_GAMEPAD_DPAD_DOWN) {
        VhPad pad{};
        if (getPadState(&pad) && (pad.buttons & 0x0100)) { // XINPUT_GAMEPAD_LEFT_SHOULDER
            g_pendingAction = UiAction::ToggleMenu;
            return;
        }
    }

    if (!g_menuOpen) return;

    switch (key) {
        case VK_UP:
        case VK_GAMEPAD_DPAD_UP:
            g_pendingAction = UiAction::Up;
            break;
        case VK_DOWN:
        case VK_GAMEPAD_DPAD_DOWN:
            g_pendingAction = UiAction::Down;
            break;
        case VK_LEFT:
        case VK_GAMEPAD_DPAD_LEFT:
            g_pendingAction = UiAction::Left;
            break;
        case VK_RIGHT:
        case VK_GAMEPAD_DPAD_RIGHT:
            g_pendingAction = UiAction::Right;
            break;
        case VK_RETURN:
        case VK_GAMEPAD_A:
            if (!wasDownBefore) g_pendingAction = UiAction::Enter;
            break;
        case VK_BACK:
        case VK_ESCAPE:
        case VK_GAMEPAD_B:
            if (!wasDownBefore) g_pendingAction = UiAction::Back;
            break;
        default:
            break;
    }
}

void processPendingAction() {
    UiAction act = g_pendingAction;
    g_pendingAction = UiAction::None;
    switch (act) {
        case UiAction::ToggleMenu:
            g_menuOpen = !g_menuOpen;
            break;
        case UiAction::QuickToggle:
            if (g_cfg.motion == MotionMode::Paused) {
                g_cfg.waterMode = WaterMode::FullWorld;
                g_cfg.motion = MotionMode::Rising;
                water_engine::setMode(WaterMode::FullWorld);
                showNotification("TsunamiMod: Rising (Full World)");
            } else {
                g_cfg.motion = MotionMode::Paused;
                showNotification("TsunamiMod: Paused");
            }
            break;
        case UiAction::Up:
            g_selected = (g_selected - 1 + kMenuCount) % kMenuCount;
            break;
        case UiAction::Down:
            g_selected = (g_selected + 1) % kMenuCount;
            break;
        case UiAction::Left:
            handleMenuAdjust(-1);
            break;
        case UiAction::Right:
            handleMenuAdjust(1);
            break;
        case UiAction::Enter:
            handleMenuEnter();
            break;
        case UiAction::Back:
            g_menuOpen = false;
            break;
        case UiAction::None:
            break;
    }
}

void updateMotion(float dt) {
    if (dt <= 0.0f || dt > 0.5f) return;
    switch (g_cfg.motion) {
        case MotionMode::Rising:
            g_cfg.heightOffset += g_cfg.riseSpeed * dt;
            if (g_cfg.heightOffset >= g_cfg.targetHeight) {
                g_cfg.heightOffset = g_cfg.targetHeight;
                g_cfg.motion = MotionMode::Paused;
                showNotification("TsunamiMod: reached target flood height");
            }
            break;
        case MotionMode::Lowering:
            g_cfg.heightOffset -= g_cfg.riseSpeed * dt;
            if (g_cfg.heightOffset <= 0.0f) {
                g_cfg.heightOffset = 0.0f;
                g_cfg.motion = MotionMode::Paused;
            }
            break;
        case MotionMode::Surge:
            g_cfg.heightOffset += static_cast<float>(g_surgeDir) * g_cfg.riseSpeed * dt;
            if (g_cfg.heightOffset >= g_cfg.targetHeight) {
                g_cfg.heightOffset = g_cfg.targetHeight;
                g_surgeDir = -1;
            } else if (g_cfg.heightOffset <= 0.0f) {
                g_cfg.heightOffset = 0.0f;
                g_surgeDir = 1;
            }
            break;
        case MotionMode::Paused:
            break;
    }
}

// ---- Script main loop -----------------------------------------------------
void scriptMain() {
    loadConfig();
    water_engine::init();
    water_engine::setUniformWaves(g_cfg.uniformWaves);

    g_lastTick = GetTickCount();
    showNotification("TsunamiMod loaded — Press F6 for menu (F5/PgUp to rise)");

    for (;;) {
        DWORD now = GetTickCount();
        float dt = static_cast<float>(now - g_lastTick) / 1000.0f;
        g_lastTick = now;

        // Capture WaterMgr once the world finishes loading, and enforce selected mode.
        if (water_engine::ensureSnapshot()) {
            WaterEngineStatus st = water_engine::getStatus();
            if (st.activeMode != g_cfg.waterMode) {
                water_engine::setMode(g_cfg.waterMode);
            }
        }

        processPendingAction();
        updateMotion(dt);

        if (g_cfg.waterMode != WaterMode::Normal || g_cfg.heightOffset != 0.0f || g_cfg.beaufort >= 0) {
            applyWaterNatives();
        }
        applyStormWeather(now);
        applyPlayerHelpers();

        if (g_menuOpen) {
            if (g_cfg.blockMenuInput) {
                blockGameKey(VK_UP);
                blockGameKey(VK_DOWN);
                blockGameKey(VK_LEFT);
                blockGameKey(VK_RIGHT);
                blockGameKey(VK_RETURN);
                blockGameKey(VK_BACK);
                blockGameKey(VK_ESCAPE);
                blockGameInput(VH_BLOCK_PAD_NAV);
            }
            drawMenu();
        }

        WAIT(0);
    }
}

void onUnload() {
    water_engine::shutdown();
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        g_module = module;
        buildIniPath(module);
        scriptRegister(module, scriptMain);
        keyboardHandlerRegister(onKey);
        if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll")) {
            using FnUnloadReg = void (*)(HMODULE, void (*)());
            if (auto fn = reinterpret_cast<FnUnloadReg>(GetProcAddress(vh, "unloadHandlerRegister"))) {
                fn(module, onUnload);
            }
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        keyboardHandlerUnregister(onKey);
        scriptUnregister(module);
        water_engine::shutdown();
    }
    return TRUE;
}
