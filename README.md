# WinMM SDL Wrapper

A drop-in `winmm.dll` that gives old games modern controller support. It answers the legacy Windows multimedia joystick API (`joyGetPosEx` and friends) using an [SDL3](https://libsdl.org) gamepad, so Xbox, PlayStation, Switch and most other controllers work without the game knowing about them.

Everything else in `winmm.dll` (audio, MIDI, MCI, timers, `mmio`) is forwarded straight to the real system DLL, so the game behaves exactly as before.

Tested in Resident Evil 1 and 2 (Steam/GOG) and Final Fantasy VII (2013).

## Features

- Any SDL3-supported controller, with hotplug support
- Fully remappable axes and buttons through an ini file
- D-pad as POV hat, as buttons, or as an analog stick override
- Adjustable stick deadzone and trigger-as-button threshold
- Optional hiding of real winmm joysticks so only the SDL pad is seen
- Optional extra controller mappings via `gamecontrollerdb.txt`
- Optional log file for debugging

Not supported: force feedback / rumble (winmm has no API for it).

## Installation

1. Find the game folder.
2. Copy these files into it:
   - `winmm.dll` (this project)
   - `SDL3.dll` (32-bit build, unless you built with `STATIC_SDL=ON`)
   - `winmm_sdl.ini`
3. Start the game and pick the joystick in its controller settings.

To uninstall, delete `winmm.dll`, `SDL3.dll` and `winmm_sdl.ini` from the game folder.

> Use the same bitness as the game. Resident Evil is 32-bit, so use the x86 build of both `winmm.dll` and `SDL3.dll`.

## Configuration

Edit `winmm_sdl.ini` next to the DLL. Every key is optional and the shipped file lists the defaults.

| Section | Key | Description |
|---|---|---|
| `[General]` | `Log` | `1` writes `winmm_proxy.log` next to the DLL |
| | `HideRealPads` | `1` reports real winmm joysticks as unplugged so only the SDL pad is seen |
| | `AlwaysPresent` | `1` reports the pad even when none is connected (neutral input until one appears) |
| | `PadIndex` | Which SDL gamepad to use (0 = first) |
| | `JoystickID` | Which winmm joystick ID (0-15) the SDL pad answers on |
| | `ProductName`, `VendorID`, `ProductID` | Identity the game sees in `joyGetDevCaps` |
| `[Input]` | `StickDeadzone` | Stick deadzone in percent (0-90) |
| | `TriggerThreshold` | Pull needed for a trigger to count as a button (percent) |
| | `DPadAsPOV` | `1` reports the d-pad as the POV hat |
| | `DPadAsStick` | `None`, `Left` or `Right`: d-pad overrides that stick with full deflection |
| `[Axes]` | `Axis0`..`Axis5` | Source for winmm axes X, Y, Z, R, U, V |
| | `Invert0`..`Invert5` | Flip an axis |
| `[Buttons]` | `Button0`..`Button31` | Source for each game button (shown to the game as 1..N) |
| | `ButtonCount` | `0` = automatic, otherwise forced |

**Axis sources:** `LeftX LeftY RightX RightY LeftTrigger RightTrigger Triggers None`
**Button sources:** `A B X Y Back Start Guide LeftStick RightStick LeftShoulder RightShoulder DPadUp DPadDown DPadLeft DPadRight Misc1 Touchpad LeftTrigger RightTrigger None`

`A/B/X/Y` follow Xbox positions (A = bottom face button). On PlayStation pads that is Cross, Circle, Square, Triangle.

### Extra controller mappings

If the log says your controller has no mapping, drop a `gamecontrollerdb.txt` (from [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB)) next to the DLL.

## Building

Requirements: MSVC (Visual Studio 2019+), CMake 3.16+, and the SDL3 development package matching the game's architecture.

```
cmake -G "Visual Studio 17 2022" -A Win32 -DCMAKE_PREFIX_PATH=<path-to-SDL3-x86> -B build
cmake --build build --config Release
```

Options:

- `-DSTATIC_SDL=ON` links SDL3 statically (no `SDL3.dll` needed; the SDL3 library must be built with `/MT`)

The project uses the static CRT, so no Visual C++ redistributable is needed.

MinGW is **not** supported: the forwarding of the non-joystick winmm exports relies on MSVC linker pragmas, and without them the game will fail to start.

## Running under Wine / Proton

Force Wine to use the DLL in the game folder instead of its built-in one:

```
WINEDLLOVERRIDES="winmm=n,b" wine ResidentEvil.exe
```

For Steam, use `WINEDLLOVERRIDES="winmm=n,b" %command%` as the launch option. If controllers show up twice, keep `HideRealPads=1`.

## Troubleshooting

- **Game ignores the controller:** set `Log=1`, start the game, and read `winmm_proxy.log`. It lists the joysticks SDL sees and the flags the game passes to `joyGetPosEx`.
- **"no mapping for this GUID":** add a mapping line to `gamecontrollerdb.txt`.
- **Wrong buttons or axes:** change `[Buttons]` and `[Axes]` in the ini.
- **Game won't start:** make sure `winmm.dll` and `SDL3.dll` are both 32-bit and sit next to the exe.

## How it works

The proxy loads in place of the system `winmm.dll` because it sits next to the game exe. The joystick functions are implemented in `winmm_sdl3.cpp`; roughly 200 other winmm exports are linker forwarders to `C:\Windows\System32\winmm.dll`. SDL is initialized lazily on the first joystick call, and state is polled directly with no event pump.

## Credits

Built on [SDL3](https://libsdl.org/) (zlib license).
