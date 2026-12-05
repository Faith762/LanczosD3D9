# Fix for the GitHub Actions C2400 errors at d3d9_proxy.cpp lines 1011-1018

The failure reported by MSVC was caused by the `GS_FORWARD_STUB` macro expanding a multi-instruction `__asm { ... }` block. MSVC treats a macro expansion as one logical line and requires `__asm` before each instruction inside an inline-assembly macro. The project now avoids that fragile pattern completely: the uncommon D3D9 exports use ordinary, explicitly typed `WINAPI` forwarding wrappers instead.

The patch also corrects the x86 stdcall stack-size decorations in `src/d3d9_proxy.def` for the wrapped functions and guards the two preprocessor definitions so they do not produce duplicate-definition warnings when CMake already supplies them.

## Files changed

- `src/d3d9_proxy.cpp`
- `src/d3d9_proxy.def`
- `.github/workflows/build-dx9-x86.yml` (updates checkout and artifact actions to Node 24 compatible major versions)

## Apply to GitHub through the browser

1. Open your repository and select the `src` folder.
2. Open `d3d9_proxy.cpp`.
3. Click the pencil (Edit this file) button.
4. Open the replacement `d3d9_proxy.cpp` from this project ZIP in Notepad, copy all text, and replace all text in GitHub's editor.
5. Click **Commit changes**.
6. Repeat for `src/d3d9_proxy.def` using the replacement `.def` file.
7. To remove the Node.js 20 warning, open `.github/workflows/build-dx9-x86.yml`, edit it, and replace it with the updated workflow from this project ZIP.
8. Commit each edit, then open Actions and run **Build GameScaler DX9 x86** again.

A successful compile is not proof of game compatibility. Test the resulting proxy with an offline native-D3D9 test game first. Do not overwrite another wrapper's existing `d3d9.dll` (including DXVK).
