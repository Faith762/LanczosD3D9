# GameScaler DX9 x86 — Lanczos3 prototype

This is the **first native-D3D9, 32-bit milestone**. It is a proxy DLL named `d3d9.dll`, controlled by AutoHotkey v2 through `gamescaler.ini`.

It is deliberately not presented as a universal scaler yet. It has not been compiled or run against a Windows game in this environment; the supplied environment has no MSVC/Windows SDK toolchain. Build it on Windows and test with an offline native-D3D9 game before installing broadly.

## What the prototype implements

- x86-only `d3d9.dll` proxy.
- Loads the real system `d3d9.dll` by absolute path from the Windows system directory.
- Forwards the common D3D9 entry points and performance/debug exports listed in `src/d3d9_proxy.def`.
- Hooks `Direct3DCreate9`, `Direct3DCreate9Ex`, `IDirect3D9::CreateDevice`, `IDirect3D9Ex::CreateDeviceEx`, `IDirect3DDevice9::Present`, `IDirect3DSwapChain9::Present`, and `IDirect3DDevice9::Reset`.
- When enabled, copies the game's backbuffer GPU-to-GPU into a render-target texture with `StretchRect`.
- Creates a windowed additional swap chain for the game's current client size.
- Runs the embedded Lanczos3 pixel shader (6 x 6 taps = 36 source samples per output pixel) and presents the filtered result after the game's normal present.
- Uses the uploaded Lanczos shader's anti-ringing idea, with an `AntiRinging` strength setting from 0 to 100 (default 65).
- Reads `gamescaler.ini` every 350 ms. It only turns on when `Enabled=1`, `GamePid` matches the current process, and the AHK `OwnerPid` is still alive.
- Releases the additional swap chain and default-pool texture on `Reset` or when AHK disables scaling.
- Writes diagnostics to `gamescaler_dx9.log` beside the proxy DLL.

## Current limitations — read before testing

1. **Native D3D9, x86 only.** It does not implement DX10/11/12, native Vulkan, DXVK, or 64-bit support.
2. **Windowed/borderless D3D9 only.** The source swap chain must report `Windowed=TRUE`. If it is still exclusive fullscreen, the proxy logs that it skipped scaling. Changing `WS_POPUP`/window styles from AHK does not convert the D3D9 device's fullscreen presentation parameters. A game must switch its own D3D9 device to a windowed swap chain (typically via its supported fullscreen toggle/settings) before this prototype can create the output chain.
3. **Additional-chain support is driver/game dependent.** Some games/drivers may reject an additional swap chain targeting the same game window. The log records the failing HRESULT.
4. **D3D9Ex is only partially covered.** `Direct3DCreate9Ex`/`CreateDeviceEx` are hooked, but a game that exclusively uses `IDirect3DDevice9Ex::PresentEx` may bypass the base `Present` hook. Treat D3D9Ex games as unverified.
5. **Proxy export table is not a byte-for-byte clone of every Windows version.** It forwards the common named exports. Games importing private/ordinal-only exports may fail to load. This is a prototype, not yet a general-purpose replacement for Microsoft's `d3d9.dll`.
6. **No anticheat guarantees.** Do not install this in protected online games or games whose rules prohibit graphics hooks. Test offline/single-player first.
7. **No compiled DLL is included.** The DLL must be built using MSVC on Windows.

## Build requirements

- Windows 10 or 11.
- Visual Studio 2022 with **Desktop development with C++**.
- A Windows 10/11 SDK selected in the Visual Studio Installer.
- CMake (included as a VS component or installed separately).

No Magpie, ReShade, Lossless Scaling, DirectX June 2010 SDK, D3DX, or separate third-party runtime is used. The project uses the Windows SDK's `d3d9.h` and `d3dcompiler.h` and links `d3dcompiler.lib` to compile the shader at runtime.


## Build on GitHub (no local Visual Studio required)

This repository includes `.github/workflows/build-dx9-x86.yml`. Upload the **extracted contents** of this project to the root of your GitHub repository, including the `.github` folder. Commit the files, open the repository's **Actions** tab, and select **Build GameScaler DX9 x86**. The workflow configures CMake with `-A Win32`, builds Release, verifies `build/Release/d3d9.dll`, and uploads it as the `GameScaler-DX9-x86-d3d9` artifact. Open a successful workflow run and download that artifact from the Artifacts section.

For click-by-click instructions, see [`docs/GITHUB_BUILD_STEPS.md`](docs/GITHUB_BUILD_STEPS.md). A successful build only proves compilation/linking; it does not prove compatibility with every game.

## Build the 32-bit DLL

Open **Developer PowerShell for VS 2022** or **x86 Native Tools Command Prompt for VS 2022**.

Change to the folder containing this `CMakeLists.txt`, then run:

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

Expected output:

```text
build\Release\d3d9.dll
```

CMake has an x86 pointer-size guard. If you configure with `-A x64`, the project intentionally fails rather than producing the wrong bitness.

## Put the master DLL beside AV1.ahk

Assuming your AHK folder is `E:\Other Stuff\AutoHotKey`:

```powershell
Copy-Item .\build\Release\d3d9.dll 'E:\Other Stuff\AutoHotKey\d3d9_x86.dll' -Force
```

Keep the master file named `d3d9_x86.dll` in that AHK folder. The controller copies it to a selected game's folder as `d3d9.dll`.

## Integrate with Av1.ahk

1. Copy `ahk\GameScaler_AHK_Library.ahk` into `E:\Other Stuff\AutoHotKey` beside `Av1.ahk`.
2. Add this include near the top of `Av1.ahk`:

   ```ahk
   #Include "E:\Other Stuff\AutoHotKey\GameScaler_AHK_Library.ahk"
   ```

3. Replace the existing hotkey:

   ```ahk
   Insert::ToggleBorderless()
   ```

   with:

   ```ahk
   Insert::ToggleBorderlessAndScaler()
   ```

4. Add these two installation hotkeys near your other hotkeys:

   ```ahk
   ^!F8::GS_InstallForActiveGame()
   ^!F9::GS_UninstallForActiveGame()
   ```

5. Keep the existing `ToggleBorderless`, `BorderlessState`, and `ShowStatusMsg` functions. The include calls those functions; it does not replace your recorder.

The include also registers a one-second process monitor and an `OnExit` callback. If the game exits or the AHK script exits normally, it writes `Enabled=0`. The DLL independently checks `OwnerPid` so a stale `Enabled=1` value is ignored after AHK crashes or exits.

## Install and test one game

1. Choose a **32-bit native-D3D9** offline game. Do not select DXVK, Vulkan, or a 64-bit game for this x86 build.
2. Start the game, focus its main window, and press **Ctrl+Alt+F8**. The AHK helper verifies the process is 32-bit and copies the DLL beside the game EXE.
3. Close the game completely and launch it again. A proxy DLL must be present before the process loads D3D9.
4. Set the game to a lower windowed resolution (for example 1280x720), then make its client window larger (for example 1920x1080) with your normal borderless workflow.
5. Press **Insert**. The existing borderless toggle runs first; then the AHK helper writes `Enabled=1`, the current game PID, and the AHK owner PID to `gamescaler.ini` in the game folder.
6. Check `gamescaler_dx9.log` in the game folder. Look for `Output swap chain ready` followed by successful presents. A failure message includes the HRESULT.
7. Press **Insert** again to disable scaling and restore the window. Press **Ctrl+Alt+F9** after closing the game to remove the proxy.

## Configuration

The AHK library writes this file beside the game EXE:

```ini
[GameScaler]
GamePid=1234
OwnerPid=5678
AntiRinging=65
Enabled=1
```

Do not set `Enabled=1` manually without valid PIDs. The DLL intentionally requires both process identities to avoid leaving the effect active for a later game launch.

## Expected initial test result

The first successful test should show that the proxy is loaded, the game is detected as a windowed D3D9 swap chain, the output-sized additional swap chain can be created, and the Lanczos3 shader can draw/present. If the output chain cannot be created or the game crashes, uninstall the proxy with the game closed and send `gamescaler_dx9.log` plus the game's EXE name and whether it uses native D3D9 or DXVK.
