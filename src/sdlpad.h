// sdlpad.h -- shared SDL3 gamepad worker thread for the dinput / dinput8 / winmm proxies.
//
// One thread owns everything SDL: init, mapping DB, hot-plug, polling, rumble.
// Hooks never call SDL. They read a snapshot (SdlPad_Get) and queue rumble
// (SdlPad_Rumble). The snapshot is RAW (SDL axis/button values); each DLL
// applies its own ini mapping on top, so one module serves all three proxies.
#pragma once
#include <cstdint>

struct PadRaw {
    int16_t  ax[6];       // indexed by SDL_GamepadAxis: LEFTX, LEFTY, RIGHTX, RIGHTY, LEFT_TRIGGER, RIGHT_TRIGGER
    uint32_t btn;         // bit N = SDL_GamepadButton N is down
    bool     connected;   // a gamepad is open
    bool     hasRumble;   // the open gamepad can rumble
};

// Called on the worker thread whenever the raw state changes (axes, buttons or
// connection). Must be quick and must not call SDL or block on game locks.
typedef void (*PadSink)(const PadRaw& prev, const PadRaw& cur, uint32_t tickMs);

struct SdlPadSettings {
    int         padIndex = 0;          // which SDL gamepad to open
    int         pollMs   = 2;          // worker poll period
    const char* dir      = "";         // proxy folder, trailing '\\' (copied)
    void      (*log)(const char* line) = nullptr;   // optional, may be called from the worker
    PadSink     sink     = nullptr;    // optional
};

// Idempotent. Creates the worker thread (safe to call outside DllMain; do not
// call it from DllMain). Pins the DLL so the thread can never outlive it.
bool SdlPad_Start(const SdlPadSettings& s);

// Waits for the worker's first device scan. Use in enumeration / capability
// hooks only, never in per-frame state reads. Returns false on timeout.
bool SdlPad_WaitReady(uint32_t ms);

// Latest snapshot. Cheap; never touches SDL.
PadRaw SdlPad_Get();

// Queue a rumble command (last one wins; SDL has a single rumble slot).
// lo=hi=0 stops. ms==0xFFFFFFFF means "until stopped": the worker re-arms it.
void SdlPad_Rumble(uint16_t lo, uint16_t hi, uint32_t ms);

// Asks the worker to exit. Never joins (safe under the loader lock).
void SdlPad_Shutdown();
