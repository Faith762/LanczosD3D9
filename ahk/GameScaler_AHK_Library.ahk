; GameScaler DX9 x86 controller library for AutoHotkey v2.
; Put d3d9_x86.dll next to the AV1 AHK script (the master copy).
; This library installs it beside a selected 32-bit native-D3D9 game EXE.
;
; Add to Av1.ahk:
;   #Include "E:\Other Stuff\AutoHotKey\GameScaler_AHK_Library.ahk"
; Replace:
;   Insert::ToggleBorderless()
; With:
;   Insert::ToggleBorderlessAndScaler()
; Add installer hotkeys:
;   ^!F8::GS_InstallForActiveGame()
;   ^!F9::GS_UninstallForActiveGame()
;
; This x86 build does NOT support DXVK, Vulkan, or 64-bit games.

global GS_DLL_SOURCE := A_ScriptDir "\d3d9_x86.dll"
global GS_LAST_TARGET_FILE := A_ScriptDir "\gamescaler_last_target.txt"
global GS_ACTIVE_TARGETS := Map() ; PID => game directory

SetTimer(GS_WatchTargets, 1000)
OnExit(GS_OnExit)

GS_InstallForActiveGame() {
    global GS_DLL_SOURCE
    target := GS_GetForegroundGame()
    if !IsObject(target) {
        MsgBox("Could not identify the foreground game process.", "GameScaler", "Icon!")
        return
    }

    if !FileExist(GS_DLL_SOURCE) {
        MsgBox("The x86 GameScaler DLL was not found:`n" GS_DLL_SOURCE
            . "`n`nBuild the project and copy its output here as d3d9_x86.dll.",
            "GameScaler", "IconX")
        return
    }

    if !GS_Is32BitProcess(target.pid) {
        MsgBox("This build is 32-bit only. The selected game is not a 32-bit process.",
            "GameScaler", "Icon!")
        return
    }

    targetDll := target.dir "\d3d9.dll"
    marker := target.dir "\gamescaler_dx9_x86.marker"

    if FileExist(targetDll) && !FileExist(marker) {
        MsgBox("Installation stopped to protect the existing file:`n" targetDll
            . "`n`nIt may belong to DXVK, ReShade, or another compatibility wrapper."
            . "`nThis installer will not overwrite it.", "GameScaler", "Icon!")
        return
    }

    try {
        FileCopy(GS_DLL_SOURCE, targetDll, true)
        FileDelete(marker)
        FileAppend("GameScaler DX9 x86 proxy installed`n", marker, "UTF-8")
        FileDelete(GS_LAST_TARGET_FILE)
        FileAppend(target.dir, GS_LAST_TARGET_FILE, "UTF-8")
        GS_WriteConfig(target.dir, false, target.pid)
    } catch as err {
        MsgBox("Install failed:`n" err.Message, "GameScaler", "IconX")
        return
    }

    MsgBox("DX9 x86 proxy installed beside:`n" target.exe
        . "`n`nClose and relaunch the game before testing."
        . "`nThen press Insert to enable borderless + Lanczos3.",
        "GameScaler", "Iconi")
}

GS_UninstallForActiveGame() {
    global GS_LAST_TARGET_FILE
    gameDir := ""

    ; Prefer the remembered install directory so uninstall still works after the game closes.
    if FileExist(GS_LAST_TARGET_FILE) {
        try gameDir := Trim(FileRead(GS_LAST_TARGET_FILE, "UTF-8"), "`r`n `t")
    }
    if (gameDir = "") {
        target := GS_GetForegroundGame()
        if IsObject(target)
            gameDir := target.dir
    }
    if (gameDir = "") {
        MsgBox("No previous GameScaler install directory is recorded.", "GameScaler", "Icon!")
        return
    }

    marker := gameDir "\gamescaler_dx9_x86.marker"
    targetDll := gameDir "\d3d9.dll"
    ini := gameDir "\gamescaler.ini"

    if !FileExist(marker) {
        MsgBox("No GameScaler x86 installation marker was found in:`n" gameDir
            . "`n`nNothing was removed.", "GameScaler", "Icon!")
        return
    }

    try {
        if FileExist(targetDll)
            FileDelete(targetDll)
        if FileExist(ini)
            FileDelete(ini)
        FileDelete(marker)
        if FileExist(GS_LAST_TARGET_FILE)
            FileDelete(GS_LAST_TARGET_FILE)
    } catch as err {
        MsgBox("Uninstall failed. Check file permissions:`n" err.Message,
            "GameScaler", "IconX")
        return
    }

    MsgBox("GameScaler proxy removed from:`n" gameDir, "GameScaler", "Iconi")
}


; Insert wrapper: calls the user's original borderless function first, then follows
; its BorderlessState map to enable/disable the per-game DLL.
ToggleBorderlessAndScaler() {
    global BorderlessState, GS_ACTIVE_TARGETS

    hwnd := DllCall("GetForegroundWindow", "Ptr")
    if hwnd
        hwnd := DllCall("GetAncestor", "Ptr", hwnd, "UInt", 2, "Ptr") ; GA_ROOT
    if !hwnd {
        ToggleBorderless()
        return
    }

    try pid := WinGetPID("ahk_id " hwnd)
    catch {
        ToggleBorderless()
        return
    }

    gamePath := GS_GetProcessPath(pid)
    if (gamePath = "") {
        ToggleBorderless()
        return
    }
    SplitPath(gamePath, , &gameDir)

    ToggleBorderless()

    isBorderless := BorderlessState.Has(hwnd)
    dllPath := gameDir "\d3d9.dll"
    marker := gameDir "\gamescaler_dx9_x86.marker"

    if !FileExist(marker) || !FileExist(dllPath) {
        ShowStatusMsg("Borderless toggled — install DX9 x86 proxy with Ctrl+Alt+F8", 2500, "FFCC00")
        return
    }

    if isBorderless {
        GS_WriteConfig(gameDir, true, pid)
        GS_ACTIVE_TARGETS[pid] := gameDir
        ShowStatusMsg("Borderless ON — Lanczos3 requested", 1800, "33FF66")
    } else {
        GS_WriteConfig(gameDir, false, pid)
        if GS_ACTIVE_TARGETS.Has(pid)
            GS_ACTIVE_TARGETS.Delete(pid)
        ShowStatusMsg("Borderless OFF — Lanczos3 disabled", 1800, "FFCC00")
    }
}

GS_WriteConfig(gameDir, enabled, gamePid) {
    ini := gameDir "\gamescaler.ini"
    ownerPid := DllCall("GetCurrentProcessId", "UInt")

    ; Write identity first; Enabled is written last so the DLL never sees a partial ON state.
    IniWrite(gamePid, ini, "GameScaler", "GamePid")
    IniWrite(ownerPid, ini, "GameScaler", "OwnerPid")
    if (IniRead(ini, "GameScaler", "AntiRinging", "") = "")
        IniWrite(65, ini, "GameScaler", "AntiRinging")
    IniWrite(enabled ? 1 : 0, ini, "GameScaler", "Enabled")
}

GS_WatchTargets() {
    global GS_ACTIVE_TARGETS
    stale := []
    for pid, gameDir in GS_ACTIVE_TARGETS {
        if !ProcessExist(pid) {
            GS_WriteConfig(gameDir, false, pid)
            stale.Push(pid)
        }
    }
    for pid in stale
        GS_ACTIVE_TARGETS.Delete(pid)
}

GS_OnExit(*) {
    global GS_ACTIVE_TARGETS
    for pid, gameDir in GS_ACTIVE_TARGETS
        try GS_WriteConfig(gameDir, false, pid)
}

GS_GetForegroundGame() {
    hwnd := DllCall("GetForegroundWindow", "Ptr")
    if !hwnd
        return 0
    hwnd := DllCall("GetAncestor", "Ptr", hwnd, "UInt", 2, "Ptr")
    if !hwnd
        return 0

    try pid := WinGetPID("ahk_id " hwnd)
    catch
        return 0

    if (pid = DllCall("GetCurrentProcessId", "UInt"))
        return 0

    path := GS_GetProcessPath(pid)
    if (path = "")
        return 0

    SplitPath(path, &exe, &dir)
    return {hwnd: hwnd, pid: pid, path: path, exe: exe, dir: dir}
}

GS_GetProcessPath(pid) {
    hProcess := DllCall("OpenProcess", "UInt", 0x1000, "Int", false, "UInt", pid, "Ptr")
    if !hProcess
        return ""

    buffer := Buffer(32768 * 2, 0)
    chars := 32768
    ok := DllCall("QueryFullProcessImageNameW", "Ptr", hProcess, "UInt", 0,
        "Ptr", buffer, "UInt*", &chars, "Int")
    DllCall("CloseHandle", "Ptr", hProcess)
    return ok ? StrGet(buffer, chars, "UTF-16") : ""
}

GS_Is32BitProcess(pid) {
    if !A_Is64bitOS
        return true

    hProcess := DllCall("OpenProcess", "UInt", 0x1000, "Int", false, "UInt", pid, "Ptr")
    if !hProcess
        return false

    isWow64 := 0
    ok := DllCall("IsWow64Process", "Ptr", hProcess, "Int*", &isWow64, "Int")
    DllCall("CloseHandle", "Ptr", hProcess)
    return ok && isWow64
}
