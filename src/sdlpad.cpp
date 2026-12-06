// sdlpad.cpp -- see sdlpad.h
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "sdlpad.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace {

// ---- shared between worker and hooks (guarded by g_cs) ----------------------
SdlPadSettings   g_set;
std::string      g_dir;
CRITICAL_SECTION g_cs;
PadRaw           g_snap{};                 // latest published state
struct Cmd { bool pending = false; uint16_t lo = 0, hi = 0; uint32_t ms = 0; } g_cmd;

HANDLE         g_ready  = nullptr;         // set after the first device scan
HANDLE         g_thread = nullptr;
volatile LONG  g_state  = 0;               // 0 = not started, 1 = starting, 2 = running
volatile LONG  g_quit   = 0;

// ---- worker-only state (no lock needed) --------------------------------------
SDL_Gamepad* g_gp = nullptr;
bool         g_hasRumble = false;
DWORD        g_lastScan = 0;
int          g_lastJoyCount = -1;

struct Rum {
    bool active = false, infinite = false, fresh = true;
    uint16_t lo = 0, hi = 0;
    DWORD end = 0, armed = 0;
} g_rum;

void L(const char* fmt, ...) {
    if (!g_set.log) return;
    char buf[1024];
    va_list a; va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    g_set.log(buf);
}

// gamecontrollerdb.txt from the proxy folder, the exe folder and the cwd.
std::vector<std::string> FindMappingDBs() {
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (char* s = strrchr(exe, '\\')) s[1] = 0;

    char cwd[MAX_PATH] = {};
    GetCurrentDirectoryA(MAX_PATH, cwd);
    size_t n = strlen(cwd);
    if (n && cwd[n - 1] != '\\' && n + 1 < MAX_PATH) { cwd[n] = '\\'; cwd[n + 1] = 0; }

    const char* dirs[3] = { g_dir.c_str(), exe, cwd };
    std::vector<std::string> found;
    for (const char* d : dirs) {
        if (!d[0]) continue;
        std::string path = std::string(d) + "gamecontrollerdb.txt";
        if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        bool dup = false;
        for (auto& f : found) if (_stricmp(f.c_str(), path.c_str()) == 0) dup = true;
        if (!dup) found.push_back(path);
    }
    return found;
}

void Publish(const PadRaw& p) {
    EnterCriticalSection(&g_cs);
    g_snap = p;
    LeaveCriticalSection(&g_cs);
}

PadRaw ReadPad() {
    PadRaw p{};
    if (!g_gp) return p;
    p.connected = true;
    p.hasRumble = g_hasRumble;
    for (int i = 0; i < 6; i++) p.ax[i] = SDL_GetGamepadAxis(g_gp, (SDL_GamepadAxis)i);
    int nb = std::min<int>(SDL_GAMEPAD_BUTTON_COUNT, 32);
    for (int b = 0; b < nb; b++)
        if (SDL_GetGamepadButton(g_gp, (SDL_GamepadButton)b)) p.btn |= 1u << b;
    return p;
}

bool Differs(const PadRaw& a, const PadRaw& b) {
    return a.connected != b.connected || a.btn != b.btn || memcmp(a.ax, b.ax, sizeof a.ax) != 0;
}

void CloseGamepad() {
    if (!g_gp) return;
    SDL_CloseGamepad(g_gp);
    g_gp = nullptr;
    g_hasRumble = false;
    g_rum = Rum();
}

// Disconnect check every tick; open attempts at most twice a second (or when forced).
void Scan(bool force) {
    if (g_gp && !SDL_GamepadConnected(g_gp)) {
        L("gamepad disconnected");
        CloseGamepad();
    }
    if (g_gp) return;

    DWORD now = GetTickCount();
    if (!force && g_lastScan && now - g_lastScan < 500) return;
    g_lastScan = now;

    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    if (ids && n > 0) {
        g_gp = SDL_OpenGamepad(ids[g_set.padIndex < n ? g_set.padIndex : 0]);
        if (g_gp) {
            g_hasRumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(g_gp),
                                                 SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
            char* mapping = SDL_GetGamepadMapping(g_gp);
            L("gamepad opened: %s (rumble=%d)\n  mapping: %s", SDL_GetGamepadName(g_gp),
              g_hasRumble ? 1 : 0, mapping ? mapping : "(none)");
            SDL_free(mapping);
        } else {
            L("SDL_OpenGamepad failed: %s", SDL_GetError());
        }
    }
    SDL_free(ids);

    if (!g_gp) {
        // Joysticks SDL sees but has no gamepad mapping for: log the GUID.
        int jn = 0;
        SDL_JoystickID* js = SDL_GetJoysticks(&jn);
        if (!js) jn = 0;
        if (jn != g_lastJoyCount) {
            g_lastJoyCount = jn;
            for (int i = 0; i < jn; i++) {
                char guid[64];
                SDL_GUIDToString(SDL_GetJoystickGUIDForID(js[i]), guid, sizeof guid);
                const char* nm = SDL_GetJoystickNameForID(js[i]);
                L("joystick present but not a mapped gamepad: \"%s\" GUID=%s\n"
                  "  -> add a mapping for this GUID to gamecontrollerdb.txt", nm ? nm : "?", guid);
            }
        }
        SDL_free(js);
    }
}

void Arm(DWORD now) {
    uint32_t dur = 1000;   // finite slices; re-armed below so a lost process can't leave the motor running
    if (!g_rum.infinite) dur = std::min<uint32_t>(dur, (uint32_t)(g_rum.end - now));
    if (!dur) dur = 1;
    SDL_RumbleGamepad(g_gp, g_rum.lo, g_rum.hi, dur);
    g_rum.armed = now;
    g_rum.fresh = false;
}

void ApplyRumble() {
    Cmd c;
    EnterCriticalSection(&g_cs);
    c = g_cmd;
    g_cmd.pending = false;
    LeaveCriticalSection(&g_cs);

    DWORD now = GetTickCount();
    if (c.pending) {
        if (!c.lo && !c.hi) {
            if (g_gp) SDL_RumbleGamepad(g_gp, 0, 0, 0);
            g_rum = Rum();
        } else {
            g_rum = Rum();
            g_rum.active = true;
            g_rum.infinite = (c.ms == 0xFFFFFFFFu);
            g_rum.lo = c.lo; g_rum.hi = c.hi;
            g_rum.end = now + (g_rum.infinite ? 0 : c.ms);
        }
    }
    if (!g_rum.active) return;
    if (!g_gp) { g_rum = Rum(); return; }
    if (!g_rum.infinite && (LONG)(g_rum.end - now) <= 0) {
        SDL_RumbleGamepad(g_gp, 0, 0, 0);
        g_rum = Rum();
        return;
    }
    if (g_rum.fresh || now - g_rum.armed >= 500) Arm(now);
}

DWORD WINAPI WorkerMain(void*) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    // First DB goes in as a hint so pads that are already connected are mapped
    // during SDL's first scan; the rest are layered on afterwards.
    std::vector<std::string> dbs = FindMappingDBs();
    if (!dbs.empty()) {
        SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG_FILE, dbs[0].c_str());
        L("gamecontrollerdb: using %s", dbs[0].c_str());
    } else {
        L("gamecontrollerdb: no gamecontrollerdb.txt found (looked in proxy dir, exe dir, cwd)");
    }

    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        L("SDL_Init failed: %s", SDL_GetError());
        Publish(PadRaw{});
        SetEvent(g_ready);
        return 1;
    }
    int v = SDL_GetVersion();
    L("SDL %d.%d.%d initialised (worker thread)", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v),
      SDL_VERSIONNUM_MICRO(v));
    for (size_t i = 1; i < dbs.size(); i++) {
        int c = SDL_AddGamepadMappingsFromFile(dbs[i].c_str());
        if (c < 0) L("gamecontrollerdb: failed to load %s: %s", dbs[i].c_str(), SDL_GetError());
        else       L("gamecontrollerdb: added %d mappings from %s", c, dbs[i].c_str());
    }

    // We poll state ourselves; keep SDL's event queue from filling up.
    SDL_SetGamepadEventsEnabled(false);
    SDL_SetJoystickEventsEnabled(false);

    // Device detection can finish asynchronously; give it a moment, here, not in a hook.
    SDL_UpdateGamepads();
    Scan(true);
    for (int i = 0; i < 15 && !g_gp; i++) { Sleep(20); SDL_UpdateGamepads(); Scan(true); }
    PadRaw prev = ReadPad();
    Publish(prev);
    SetEvent(g_ready);

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_ALL_ACCESS);
    const LONGLONG due = -(LONGLONG)std::max(1, g_set.pollMs) * 10000;   // 100 ns units, relative

    while (!g_quit) {
        SDL_UpdateGamepads();
        Scan(false);
        PadRaw cur = ReadPad();
        Publish(cur);
        if (g_set.sink && Differs(prev, cur)) g_set.sink(prev, cur, GetTickCount());
        prev = cur;
        ApplyRumble();

        LARGE_INTEGER li; li.QuadPart = due;
        if (timer && SetWaitableTimer(timer, &li, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, 50);
        else
            Sleep(1);   // ~15 ms on older Windows without high-resolution timers
    }

    if (g_gp) SDL_RumbleGamepad(g_gp, 0, 0, 0);
    CloseGamepad();
    SDL_Quit();
    return 0;
}

} // namespace

bool SdlPad_Start(const SdlPadSettings& s) {
    if (InterlockedCompareExchange(&g_state, 1, 0) != 0) return true;

    g_set = s;
    g_dir = s.dir ? s.dir : "";
    InitializeCriticalSection(&g_cs);
    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    InterlockedExchange(&g_state, 2);   // lock + event exist; Get/Rumble/WaitReady are now safe

    // The worker runs code in this DLL; never let FreeLibrary pull it out from under us.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                       (LPCWSTR)&WorkerMain, &self);

    g_thread = CreateThread(nullptr, 0, WorkerMain, nullptr, 0, nullptr);
    if (!g_thread) { SetEvent(g_ready); return false; }
    return true;
}

bool SdlPad_WaitReady(uint32_t ms) {
    if (g_state != 2) return false;
    return WaitForSingleObject(g_ready, ms) == WAIT_OBJECT_0;
}

PadRaw SdlPad_Get() {
    PadRaw p{};
    if (g_state != 2) return p;
    EnterCriticalSection(&g_cs);
    p = g_snap;
    LeaveCriticalSection(&g_cs);
    return p;
}

void SdlPad_Rumble(uint16_t lo, uint16_t hi, uint32_t ms) {
    if (g_state != 2) return;
    EnterCriticalSection(&g_cs);
    g_cmd.pending = true; g_cmd.lo = lo; g_cmd.hi = hi; g_cmd.ms = ms;
    LeaveCriticalSection(&g_cs);
}

void SdlPad_Shutdown() { InterlockedExchange(&g_quit, 1); }
