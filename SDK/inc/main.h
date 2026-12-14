// ViceHook SDK: the functions ViceHook.dll exports to plugins (.asi).
//
// The shape follows Script Hook V's SDK on purpose: register a script, loop
// with WAIT, call natives by their 64-bit id. Link against ViceHook.lib.
#pragma once
#include <windows.h>
#include <cstdint>
#include "types.h"

#ifdef VICEHOOK_BUILDING
#define VH_API extern "C" __declspec(dllexport)
#else
#define VH_API extern "C" __declspec(dllimport)
#endif

// ---- Scripts --------------------------------------------------------------
// A script's main function runs as a fiber on the game's script update
// thread. It must loop forever and call scriptWait() every iteration.
VH_API void scriptRegister(HMODULE module, void (*main)());
VH_API void scriptUnregister(HMODULE module);
// Gives the frame back to the game; resumes after at least `ms` milliseconds
// (0 = next frame). Only valid inside a script's main fiber.
VH_API void scriptWait(DWORD ms);
#define WAIT(ms) scriptWait(ms)

// ---- Natives --------------------------------------------------------------
// Natives are called by their 64-bit id (see natives.h). Only from a script
// fiber. nativeCall returns the result cells (up to 16).
VH_API void nativeInit(uint64_t id);
VH_API void nativePush64(uint64_t cell);
VH_API uint64_t* nativeCall();
// TRUE when the id was found in the running game.
VH_API BOOL nativeExists(uint64_t id);

// ---- Keyboard and pad -----------------------------------------------------
// Called on the script thread for each key transition while the game window
// has focus. Same signature as Script Hook V's KeyboardHandler. Pad buttons
// (see getPadState: XInput, and SDL 3 under larp) arrive here too, as VK_GAMEPAD_A ... VK_GAMEPAD_VIEW
// (winuser.h): A B X Y, the shoulders, the triggers, the d-pad, Menu and View.
// No keys reach plugins while ViceHook's console is open.
typedef void (*KeyboardHandler)(DWORD key, WORD repeats, BYTE scanCode, BOOL isExtended,
                                BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow);
VH_API void keyboardHandlerRegister(KeyboardHandler handler);
VH_API void keyboardHandlerUnregister(KeyboardHandler handler);
// Keeps input from the game for this frame: call it every frame you need it
// (it lapses on its own). The game reads the keyboard through the layer, which
// is blocked for every key; for pads only the d-pad, A and B are blocked: Xbox
// pads read through XInput, and under larp every pad it reads through SDL 3.
#define VH_BLOCK_KEYBOARD 1
#define VH_BLOCK_PAD_NAV 2
VH_API void blockGameInput(uint32_t what);
// Keeps one key (a virtual-key code) from the game for this frame; call it every frame, per key, as above. Other keys
// still reach the game. Since ViceHook 0.7.0 (ViceMenu keeps its own keys from the game with it).
VH_API void blockGameKey(int vk);
// The text a press of key VK (a virtual-key code, as a KeyboardHandler gets it) types with the Shift, Ctrl and Alt
// keys held now, AltGr included, in the calling thread's keyboard layout: what ViceHook's console inserts. UTF-8 into
// OUT, cut to CAP bytes; returns the whole length, 0 for a key that types nothing (F1, the arrows, Enter, Backspace,
// Ctrl+C, a dead key, a pad button). Caps Lock is not read, and dead keys don't combine. Any thread. Newer than
// ViceHook 0.9.1: look it up with GetProcAddress.
VH_API int keyToText(DWORD vk, char* out, int cap);
// Every pad ViceHook reads, merged: XInput pads (Xbox pads, and anything
// DS4Windows or Steam shows as one) and, under a layer that reads controllers
// through SDL 3 (larp), the pads it sees, PlayStation pads included. Same layout
// as XINPUT_GAMEPAD: XINPUT_GAMEPAD_* button bits (A is cross, B circle), sticks
// -32768..32767 with up and right positive, triggers 0..255. Never blocked.
// FALSE, all zero, without a pad. Script thread only (from a script fiber or a
// keyboard handler): the merged state is kept without a lock. Since ViceHook
// 0.6.0: a plugin that should also run under older builds looks it up with
// GetProcAddress(GetModuleHandleW(L"ViceHook.dll"), "getPadState").
typedef struct VhPad {
    WORD buttons;
    BYTE leftTrigger, rightTrigger;
    SHORT thumbLX, thumbLY, thumbRX, thumbRY;
} VhPad;
VH_API BOOL getPadState(VhPad* out);

// ---- Overlay drawing ------------------------------------------------------
// GTA VI has no script drawing natives, so ViceHook draws a 2D overlay on top
// of the game window. Coordinates are 0..1 of the window, origin top left.
// Draw every frame you want it shown; the list is cleared each frame.
// rgba = 0xRRGGBBAA (alpha 0 = skip, anything else is drawn).
VH_API void drawRect(float x, float y, float w, float h, uint32_t rgba);
// size: text height as a fraction of window height. align: 0 left, 1 centre, 2 right.
VH_API void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
// How wide drawText draws that text at that size, as a fraction of the window's width (x units), trailing spaces
// included: measured with the font and the text path the overlay uses here (DirectWrite, or GDI where it draws in
// software). 0 for an empty text, and until ViceHook has found the game window (a moment after it starts). The
// answer changes with the window's size (pixels are rounded, and text is never under 6 pixels high): measure again
// after a resize rather than keeping it. Any thread. Newer than ViceHook 0.9.1: look it up with GetProcAddress.
VH_API float getTextWidth(const char* utf8, float size);
// A PNG, JPEG, BMP, GIF or TIFF file; a relative path is relative to ViceHook's
// folder. Returns a texture id for drawImage, or -1 when the file isn't there.
// Load once, draw every frame. The same path again gives the same id. At most 64 images stay decoded: one not
// drawn for a while is decoded again when next drawn.
VH_API int createTexture(const char* utf8Path);
// h <= 0 keeps the image's aspect ratio. opacity 0..1.
VH_API void drawImage(int texture, float x, float y, float w, float h, float opacity);
// A message in the corner of the screen for a few seconds; up to five stack.
// Any thread.
VH_API void showNotification(const char* utf8);

// ---- Spawning -------------------------------------------------------------
// Creates an object, vehicle or ped and waits for it (a few frames): only from a script fiber, as it calls
// scriptWait. Model keys are the game's 64-bit keys (GET_ENTITY_MODEL in the console shows one), not 32-bit
// hashes. FALSE when the game refused it or this game build is unknown; ViceHook.log says why. spawnPed shows the new
// ped (SET_ENTITY_VISIBLE): the game creates it hidden.
VH_API BOOL spawnObject(uint64_t modelKey, Vector3 pos, Object* out);
VH_API BOOL spawnVehicle(uint64_t modelKey, Vector3 pos, float heading, Vehicle* out);
VH_API BOOL spawnPed(uint64_t modelKey, Vector3 pos, float heading, Ped* out);
// Gives a ped one weapon, as the game's own weapon cheats do, and waits for it (a few frames): only from a script
// fiber. weaponKey is the 32-bit joaat of the uppercase WEAPONSPEC_* name (WEAPONSPEC_PISTOL_SERVICE_DEFAULT,
// 0x63701876, is the Duke 1922), the key HAS_PED_GOT_WEAPON and SET_CURRENT_PED_WEAPON take too. FALSE when the
// game refused it or this build is unknown; ViceHook.log says why. Since ViceHook 0.6.0.
VH_API BOOL giveWeapon(Ped ped, uint32_t weaponKey);

// ---- Vehicle parts --------------------------------------------------------
// Every look in this game is a part (paint, rims, tints, neon, liveries, body parts, performance parts), each a
// 32-bit id of the game's part catalogue. getVehicleParts writes the parts VEHICLE has now into OUT (at most CAP;
// the parts it came with, the ones from the game's shops, and the ones added since) and returns how many it has,
// or -1 when it can't tell (not a vehicle, unknown game build: ViceHook.log says why). addVehiclePart puts a part
// on as the add-a-part native (_0xF8D9720AB9633C40) does, replacing the part in its slot, and also takes the parts
// that native refuses (the ones a preset such as a paint, a neon kit or a trim stands for, which getVehicleParts
// lists). removeVehiclePart takes a part off, those too (the remove native _0xBAF45734DD937C4E refuses them). Both are
// FALSE when the id is not a part. A change shows a frame later. Script thread only. Since ViceHook 0.9.0: look them
// up with GetProcAddress to also run under older builds.
VH_API int getVehicleParts(Vehicle vehicle, uint32_t* out, int cap);
VH_API BOOL addVehiclePart(Vehicle vehicle, uint32_t part);
VH_API BOOL removeVehiclePart(Vehicle vehicle, uint32_t part);

// ---- Story ----------------------------------------------------------------
// Runs the story cheat "playercash" (+$250,000; the carried cash stops at its cap). From a script fiber. FALSE when
// it did not run (unknown game build, no cheat object yet); ViceHook.log says why. Newer than ViceHook 0.4.0: a
// plugin that should also run under older builds looks it up with GetProcAddress.
VH_API BOOL addStoryCash();
// The console's `flow` command (README: "Native console"): LINE is what follows "flow" ("" for the status,
// "active 300", "pass 0x1234ABCD", "arm 0x1234ABCD"). Its output lines go into OUT, separated by '\n' and cut to
// CAP bytes. Returns 1 when no output line is an error. Build 1.0.2.1 only; script thread only (from a script
// fiber). Since ViceHook 0.6.0: look it up with GetProcAddress to also run under older builds.
VH_API int flowRun(const char* line, char* out, int cap);
// The story flow's state without reading flowRun's English lines: running is the flow controller's IsRunning (what
// `flow ctl` shows), ticking is FALSE while the game holds the runner (in the live tests: for as long as a mission was
// in progress; `flow pass` and `flow post` then answer "the runner is paused") and while the flow is stopped, busy is TRUE while a flow jump runs,
// activeNodes is how many nodes are active. FALSE, OUT all zero, when the flow can't be read: an unknown game build,
// no flow yet (still loading), or a frame whose script thread doesn't run the story program (try again the next
// frame). Each call searches the script heaps for the flow, as every `flow` command does: ask a few times a second,
// not every frame. ViceHook.log says why a call failed, once per reason.
typedef struct VhFlow {
    BOOL running, ticking, busy;
    int activeNodes;
} VhFlow;
VH_API BOOL getFlowState(VhFlow* out);
// StopFlow (RUN FALSE) or StartFlow (RUN TRUE), as `flow stop` and `flow start`; TRUE when IsRunning then reads as
// asked (nothing is called when it already does). Unlike the console it refuses, FALSE, to start while ticking is
// FALSE (StartFlow under a mission in progress forces the runner on: the game then stopped autosaving) unless its own
// last call stopped the flow while it ticked (a stop clears ticking too) and nothing started it since, and to do
// either while busy. So it starts a flow it stopped, not one `flow stop` or the game stopped, nor one it stopped during
// a mission. FALSE too whenever getFlowState would be.
VH_API BOOL setFlowRunning(BOOL run);
// The active nodes' ids (what `flow active` lists) into OUT, at most CAP; returns how many are active, or -1 when the
// flow can't be read (as getFlowState, but any frame of the script thread will do). OUT may be null to count.
// The three: build 1.0.2.1 only (gameStoryKnown), script thread only (from a script fiber). Newer than ViceHook
// 0.9.1: look them up with GetProcAddress.
VH_API int getFlowActiveNodes(uint32_t* out, int cap);

// ---- Saves ----------------------------------------------------------------
// Holds the game's own saves for MS more milliseconds; 0 lets them go. Held: its scripts' _QUEUE_SAVEGAME_OPERATION
// calls (ops 0 and 1, in-memory story saves) and the free-roam autosave _0xC558FB942845F764, which writes the story
// save SARC0015 "(Autosave) ...". Not held: a save made from the pause menu. Call it every frame while saves must
// wait: the hold lapses by itself. A save asked for while held is not lost: ViceHook makes it at the end of the first
// tick the hold is off (one the game refuses is tried again each tick and dropped after 10 s). Returns the saves
// waiting (bit 0: op 0, bit 1: op 1, bit 2: the autosave), or 0xFFFFFFFF when neither native could be hooked.
// Plugin calls to the natives are never held. Script thread only. One holder: the last call wins. ViceMenu holds
// while its Change model is in use (until the player is their own character again): don't call it then.
VH_API uint32_t holdGameSaves(DWORD ms);
// Forgets the held saves in BITS (as holdGameSaves returns them): they are not made when the hold ends. For a holder
// whose reason went away without it, e.g. the game itself switched the player while the save waited.
VH_API void dropHeldSaves(uint32_t bits);
// 1 while the free-roam autosave is queued or being written (it reads the player some frames after it is queued),
// 0 when it is not, -1 when ViceHook can't tell (its engine pattern autosave_job was not found).
// The three: since ViceHook 0.9.1 (GetProcAddress for older ones).
VH_API int autosaveRunning();
// WATCHER is called after each call a game script makes to native ID, on the game thread that made it, with the
// arguments as passed (ARGS, ARGC cells) and the result cells (RET; null for a native that returns nothing). A pointer
// argument still points at the game's buffer, filled by then: this is how a plugin reads what a native gave a game
// script. Calls by ViceHook and plugins are not shown. The game runs its scripts on several worker threads, so a
// watcher can run on several threads at once, while the plugin's own script runs: guard what it shares with them
// (an atomic, or a lock held only for a copy). It must return at once: no natives (refused there, nothing happens),
// no waiting, no locks a script fiber holds for long. It must not write through ARGS, RET or the pointers in them. A
// watcher that faults is dropped (logged). Up to four watchers per native; the same one twice is one. FALSE when
// the native is unknown, is PLAYER_PED_ID (ViceHook's own hook), or can't be hooked. A reload forgets every watcher:
// register again from ScriptMain. Script thread only (from a script fiber). Newer than ViceHook 0.9.1: look it up with
// GetProcAddress.
typedef void (*NativeWatcher)(uint64_t id, const uint64_t* args, int argc, const uint64_t* ret);
VH_API BOOL nativeWatch(uint64_t id, NativeWatcher watcher);

// ---- Misc -----------------------------------------------------------------
// The game executable's PE timestamp (1794606036 = Xbox Series 1.0.2.1).
VH_API uint32_t getGameVersion();
// Since ViceHook 0.9.1 (GetProcAddress for older ones): the build's name ("Xbox Series 1.0.2.1"), "" for a build
// ViceHook does not know (UTF-8 into OUT, cut to CAP bytes; returns the whole length); and whether ViceHook knows
// this build's story programs (the flow commands, story cash).
VH_API int getGameBuildName(char* out, int cap);
VH_API bool gameStoryKnown();
// ViceHook's own version, 0xMMmmpp.
VH_API uint32_t getHookVersion();
// Writes a line to ViceHook.log.
VH_API void logLine(const char* utf8);
// Address of the mapped game image (for advanced plugins).
VH_API void* getGameBase();
// For a bug report, since ViceHook 0.7.0: the natives bound in this game; the layer ("larp (larp.exe; game image
// larp-image-....dll)"); ViceHook.log's full path. The texts are UTF-8 into OUT, cut to CAP bytes; they return the
// whole length.
VH_API int getNativeCount();
VH_API int getLayerName(char* out, int cap);
VH_API int getLogPath(char* out, int cap);
// Since ViceHook 0.7.0: which engine functions and globals found by byte pattern (pin, unpin, script_call, newobj,
// the GC heap globals, since 0.9.1 the autosave job) resolved in this game: "7 of 7 engine patterns resolved", or
// "...; not found: NAME, ...". UTF-8 into OUT, cut to CAP bytes; returns the whole length.
VH_API int getPatterns(char* out, int cap);

// Plugins, since ViceHook 0.9.0 (look them up with GetProcAddress to also run under older ones).
// Reloads every plugin, as Insert does: at the end of this tick, after the scripts ran. Any thread. The plugin that
// asks is reloaded too: its script ends (its fiber is deleted) and its DllMain gets DLL_PROCESS_DETACH. Call it on a
// user's request, never from DllMain or every time a script starts: that would reload every plugin over and over.
// A request made while a reload is loading the plugins is dropped.
VH_API void pluginsReload();
// HANDLER runs once, just before a reload (Insert, the console's `reload`, pluginsReload) unloads the plugin MODULE:
// on the script thread, before the plugin's script is ended and its DLL_PROCESS_DETACH, so it can put the game back
// as it found it (delete what it spawned, switch off what it switched on). Natives and the script-thread exports work
// in it. It runs inside the game's frame, between two scriptWait calls of the plugin's own script: it must return
// within a few milliseconds and can't wait. scriptWait returns at once in it, so the exports that wait (the spawn
// functions, giveWeapon) are refused there (FALSE), and it must not wait on a lock or a thread either. A handler that
// faults is logged and the reload goes on. Several handlers run in the order registered; a null one is ignored. Not run when
// the game exits (ViceHook unloads nothing then), nor for a module ViceHook did not load itself. Register from
// DllMain or any thread. Newer than ViceHook 0.9.1: look it up with GetProcAddress.
VH_API void unloadHandlerRegister(HMODULE module, void (*handler)());
// The .asi files of the last load, in the order they were tried, loaded or not.
VH_API int getPluginCount();
// Plugin INDEX: its file name ("ViceMenu.asi", UTF-8) into NAME, cut to CAP bytes; ERROR gets 0 when it loaded, else
// the Windows error LoadLibrary gave. Returns the name's whole length, or -1 for an INDEX past the end. Any thread.
VH_API int getPluginInfo(int index, char* name, int cap, uint32_t* error);

// Since ViceHook 0.9.1 (GetProcAddress for older ones): this build, such as "0.9.1 release 1a2b3c4": the version,
// "release" when tools/release.ps1 built it ("dev" for any other build) and the commit it was built from (with
// "-dirty" when it had changes not committed). UTF-8 into OUT, cut to CAP bytes; returns the whole length. Any thread.
// "release" only says how it was built: the release page's SHA-256, not this text, proves a file official.
VH_API int getHookBuild(char* out, int cap);

// ViceHook's own keys: VH_KEY_CONSOLE (` unless changed) opens the console, VH_KEY_RELOAD (Insert unless changed)
// reloads every plugin. Their presses never reach keyboardHandler. getHookKey: the key's virtual-key code, 0 for none,
// -1 for an unknown `which`. setHookKey: vk 0 takes the key away; saved in ViceHook.ini beside ViceHook.dll ([keys]
// console_key, reload_key), so it holds from the next start's first frame too. FALSE for a mouse or pad button, or the
// other one's key. requestPluginReload: the plugins reload after this frame's scripts (the calling plugin too), as
// pluginsReload does. getHookKey and requestPluginReload: any thread; setHookKey: script thread (a script fiber or a
// keyboard handler). Since ViceHook 0.9.1 (GetProcAddress for older ones), as in Kerosene's ViceHook build.
#define VH_KEY_CONSOLE 0
#define VH_KEY_RELOAD 1
#define VH_KEY_COUNT 2
VH_API int getHookKey(int which);
VH_API BOOL setHookKey(int which, int vk);
VH_API void requestPluginReload();
// Timings in ViceHook.log every 10 s: the game thread's share (keys and pads, plugins, the end of the frame), as
// ViceHook.ini [debug] perf_log=1 does from the start. For a plugin's own performance switch. Any thread. Since
// ViceHook 0.9.1 (GetProcAddress for older ones).
VH_API void setPerfLog(BOOL on);
// TRUE while the game is in front (a window of its process is the foreground window): keys and pad buttons reach
// keyboardHandler only then. Any thread. Since ViceHook 0.9.1 (GetProcAddress for older ones). Kerosene's ViceHook
// build also says TRUE while the game is in plain view behind another program; that comes with its overlay changes.
VH_API BOOL gameInView();

// ---- Exported by a plugin -------------------------------------------------
// extern "C" __declspec(dllexport) void ViceHookOnLoad();
// Optional. ViceHook calls it once per load, right after it loads the plugin, outside the loader lock: for work the
// plugin's DllMain must not do, such as starting a process. On the first load it runs on ViceHook's start thread, and
// the plugin's script may already be running, on another thread. On a reload (the reload key, the console's `reload`,
// pluginsReload or requestPluginReload) it runs on the script thread at the end of a frame, which waits for it: return
// quickly. No natives in it: they are refused on either thread. A fault in it is caught and logged. Not called for an
// .asi that ViceHook didn't load itself (one the layer or an ASI loader loaded). Since ViceHook 0.9.1, which calls it
// by the name and at the point Leonida Undead's ViceHook build does; older builds never call it.
