// 传奇.exe - Extract list/runtime.apk to a hidden runtime dir, configure redirect,
// spawn AA.exe (suspended), inject theme_hook.dll, then resume.

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>

static const char* kApkName = "runtime.apk";
static const char* kHiddenRuntimeDir = ".cq_runtime";

static void ErrorBox(const char* msg)
{
    char buf[1024];
    DWORD err = GetLastError();
    _snprintf_s(buf, _TRUNCATE, "%s\nWin32 error: %lu (0x%lX)", msg, err, err);
    MessageBoxA(NULL, buf, "传奇", MB_ICONERROR | MB_OK);
}

static void ErrorBoxNoLastError(const char* msg)
{
    MessageBoxA(NULL, msg, "传奇", MB_ICONERROR | MB_OK);
}

static bool RunCmdInDir(const char* command, const char* workDir, DWORD* exitCode = NULL)
{
    char cmdLine[2048];
    _snprintf_s(cmdLine, _TRUNCATE, "cmd.exe /c %s", command);

    STARTUPINFOA si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(NULL, cmdLine, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, workDir, &si, &pi)) {
        return false;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exitCode) *exitCode = code;
    return code == 0;
}

static bool RunBatInDir(const char* batPath, const char* args, const char* workDir,
                        DWORD* exitCode = NULL)
{
    char command[2048];
    if (args && args[0])
        _snprintf_s(command, _TRUNCATE, "\"\"%s\" %s\"", batPath, args);
    else
        _snprintf_s(command, _TRUNCATE, "\"\"%s\"\"", batPath);
    return RunCmdInDir(command, workDir, exitCode);
}

static bool IsRunAsAdmin()
{
    BOOL isAdmin = FALSE;
    PSID adminGroup = NULL;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &adminGroup)) {
        CheckTokenMembership(NULL, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin != FALSE;
}

static bool PathExists(const char* path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static void SetHiddenAttributes(const char* path, bool isDir)
{
    DWORD attrs = GetFileAttributesA(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) return;
    attrs |= FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    if (isDir) attrs |= FILE_ATTRIBUTE_DIRECTORY;
    SetFileAttributesA(path, attrs);
}

static void SetHiddenRecursive(const char* dir)
{
    char pattern[MAX_PATH];
    _snprintf_s(pattern, _TRUNCATE, "%s\\*", dir);

    WIN32_FIND_DATAA fd = {};
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
                continue;
            char full[MAX_PATH];
            _snprintf_s(full, _TRUNCATE, "%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                SetHiddenRecursive(full);
                SetHiddenAttributes(full, true);
            } else {
                SetHiddenAttributes(full, false);
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }
    SetHiddenAttributes(dir, true);
}

static bool GetHiddenRuntimeDir(char* outDir, size_t outSize)
{
    char localAppData[MAX_PATH] = {0};
    DWORD n = ExpandEnvironmentStringsA("%LOCALAPPDATA%", localAppData, MAX_PATH);
    if (n == 0 || n > MAX_PATH) return false;

    _snprintf_s(outDir, outSize, _TRUNCATE, "%s\\%s", localAppData, kHiddenRuntimeDir);
    if (!CreateDirectoryA(localAppData, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    if (!CreateDirectoryA(outDir, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    SetHiddenAttributes(outDir, true);
    return true;
}

static bool ResolveApkPath(const char* dirBase, char* apkPath, size_t apkSize)
{
    _snprintf_s(apkPath, apkSize, _TRUNCATE, "%s\\list\\%s", dirBase, kApkName);
    if (PathExists(apkPath)) return true;

    char pattern[MAX_PATH];
    _snprintf_s(pattern, _TRUNCATE, "%s\\list\\*.apk", dirBase);
    WIN32_FIND_DATAA fd = {};
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return false;
    _snprintf_s(apkPath, apkSize, _TRUNCATE, "%s\\list\\%s", dirBase, fd.cFileName);
    FindClose(hFind);
    return true;
}

static bool NeedsExtract(const char* apkPath, const char* aaPath)
{
    if (!PathExists(aaPath)) return true;

    WIN32_FILE_ATTRIBUTE_DATA apkInfo = {}, aaInfo = {};
    if (!GetFileAttributesExA(apkPath, GetFileExInfoStandard, &apkInfo)) return true;
    if (!GetFileAttributesExA(aaPath, GetFileExInfoStandard, &aaInfo)) return true;
    return CompareFileTime(&apkInfo.ftLastWriteTime, &aaInfo.ftLastWriteTime) > 0;
}

static void RemovePathRecursive(const char* path, bool isDir)
{
    if (isDir) {
        char pattern[MAX_PATH];
        _snprintf_s(pattern, _TRUNCATE, "%s\\*", path);
        WIN32_FIND_DATAA fd = {};
        HANDLE h = FindFirstFileA(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
                    continue;
                char full[MAX_PATH];
                _snprintf_s(full, _TRUNCATE, "%s\\%s", path, fd.cFileName);
                RemovePathRecursive(full, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        RemoveDirectoryA(path);
    } else {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(path);
    }
}

static bool ClearDirectoryContents(const char* dir)
{
    char pattern[MAX_PATH];
    _snprintf_s(pattern, _TRUNCATE, "%s\\*", dir);

    WIN32_FIND_DATAA fd = {};
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;

    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        char full[MAX_PATH];
        _snprintf_s(full, _TRUNCATE, "%s\\%s", dir, fd.cFileName);
        RemovePathRecursive(full, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
    return true;
}

static bool ExtractApkArchive(const char* apkPath, const char* destDir)
{
    ClearDirectoryContents(destDir);

    char command[4096];
    _snprintf_s(command, _TRUNCATE, "tar -xf \"%s\" -C \"%s\"", apkPath, destDir);
    if (RunCmdInDir(command, destDir, NULL))
        return true;

    char psCommand[8192];
    _snprintf_s(psCommand, _TRUNCATE,
        "powershell -NoProfile -ExecutionPolicy Bypass -Command \""
        "Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        "[IO.Compression.ZipFile]::ExtractToDirectory('%s','%s')\"",
        apkPath, destDir);
    return RunCmdInDir(psCommand, destDir, NULL);
}

static bool PrepareRuntimeFromApk(const char* dirBase, char* runtimeDir, size_t runtimeSize)
{
    char apkPath[MAX_PATH];
    if (!ResolveApkPath(dirBase, apkPath, sizeof(apkPath)))
        return false;

    if (!GetHiddenRuntimeDir(runtimeDir, runtimeSize))
        return false;

    char aaPath[MAX_PATH];
    char zintPath[MAX_PATH];
    _snprintf_s(aaPath, _TRUNCATE, "%s\\AA.exe", runtimeDir);
    _snprintf_s(zintPath, _TRUNCATE, "%s\\libzint.dll", runtimeDir);

    if (NeedsExtract(apkPath, aaPath) || NeedsExtract(apkPath, zintPath)) {
        if (!ExtractApkArchive(apkPath, runtimeDir))
            return false;
        SetHiddenRecursive(runtimeDir);
    }
    return PathExists(aaPath);
}

static bool PrepareRuntimeFromPlainList(const char* dirBase, char* runtimeDir, size_t runtimeSize)
{
    char listDir[MAX_PATH];
    _snprintf_s(listDir, _TRUNCATE, "%s\\list", dirBase);
    if (!PathExists(listDir)) return false;

    char aaPath[MAX_PATH];
    _snprintf_s(aaPath, _TRUNCATE, "%s\\AA.exe", listDir);
    if (!PathExists(aaPath)) return false;

    lstrcpynA(runtimeDir, listDir, (int)runtimeSize);
    return true;
}

static bool PrepareRuntime(const char* dirBase, char* runtimeDir, size_t runtimeSize)
{
    if (PrepareRuntimeFromApk(dirBase, runtimeDir, runtimeSize))
        return true;
    return PrepareRuntimeFromPlainList(dirBase, runtimeDir, runtimeSize);
}

static bool EnsureRedirectConfigured(const char* runtimeDir)
{
    char batPath[MAX_PATH];
    _snprintf_s(batPath, _TRUNCATE, "%s\\redirect_to_mock_setup.bat", runtimeDir);
    if (!PathExists(batPath)) return false;

    DWORD code = 1;
    if (!RunBatInDir(batPath, "silent", runtimeDir, &code))
        return false;
    return code == 0;
}

static HMODULE FindRemoteModule(DWORD pid, const char* moduleName)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return NULL;

    MODULEENTRY32 me = {};
    me.dwSize = sizeof(me);
    HMODULE result = NULL;
    if (Module32First(snap, &me)) {
        do {
            if (_stricmp(me.szModule, moduleName) == 0) {
                result = me.hModule;
                break;
            }
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    return result;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    char exePath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);
    char* slash = strrchr(exePath, '\\');
    if (!slash) return 1;
    *slash = 0;
    char dirBase[MAX_PATH];
    lstrcpyA(dirBase, exePath);

    if (!IsRunAsAdmin()) {
        char selfPath[MAX_PATH];
        GetModuleFileNameA(NULL, selfPath, MAX_PATH);
        HINSTANCE r = ShellExecuteA(NULL, "runas", selfPath, NULL, dirBase, SW_SHOWNORMAL);
        if ((INT_PTR)r <= 32) {
            ErrorBoxNoLastError("Need administrator permission to configure redirect.");
            return 1;
        }
        return 0;
    }

    char runtimeDir[MAX_PATH];
    if (!PrepareRuntime(dirBase, runtimeDir, sizeof(runtimeDir))) {
        ErrorBoxNoLastError("Failed to prepare runtime from list/runtime.apk.");
        return 1;
    }

    if (!EnsureRedirectConfigured(runtimeDir)) {
        ErrorBoxNoLastError("Failed to configure 43.137.17.57:80 redirect to 47.110.44.46:8000.");
        return 1;
    }

    char target[MAX_PATH];
    _snprintf_s(target, _TRUNCATE, "%s\\AA.exe", runtimeDir);
    char dllPath[MAX_PATH];
    _snprintf_s(dllPath, _TRUNCATE, "%s\\theme_hook.dll", dirBase);

    if (!PathExists(target)) {
        ErrorBox("AA.exe not found in runtime package");
        return 1;
    }
    if (!PathExists(dllPath)) {
        ErrorBox("theme_hook.dll not found next to launcher");
        return 1;
    }

    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    char cmdLine[MAX_PATH * 2];
    _snprintf_s(cmdLine, _TRUNCATE, "\"%s\"", target);
    if (!CreateProcessA(target, cmdLine, NULL, NULL, FALSE,
                        CREATE_SUSPENDED, NULL, runtimeDir, &si, &pi)) {
        ErrorBox("CreateProcess failed");
        return 1;
    }

    // Named event the injected DLL signals once it has finished installing
    // its hooks. Must be created BEFORE the DLL is loaded/resumed so there
    // is no race between CreateEvent (here) and OpenEvent (in the DLL).
    char readyEventName[64];
    _snprintf_s(readyEventName, _TRUNCATE, "Local\\ThemeHookReady_%lu", pi.dwProcessId);
    HANDLE hReady = CreateEventA(NULL, TRUE, FALSE, readyEventName);

    SIZE_T dllPathSize = lstrlenA(dllPath) + 1;
    LPVOID remoteMem = VirtualAllocEx(pi.hProcess, NULL, dllPathSize,
                                       MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        ErrorBox("VirtualAllocEx failed");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    SIZE_T written = 0;
    if (!WriteProcessMemory(pi.hProcess, remoteMem, dllPath, dllPathSize, &written)) {
        ErrorBox("WriteProcessMemory failed");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    LPTHREAD_START_ROUTINE loadLib =
        (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryA");
    if (!loadLib) {
        ErrorBox("GetProcAddress(LoadLibraryA) failed");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    HANDLE hThread = CreateRemoteThread(pi.hProcess, NULL, 0, loadLib,
                                         remoteMem, 0, NULL);
    if (!hThread) {
        ErrorBox("CreateRemoteThread failed");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    WaitForSingleObject(hThread, INFINITE);
    DWORD loadResult = 0;
    GetExitCodeThread(hThread, &loadResult);
    CloseHandle(hThread);
    VirtualFreeEx(pi.hProcess, remoteMem, 0, MEM_RELEASE);

    if (loadResult == 0) {
        HMODULE remoteModule = FindRemoteModule(pi.dwProcessId, "theme_hook.dll");
        if (!remoteModule) {
            ErrorBoxNoLastError("DLL injection failed (LoadLibraryA returned NULL in target)");
            TerminateProcess(pi.hProcess, 1);
            return 1;
        }
        loadResult = (DWORD)(ULONG_PTR)remoteModule;
    }

    // Wait for the DLL to actually finish installing its hooks before we let
    // AA.exe's main thread run; a fixed Sleep() cannot guarantee this and
    // risks resuming mid-patch (crash) on slower machines / heavier hook sets.
    if (hReady) {
        DWORD wr = WaitForSingleObject(hReady, 5000);
        if (wr != WAIT_OBJECT_0) {
            // Fall back to the old fixed delay so we still make forward
            // progress even if the ready-signal somehow never arrives.
            Sleep(800);
        }
        CloseHandle(hReady);
    } else {
        Sleep(800);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
