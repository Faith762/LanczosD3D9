# Build GameScaler DX9 x86 using GitHub Actions

This workflow asks a GitHub-hosted Windows runner with Visual Studio to compile the project as **Win32 / x86**. You do not need to install Visual Studio or CMake on your own PC just to produce the build artifact.

## A. Put the project files in the repository

1. Open your new GitHub repository.
2. Choose **Add file -> Upload files**.
3. Extract `GameScaler_DX9_x86_Source.zip` on your PC first.
4. Open the extracted `GameScaler_DX9_x86` folder.
5. Upload the *contents* of that folder to the repository root. The repository root must contain `CMakeLists.txt`, `README.md`, `src/`, `ahk/`, `docs/`, and `.github/`.
6. Make sure this file exists in the repository at exactly:

   `.github/workflows/build-dx9-x86.yml`

   GitHub may hide dot-folders in some file pickers. If `.github` did not upload, create the workflow separately using **Add file -> Create new file**, enter `.github/workflows/build-dx9-x86.yml` as the filename, paste in the workflow from this project, and commit it.
7. Enter a commit message such as `Add GameScaler DX9 x86 source and build workflow`, then click **Commit changes**.

Do not upload only the ZIP as a single file. GitHub Actions needs the extracted project files and their directory structure.

## B. Run the build

1. In the repository, click the **Actions** tab.
2. Select **Build GameScaler DX9 x86** in the workflow list on the left.
3. If this is the first workflow run, click **I understand my workflows, go ahead and enable them** if GitHub displays that prompt.
4. If the workflow did not run automatically after your commit, click **Run workflow**, select your branch (normally `main`), and click the green **Run workflow** button.
5. Click the new run at the top of the list.
6. Wait for the job `Build 32-bit Direct3D 9 proxy` to finish. A green check means the compile and output-file check passed. A red X means it failed; click the job and expand the first red step to read the compiler error.

The workflow is also configured to run automatically after future commits that change `CMakeLists.txt`, anything under `src/`, or the workflow itself.

## C. Download the DLL

1. Open the successful workflow run.
2. Scroll down to **Artifacts** at the bottom of the run summary.
3. Download `GameScaler-DX9-x86-d3d9`.
4. Extract the downloaded artifact ZIP. It contains `d3d9.dll`.
5. Copy that file to your AHK folder and rename the master copy to:

   `E:\Other Stuff\AutoHotKey\d3d9_x86.dll`

The AHK installer expects that exact master filename.

## D. Use it with AV1.ahk

Follow `ahk/Av1_Insert_Integration.txt` and `README.md` to install the proxy beside a **32-bit native Direct3D 9** game's EXE. The game must be fully closed before installation and relaunched afterwards, because Windows loads the proxy when the game starts.

Do not install this x86 prototype into a 64-bit game, a DXVK game, a native Vulkan game, or a D3D10/11/12 game. Do not overwrite an existing `d3d9.dll` belonging to DXVK or another wrapper.

## Important build/test distinction

A green GitHub Actions check proves that MSVC compiled and linked the x86 DLL. It does **not** prove that the DLL works with every D3D9 game or graphics driver. Test first with an offline, windowed, native-D3D9 game. Check `gamescaler_dx9.log` next to the game executable and share that log if the game fails to initialize or scaling does not appear.
