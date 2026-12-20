// theme_hook.dll  --  Network/UI patcher injected by AA_launcher.exe.
//
// Hooks installed in this DLL:
//   * ws2_32!WSASend              -> recomputes secret in POST bodies (keeps real Machine_code)
//   * ws2_32!WSASend / WSARecv / recv -> dumps every raw byte to logs\net-*.log
//   * Background scrubber thread  -> hides any "机器码不存在" labels left over
//   * KL8 选五单式: ComboBox 注入 + 5 格单式 UI 强制显隐 + 上传/统计 form 改写
//
// 早期版本会在主窗体上绘制 theme.png 作为彩票背景图，已按需求移除。
// 当前版本不再修改主窗口绘制，也不再加载 theme.png。

// winsock2 must be included BEFORE windows.h to avoid Winsock 1.1 conflicts.
// _CRT_RAND_S must be defined before <cstdlib> to expose the thread-safe rand_s().
#define _CRT_RAND_S
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ws2_32.lib")

// ---- API signing -------------------------------------------------------
static const char SECRET_KEY[]  = "LKSDKLJDS2222LJKL3232433J878998SDLKJ==";

// ---- Server redirection ------------------------------------------------
// 把所有打到原 cloud `43.137.17.57:80` 的连接重定向到 mock backend。
// AA.exe 登录走 WinINet (InternetConnectA), 不走 ws2_32!connect; 因此必须 hook
// InternetConnectA。connect/WSASend hook 仍保留, 覆盖其它可能路径。
//   1) hook InternetConnectA()   -> 改写 WinINet 目标主机/端口
//   2) hook connect()/WSAConnect() -> 改写 sockaddr_in 的 IP/PORT
//   3) hook WSASend()            -> 改写 HTTP "Host: ..." 行 + Referer 行
static const char REDIR_ORIG_IP[]      = "43.137.17.57";
static const u_short REDIR_ORIG_PORT   = 80;
static const char REDIR_NEW_IP[]       = "47.110.44.46";
static const u_short REDIR_NEW_PORT    = 8000;
// 完整 "Host: ..." 行 (不含 \r\n), 用于 body 替换
static const char REDIR_ORIG_HOST[]    = "Host: 43.137.17.57";
static const char REDIR_NEW_HOST[]     = "Host: 47.110.44.46:8000";
static const char REDIR_ORIG_REFERER[] = "Referer: http://43.137.17.57";
static const char REDIR_NEW_REFERER[]  = "Referer: http://47.110.44.46:8000";

// 本地 TCP 中继: 模拟 portproxy, 让同一 socket 上 send/recv 都走 relay -> backend。
static const char RELAY_LISTEN_IP[]   = "127.0.0.1";
static const u_short RELAY_LISTEN_PORT = 17443;
static volatile long gRelayReady = 0;
static unsigned long gRedirOrigAddr = 0;
static unsigned long gRelayListenAddr = 0;
static unsigned long gRedirNewAddr = 0;
static SOCKET        g_relayLastAppSock = INVALID_SOCKET;
static std::map<SOCKET, SOCKET> g_relayClientToApp;
static CRITICAL_SECTION         gRelayMapCs;

static void log_note(const char* fmt, ...);
static void log_packet(const char* dir, SOCKET s, const char* data, size_t len,
                       const char* tag);
static void startup_log(const char* phase, const char* fmt, ...);
static void startup_log_init();
static void startup_log_system_info();
static void startup_track_http_tx(SOCKET s, const char* data, size_t len);
static void startup_track_http_rx(SOCKET s, const char* data, size_t len);
static void startup_install_handlers();
static void startup_log_stack_trace(CONTEXT* ctx);
static bool startup_addr_module(void* addr, char* path, size_t pathSize,
                                DWORD* outBase, DWORD* outOff);
static void startup_note_api_request(const std::string& path, const std::string& body);
static std::string extract_param(const std::string& body, const std::string& key);
static bool install_inline_hook(void* target, void* hook, BYTE*& tramp_out);
static void* hook_real_entry(void* exportAddr, BYTE* tramp, void* hookFn, void* currentReal);
static bool hook_trampoline_valid(BYTE* tramp, void* hook, void* target);
static void complete_pending_recvs(SOCKET appSock);
static void relay_start();
static void init_redir_addrs();
static int try_inject_iocp_recvs(HANDLE portHint);
static bool try_post_iocp_completion(SOCKET s, LPWSAOVERLAPPED ov, DWORD n, ULONG_PTR keyHint);
static void completion_worker_start();
static void iat_hook_connectex_all(void* pConnectEx, void* newFunc);

typedef HANDLE (WINAPI *FnCreateIoCompletionPort)(HANDLE, HANDLE, ULONG_PTR, DWORD);
static FnCreateIoCompletionPort gRealCreateIoCompletionPort = nullptr;

typedef BOOL (WINAPI *PFN_ConnectEx)(SOCKET, const sockaddr*, int,
                                     PVOID, DWORD, LPDWORD, LPOVERLAPPED);
static PFN_ConnectEx gRealConnectEx = nullptr;
static PFN_ConnectEx gOrigConnectEx = nullptr;
static void ensure_connectex();

typedef unsigned long (WINAPI *PFN_inet_addr)(const char*);
static PFN_inet_addr gRealInetAddr = nullptr;

typedef int (WINAPI *PFN_WSAIoctl)(SOCKET, DWORD, LPVOID, DWORD,
                                   LPVOID, DWORD, LPDWORD,
                                   LPWSAOVERLAPPED,
                                   LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static PFN_WSAIoctl gRealWSAIoctl = nullptr;
static void*      gExportWSAIoctl = nullptr;
static int call_orig_wsaiocl(SOCKET s, DWORD code, LPVOID inBuf, DWORD inLen,
                              LPVOID outBuf, DWORD outLen, LPDWORD retLen,
                              LPWSAOVERLAPPED ov,
                              LPWSAOVERLAPPED_COMPLETION_ROUTINE comp);

typedef int (WINAPI *PFN_connect)(SOCKET, const sockaddr*, int);
typedef int (WINAPI *PFN_send)(SOCKET, const char*, int, int);
typedef int (WINAPI *PFN_recv)(SOCKET, char*, int, int);
static PFN_connect gRealConnect = nullptr;
static PFN_send    gRealSend = nullptr;
static PFN_recv    gRealRecv = nullptr;

#ifndef SIO_GET_EXTENSION_FUNCTION_POINTER
#define SIO_GET_EXTENSION_FUNCTION_POINTER 0xC8000006
#endif

// ---- DLL handle for path resolution -----------------------------------
static HINSTANCE gSelfInstance = nullptr;
static char gDllDir[MAX_PATH] = {0};

// ============================================================
// Network traffic logger
// ============================================================
static CRITICAL_SECTION gLogCs;
static FILE*            gLogFp = nullptr;
static bool             gLogReady = false;
// Fine-grained per-packet/per-call tracing (IOCP internals, relay byte
// counts, connect() bookkeeping, etc.). Off by default now that the
// network redirect/secret/print flow is verified working; set env var
// THEME_HOOK_VERBOSE=1 before launching to re-enable full tracing for
// future debugging without having to re-add these calls by hand.
static bool             gVerboseLog = false;

static void log_init()
{
    InitializeCriticalSection(&gLogCs);

    char dllPath[MAX_PATH] = {0};
    GetModuleFileNameA(gSelfInstance, dllPath, MAX_PATH);
    char* slash = strrchr(dllPath, '\\');
    if (!slash) return;
    *slash = 0;
    lstrcpynA(gDllDir, dllPath, MAX_PATH);

    char logDir[MAX_PATH];
    _snprintf_s(logDir, _TRUNCATE, "%s\\logs", dllPath);
    CreateDirectoryA(logDir, NULL);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char logPath[MAX_PATH];
    _snprintf_s(logPath, _TRUNCATE,
                "%s\\net-%04d%02d%02d-%02d%02d%02d-pid%lu.log",
                logDir, st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond,
                (unsigned long)GetCurrentProcessId());

    gLogFp = fopen(logPath, "ab");
    if (gLogFp) {
        gLogReady = true;
        fprintf(gLogFp,
                "=== theme_hook log opened %04d-%02d-%02d %02d:%02d:%02d ===\n",
                st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond);
        fflush(gLogFp);
    }

    char verboseEnv[8] = {0};
    if (GetEnvironmentVariableA("THEME_HOOK_VERBOSE", verboseEnv, sizeof(verboseEnv)) > 0 &&
        verboseEnv[0] == '1') {
        gVerboseLog = true;
    }

    startup_log_init();
    startup_log_system_info();
}

static void log_header(const char* tag, SOCKET s, size_t len, const char* extra)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(gLogFp,
            "\n>>> [%02d:%02d:%02d.%03d] %-8s sock=%u len=%zu%s%s\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            tag, (unsigned)s, len,
            (extra && *extra) ? " " : "",
            extra ? extra : "");
}

// Dump raw bytes. HTTP traffic is mostly ASCII; print as-is, but escape
// the few bytes that would break a text reader (NUL, lone CR, etc.).
static void log_dump_body(const char* data, size_t len)
{
    if (!data || !len) return;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)data[i];
        if (c == '\r' || c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7F)) {
            fputc(c, gLogFp);
        } else if (c >= 0x80) {
            // Likely GBK/UTF-8 payload byte; write raw so the file
            // still round-trips if you open it as binary.
            fputc(c, gLogFp);
        } else {
            fprintf(gLogFp, "\\x%02X", c);
        }
    }
    fputc('\n', gLogFp);
}

static void log_packet(const char* tag, SOCKET s, const char* data, size_t len,
                       const char* extra = nullptr)
{
    if (!gLogReady || !data || !len) return;
    if (strcmp(tag, "SEND-RW") == 0 || strcmp(tag, "RELAY-TX-RW") == 0)
        startup_track_http_tx(s, data, len);
    else if (strncmp(tag, "RECV", 4) == 0 || strcmp(tag, "HTTP-RX") == 0)
        startup_track_http_rx(s, data, len);
    else if (strcmp(tag, "SEND") == 0)
        startup_track_http_tx(s, data, len);
    EnterCriticalSection(&gLogCs);
    log_header(tag, s, len, extra);
    log_dump_body(data, len);
    fflush(gLogFp);
    LeaveCriticalSection(&gLogCs);
}

static void log_note(const char* fmt, ...)
{
    if (!gLogReady) return;
    EnterCriticalSection(&gLogCs);
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(gLogFp, "\n--- [%02d:%02d:%02d.%03d] ",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    vfprintf(gLogFp, fmt, ap);
    va_end(ap);
    fputc('\n', gLogFp);
    fflush(gLogFp);
    LeaveCriticalSection(&gLogCs);
}

static void log_verbose(const char* fmt, ...)
{
    if (!gLogReady || !gVerboseLog) return;
    EnterCriticalSection(&gLogCs);
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(gLogFp, "\n--- [%02d:%02d:%02d.%03d] ",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    vfprintf(gLogFp, fmt, ap);
    va_end(ap);
    fputc('\n', gLogFp);
    fflush(gLogFp);
    LeaveCriticalSection(&gLogCs);
}

// ============================================================
// Startup / homepage diagnostic logger (logs/startup-*.log)
// ============================================================
static CRITICAL_SECTION gStartupLogCs;
static FILE*            gStartupLogFp = nullptr;
static bool             gStartupLogReady = false;
static DWORD            gStartupTick = 0;
static volatile long    gPhaseLoginReq = 0;
static volatile long    gPhaseLoginRsp = 0;
static volatile long    gPhaseHomeReq = 0;
static volatile long    gPhaseHomeRsp = 0;
static volatile long    gPhaseMainWnd = 0;
static std::map<SOCKET, std::string> g_startupPendingPath;
static std::map<uintptr_t, std::string> g_startupPendingHttpHandle;

// Startup/crash diagnostic logging (logs/startup-*.log) served its purpose
// (root-caused the uninitialized sockmap_init() crash) and is intentionally
// disabled now: gStartupLogReady stays false, so every startup_log() /
// startup_track_http_*() call below is a no-op and no log file is created.
static void startup_log_init()
{
}

static void startup_log(const char* phase, const char* fmt, ...)
{
    if (!gStartupLogReady || !phase) return;
    EnterCriticalSection(&gStartupLogCs);
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(gStartupLogFp, "[%02d:%02d:%02d.%03d][+%5lums][%-8s] ",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            (unsigned long)(GetTickCount() - gStartupTick), phase);
    if (fmt && *fmt) {
        va_list ap;
        va_start(ap, fmt);
        vfprintf(gStartupLogFp, fmt, ap);
        va_end(ap);
    }
    fputc('\n', gStartupLogFp);
    fflush(gStartupLogFp);
    LeaveCriticalSection(&gStartupLogCs);
}

static void startup_log_system_info()
{
    char exePath[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, exePath, MAX_PATH);

    OSVERSIONINFOEXA ovi = {sizeof(ovi)};
#pragma warning(push)
#pragma warning(disable:4996)
    GetVersionExA((OSVERSIONINFOA*)&ovi);
#pragma warning(pop)

    SYSTEM_INFO si = {0};
    GetSystemInfo(&si);

    MEMORYSTATUSEX mem = {sizeof(mem)};
    GlobalMemoryStatusEx(&mem);

    startup_log("START", "exe=%s", exePath);
    startup_log("START", "os=%lu.%lu.%lu sp=%u arch=%u procs=%u",
                (unsigned long)ovi.dwMajorVersion,
                (unsigned long)ovi.dwMinorVersion,
                (unsigned long)ovi.dwBuildNumber,
                (unsigned)ovi.wServicePackMajor,
                (unsigned)si.wProcessorArchitecture,
                (unsigned)si.dwNumberOfProcessors);
    startup_log("START", "mem_total_mb=%lu mem_avail_mb=%lu load=%u",
                (unsigned long)(mem.ullTotalPhys / (1024 * 1024)),
                (unsigned long)(mem.ullAvailPhys / (1024 * 1024)),
                (unsigned)mem.dwMemoryLoad);
}

static std::string startup_extract_http_path(const std::string& data)
{
    if (data.size() < 8) return "";
    size_t sp1 = data.find(' ');
    if (sp1 == std::string::npos) return "";
    size_t sp2 = data.find(' ', sp1 + 1);
    if (sp2 == std::string::npos) return "";
    return data.substr(sp1 + 1, sp2 - sp1 - 1);
}

static std::string startup_extract_json_field(const std::string& data,
                                              const char* key)
{
    if (!key || !*key) return "";
    std::string needle = std::string("\"") + key + "\"";
    size_t p = data.find(needle);
    if (p == std::string::npos) return "";
    p = data.find(':', p + needle.size());
    if (p == std::string::npos) return "";
    ++p;
    while (p < data.size() && (data[p] == ' ' || data[p] == '\t')) ++p;
    if (p >= data.size()) return "";
    if (data[p] == '"') {
        size_t e = data.find('"', p + 1);
        if (e == std::string::npos) return "";
        return data.substr(p + 1, e - p - 1);
    }
    size_t e = p;
    while (e < data.size() && data[e] != ',' && data[e] != '}' &&
           data[e] != '\r' && data[e] != '\n') {
        ++e;
    }
    return data.substr(p, e - p);
}

static std::string startup_shorten(const std::string& s, size_t maxLen)
{
    if (s.size() <= maxLen) return s;
    return s.substr(0, maxLen) + "...";
}

static bool startup_is_key_api_path(const std::string& path)
{
    return path.find("zhanghao_denglu.php") != std::string::npos ||
           path.find("chaxunyonghu.php") != std::string::npos ||
           path.find("huoqulishiliebiao.php") != std::string::npos ||
           path.find("tongji.php") != std::string::npos ||
           path.find("zuixin_paoshouzhushu.php") != std::string::npos;
}

static void startup_note_api_request(const std::string& path,
                                     const std::string& body)
{
    if (!startup_is_key_api_path(path)) return;

    std::string mc = extract_param(body, "Machine_code");
    std::string phase = "API_REQ";
    if (path.find("zhanghao_denglu.php") != std::string::npos) {
        phase = "LOGIN_REQ";
        InterlockedExchange(&gPhaseLoginReq, 1);
    } else if (path.find("huoqulishiliebiao.php") != std::string::npos) {
        phase = "HOME_REQ";
        InterlockedExchange(&gPhaseHomeReq, 1);
    }

    startup_log(phase.c_str(), "path=%s mc=%s body_len=%zu",
                path.c_str(),
                mc.empty() ? "(empty)" : mc.c_str(),
                body.size());
}

static void startup_note_api_response(const std::string& path,
                                      const std::string& body)
{
    if (!startup_is_key_api_path(path)) return;

    std::string status = startup_extract_json_field(body, "status");
    std::string msg = startup_shorten(startup_extract_json_field(body, "msg"), 120);
    std::string phase = "API_RSP";
    if (path.find("zhanghao_denglu.php") != std::string::npos) {
        phase = "LOGIN_RSP";
        InterlockedExchange(&gPhaseLoginRsp, 1);
        if (status != "1")
            startup_log("WARN", "login failed status=%s msg=%s",
                        status.c_str(), msg.c_str());
    } else if (path.find("huoqulishiliebiao.php") != std::string::npos) {
        phase = "HOME_RSP";
        InterlockedExchange(&gPhaseHomeRsp, 1);
        if (status != "1")
            startup_log("WARN", "home list failed status=%s msg=%s",
                        status.c_str(), msg.c_str());
    }

    startup_log(phase.c_str(), "path=%s status=%s msg=%s body_len=%zu preview=%s",
                path.c_str(),
                status.empty() ? "(none)" : status.c_str(),
                msg.empty() ? "(none)" : msg.c_str(),
                body.size(),
                startup_shorten(body, 160).c_str());
}

static void startup_track_http_tx(SOCKET s, const char* data, size_t len)
{
    if (!gStartupLogReady || !data || !len) return;
    std::string chunk(data, len);

    std::string path = startup_extract_http_path(chunk);
    if (!path.empty() && path.find(".php") != std::string::npos) {
        g_startupPendingPath[s] = path;
        if (chunk.find("Machine_code=") != std::string::npos)
            startup_note_api_request(path, chunk);
        return;
    }

    auto it = g_startupPendingPath.find(s);
    if (it == g_startupPendingPath.end()) return;
    if (chunk.find("Machine_code=") == std::string::npos) return;
    startup_note_api_request(it->second, chunk);
}

static void startup_track_http_rx(SOCKET s, const char* data, size_t len)
{
    if (!gStartupLogReady || !data || !len) return;
    std::string chunk(data, len);
    auto it = g_startupPendingPath.find(s);
    if (it == g_startupPendingPath.end()) return;
    if (chunk.find("\"status\"") == std::string::npos &&
        chunk.find("\"msg\"") == std::string::npos &&
        chunk.find("status=") == std::string::npos) {
        return;
    }
    startup_note_api_response(it->second, chunk);
}

static void startup_track_http_rx_handle(uintptr_t handle,
                                         const char* data, size_t len)
{
    if (!gStartupLogReady || !data || !len) return;
    std::string chunk(data, len);
    auto it = g_startupPendingHttpHandle.find(handle);
    if (it == g_startupPendingHttpHandle.end()) return;
    if (chunk.find("\"status\"") == std::string::npos &&
        chunk.find("\"msg\"") == std::string::npos) {
        return;
    }
    startup_note_api_response(it->second, chunk);
}

static int startup_count_children(HWND parent)
{
    int count = 0;
    EnumChildWindows(parent, [](HWND, LPARAM lp) -> BOOL {
        ++*(int*)lp;
        return TRUE;
    }, (LPARAM)&count);
    return count;
}

struct StartupMainWndSearch {
    DWORD pid;
    HWND  hwnd;
};

static BOOL CALLBACK StartupFindMainWnd(HWND hwnd, LPARAM lp)
{
    auto* ctx = (StartupMainWndSearch*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;

    char cls[64] = {0};
    GetClassNameA(hwnd, cls, sizeof(cls));
    if (_stricmp(cls, "WTWindow") != 0) return TRUE;

    if (!ctx->hwnd || IsWindowVisible(hwnd))
        ctx->hwnd = hwnd;
    return TRUE;
}

static DWORD WINAPI StartupMonitorThread(LPVOID)
{
    startup_log("MONITOR", "startup monitor thread started");

    StartupMainWndSearch ctx = {GetCurrentProcessId(), NULL};
    HWND lastMain = NULL;
    int lastChildren = -1;
    int blankWarnCount = 0;

    for (int i = 0; i < 240; ++i) {
        Sleep(500);
        ctx.hwnd = NULL;
        EnumWindows(StartupFindMainWnd, (LPARAM)&ctx);
        HWND main = ctx.hwnd;

        if (!main) {
            if (i % 10 == 0)
                startup_log("WINDOW", "WTWindow not found yet");
            continue;
        }

        char title[256] = {0};
        char cls[64] = {0};
        GetWindowTextA(main, title, sizeof(title));
        GetClassNameA(main, cls, sizeof(cls));
        RECT rc = {0};
        GetClientRect(main, &rc);
        int children = startup_count_children(main);
        bool visible = IsWindowVisible(main) != FALSE;
        bool enabled = IsWindowEnabled(main) != FALSE;

        if (main != lastMain || children != lastChildren) {
            startup_log("WINDOW",
                        "hwnd=%p class=%s title=%s visible=%d enabled=%d "
                        "client=%ldx%ld children=%d",
                        main, cls, title[0] ? title : "(empty)",
                        visible ? 1 : 0, enabled ? 1 : 0,
                        (long)rc.right, (long)rc.bottom, children);

            if (!InterlockedCompareExchange(&gPhaseMainWnd, 1, 0))
                startup_log("PHASE", "MAIN_WINDOW_DETECTED");

            if (visible && children < 10 && blankWarnCount < 5) {
                startup_log("WARN",
                            "main window child count very low (%d), "
                            "possible blank homepage",
                            children);
                ++blankWarnCount;
            }
        }

        lastMain = main;
        lastChildren = children;
    }

    startup_log("MONITOR", "startup monitor thread finished");
    return 0;
}

static void startup_log_crash(EXCEPTION_POINTERS* ep, const char* kind)
{
    if (!ep || !ep->ExceptionRecord) return;

    static volatile long gInCrashLog = 0;
    if (InterlockedCompareExchange(&gInCrashLog, 1, 0) != 0)
        return;

    __try {
        EXCEPTION_RECORD* rec = ep->ExceptionRecord;
        CONTEXT* ctx = ep->ContextRecord;
        DWORD code = rec->ExceptionCode;
        void* addr = rec->ExceptionAddress;
        DWORD tid = GetCurrentThreadId();

        const char* codeName = "UNKNOWN";
        switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      codeName = "ACCESS_VIOLATION"; break;
        case EXCEPTION_STACK_OVERFLOW:        codeName = "STACK_OVERFLOW"; break;
        case EXCEPTION_ILLEGAL_INSTRUCTION:   codeName = "ILLEGAL_INSTRUCTION"; break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:      codeName = "INT_DIVIDE_BY_ZERO"; break;
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:   codeName = "ARRAY_BOUNDS_EXCEEDED"; break;
        case EXCEPTION_DATATYPE_MISALIGNMENT:   codeName = "DATATYPE_MISALIGNMENT"; break;
        case EXCEPTION_IN_PAGE_ERROR:           codeName = "IN_PAGE_ERROR"; break;
        case EXCEPTION_PRIV_INSTRUCTION:      codeName = "PRIV_INSTRUCTION"; break;
        case EXCEPTION_BREAKPOINT:            codeName = "BREAKPOINT"; break;
        case EXCEPTION_SINGLE_STEP:           codeName = "SINGLE_STEP"; break;
        default: break;
        }

        startup_log("CRASH", "%s %s code=0x%08lX addr=%p tid=%lu",
                    kind ? kind : "unknown", codeName,
                    (unsigned long)code, addr, (unsigned long)tid);

        char modPath[MAX_PATH] = {0};
        DWORD modBase = 0;
        DWORD modOff = 0;
        if (startup_addr_module(addr, modPath, sizeof(modPath), &modBase, &modOff)) {
            startup_log("CRASH", "fault_module base=%08lX+%08lX %s",
                        (unsigned long)modBase, (unsigned long)modOff, modPath);
        } else {
            startup_log("CRASH", "fault_module (unresolved) addr=%p", addr);
        }

        if (rec->NumberParameters >= 2 && code == EXCEPTION_ACCESS_VIOLATION) {
            const char* op = rec->ExceptionInformation[0] == 0 ? "read" :
                             rec->ExceptionInformation[0] == 1 ? "write" :
                             rec->ExceptionInformation[0] == 8 ? "DEP" : "other";
            startup_log("CRASH", "av_op=%s target=%p",
                        op, (void*)(uintptr_t)rec->ExceptionInformation[1]);
        } else if (rec->NumberParameters >= 3 && code == EXCEPTION_IN_PAGE_ERROR) {
            startup_log("CRASH", "in_page target=%p status=0x%lX",
                        (void*)(uintptr_t)rec->ExceptionInformation[1],
                        (unsigned long)rec->ExceptionInformation[2]);
        }

        if (ctx) {
            startup_log("CRASH",
                        "ctx EIP=%08lX ESP=%08lX EBP=%08lX EAX=%08lX EBX=%08lX "
                        "ECX=%08lX EDX=%08lX ESI=%08lX EDI=%08lX",
                        (unsigned long)ctx->Eip, (unsigned long)ctx->Esp,
                        (unsigned long)ctx->Ebp, (unsigned long)ctx->Eax,
                        (unsigned long)ctx->Ebx, (unsigned long)ctx->Ecx,
                        (unsigned long)ctx->Edx, (unsigned long)ctx->Esi,
                        (unsigned long)ctx->Edi);
            startup_log_stack_trace(ctx);
        }

        if (gStartupLogFp) fflush(gStartupLogFp);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (gStartupLogFp) {
            fprintf(gStartupLogFp, "[CRASH] handler fault while logging\n");
            fflush(gStartupLogFp);
        }
    }

    InterlockedExchange(&gInCrashLog, 0);
}

static bool startup_addr_module(void* addr, char* path, size_t pathSize,
                                DWORD* outBase, DWORD* outOff)
{
    if (!addr || !path || !outBase || !outOff) return false;
    HMODULE mod = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &mod)) {
        return false;
    }
    DWORD got = GetModuleFileNameA(mod, path, (DWORD)pathSize);
    if (!got) return false;
    *outBase = (DWORD)(uintptr_t)mod;
    *outOff = (DWORD)((uintptr_t)addr - (uintptr_t)mod);
    return true;
}

static void startup_log_stack_frame(int index, DWORD pc)
{
    if (!pc || pc < 0x10000) return;
    char modPath[MAX_PATH] = {0};
    DWORD modBase = 0;
    DWORD modOff = 0;
    if (startup_addr_module((void*)(uintptr_t)pc, modPath, sizeof(modPath),
                            &modBase, &modOff)) {
        const char* slash = strrchr(modPath, '\\');
        const char* name = slash ? slash + 1 : modPath;
        startup_log("STACK", "#%02d pc=%08lX %s+%08lX",
                    index, (unsigned long)pc, name, (unsigned long)modOff);
    } else {
        startup_log("STACK", "#%02d pc=%08lX (no module)", index, (unsigned long)pc);
    }
}

static void startup_log_stack_trace(CONTEXT* ctx)
{
    if (!ctx) return;
    startup_log_stack_frame(0, ctx->Eip);

    DWORD ebp = ctx->Ebp;
    for (int i = 1; i < 24; ++i) {
        if (!ebp || ebp < 0x10000) break;
        __try {
            DWORD* frame = (DWORD*)(uintptr_t)ebp;
            DWORD nextEbp = frame[0];
            DWORD retAddr = frame[1];
            if (!retAddr || retAddr < 0x10000) break;
            startup_log_stack_frame(i, retAddr);
            if (nextEbp <= ebp) break;
            ebp = nextEbp;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            startup_log("STACK", "walk aborted at frame %d (stack unreadable)", i);
            break;
        }
    }
}

static bool startup_try_reset_stack_overflow()
{
    typedef int (__cdecl *FnResetStkOflw)(void);
    static FnResetStkOflw pReset = nullptr;
    if (!pReset) {
        HMODULE crt = GetModuleHandleA("msvcrt.dll");
        if (!crt) crt = GetModuleHandleA("ucrtbase.dll");
        if (crt) pReset = (FnResetStkOflw)GetProcAddress(crt, "_resetstkoflw");
    }
    if (!pReset) return false;
    return pReset() != 0;
}

static LONG WINAPI StartupUnhandledFilter(EXCEPTION_POINTERS* ep)
{
    if (ep && ep->ExceptionRecord &&
        ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        startup_try_reset_stack_overflow();
    }
    startup_log_crash(ep, "unhandled");
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG CALLBACK StartupVectoredHandler(PEXCEPTION_POINTERS ep)
{
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION ||
        code == EXCEPTION_STACK_OVERFLOW ||
        code == EXCEPTION_ILLEGAL_INSTRUCTION ||
        code == EXCEPTION_INT_DIVIDE_BY_ZERO ||
        code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED ||
        code == EXCEPTION_DATATYPE_MISALIGNMENT ||
        code == EXCEPTION_IN_PAGE_ERROR ||
        code == EXCEPTION_PRIV_INSTRUCTION) {
        if (code == EXCEPTION_STACK_OVERFLOW)
            startup_try_reset_stack_overflow();
        startup_log_crash(ep, "vectored");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

typedef VOID (WINAPI *FnExitProcess)(UINT);
static FnExitProcess gRealExitProcess = nullptr;
static BYTE*         gTrampolineExitProcess = nullptr;

static VOID WINAPI MyExitProcess(UINT uExitCode)
{
    startup_log("EXIT",
                "ExitProcess code=%u uptime=%lums "
                "login_req=%ld login_rsp=%ld home_req=%ld home_rsp=%ld main_wnd=%ld",
                (unsigned)uExitCode,
                (unsigned long)(GetTickCount() - gStartupTick),
                gPhaseLoginReq, gPhaseLoginRsp,
                gPhaseHomeReq, gPhaseHomeRsp, gPhaseMainWnd);
    if (gStartupLogFp) {
        fflush(gStartupLogFp);
        fclose(gStartupLogFp);
        gStartupLogFp = nullptr;
        gStartupLogReady = false;
    }
    if (gRealExitProcess)
        gRealExitProcess(uExitCode);
}

static void startup_install_handlers()
{
    typedef BOOL (WINAPI *FnSetThreadStackGuarantee)(PULONG);
    HMODULE hK32 = GetModuleHandleA("kernel32.dll");
    if (hK32) {
        auto pGuarantee = (FnSetThreadStackGuarantee)GetProcAddress(
            hK32, "SetThreadStackGuarantee");
        if (pGuarantee) {
            ULONG reserve = 256 * 1024;
            if (pGuarantee(&reserve))
                startup_log("INIT", "SetThreadStackGuarantee=%lu bytes", (unsigned long)reserve);
        }
    }

    PVOID veh = AddVectoredExceptionHandler(1, StartupVectoredHandler);
    SetUnhandledExceptionFilter(StartupUnhandledFilter);
    startup_log("INIT", "crash handlers installed veh=%p", veh);

    if (!hK32) return;
    void* pExit = (void*)GetProcAddress(hK32, "ExitProcess");
    if (pExit && install_inline_hook(pExit, (void*)MyExitProcess,
                                       gTrampolineExitProcess)) {
        gRealExitProcess = (FnExitProcess)gTrampolineExitProcess;
        startup_log("INIT", "hooked ExitProcess @ %p", pExit);
    } else {
        startup_log("WARN", "hook ExitProcess failed");
    }
}

static unsigned long redir_orig_addr()
{
    if (gRedirOrigAddr) return gRedirOrigAddr;
    return inet_addr(REDIR_ORIG_IP);
}

static unsigned long relay_listen_addr()
{
    if (gRelayListenAddr) return gRelayListenAddr;
    return inet_addr(RELAY_LISTEN_IP);
}

static unsigned long redir_new_addr()
{
    if (gRedirNewAddr) return gRedirNewAddr;
    return inet_addr(REDIR_NEW_IP);
}

static void init_redir_addrs()
{
    if (!gRealInetAddr) return;
    gRedirOrigAddr = gRealInetAddr(REDIR_ORIG_IP);
    gRelayListenAddr = gRealInetAddr(RELAY_LISTEN_IP);
    gRedirNewAddr = gRealInetAddr(REDIR_NEW_IP);
    log_note("redir addrs orig=0x%08lX relay=0x%08lX new=0x%08lX",
             gRedirOrigAddr, gRelayListenAddr, gRedirNewAddr);
}

struct RelayPair {
    SOCKET client;
    SOCKET appSock;
};

static bool relay_connect_backend(SOCKET backend)
{
    sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = redir_new_addr();
    dst.sin_port = htons(REDIR_NEW_PORT);
    int rc = gRealConnect ? gRealConnect(backend, (sockaddr*)&dst, sizeof(dst))
                          : connect(backend, (sockaddr*)&dst, sizeof(dst));
    if (rc != 0) {
        log_note("RELAY backend connect FAILED err=%d", WSAGetLastError());
        return false;
    }
    return true;
}

static SOCKET relay_open_backend()
{
    SOCKET backend = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (backend == INVALID_SOCKET || !relay_connect_backend(backend)) {
        if (backend != INVALID_SOCKET) closesocket(backend);
        return INVALID_SOCKET;
    }
    return backend;
}

static bool relay_send_all(SOCKET s, const char* data, int len)
{
    if (!data || len <= 0) return true;
    typedef int (WINAPI *FnSend)(SOCKET, const char*, int, int);
    FnSend fn = gRealSend ? (FnSend)gRealSend : send;
    int off = 0;
    while (off < len) {
        int sent = fn(s, data + off, len - off, 0);
        if (sent <= 0) {
            log_note("RELAY send FAILED sock=%u sent=%d/%d err=%d",
                     (unsigned)s, off, len, WSAGetLastError());
            return false;
        }
        off += sent;
    }
    return true;
}

static bool rewrite_outbound(SOCKET s, const std::string& body,
                             std::string& out,
                             const char*& whyOut,
                             bool& holdBack);
static bool relay_forward_client(SOCKET client, SOCKET backend,
                                 const char* data, int len);

static bool relay_deliver_to_app(SOCKET client, const char* data, int len);

static bool relay_response_to_client(SOCKET client, const char* data, int len)
{
    return relay_send_all(client, data, len);
}

static SRWLOCK gKl8HistoryLock = SRWLOCK_INIT;
static std::set<std::string> gKl8HistorySingleSerials;
static std::set<int> gKl8HistorySingleRowYs;

static void kl8_history_add_serial(const std::string& serial)
{
    if (serial.empty()) return;
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    gKl8HistorySingleSerials.insert(serial);
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
}

static bool kl8_history_has_serial(const std::string& serial)
{
    AcquireSRWLockShared(&gKl8HistoryLock);
    bool found = gKl8HistorySingleSerials.find(serial) !=
                 gKl8HistorySingleSerials.end();
    ReleaseSRWLockShared(&gKl8HistoryLock);
    return found;
}

static void kl8_history_add_row_y(int y)
{
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    gKl8HistorySingleRowYs.insert(y);
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
}

static bool kl8_history_has_row_y(int y)
{
    AcquireSRWLockShared(&gKl8HistoryLock);
    bool found = gKl8HistorySingleRowYs.find(y) !=
                 gKl8HistorySingleRowYs.end();
    ReleaseSRWLockShared(&gKl8HistoryLock);
    return found;
}

// ------------------------------------------------------------------
// 打印历史弹窗里, 单元格是按列从左到右依次 TextOut 出来的(流水号/时间/
// 金额/玩法/号码/最高赔/注数/已卖/...)。玩法列命中"选五复式"(=前面已
// 重定向识别出的那一行)那一刻起, 后续几个 TextOut 调用相对位置就固定了:
// 第 0 个是号码, 第 2 个是注数。用这个相对计数代替猜测 X 坐标, 同时把
// 命中"玩法"之前最后一次看到的纯数字/小数文本记成"金额", 换算成注数
// (每注 2 元)供号码/注数两列展示用。
struct Kl8HistoryRowState {
    std::string lastNumeric; // 玩法列之前最后一个"纯数字/小数"文本 = 金额
    int afterAnchor = -1;    // -1 = 本轮还没画到玩法列; >=0 = 玩法列之后第几次调用
    int zhu = 1;             // 金额/2, 命中玩法列那一刻锁定
};
static std::map<int, Kl8HistoryRowState> gKl8HistoryRowState;

static void kl8_history_reset_row(int y)
{
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    gKl8HistoryRowState[y] = Kl8HistoryRowState{};
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
}

static bool kl8_history_looks_numeric(const std::string& s)
{
    if (s.empty()) return false;
    bool dot = false;
    for (char ch : s) {
        if (ch == '.') { if (dot) return false; dot = true; continue; }
        if (ch < '0' || ch > '9') return false;
    }
    return true;
}

static void kl8_history_note_numeric(int y, const std::string& s)
{
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    auto& st = gKl8HistoryRowState[y];
    if (st.afterAnchor < 0) st.lastNumeric = s;
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
}

static void kl8_history_mark_anchor(int y)
{
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    auto& st = gKl8HistoryRowState[y];
    double amount = st.lastNumeric.empty() ? 0.0 : atof(st.lastNumeric.c_str());
    int zhu = (int)(amount / 2.0 + 0.5);
    st.zhu = zhu > 0 ? zhu : 1;
    st.afterAnchor = 0;
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
}

// 返回玩法列之后第几次调用(0=号码列, 2=注数列, 其它列不处理); -1 表示
// 玩法列还没出现过, 调用方不应改写当前这次 TextOut。
static int kl8_history_next_col(int y, int& zhuOut)
{
    AcquireSRWLockExclusive(&gKl8HistoryLock);
    auto it = gKl8HistoryRowState.find(y);
    int idx = -1;
    zhuOut = 1;
    if (it != gKl8HistoryRowState.end() && it->second.afterAnchor >= 0) {
        idx = it->second.afterAnchor++;
        zhuOut = it->second.zhu;
    }
    ReleaseSRWLockExclusive(&gKl8HistoryLock);
    return idx;
}

// AA 原生"选X复式"号码列在选中数刚好等于选择数(池=选, 只有 1 个组合)
// 时有个渲染 bug: 模板按固定槧位拼接号码, 选够的槧位后面跟着一串没填数字
// 的空槧位(表现为连续逗号), 注数也没算出来, 画出类似
// "【12,11,13,45,22,,,,,×注】" 的半截文本(×和注之间没有数字)。
// 只认"×注"紧挨着(中间没数字)这个特征, 不碰任何正常单元格。
static bool kl8_history_fix_number_cell(const char* text, int len, int zhu, std::string& out)
{
    if (!text || len <= 0) return false;
    std::string s(text, len);

    char times[16] = {0};
    WideCharToMultiByte(CP_ACP, 0, L"\x00D7", -1, times, sizeof(times), NULL, NULL);
    char zhuChar[16] = {0};
    WideCharToMultiByte(CP_ACP, 0, L"\x6CE8", -1, zhuChar, sizeof(zhuChar), NULL, NULL);
    std::string marker = std::string(times) + zhuChar; // "×注"(中间没数字)

    size_t markerPos = s.find(marker);
    if (markerPos == std::string::npos) return false;

    size_t start = markerPos;
    while (start > 0) {
        char ch = s[start - 1];
        if ((ch >= '0' && ch <= '9') || ch == ',') { --start; continue; }
        break;
    }
    if (start >= markerPos) return false;

    std::string numsPart = s.substr(start, markerPos - start);
    while (!numsPart.empty() && numsPart.back() == ',') numsPart.pop_back();
    if (numsPart.empty()) return false;

    std::string prefix = s.substr(0, start);
    std::string suffix = s.substr(markerPos + marker.size());
    out = prefix + numsPart + times + std::to_string(zhu) + zhuChar + suffix;
    return true;
}

// 宽字符(Unicode)版本, 供 TextOutW/ExtTextOutW 用。实测历史弹窗表格实际
// 走的是 DrawTextA(ANSI)路径, 这两个宽字符 API 目前用不上, 保留是为了
// 万一其它窗口走 Unicode 绘制时也能按同样规则改写。
static const wchar_t kWideXuan5Fushi[]  = L"\x9009\x4e94\x590d\x5f0f";  // 选五复式
static const wchar_t kWideXuan5Danshi[] = L"\x9009\x4e94\x5355\x5f0f";  // 选五单式

static bool kl8_wide_is_ascii_digits_dot(const wchar_t* s, int len)
{
    if (!s || len <= 0) return false;
    bool dot = false;
    for (int i = 0; i < len; ++i) {
        wchar_t ch = s[i];
        if (ch == L'.') { if (dot) return false; dot = true; continue; }
        if (ch < L'0' || ch > L'9') return false;
    }
    return true;
}

static std::string kl8_wide_ascii_to_narrow(const wchar_t* s, int len)
{
    std::string out;
    out.reserve(len);
    for (int i = 0; i < len; ++i) out += (char)s[i];
    return out;
}

static bool kl8_history_fix_number_cell_w(const wchar_t* text, int len, int zhu, std::wstring& out)
{
    if (!text || len <= 0) return false;
    std::wstring s(text, len);
    static const wchar_t kMarker[] = { 0x00D7, 0x6CE8, 0 }; // "×注"(中间没数字)

    size_t markerPos = s.find(kMarker);
    if (markerPos == std::wstring::npos) return false;

    size_t start = markerPos;
    while (start > 0) {
        wchar_t ch = s[start - 1];
        if ((ch >= L'0' && ch <= L'9') || ch == L',') { --start; continue; }
        break;
    }
    if (start >= markerPos) return false;

    std::wstring numsPart = s.substr(start, markerPos - start);
    while (!numsPart.empty() && numsPart.back() == L',') numsPart.pop_back();
    if (numsPart.empty()) return false;

    std::wstring prefix = s.substr(0, start);
    std::wstring suffix = s.substr(markerPos + 2);
    out = prefix + numsPart + wchar_t(0x00D7) + std::to_wstring(zhu) + wchar_t(0x6CE8) + suffix;
    return true;
}

static bool kl8_patch_history_response(std::string& response)
{
    if (response.find("combination_zuigaopei") == std::string::npos)
        return false;

    static const char kSingleEscaped[] = "\\u9009\\u4e94\\u5355\\u5f0f";
    static const char kFushiEscaped[]  = "\\u9009\\u4e94\\u590d\\u5f0f";
    bool changed = false;
    size_t pos = 0;
    while ((pos = response.find(kSingleEscaped, pos)) != std::string::npos) {
        size_t objectStart = response.rfind('{', pos);
        size_t serialKey = objectStart == std::string::npos
            ? std::string::npos
            : response.find("\"serial_number\":\"", objectStart);
        if (serialKey != std::string::npos && serialKey < pos) {
            serialKey += strlen("\"serial_number\":\"");
            size_t serialEnd = response.find('"', serialKey);
            if (serialEnd != std::string::npos && serialEnd < pos)
                kl8_history_add_serial(response.substr(serialKey, serialEnd - serialKey));
        }
        response.replace(pos, strlen(kSingleEscaped), kFushiEscaped);
        pos += strlen(kFushiEscaped);
        changed = true;
    }
    return changed;
}

// ------------------------------------------------------------------
// Backend HTTP response reassembly.
//
// relay_pump_backend() hands us whatever recv() happened to return for
// the backend socket, in chunks up to 8KB. The mock backend's
// huoqulishiliebiao.php response (打印历史/号码列 data) easily exceeds
// that once more than a handful of rows are returned, so the JSON gets
// split across multiple recv() calls. kl8_patch_history_response() does
// a plain byte-string search for "combination_zuigaopei" (present once,
// near the top of the JSON) and for each "选五单式" occurrence -- if
// either of those ever straddles a chunk boundary, or ends up in a
// different chunk than "combination_zuigaopei", the rewrite silently
// no-ops for that response/row and AA falls back to its own (blank)
// unknown-playtype rendering. Buffer per-client until we have the full
// Content-Length-declared body, then patch+forward exactly once.
static CRITICAL_SECTION gRelayRespReasmCs;
static bool             gRelayRespReasmReady = false;
static std::map<SOCKET, std::string> g_relayRespReasmPending;

static void relay_resp_reasm_init()
{
    if (gRelayRespReasmReady) return;
    InitializeCriticalSection(&gRelayRespReasmCs);
    gRelayRespReasmReady = true;
}

static void relay_resp_reasm_clear(SOCKET client)
{
    if (!gRelayRespReasmReady) return;
    EnterCriticalSection(&gRelayRespReasmCs);
    g_relayRespReasmPending.erase(client);
    LeaveCriticalSection(&gRelayRespReasmCs);
}

static bool ci_equal_at(const std::string& hay, size_t pos, const char* needle, size_t needleLen)
{
    if (pos + needleLen > hay.size()) return false;
    for (size_t i = 0; i < needleLen; ++i) {
        char a = hay[pos + i];
        char b = needle[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static size_t find_ci(const std::string& hay, const char* needle)
{
    size_t needleLen = strlen(needle);
    if (needleLen == 0 || hay.size() < needleLen) return std::string::npos;
    for (size_t i = 0; i + needleLen <= hay.size(); ++i) {
        if (ci_equal_at(hay, i, needle, needleLen)) return i;
    }
    return std::string::npos;
}

static long parse_response_content_length(const std::string& headers)
{
    size_t p = find_ci(headers, "Content-Length:");
    if (p == std::string::npos) return -1;
    p += strlen("Content-Length:");
    while (p < headers.size() && (headers[p] == ' ' || headers[p] == '\t')) ++p;
    long v = 0;
    bool any = false;
    while (p < headers.size() && headers[p] >= '0' && headers[p] <= '9') {
        v = v * 10 + (headers[p] - '0');
        ++p;
        any = true;
    }
    return any ? v : -1;
}

static bool relay_deliver_backend_response(SOCKET client, const char* data, int len)
{
    relay_resp_reasm_init();

    EnterCriticalSection(&gRelayRespReasmCs);
    std::string pending = std::move(g_relayRespReasmPending[client]);
    g_relayRespReasmPending.erase(client);
    LeaveCriticalSection(&gRelayRespReasmCs);

    pending.append(data, (size_t)len);

    std::vector<std::string> readyMessages;
    bool fallbackFlush = false;

    for (;;) {
        size_t sep = pending.find("\r\n\r\n");
        if (sep == std::string::npos) {
            // Header block itself split across recv() calls (or this
            // chunk isn't HTTP-framed at all) -- keep buffering, but
            // don't stall forever if something is malformed.
            if (pending.size() > 4 * 1024 * 1024) fallbackFlush = true;
            break;
        }

        std::string headers = pending.substr(0, sep + 4);
        long contentLen = parse_response_content_length(headers);
        size_t bodyStart = sep + 4;

        if (contentLen < 0) {
            // No Content-Length we can trust (chunked/streaming/etc.) --
            // fall back to forwarding immediately, same as the old
            // unconditional per-chunk behaviour.
            fallbackFlush = true;
            break;
        }
        if (pending.size() < bodyStart + (size_t)contentLen)
            break; // body still incomplete; wait for the next recv()

        std::string body = pending.substr(bodyStart, (size_t)contentLen);
        if (kl8_patch_history_response(body))
            log_note("KL8 history response patched single -> native fushi renderer");
        readyMessages.push_back(headers + body);
        pending.erase(0, bodyStart + (size_t)contentLen);
    }

    if (fallbackFlush && !pending.empty()) {
        std::string body = std::move(pending);
        pending.clear();
        if (kl8_patch_history_response(body))
            log_note("KL8 history response patched single -> native fushi renderer (fallback)");
        readyMessages.push_back(std::move(body));
    }

    if (!pending.empty()) {
        EnterCriticalSection(&gRelayRespReasmCs);
        g_relayRespReasmPending[client] = std::move(pending);
        LeaveCriticalSection(&gRelayRespReasmCs);
    }

    for (auto& msg : readyMessages) {
        bool ok = relay_deliver_to_app(client, msg.data(), (int)msg.size()) ||
                  relay_response_to_client(client, msg.data(), (int)msg.size());
        if (!ok) return false;
    }
    return true;
}

static void relay_pump_backend(SOCKET client, SOCKET backend)
{
    DWORD to = 15000;
    setsockopt(backend, SOL_SOCKET, SO_RCVTIMEO, (char*)&to, sizeof(to));
    char buf[8192];
    for (;;) {
        int n = gRealRecv ? gRealRecv(backend, buf, sizeof(buf), 0)
                          : recv(backend, buf, sizeof(buf), 0);
        if (n > 0) {
            log_verbose("RELAY backend->client bytes=%d client_sock=%u",
                     n, (unsigned)client);
            if (!relay_deliver_backend_response(client, buf, n)) break;
            if (n < (int)sizeof(buf)) break;
            continue;
        }
        if (n == 0) {
            log_verbose("RELAY backend EOF client_sock=%u", (unsigned)client);
            break;
        }
        log_note("RELAY backend recv err=%d client_sock=%u", WSAGetLastError(),
                 (unsigned)client);
        break;
    }
}

static DWORD WINAPI RelayWorker(LPVOID param)
{
    RelayPair* rp = (RelayPair*)param;
    SOCKET client = rp->client;
    SOCKET appSock = rp->appSock;
    delete rp;

    SOCKET backend = relay_open_backend();
    if (backend == INVALID_SOCKET) {
        closesocket(client);
        return 0;
    }
    log_note("RELAY session client_sock=%u backend_sock=%u app_sock=%u",
             (unsigned)client, (unsigned)backend, (unsigned)appSock);

    char buf[8192];
    bool forwarded = false;
    for (int waitRound = 0; waitRound < 50 && !forwarded; ++waitRound) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(client, &rfds);
        timeval tv = {0, 100000};
        int sr = select((int)client + 1, &rfds, NULL, NULL, &tv);
        if (sr <= 0) continue;
        int n = gRealRecv ? gRealRecv(client, buf, sizeof(buf), 0)
                          : recv(client, buf, sizeof(buf), 0);
        if (n > 0) {
            if (!relay_forward_client(client, backend, buf, n)) break;
            log_note("RELAY client->backend bytes=%d", n);
            forwarded = true;
            break;
        }
        if (n == 0) break;
        log_note("RELAY client recv err=%d sock=%u", WSAGetLastError(), (unsigned)client);
        break;
    }

    if (forwarded)
        relay_pump_backend(client, backend);

    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(client, &rfds);
        SOCKET mx = client;
        if (backend != INVALID_SOCKET) {
            FD_SET(backend, &rfds);
            if (backend > mx) mx = backend;
        }
        timeval tv = {60, 0};
        int sr = select((int)mx + 1, &rfds, NULL, NULL, &tv);
        if (sr == 0) {
            log_verbose("RELAY select timeout client_sock=%u", (unsigned)client);
            break;
        }
        if (sr < 0) {
            log_note("RELAY select err=%d client_sock=%u", WSAGetLastError(), (unsigned)client);
            break;
        }
        bool clientDead = false;
        if (FD_ISSET(client, &rfds)) {
            int n = gRealRecv ? gRealRecv(client, buf, sizeof(buf), 0)
                              : recv(client, buf, sizeof(buf), 0);
            if (n > 0) {
                if (backend == INVALID_SOCKET) {
                    backend = relay_open_backend();
                    if (backend == INVALID_SOCKET) break;
                    log_note("RELAY backend reconnected sock=%u client_sock=%u",
                             (unsigned)backend, (unsigned)client);
                }
                log_verbose("RELAY client->backend bytes=%d", n);
                if (!relay_forward_client(client, backend, buf, n)) break;
            } else {
                log_verbose("RELAY client closed/err n=%d err=%d", n, WSAGetLastError());
                clientDead = true;
            }
        }
        if (backend != INVALID_SOCKET && FD_ISSET(backend, &rfds)) {
            int n = gRealRecv ? gRealRecv(backend, buf, sizeof(buf), 0)
                              : recv(backend, buf, sizeof(buf), 0);
            if (n <= 0) {
                log_verbose("RELAY backend EOF client_sock=%u (keep client open)",
                         (unsigned)client);
                closesocket(backend);
                backend = INVALID_SOCKET;
                // Any partially-buffered response tied to this (now dead)
                // backend connection can never be completed; drop it so a
                // future reconnect's bytes don't get wrongly appended
                // after stale leftovers.
                relay_resp_reasm_clear(client);
            } else {
                log_verbose("RELAY backend->client bytes=%d client_sock=%u",
                         n, (unsigned)client);
                if (!relay_deliver_backend_response(client, buf, n)) break;
            }
        }
        if (clientDead) break;
    }
    if (backend != INVALID_SOCKET) closesocket(backend);
    closesocket(client);
    relay_resp_reasm_clear(client);
    return 0;
}

static DWORD WINAPI RelayThread(LPVOID)
{
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) return 1;
    BOOL reuse = TRUE;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));
    sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = relay_listen_addr();
    addr.sin_port = htons(RELAY_LISTEN_PORT);
    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) != 0) {
        log_note("RELAY bind %s:%d FAILED err=%d",
                 RELAY_LISTEN_IP, (int)RELAY_LISTEN_PORT, WSAGetLastError());
        closesocket(listenSock);
        return 1;
    }
    if (listen(listenSock, SOMAXCONN) != 0) {
        closesocket(listenSock);
        return 1;
    }
    InterlockedExchange(&gRelayReady, 1);
    log_note("RELAY listening %s:%d -> %s:%d",
             RELAY_LISTEN_IP, (int)RELAY_LISTEN_PORT,
             REDIR_NEW_IP, (int)REDIR_NEW_PORT);
    for (;;) {
        SOCKET client = accept(listenSock, NULL, NULL);
        if (client == INVALID_SOCKET) continue;
        SOCKET mappedApp = INVALID_SOCKET;
        EnterCriticalSection(&gRelayMapCs);
        if (g_relayLastAppSock != INVALID_SOCKET) {
            g_relayClientToApp[client] = g_relayLastAppSock;
            mappedApp = g_relayLastAppSock;
            g_relayLastAppSock = INVALID_SOCKET;
        }
        LeaveCriticalSection(&gRelayMapCs);
        log_note("RELAY accept client_sock=%u app_sock=%u",
                 (unsigned)client, (unsigned)mappedApp);
        RelayPair* rp = new RelayPair{client, mappedApp};
        HANDLE ht = CreateThread(NULL, 0, RelayWorker, rp, 0, NULL);
        if (ht) CloseHandle(ht);
        else {
            closesocket(client);
            delete rp;
        }
    }
}

static void relay_start()
{
    HANDLE ht = CreateThread(NULL, 0, RelayThread, NULL, 0, NULL);
    if (ht) CloseHandle(ht);
    for (int i = 0; i < 50 && !gRelayReady; ++i) Sleep(20);
}

// ============================================================
// Server error scrubber (kills "机器码不存在" banners just in case)
// ============================================================
static const char kErrorSubstr[] =
    "\xBB\xFA\xC6\xF7\xC2\xEB\xB2\xBB\xB4\xE6\xD4\xDA";  // GBK '机器码不存在'

static BOOL CALLBACK ScrubChildProc(HWND hwnd, LPARAM)
{
    char text[256] = {0};
    GetWindowTextA(hwnd, text, sizeof(text));
    if (text[0] && strstr(text, kErrorSubstr)) {
        wchar_t wtext[256] = {0};
        MultiByteToWideChar(CP_ACP, 0, text, -1, wtext, 256);
        char utf8[512] = {0};
        WideCharToMultiByte(CP_UTF8, 0, wtext, -1, utf8, 512, NULL, NULL);
        log_note("SCRUB about to blank dialog text (utf8): %s", utf8);
        SetWindowTextA(hwnd, "");
        ShowWindow(hwnd, SW_HIDE);
        HWND dlg = GetParent(hwnd);
        for (int i = 0; i < 8 && dlg; ++i) {
            char cls[64] = {0};
            GetClassNameA(dlg, cls, sizeof(cls));
            if (strcmp(cls, "#32770") == 0) {
                PostMessage(dlg, WM_CLOSE, 0, 0);
                break;
            }
            dlg = GetParent(dlg);
        }
    }
    return TRUE;
}

static BOOL CALLBACK ScrubTopProc(HWND hwnd, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    EnumChildWindows(hwnd, ScrubChildProc, 0);
    return TRUE;
}

static DWORD WINAPI ScrubberThread(LPVOID)
{
    for (;;) {
        EnumWindows(ScrubTopProc, 0);
        Sleep(250);
    }
}

// ============================================================
// String_code / Ticket_code position-template fixer.
//
// The original AA.exe generator always assigns letter-vs-digit by a fixed
// per-slot template (verified empirically: "串码" always comes out as
// LDDD-DLDD-LDDL-LDDL-LDDL-LDDL-LDDL regardless of restart), not a uniform
// pick across the full hex alphabet at every position. Since the exact
// generator function was not pinned down statically, we neutralize this at
// the UI + network layer instead: watch the on-screen 串码/验票码 text boxes
// and, whenever AA.exe (re)generates one, overwrite it with a value drawn
// uniformly from 0-9A-F at every character; the outgoing POST body is fixed
// the same way in rewrite_body() below.
// ============================================================
static unsigned int rand_hex_index()
{
    unsigned int r = 0;
    if (rand_s(&r) != 0) r = (unsigned int)GetTickCount() ^ (unsigned int)(ULONG_PTR)&r;
    return r % 16;
}

static std::string gen_random_hex_code(const int* groupLens, size_t groupCount)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (size_t gi = 0; gi < groupCount; ++gi) {
        if (gi) out += '-';
        for (int i = 0; i < groupLens[gi]; ++i)
            out += kHex[rand_hex_index()];
    }
    return out;
}

static std::string gen_string_code()
{
    static const int lens[] = { 4, 4, 4, 4, 4, 4, 4 };
    return gen_random_hex_code(lens, 7);
}

static std::string gen_ticket_code()
{
    static const int lens[] = { 8, 8, 8, 8 };
    return gen_random_hex_code(lens, 4);
}

static bool is_hex_char(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

static bool matches_grouped_hex(const char* s, const int* groupLens, size_t groupCount)
{
    size_t pos = 0;
    size_t n = strlen(s);
    for (size_t gi = 0; gi < groupCount; ++gi) {
        if (gi) {
            if (pos >= n || s[pos] != '-') return false;
            ++pos;
        }
        for (int i = 0; i < groupLens[gi]; ++i) {
            if (pos >= n || !is_hex_char(s[pos])) return false;
            ++pos;
        }
    }
    return pos == n;
}

static bool is_string_code_text(const char* s)
{
    static const int lens[] = { 4, 4, 4, 4, 4, 4, 4 };
    return matches_grouped_hex(s, lens, 7);
}

static bool is_ticket_code_text(const char* s)
{
    static const int lens[] = { 8, 8, 8, 8 };
    return matches_grouped_hex(s, lens, 4);
}

static std::map<HWND, std::string> g_lastAppliedCodeText;

static BOOL CALLBACK CodeFixChildProc(HWND hwnd, LPARAM)
{
    char text[128] = { 0 };
    GetWindowTextA(hwnd, text, sizeof(text));
    if (!text[0]) return TRUE;

    auto it = g_lastAppliedCodeText.find(hwnd);
    if (it != g_lastAppliedCodeText.end() && it->second == text) return TRUE; // already fixed, untouched since

    std::string replacement;
    if (is_string_code_text(text)) replacement = gen_string_code();
    else if (is_ticket_code_text(text)) replacement = gen_ticket_code();
    else return TRUE;

    SetWindowTextA(hwnd, replacement.c_str());
    g_lastAppliedCodeText[hwnd] = replacement;
    return TRUE;
}

static BOOL CALLBACK CodeFixTopProc(HWND hwnd, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    EnumChildWindows(hwnd, CodeFixChildProc, 0);
    return TRUE;
}

static DWORD WINAPI CodeFixerThread(LPVOID)
{
    for (;;) {
        EnumWindows(CodeFixTopProc, 0);
        Sleep(200);
    }
}

// ============================================================
// 快乐8「选五单式」: Combo 注入 + UI 显隐 + 上传/统计改写
//
// AA.exe 内嵌玩法表只有选一~选四单式, 但主窗已有 5 个单式 Edit
// (id 640/670/680/650/660) 与 4 个 "+"。本模块运行时补齐下拉项,
// 选中后强制单式布局, 并在 POST 中保证 playing/number_data/playing_list。
// 关闭: 环境变量 THEME_HOOK_KL8_XUAN5=0
// dump: 环境变量 THEME_HOOK_DUMP_CTRL=1
// ============================================================
static bool gKl8Xuan5Enabled = true;
static bool gKl8DumpCtrl = false;
static volatile long gKl8Xuan5Active = 0; // 当前是否处于(重定向后的)选五单式

// GBK: 选四单式 / 选五单式 / 选五复式 (用于识别快乐8 Combo)
static const char kGbkXuan4Danshi[] =
    "\xD1\xA1\xCB\xC4\xB5\xA5\xCA\xBD";
static const char kGbkXuan5Danshi[] =
    "\xD1\xA1\xCE\xE5\xB5\xA5\xCA\xBD";
static const char kUtf8Xuan5Danshi[] =
    "\xE9\x80\x89\xE4\xBA\x94\xE5\x8D\x95\xE5\xBC\x8F";
static const char kGbkXuan5Fushi[] =
    "\xD1\xA1\xCE\xE5\xB8\xB4\xCA\xBD";
static const char kGbkXuan2Fushi[] =
    "\xD1\xA1\xB6\xFE\xB8\xB4\xCA\xBD";

// ------------------------------------------------------------------
// 快乐8面板"玩法:"下拉 id=1710 (从实机 CTRL dump 里核对过的真实控件)。
// AA 原生就有"选五复式"这一项, 号码填在它自己管理的 5 格里
// (kKl8FushiEditIds, 配 4 个"+"号 kKl8FushiPlusIds 用来加到 6 个及以上)。
// "选五单式" = 只用这 5 格、不点"+", 让 AA 走它自己完全原生的选五复式
// 逻辑(组合数 C(5,5)=1, 等价于单式 1 注), 见 kl8_maybe_redirect_to_fushi5。
static const int kKl8QtyLabelId = 1900;
static const int kKl8QtyEditId  = 1910;
static const int kKl8FushiEditIds[] = { 1680, 1660, 1730, 1760, 1740 };
static const int kKl8FushiPlusIds[] = { 1670, 1720, 1770, 1750 };
static const int kKl8FushiExtraEditIds[] = { 1850, 1830, 1860, 1800, 1780 };
static const int kKl8FushiExtraPlusIds[] = { 1840, 1820, 1810, 1790 };
static const int kKl8PlayComboIds[] = { 750, 770, 1550, 1710, 1970 };

static HWND kl8_find_main_wnd()
{
    StartupMainWndSearch ctx = { GetCurrentProcessId(), NULL };
    EnumWindows(StartupFindMainWnd, (LPARAM)&ctx);
    return ctx.hwnd;
}

static HWND kl8_find_by_id(HWND parent, int id)
{
    if (!parent) return nullptr;
    struct Ctx { int id; HWND result; } ctx = { id, nullptr };
    EnumChildWindows(parent, [](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        if (GetDlgCtrlID(hwnd) == c->id) { c->result = hwnd; return FALSE; }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.result;
}

static void kl8_show(HWND h, bool show)
{
    if (!h) return;
    ShowWindow(h, show ? SW_SHOW : SW_HIDE);
}

static bool kl8_combo_has_text(HWND combo, const char* text)
{
    if (!combo || !text) return false;
    int idx = (int)SendMessageA(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)text);
    return idx != CB_ERR;
}

static bool kl8_combo_looks_like_kl8(HWND combo)
{
    return kl8_combo_has_text(combo, kGbkXuan4Danshi) ||
           kl8_combo_has_text(combo, kGbkXuan5Fushi) ||
           kl8_combo_has_text(combo, kGbkXuan2Fushi);
}

static bool kl8_inject_xuan5_danshi(HWND combo)
{
    if (!combo || !IsWindow(combo)) return false;
    // 下拉列表展开浏览期间绝不能改列表内容, 否则用户正在滑的这份列表
    // 被我们在背后插了一条, 表现就是选中项莫名其妙跳一下。
    if (SendMessageA(combo, CB_GETDROPPEDSTATE, 0, 0)) return false;
    if (!kl8_combo_looks_like_kl8(combo)) return false;
    if (kl8_combo_has_text(combo, kGbkXuan5Danshi)) return false;

    int after = (int)SendMessageA(combo, CB_FINDSTRINGEXACT, (WPARAM)-1,
                                  (LPARAM)kGbkXuan4Danshi);
    LRESULT r;
    if (after != CB_ERR)
        r = SendMessageA(combo, CB_INSERTSTRING, (WPARAM)(after + 1),
                         (LPARAM)kGbkXuan5Danshi);
    else
        r = SendMessageA(combo, CB_ADDSTRING, 0, (LPARAM)kGbkXuan5Danshi);

    if (r == CB_ERR || r == CB_ERRSPACE) {
        log_note("KL8 inject FAILED combo=%p", (void*)combo);
        return false;
    }
    log_note("KL8 injected 选五单式 into combo=%p id=%d at %ld",
             (void*)combo, GetDlgCtrlID(combo), (long)r);
    return true;
}

static void kl8_inject_all(HWND main)
{
    if (!main) return;
    for (int id : kKl8PlayComboIds) {
        HWND c = kl8_find_by_id(main, id);
        if (c) kl8_inject_xuan5_danshi(c);
    }
    // 兜底: 枚举所有 ComboBox
    EnumChildWindows(main, [](HWND hwnd, LPARAM) -> BOOL {
        char cls[64] = {0};
        GetClassNameA(hwnd, cls, sizeof(cls));
        if (_stricmp(cls, "ComboBox") == 0 || _stricmp(cls, "ComboBoxEx32") == 0)
            kl8_inject_xuan5_danshi(hwnd);
        return TRUE;
    }, 0);
}

static HWND kl8_find_visible_play_combo(HWND main)
{
    if (!main) return nullptr;
    for (int id : kKl8PlayComboIds) {
        HWND c = kl8_find_by_id(main, id);
        if (c && IsWindowVisible(c) && kl8_combo_looks_like_kl8(c))
            return c;
    }
    HWND found = nullptr;
    EnumChildWindows(main, [](HWND hwnd, LPARAM lp) -> BOOL {
        HWND* out = (HWND*)lp;
        if (!IsWindowVisible(hwnd)) return TRUE;
        char cls[64] = {0};
        GetClassNameA(hwnd, cls, sizeof(cls));
        if (_stricmp(cls, "ComboBox") != 0) return TRUE;
        if (kl8_combo_looks_like_kl8(hwnd)) { *out = hwnd; return FALSE; }
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

// 现在号码始终填在 AA 自己原生管理的"选五复式"那 5 格里(kKl8FushiEditIds),
// AA 收到的是它完全认识的 combo index, 哪一行输入框该显示/该隐藏全部由它
// 自己原生处理, 不用再猜任何 ID 或几何范围。这里只做一件事: 把复式行的
// 4 个"+"号藏起来, 不让用户点出第 6 个号码框, 保住"单式=1 组合"的语义;
// 离开时把"+"号还回去, 让它照常是一个功能完整的原生"选五复式"。
static void kl8_apply_fushi5_lock(HWND main, bool active)
{
    if (!main) return;
    for (int id : kKl8FushiPlusIds)
        kl8_show(kl8_find_by_id(main, id), !active);
    for (int id : kKl8FushiExtraEditIds)
        kl8_show(kl8_find_by_id(main, id), !active);
    for (int id : kKl8FushiExtraPlusIds)
        kl8_show(kl8_find_by_id(main, id), !active);
}

static void kl8_ensure_qty(HWND main)
{
    HWND h = kl8_find_by_id(main, kKl8QtyEditId);
    if (!h) return;
    char buf[32] = {0};
    GetWindowTextA(h, buf, sizeof(buf));
    if (atoi(buf) > 0) return;

    SetWindowTextA(h, "1");
    HWND parent = GetParent(h);
    if (parent)
        SendMessageA(parent, WM_COMMAND,
                     MAKEWPARAM(kKl8QtyEditId, EN_CHANGE), (LPARAM)h);
}

static int kl8_read_qty(HWND main)
{
    HWND h = kl8_find_by_id(main, kKl8QtyEditId);
    if (!h) return 1;
    char buf[32] = {0};
    GetWindowTextA(h, buf, sizeof(buf));
    int q = atoi(buf);
    return q > 0 ? q : 1;
}

static int kl8_count_filled_single(HWND main)
{
    int n = 0;
    for (int id : kKl8FushiEditIds) {
        HWND h = kl8_find_by_id(main, id);
        if (!h) continue;
        char buf[32] = {0};
        GetWindowTextA(h, buf, sizeof(buf));
        // trim
        char* p = buf;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p) ++n;
    }
    return n;
}

static std::string kl8_build_number_data_json(HWND main)
{
    // 与 new 客户端 flatNumberData panel4 单式一致: 前 N 格号码, 补齐到 31。
    // 号码现在填在 AA 原生"选五复式"那 5 格(kKl8FushiEditIds)里。
    std::string out = "[";
    for (int i = 0; i < 31; ++i) {
        if (i) out += ',';
        out += '"';
        if (i < 5) {
            HWND h = kl8_find_by_id(main, kKl8FushiEditIds[i]);
            char buf[32] = {0};
            if (h) GetWindowTextA(h, buf, sizeof(buf));
            // trim spaces
            char* p = buf;
            while (*p == ' ' || *p == '\t') ++p;
            char* e = p + strlen(p);
            while (e > p && (e[-1] == ' ' || e[-1] == '\t')) --e;
            *e = 0;
            out += p;
        }
        out += '"';
    }
    out += ']';
    return out;
}

static void kl8_dump_ctrl_tree(HWND main, bool force = false)
{
    if (!main || !gLogReady) return;
    if (!force && !gKl8DumpCtrl) return;
    char path[MAX_PATH];
    SYSTEMTIME st; GetLocalTime(&st);
    _snprintf_s(path, _TRUNCATE,
                "%s\\logs\\ctrl-%04d%02d%02d-%02d%02d%02d-pid%lu.log",
                gDllDir, st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond,
                (unsigned long)GetCurrentProcessId());
    FILE* fp = fopen(path, "ab");
    if (!fp) return;
    fprintf(fp, "=== CTRL DUMP main=%p ===\n", (void*)main);
    EnumChildWindows(main, [](HWND hwnd, LPARAM lp) -> BOOL {
        FILE* f = (FILE*)lp;
        char cls[64] = {0}, text[128] = {0};
        GetClassNameA(hwnd, cls, sizeof(cls));
        GetWindowTextA(hwnd, text, sizeof(text));
        RECT rc = {0};
        GetWindowRect(hwnd, &rc);
        POINT tl = { rc.left, rc.top }, br = { rc.right, rc.bottom };
        HWND root = GetAncestor(hwnd, GA_ROOT);
        ScreenToClient(root ? root : hwnd, &tl);
        ScreenToClient(root ? root : hwnd, &br);
        fprintf(f, "  HWND=%p id=%d class=%-16s vis=%d rect=(%ld,%ld,%ld,%ld) text=\"",
                (void*)hwnd, GetDlgCtrlID(hwnd), cls, IsWindowVisible(hwnd) ? 1 : 0,
                tl.x, tl.y, br.x, br.y);
        for (const char* p = text; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') fputc('\\', f);
            if (c >= 0x20) fputc(c, f);
            else fprintf(f, "\\x%02X", c);
        }
        fprintf(f, "\"\n");
        if (_stricmp(cls, "ComboBox") == 0) {
            int n = (int)SendMessageA(hwnd, CB_GETCOUNT, 0, 0);
            fprintf(f, "    Combo items=%d sel=%d\n", n,
                    (int)SendMessageA(hwnd, CB_GETCURSEL, 0, 0));
            for (int i = 0; i < n && i < 32; ++i) {
                char item[128] = {0};
                SendMessageA(hwnd, CB_GETLBTEXT, (WPARAM)i, (LPARAM)item);
                fprintf(f, "      [%d] ", i);
                for (const char* p = item; *p; ++p) fputc((unsigned char)*p, f);
                fputc('\n', f);
            }
        }
        return TRUE;
    }, (LPARAM)fp);
    fclose(fp);
    log_note("KL8 CTRL dump written");
}

// ------------------------------------------------------------------
// 新方案: 不再伪装成「选四单式」骗过打印。改为把用户点的这个注入项直接
// 重定向到 AA 自己原生就认识、且原生就支持 5 个号码的「选五复式」——
// 只填 5 个号码、一个"+"都不点, 组合数 C(5,5)=1, 跟"选五单式"(1注2元)
// 在计算上完全等价。已用不带任何 hook 的原生"选五复式"实测验证过整套
// 录入/定价/打印链路都是好的, 不再需要伪装 combo、补发 EN_CHANGE、
// 打印时 GDI 补号码这些猜测性质的手段, 也不再需要给"开始打印"按钮做
// 子类化(之前那套 WNDPROC 换页逻辑连带的崩溃风险随之一起消除)。
//
// 真实 index 全程停在原生「选五复式」那一项上, 只把它在列表里显示的文字
// 换成「选五单式」(kKl8FushiRedirIdxProp 记住这个 index, 方便离开时把
// 文字换回「选五复式」); AA 收到的 CBN_SELCHANGE 和后续每次编辑框输入,
// 都认为用户在操作一个它完全认识的合法玩法, 不会有任何"未知索引"的分支。
static const char kKl8FushiRedirIdxProp[] = "Kl8FushiRedirIdx"; // 存的是 index+1, 0 表示未设置
static volatile long gKl8NativePrintLabel = 0;
static volatile long gKl8PrintQty = 1;
static volatile long gKl8PrintNumberRowY = -1;
static volatile long gKl8PrintMultiplierX = 335;

static int kl8_get_fushi_redir_idx(HWND combo)
{
    HANDLE h = GetPropA(combo, kKl8FushiRedirIdxProp);
    return h ? ((int)(intptr_t)h - 1) : -1;
}

static bool kl8_replace_combo_item(HWND combo, int idx, const char* text)
{
    if (!combo || !IsWindow(combo) || idx < 0 || !text) return false;
    int curSel = (int)SendMessageA(combo, CB_GETCURSEL, 0, 0);
    if (SendMessageA(combo, CB_DELETESTRING, (WPARAM)idx, 0) == CB_ERR)
        return false;
    if (SendMessageA(combo, CB_INSERTSTRING, (WPARAM)idx, (LPARAM)text) == CB_ERR)
        return false;
    SendMessageA(combo, CB_SETCURSEL, (WPARAM)curSel, 0);
    return true;
}

static void kl8_restore_fushi5_label(HWND combo, int idx)
{
    if (!combo || !IsWindow(combo) || idx < 0) return;
    SendMessageA(combo, CB_DELETESTRING, (WPARAM)idx, 0);
    SendMessageA(combo, CB_INSERTSTRING, (WPARAM)idx, (LPARAM)kGbkXuan5Fushi);
    RemovePropA(combo, kKl8FushiRedirIdxProp);
    log_note("KL8 restore combo=%p idx=%d label -> 选五复式", (void*)combo, idx);
}

// 每轮轮询调用一次。返回 true 表示当前处于"选五单式"(=重定向后的原生
// 选五复式)状态; 返回 false 且之前是重定向状态的话, 顺手把文字改回来。
static bool kl8_maybe_redirect_to_fushi5(HWND combo)
{
    if (!combo || !IsWindow(combo)) return false;
    // 下拉列表展开浏览期间, CB_GETCURSEL 会随鼠标悬停/键盘上下实时变化,
    // 这时候做 CB_SETCURSEL/CB_DELETESTRING 会把用户正在浏览的列表搞乱,
    // 表现就是"选中项一直跳、卡住选不中"。这段时间什么都不做, 只维持上一次
    // 已确定的状态, 等真正选定、下拉收起后再处理。
    if (SendMessageA(combo, CB_GETDROPPEDSTATE, 0, 0))
        return kl8_get_fushi_redir_idx(combo) >= 0;
    int redirIdx = kl8_get_fushi_redir_idx(combo);
    int curSel = (int)SendMessageA(combo, CB_GETCURSEL, 0, 0);
    if (curSel < 0) return false;

    if (redirIdx >= 0 && curSel == redirIdx)
        return true; // 已经是重定向状态, 不用重复处理

    char buf[64] = {0};
    if (SendMessageA(combo, CB_GETLBTEXT, (WPARAM)curSel, (LPARAM)buf) == CB_ERR)
        return false;
    if (strcmp(buf, kGbkXuan5Danshi) != 0) {
        // 用户选中的既不是我们注入的原始项, 也不是重定向后的项 ——
        // 说明已经离开选五单式, 之前若有重定向要还原显示文字。
        if (redirIdx >= 0) kl8_restore_fushi5_label(combo, redirIdx);
        return false;
    }

    // 走到这里: 当前选中项文字是"选五单式", 但 index 还不是已记录的
    // 重定向 index —— 说明这是用户刚点的、我们注入的那个原始假选项,
    // 现在做重定向: 真正选中原生"选五复式", 让 AA 走它自己完全认识的
    // 那一套逻辑, 只是显示文字改回"选五单式"。
    int fushiIdx = (int)SendMessageA(combo, CB_FINDSTRINGEXACT, (WPARAM)-1,
                                      (LPARAM)kGbkXuan5Fushi);
    if (fushiIdx == CB_ERR) {
        log_note("KL8 redirect FAILED: combo=%p 找不到原生选五复式", (void*)combo);
        return false;
    }

    // 先删掉当前这个注入的占位项(跟原生"选五复式"是两个不同的 index),
    // 避免重定向后下拉列表里出现两条重复的"选五单式"。
    int origIdx = curSel;
    if (origIdx != fushiIdx) {
        SendMessageA(combo, CB_DELETESTRING, (WPARAM)origIdx, 0);
        if (origIdx < fushiIdx) --fushiIdx;
    }

    SendMessageA(combo, CB_SETCURSEL, (WPARAM)fushiIdx, 0);
    HWND parent = GetParent(combo);
    if (!parent) parent = GetAncestor(combo, GA_PARENT);
    int cid = GetDlgCtrlID(combo);
    if (parent) {
        SendMessageA(parent, WM_COMMAND, MAKEWPARAM(cid, CBN_SELCHANGE), (LPARAM)combo);
        SendMessageA(parent, WM_COMMAND, MAKEWPARAM(cid, CBN_SELENDOK), (LPARAM)combo);
    }
    SendMessageA(combo, CB_DELETESTRING, (WPARAM)fushiIdx, 0);
    SendMessageA(combo, CB_INSERTSTRING, (WPARAM)fushiIdx, (LPARAM)kGbkXuan5Danshi);
    SendMessageA(combo, CB_SETCURSEL, (WPARAM)fushiIdx, 0);
    SetPropA(combo, kKl8FushiRedirIdxProp, (HANDLE)(intptr_t)(fushiIdx + 1));

    log_note("KL8 redirected combo=%p id=%d -> 原生选五复式(idx=%d), 显示文字改选五单式",
             (void*)combo, cid, fushiIdx);
    return true;
}

static DWORD WINAPI Kl8Xuan5Thread(LPVOID)
{
    char env[8] = {0};
    if (GetEnvironmentVariableA("THEME_HOOK_KL8_XUAN5", env, sizeof(env)) > 0 &&
        env[0] == '0') {
        gKl8Xuan5Enabled = false;
        log_note("KL8 选五单式 DISABLED by THEME_HOOK_KL8_XUAN5=0");
        return 0;
    }
    env[0] = 0;
    if (GetEnvironmentVariableA("THEME_HOOK_DUMP_CTRL", env, sizeof(env)) > 0 &&
        env[0] == '1') {
        gKl8DumpCtrl = true;
        log_note("KL8 CTRL dump ENABLED");
    }

    log_note("KL8 选五单式 thread started");
    int dumpLeft = gKl8DumpCtrl ? 3 : 0;
    bool lastActive = false;

    for (;;) {
        Sleep(300);
        if (!gKl8Xuan5Enabled) continue;

        HWND main = kl8_find_main_wnd();
        if (!main) continue;

        kl8_inject_all(main);

        HWND combo = kl8_find_visible_play_combo(main);
        bool uiActive = combo && kl8_maybe_redirect_to_fushi5(combo);
        InterlockedExchange(&gKl8Xuan5Active, uiActive ? 1 : 0);

        if (uiActive != lastActive) {
            // 进入选五单式这一刻的控件树是诊断的关键快照, 不依赖
            // THEME_HOOK_DUMP_CTRL 环境变量(经常因启动方式不对没生效),
            // 这里强制落一份日志。
            if (uiActive) kl8_dump_ctrl_tree(main, /*force=*/true);
            kl8_apply_fushi5_lock(main, uiActive);
            if (uiActive) kl8_ensure_qty(main);
            log_note("KL8 选五单式 active=%d filled=%d",
                     uiActive ? 1 : 0, kl8_count_filled_single(main));
            lastActive = uiActive;
            if (gKl8DumpCtrl) kl8_dump_ctrl_tree(main);
        } else if (uiActive) {
            kl8_apply_fushi5_lock(main, true);
            kl8_ensure_qty(main);
        }

        if (dumpLeft > 0) {
            kl8_dump_ctrl_tree(main);
            --dumpLeft;
        }
    }
}

// ============================================================
// MD5 (Windows CryptoAPI) + URL-form body rewriting
// ============================================================
static std::string md5_hex(const std::string& input)
{
    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    if (!CryptAcquireContextA(&hProv, NULL, NULL, PROV_RSA_FULL,
                               CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) return "";
    if (!CryptCreateHash(hProv, CALG_MD5, 0, 0, &hHash)) {
        CryptReleaseContext(hProv, 0); return "";
    }
    CryptHashData(hHash, (const BYTE*)input.data(), (DWORD)input.size(), 0);
    BYTE digest[16]; DWORD len = 16;
    CryptGetHashParam(hHash, HP_HASHVAL, digest, &len, 0);
    CryptDestroyHash(hHash);
    CryptReleaseContext(hProv, 0);

    char hex[33];
    for (int i = 0; i < 16; ++i)
        sprintf_s(hex + i * 2, 3, "%02x", digest[i]);
    hex[32] = 0;
    return std::string(hex);
}

static std::string extract_param(const std::string& body, const std::string& key)
{
    std::string token = key + "=";
    size_t p = body.find(token);
    if (p == std::string::npos) return "";
    p += token.size();
    size_t e = body.find('&', p);
    if (e == std::string::npos) e = body.size();
    return body.substr(p, e - p);
}

static bool replace_param(std::string& body, const std::string& key, const std::string& v)
{
    std::string token = key + "=";
    size_t p = body.find(token);
    if (p == std::string::npos) return false;
    size_t vs = p + token.size();
    size_t ve = body.find('&', vs);
    if (ve == std::string::npos) ve = body.size();
    body.replace(vs, ve - vs, v);
    return true;
}

static void upsert_param(std::string& body, const std::string& key, const std::string& v)
{
    if (replace_param(body, key, v)) return;
    if (!body.empty() && body[body.size() - 1] != '&') body += '&';
    body += key;
    body += '=';
    body += v;
}

static std::string extract_post_path(const std::string& hdr)
{
    size_t p = hdr.find("POST ");
    if (p == std::string::npos) return "";
    p += 5;
    size_t e = hdr.find(' ', p);
    if (e == std::string::npos) return "";
    return hdr.substr(p, e - p);
}

static bool fix_content_length(std::string& hdr, size_t newLen)
{
    const char* key = "Content-Length:";
    size_t p = hdr.find(key);
    if (p == std::string::npos) return false;
    size_t vstart = p + strlen(key);
    while (vstart < hdr.size() && hdr[vstart] == ' ') ++vstart;
    size_t vend = hdr.find("\r\n", vstart);
    if (vend == std::string::npos) return false;
    char buf[16];
    _snprintf_s(buf, _TRUNCATE, "%zu", newLen);
    hdr.replace(vstart, vend - vstart, buf);
    return true;
}

static std::string url_decode_form(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out += ' ';
            continue;
        }
        if (in[i] == '%' && i + 2 < in.size()) {
            char hex[3] = { in[i + 1], in[i + 2], 0 };
            char* end = nullptr;
            long v = strtol(hex, &end, 16);
            if (end && *end == 0) {
                out += (char)v;
                i += 2;
                continue;
            }
        }
        out += in[i];
    }
    return out;
}

static bool is_draw_winning_numbers(const std::string& val)
{
    if (val.empty()) return true;
    static const char kGbk[] = "\xc6\xda\xbf\xaa\xbd\xb1\xba\xc5";
    static const char kUtf8[] = "\xE6\x9C\x9F\xE5\xBC\x80\xE5\xA5\x96\xE5\x8F\xB7";
    return val.find(kGbk) != std::string::npos ||
           val.find(kUtf8) != std::string::npos;
}

static std::string extract_winning_numbers_param(const std::string& body)
{
    std::string raw = extract_param(body, "Winning_numbers");
    if (!raw.empty()) return raw;

    const std::string data = extract_param(body, "data");
    if (data.empty()) return "";

    const std::string decoded = url_decode_form(data);
    const char* key = "\"Winning_numbers\"";
    size_t p = decoded.find(key);
    if (p == std::string::npos) return "";
    p = decoded.find(':', p + strlen(key));
    if (p == std::string::npos) return "";
    p = decoded.find('"', p + 1);
    if (p == std::string::npos) return "";
    const size_t e = decoded.find('"', p + 1);
    if (e == std::string::npos) return "";
    return decoded.substr(p + 1, e - p - 1);
}

static bool is_print_upload_path(const std::string& postPath)
{
    return postPath.find("zuixin_dayin.php") != std::string::npos ||
           postPath.find("dayinhemai.php") != std::string::npos;
}

static bool looks_like_print_upload_body(const std::string& body)
{
    return body.find("number_data=") != std::string::npos &&
           body.find("playing=") != std::string::npos;
}

static void kl8_patch_playing_list(std::string& body)
{
    const std::string key = "playing_list=";
    size_t p = body.find(key);
    if (p == std::string::npos) return;
    p += key.size();
    if (p >= body.size() || body[p] != '[') return;
    size_t e = body.find(']', p);
    if (e == std::string::npos) return;

    std::string arr = body.substr(p, e - p + 1);
    if (arr.find(kUtf8Xuan5Danshi) != std::string::npos) return;

    std::string insert = ",\"";
    insert += kUtf8Xuan5Danshi;
    insert += '"';
    body.insert(e, insert);
    log_note("KL8 playing_list appended 选五单式");
}

static bool kl8_patch_print_upload(std::string& body)
{
    if (!looks_like_print_upload_body(body)) return false;

    const bool active = (InterlockedCompareExchange(&gKl8Xuan5Active, 0, 0) != 0);
    std::string playing = extract_param(body, "playing");
    std::string playingDec = url_decode_form(playing);
    if (!playingDec.empty()) playing = playingDec;

    HWND main = kl8_find_main_wnd();
    const int filled = main ? kl8_count_filled_single(main) : 0;
    const bool wantXuan5 =
        active ||
        (playing == kUtf8Xuan5Danshi) ||
        (playing == kGbkXuan5Danshi) ||
        (filled == 5 && playing == kGbkXuan5Fushi);

    if (!wantXuan5) return false;

    if (main && active) {
        HWND combo = kl8_find_visible_play_combo(main);
        int idx = kl8_get_fushi_redir_idx(combo);
        if (idx >= 0 && kl8_replace_combo_item(combo, idx, kGbkXuan5Fushi)) {
            InterlockedExchange(&gKl8PrintQty, kl8_read_qty(main));
            InterlockedExchange(&gKl8NativePrintLabel, 1);
            HWND parent = GetParent(combo);
            if (parent) {
                for (int id : kKl8FushiEditIds) {
                    HWND edit = kl8_find_by_id(main, id);
                    if (edit)
                        SendMessageA(parent, WM_COMMAND,
                                     MAKEWPARAM(id, EN_CHANGE), (LPARAM)edit);
                }
                HWND qty = kl8_find_by_id(main, kKl8QtyEditId);
                if (qty)
                    SendMessageA(parent, WM_COMMAND,
                                 MAKEWPARAM(kKl8QtyEditId, EN_CHANGE), (LPARAM)qty);
            }
            log_note("KL8 print prep: native 选五复式 label enabled for AA layout");
        }
    }

    bool changed = false;
    if (playing != kUtf8Xuan5Danshi) {
        upsert_param(body, "playing", kUtf8Xuan5Danshi);
        changed = true;
    }

    if (main && filled >= 1) {
        std::string nd = kl8_build_number_data_json(main);
        std::string oldNd = extract_param(body, "number_data");
        if (oldNd.find("%22") != std::string::npos ||
            oldNd.find("%5B") != std::string::npos) {
            std::string enc;
            enc.reserve(nd.size() * 3);
            for (unsigned char c : nd) {
                if (c == '"' || c == '[' || c == ']' || c == ',' || c == ' ') {
                    char tmp[4];
                    _snprintf_s(tmp, _TRUNCATE, "%%%02X", c);
                    enc += tmp;
                } else {
                    enc += (char)c;
                }
            }
            upsert_param(body, "number_data", enc);
        } else {
            upsert_param(body, "number_data", nd);
        }

        int qty = kl8_read_qty(main);
        char calc[16];
        _snprintf_s(calc, _TRUNCATE, "%d", qty);
        upsert_param(body, "calculate", calc);

        char price[16];
        _snprintf_s(price, _TRUNCATE, "%d", qty * 200);
        upsert_param(body, "price", price);
        changed = true;
    }

    if (changed)
        log_note("KL8 print upload patched playing=选五单式 filled=%d", filled);
    return changed;
}

static void warn_winning_numbers_if_abnormal(const std::string& body,
                                             const std::string& postPath)
{
    if (!is_print_upload_path(postPath) &&
        !(postPath.empty() && looks_like_print_upload_body(body))) {
        return;
    }

    const std::string raw = extract_winning_numbers_param(body);
    if (raw.empty()) return;

    const std::string val = url_decode_form(raw);
    if (is_draw_winning_numbers(val)) return;

    const char* pathLabel = postPath.empty() ? "(form)" : postPath.c_str();
    if (val.size() <= 160) {
        log_note("WARN Winning_numbers 非开奖号格式 (可能处于兑奖模式): path=%s value=%s",
                 pathLabel, val.c_str());
    } else {
        log_note("WARN Winning_numbers 非开奖号格式 (可能处于兑奖模式): path=%s value=%.160s...",
                 pathLabel, val.c_str());
    }
}

// AA.exe 顶部「全部/合买/散票」与打印历史共用; 点「统计3D」时 tongji.php
// 常固定 combination_type=2, 需跟最近一次下拉(0/1/2)同步。
static CRITICAL_SECTION gRewriteCs;
static bool gRewriteReady = false;
// AA.exe writes a POST's headers and its form body as two separate
// send()/WSASend() calls. The header chunk already carries a Content-Length
// computed from the ORIGINAL (unpatched) body. If the body rewrite below
// changes the body's length (Machine_code stays the same length, but
// `secret=` goes from empty to a 32-char MD5), that already-sent
// Content-Length becomes stale and the server truncates the body right at
// `secret=`, which is why "got" always showed up empty server-side. We hold
// the header chunk here until the matching body chunk arrives, then patch
// Content-Length and send them merged.
static std::map<SOCKET, std::string> g_pendingHeaderOut;
static std::string g_last_combo_type = "2";
static std::map<SOCKET, std::string> g_pending_path;

static void rewrite_init()
{
    if (!gRewriteReady) {
        InitializeCriticalSection(&gRewriteCs);
        gRewriteReady = true;
    }
}

static void note_combo_type(const std::string& body)
{
    std::string ct = extract_param(body, "combination_type");
    if (!ct.empty()) g_last_combo_type = ct;
}

static void patch_tongji_combo_type(std::string& body)
{
    std::string ct = extract_param(body, "combination_type");
    if (ct == "2" && (g_last_combo_type == "0" || g_last_combo_type == "1")) {
        replace_param(body, "combination_type", g_last_combo_type);
    }
}

// Recompute `secret` as MD5(Machine_code + banben + timestamp + global_type + KEY).
// Machine_code is left untouched so backend client authorization applies per device.
static std::string rewrite_body(const std::string& body)
{
    if (body.find("Machine_code=") == std::string::npos) return body;
    std::string out = body;

    std::string mc = extract_param(out, "Machine_code");
    if (mc.empty()) return body;

    std::string bb = extract_param(out, "banben");
    std::string ts = extract_param(out, "timestamp");
    std::string gt = extract_param(out, "global_type");

    std::string newSecret = md5_hex(mc + bb + ts + gt + SECRET_KEY);
    if (newSecret.size() == 32) upsert_param(out, "secret", newSecret);

    // AA.exe's own String_code/Ticket_code generator uses a fixed per-slot
    // letter/digit template (verified empirically), not a uniform pick over
    // the full hex alphabet. These two fields are purely decorative/display
    // (server only regex-validates the shape, never recomputes them), so we
    // just re-roll them here with a genuinely uniform value in the same
    // shape before they go out on the wire.
    std::string sc = extract_param(out, "String_code");
    if (!sc.empty() && is_string_code_text(sc.c_str())) upsert_param(out, "String_code", gen_string_code());
    std::string tc = extract_param(out, "Ticket_code");
    if (!tc.empty() && is_ticket_code_text(tc.c_str())) upsert_param(out, "Ticket_code", gen_ticket_code());

    return out;
}

// Find a header line by prefix, replace the whole line up to (but not including) \r\n.
// Returns true if any replacement happened.
static bool replace_header_line(std::string& body,
                                 const char* prefix, size_t prefixLen,
                                 const char* newLine, size_t newLen)
{
    bool changed = false;
    size_t scan = 0;
    while (scan < body.size()) {
        size_t p = body.find(prefix, scan, prefixLen);
        if (p == std::string::npos) break;
        // confirm it really is the start of a line
        if (p != 0 && body[p - 1] != '\n') { scan = p + 1; continue; }
        size_t lineEnd = body.find("\r\n", p);
        if (lineEnd == std::string::npos) break;
        body.replace(p, lineEnd - p, newLine, newLen);
        scan = p + newLen;
        changed = true;
    }
    return changed;
}

static std::string rewrite_header_chunk(const std::string& body, const char*& whyOut)
{
    std::string out = body;
    bool anyChange = false;
    const char* why = nullptr;

    if (replace_header_line(out,
            REDIR_ORIG_HOST, sizeof(REDIR_ORIG_HOST) - 1,
            REDIR_NEW_HOST,  sizeof(REDIR_NEW_HOST) - 1)) {
        anyChange = true;
        why = "(Host rewritten)";
    }
    if (replace_header_line(out,
            REDIR_ORIG_REFERER, sizeof(REDIR_ORIG_REFERER) - 1,
            REDIR_NEW_REFERER,  sizeof(REDIR_NEW_REFERER) - 1)) {
        anyChange = true;
        if (!why) why = "(Referer rewritten)";
    }

    whyOut = anyChange ? (why ? why : "(rewritten)") : nullptr;
    return anyChange ? out : body;
}

static std::string rewrite_form_body(const std::string& body,
                                     const std::string& postPath,
                                     const char*& whyOut)
{
    std::string out = body;
    const char* why = nullptr;

    note_combo_type(out);

    if (postPath.find("tongji.php") != std::string::npos) {
        patch_tongji_combo_type(out);
    }

    if (out.find("playing_list=") != std::string::npos) {
        std::string before = out;
        kl8_patch_playing_list(out);
        if (out != before) why = "(kl8 playing_list)";
    }

    if (kl8_patch_print_upload(out)) {
        why = "(kl8 xuan5danshi)";
    }

    std::string rw = rewrite_body(out);
    if (rw != out) {
        out = std::move(rw);
        if (!why) why = "(secret rewritten)";
    } else if (!why && extract_param(body, "combination_type") !=
               extract_param(out, "combination_type")) {
        why = "(combination_type synced)";
    }

    whyOut = why;
    return out;
}

// One-stop rewrite for any outbound buffer (HTTP header chunk or body chunk):
//   - Host / Referer  -> point at mock backend
//   - Machine_code + secret  -> recompute secret for real Machine_code
//   - tongji.php combination_type 与最近一次下拉同步
static bool rewrite_outbound(SOCKET s, const std::string& body,
                             std::string& out,
                             const char*& whyOut,
                             bool& holdBack)
{
    rewrite_init();
    out = body;
    whyOut = nullptr;
    holdBack = false;

    const bool isHeader = body.rfind("POST /ASA/", 0) == 0;
    const bool isForm = body.find("Machine_code=") != std::string::npos;

    EnterCriticalSection(&gRewriteCs);

    if (isHeader) {
        std::string path = extract_post_path(body);
        if (!path.empty()) g_pending_path[s] = path;
    }

    if (isForm) {
        std::string path;
        auto pit = g_pending_path.find(s);
        if (pit != g_pending_path.end()) path = pit->second;
        g_pending_path.erase(s);

        size_t sep = body.find("\r\n\r\n");
        if (sep != std::string::npos && body.rfind("POST /ASA/", 0) == 0) {
            if (path.empty()) path = extract_post_path(body);
            std::string hdr = body.substr(0, sep + 4);
            std::string form = body.substr(sep + 4);
            const char* hdrWhy = nullptr;
            hdr = rewrite_header_chunk(hdr, hdrWhy);
            out = rewrite_form_body(form, path, whyOut);
            warn_winning_numbers_if_abnormal(out, path);
            if (fix_content_length(hdr, out.size())) {
                log_note("FIX Content-Length sock=%u -> %zu (combined POST)",
                         (unsigned)s, out.size());
            } else {
                log_note("WARN Content-Length missing sock=%u (combined POST)",
                         (unsigned)s);
            }
            out = hdr + out;
            if (hdrWhy && !whyOut) whyOut = hdrWhy;
            else if (whyOut || hdrWhy)
                whyOut = "(combined POST, secret/Host rewritten)";
            LeaveCriticalSection(&gRewriteCs);
            return true;
        }

        out = rewrite_form_body(body, path, whyOut);
        warn_winning_numbers_if_abnormal(out, path);

        auto hit = g_pendingHeaderOut.find(s);
        if (hit != g_pendingHeaderOut.end()) {
            std::string hdr = std::move(hit->second);
            g_pendingHeaderOut.erase(hit);
            if (fix_content_length(hdr, out.size())) {
                log_note("MERGE header+body sock=%u Content-Length -> %zu",
                         (unsigned)s, out.size());
            } else {
                log_note("MERGE header+body sock=%u WARN Content-Length header not found",
                         (unsigned)s);
            }
            out = hdr + out;
            whyOut = "(header+body merged, Content-Length fixed)";
            LeaveCriticalSection(&gRewriteCs);
            return true;
        }

        LeaveCriticalSection(&gRewriteCs);
        return out != body || whyOut;
    }

    LeaveCriticalSection(&gRewriteCs);

    const char* hdrWhy = nullptr;
    std::string hdr = rewrite_header_chunk(body, hdrWhy);

    // Headers-only chunk for a POST /ASA/ request that already declares a
    // Content-Length but carries no body bytes of its own -- hold it back
    // instead of sending immediately; see g_pendingHeaderOut comment above.
    if (isHeader && body.find("Content-Length:") != std::string::npos) {
        EnterCriticalSection(&gRewriteCs);
        g_pendingHeaderOut[s] = hdr;
        LeaveCriticalSection(&gRewriteCs);
        holdBack = true;
        whyOut = hdrWhy ? hdrWhy : "(header held pending body for Content-Length fixup)";
        return true;
    }

    if (hdr != body) {
        out = std::move(hdr);
        whyOut = hdrWhy;
        return true;
    }
    return false;
}

static bool relay_forward_client(SOCKET client, SOCKET backend,
                                 const char* data, int len)
{
    if (!data || len <= 0) return true;
    std::string chunk(data, (size_t)len);
    const char* why = nullptr;
    std::string rewritten;
    bool holdBack = false;
    bool changed = rewrite_outbound(client, chunk, rewritten, why, holdBack);
    if (holdBack) {
        log_note("RELAY hold client_sock=%u bytes=%zu %s",
                 (unsigned)client, chunk.size(), why ? why : "");
        return true;
    }
    if (changed && !rewritten.empty()) {
        log_packet("RELAY-TX-RW", client, rewritten.data(), rewritten.size(), why);
        log_note("RELAY forward client_sock=%u bytes=%zu %s",
                 (unsigned)client, rewritten.size(), why ? why : "");
        return relay_send_all(backend, rewritten.data(), (int)rewritten.size());
    }
    log_note("RELAY forward passthrough client_sock=%u bytes=%d",
             (unsigned)client, len);
    return relay_send_all(backend, data, len);
}

// ============================================================
// Inline 5-byte hook scaffolding
// ============================================================
static std::map<void*, BYTE[5]> g_hookOrigBytes;

static bool hook_target_patched(void* target)
{
    if (!target) return false;
    __try {
        return *(BYTE*)target == 0xE9;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool hook_trampoline_valid(BYTE* tramp, void* hook, void* target)
{
    if (!tramp || !target || !hook) return false;
    __try {
        if (tramp[0] == 0xE9) {
            DWORD dest = (DWORD)(tramp + 5) + *(DWORD*)(tramp + 1);
            if (dest == (DWORD)hook) return false;
        }
        if (tramp[5] == 0xE9) {
            DWORD dest = (DWORD)(tramp + 10) + *(DWORD*)(tramp + 6);
            return dest == (DWORD)((BYTE*)target + 5);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

static void* hook_real_entry(void* exportAddr, BYTE* tramp, void* hookFn, void* currentReal)
{
    if (currentReal && (void*)currentReal != hookFn
        && hook_trampoline_valid((BYTE*)currentReal, hookFn, exportAddr)) {
        return currentReal;
    }
    if (tramp && hook_trampoline_valid(tramp, hookFn, exportAddr))
        return tramp;
    return nullptr;
}

static bool install_inline_hook(void* target, void* hook, BYTE*& tramp_out)
{
    if (!target || !hook) return false;

    if (tramp_out && hook_trampoline_valid(tramp_out, hook, target))
        return true;

    BYTE orig[5] = {0};
    if (hook_target_patched(target)) {
        auto it = g_hookOrigBytes.find(target);
        if (it == g_hookOrigBytes.end()) {
            log_note("WARN inline hook skip @ %p: already patched, no saved orig", target);
            return false;
        }
        memcpy(orig, it->second, 5);
    } else {
        memcpy(orig, target, 5);
        memcpy(g_hookOrigBytes[target], orig, 5);
    }

    if (tramp_out)
        VirtualFree(tramp_out, 0, MEM_RELEASE);

    DWORD oldProtect;
    if (!VirtualProtect(target, 16, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;

    BYTE* tramp = (BYTE*)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE,
                                       PAGE_EXECUTE_READWRITE);
    if (!tramp) {
        VirtualProtect(target, 16, oldProtect, &oldProtect);
        return false;
    }

    memcpy(tramp, orig, 5);
    tramp[5] = 0xE9;
    DWORD relBack = (DWORD)((BYTE*)target + 5) - (DWORD)(tramp + 5) - 5;
    memcpy(tramp + 6, &relBack, 4);

    if (!hook_target_patched(target)) {
        BYTE patch[5];
        patch[0] = 0xE9;
        DWORD relHook = (DWORD)hook - (DWORD)target - 5;
        memcpy(patch + 1, &relHook, 4);
        memcpy(target, patch, 5);
    }

    VirtualProtect(target, 16, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), target, 5);

    if (!hook_target_patched(target)) {
        log_note("WARN inline hook readback FAIL @ %p", target);
    }
    if (!hook_trampoline_valid(tramp, hook, target)) {
        log_note("WARN inline hook tramp invalid export=%p tramp=%p hook=%p",
                 target, tramp, hook);
        VirtualFree(tramp, 0, MEM_RELEASE);
        VirtualProtect(target, 16, oldProtect, &oldProtect);
        return false;
    }

    tramp_out = tramp;
    return true;
}

static int call_orig_wsaiocl(SOCKET s, DWORD code, LPVOID inBuf, DWORD inLen,
                              LPVOID outBuf, DWORD outLen, LPDWORD retLen,
                              LPWSAOVERLAPPED ov,
                              LPWSAOVERLAPPED_COMPLETION_ROUTINE comp)
{
    void* exportAddr = gExportWSAIoctl;
    if (!exportAddr) {
        return gRealWSAIoctl
            ? gRealWSAIoctl(s, code, inBuf, inLen, outBuf, outLen, retLen, ov, comp)
            : SOCKET_ERROR;
    }
    auto it = g_hookOrigBytes.find(exportAddr);
    if (it == g_hookOrigBytes.end()) {
        return gRealWSAIoctl
            ? gRealWSAIoctl(s, code, inBuf, inLen, outBuf, outLen, retLen, ov, comp)
            : SOCKET_ERROR;
    }
    BYTE* target = (BYTE*)exportAddr;
    BYTE savedJmp[5];
    memcpy(savedJmp, target, 5);
    DWORD oldProt = 0;
    if (!VirtualProtect(target, 5, PAGE_EXECUTE_READWRITE, &oldProt))
        return SOCKET_ERROR;
    memcpy(target, it->second, 5);
    FlushInstructionCache(GetCurrentProcess(), target, 5);
    int rc = ((PFN_WSAIoctl)target)(s, code, inBuf, inLen, outBuf, outLen,
                                    retLen, ov, comp);
    memcpy(target, savedJmp, 5);
    VirtualProtect(target, 5, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), target, 5);
    return rc;
}

// ---- Socket remap fallback -------------------------------------------
// AA.exe 建连路径绕过了 connect/ConnectEx/InternetConnectA 等全部 hook
// (日志里 PEER 一直是 43.137.17.57:80 且无任何 REDIR 记录)。
// 在首次 WSASend 时检测 peer, 新建一条到自建后端的 TCP 连接并做句柄映射。

static std::map<SOCKET, SOCKET> g_sockRedirect;
static CRITICAL_SECTION         gSockMapCs;
static bool                     gSockMapReady = false;
static std::map<SOCKET, bool>   g_relayMigrated;
static std::map<SOCKET, bool>   g_relayMigrateFailed;
static CRITICAL_SECTION         gRelayMigCs;

struct PendingConnectOv {
    SOCKET    s;
    ULONG_PTR key;
    HANDLE    port;
};
static std::map<LPOVERLAPPED, PendingConnectOv> g_pendingConnectOv;
static CRITICAL_SECTION                         gConnectOvCs;

static void sockmap_init()
{
    InitializeCriticalSection(&gSockMapCs);
    InitializeCriticalSection(&gRelayMigCs);
    InitializeCriticalSection(&gConnectOvCs);
    InitializeCriticalSection(&gRelayMapCs);
    gSockMapReady = true;
}

static SOCKET map_sock(SOCKET s)
{
    if (!gSockMapReady) return s;
    EnterCriticalSection(&gSockMapCs);
    auto it = g_sockRedirect.find(s);
    SOCKET out = (it != g_sockRedirect.end()) ? it->second : s;
    LeaveCriticalSection(&gSockMapCs);
    return out;
}

static bool is_relay_sock(SOCKET s)
{
    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(s, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    return peer.sin_addr.s_addr == relay_listen_addr()
        && ntohs(peer.sin_port) == RELAY_LISTEN_PORT;
}

static bool is_tls_sock(SOCKET s)
{
    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(s, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    return ntohs(peer.sin_port) == 443;
}

typedef BOOL (WINAPI *PFN_DisconnectEx)(SOCKET, LPOVERLAPPED, DWORD, DWORD);
static PFN_DisconnectEx gRealDisconnectEx = nullptr;
static const GUID kDisconnectExGuid = {
    0x7fda2e11, 0x8630, 0x436f,
    {0xa0, 0x31, 0xf5, 0x36, 0xa6, 0xe5, 0x6f, 0x93}
};

static void ensure_disconnectex(SOCKET /*probe*/)
{
    if (gRealDisconnectEx) return;
    if (!gRealWSAIoctl) {
        log_note("DisconnectEx resolve skipped: WSAIoctl hook missing");
        return;
    }
    SOCKET tmp = WSASocketA(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                            WSA_FLAG_OVERLAPPED);
    if (tmp == INVALID_SOCKET) {
        log_note("DisconnectEx resolve FAILED: temp socket err=%d", WSAGetLastError());
        return;
    }
    sockaddr_in any = {0};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = INADDR_ANY;
    if (bind(tmp, (sockaddr*)&any, sizeof(any)) != 0) {
        log_note("DisconnectEx resolve bind FAILED err=%d", WSAGetLastError());
        closesocket(tmp);
        return;
    }
    PFN_DisconnectEx fn = nullptr;
    DWORD n = 0;
    int rc = call_orig_wsaiocl(tmp, SIO_GET_EXTENSION_FUNCTION_POINTER,
                           (LPVOID)&kDisconnectExGuid, sizeof(kDisconnectExGuid),
                           &fn, sizeof(fn), &n, NULL, NULL);
    closesocket(tmp);
    if (rc == 0 && fn) {
        gRealDisconnectEx = fn;
        log_note("resolved DisconnectEx @ %p", fn);
    } else {
        log_note("DisconnectEx resolve FAILED rc=%d err=%d", rc, WSAGetLastError());
    }
}

static bool wait_connect_complete(SOCKET s, int timeoutMs)
{
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv = {timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    if (select(0, NULL, &wfds, NULL, &tv) <= 0) return false;
    int err = 0;
    int errLen = sizeof(err);
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &errLen) != 0) return false;
    if (err != 0) {
        WSASetLastError(err);
        return false;
    }
    return true;
}

static bool ensure_socket_on_relay(SOCKET s)
{
    if (!gRelayReady || s == INVALID_SOCKET || !gRealConnect) return false;
    if (is_relay_sock(s)) return true;

    EnterCriticalSection(&gRelayMigCs);
    if (g_relayMigrated[s]) {
        LeaveCriticalSection(&gRelayMigCs);
        return true;
    }
    if (g_relayMigrateFailed[s]) {
        LeaveCriticalSection(&gRelayMigCs);
        return false;
    }
    LeaveCriticalSection(&gRelayMigCs);

    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(s, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    if (peer.sin_addr.s_addr != redir_orig_addr()
        || ntohs(peer.sin_port) != REDIR_ORIG_PORT) {
        return false;
    }

    ensure_disconnectex(s);
    if (!gRealDisconnectEx) {
        EnterCriticalSection(&gRelayMigCs);
        g_relayMigrateFailed[s] = true;
        LeaveCriticalSection(&gRelayMigCs);
        return false;
    }
    if (!gRealDisconnectEx(s, NULL, 0, 0)) {
        log_note("DisconnectEx FAILED sock=%u err=%d", (unsigned)s, WSAGetLastError());
        EnterCriticalSection(&gRelayMigCs);
        g_relayMigrateFailed[s] = true;
        LeaveCriticalSection(&gRelayMigCs);
        return false;
    }

    sockaddr_in relay = {0};
    relay.sin_family = AF_INET;
    relay.sin_addr.s_addr = relay_listen_addr();
    relay.sin_port = htons(RELAY_LISTEN_PORT);

    ensure_connectex();
    if (gRealConnectEx) {
        sockaddr_in local = {0};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = INADDR_ANY;
        bind(s, (sockaddr*)&local, sizeof(local));
        DWORD bytes = 0;
        if (!gRealConnectEx(s, (sockaddr*)&relay, sizeof(relay), NULL, 0, &bytes, NULL)) {
            int err = WSAGetLastError();
            if (err != ERROR_IO_PENDING || !wait_connect_complete(s, 5000)) {
                log_note("ConnectEx relay FAILED sock=%u err=%d", (unsigned)s, WSAGetLastError());
                EnterCriticalSection(&gRelayMigCs);
                g_relayMigrateFailed[s] = true;
                LeaveCriticalSection(&gRelayMigCs);
                return false;
            }
        }
    } else if (gRealConnect(s, (sockaddr*)&relay, sizeof(relay)) != 0) {
        log_note("relay migrate FAILED sock=%u err=%d", (unsigned)s, WSAGetLastError());
        EnterCriticalSection(&gRelayMigCs);
        g_relayMigrateFailed[s] = true;
        LeaveCriticalSection(&gRelayMigCs);
        return false;
    }

    EnterCriticalSection(&gRelayMigCs);
    g_relayMigrated[s] = true;
    LeaveCriticalSection(&gRelayMigCs);
    log_verbose("relay migrate OK sock=%u -> %s:%d",
             (unsigned)s, RELAY_LISTEN_IP, (int)RELAY_LISTEN_PORT);
    return true;
}

static bool ensure_sock_redirected(SOCKET appSock)
{
    if (gRelayReady && ensure_socket_on_relay(appSock))
        return false;
    if (!gSockMapReady || appSock == INVALID_SOCKET) return false;
    if (is_relay_sock(appSock)) return false;
    if (map_sock(appSock) != appSock) return true;

    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(appSock, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    if (peer.sin_addr.s_addr != redir_orig_addr()
        || ntohs(peer.sin_port) != REDIR_ORIG_PORT) {
        return false;
    }
    if (!gRealConnect) return false;

    SOCKET backendSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (backendSock == INVALID_SOCKET) return false;

    sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = redir_new_addr();
    dst.sin_port = htons(REDIR_NEW_PORT);
    if (gRealConnect(backendSock, (sockaddr*)&dst, sizeof(dst)) != 0) {
        closesocket(backendSock);
        return false;
    }

    EnterCriticalSection(&gSockMapCs);
    g_sockRedirect[appSock] = backendSock;
    LeaveCriticalSection(&gSockMapCs);
    log_verbose("SOCK-REDIR app_sock=%u -> backend_sock=%u (%s:%d -> %s:%d)",
             (unsigned)appSock, (unsigned)backendSock,
             REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
             REDIR_NEW_IP, (int)REDIR_NEW_PORT);
    return true;
}

static bool is_cloud_target_sock(SOCKET s)
{
    if (is_relay_sock(s)) return false;
    if (map_sock(s) != s) return true;
    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(s, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    return peer.sin_addr.s_addr == redir_orig_addr()
        && ntohs(peer.sin_port) == REDIR_ORIG_PORT;
}

static bool is_backend_sock(SOCKET s)
{
    sockaddr_in peer = {0};
    int peerLen = sizeof(peer);
    if (getpeername(s, (sockaddr*)&peer, &peerLen) != 0
        || peer.sin_family != AF_INET) {
        return false;
    }
    return peer.sin_addr.s_addr == redir_new_addr()
        && ntohs(peer.sin_port) == REDIR_NEW_PORT;
}

static bool needs_http_rewrite_sock(SOCKET s)
{
    return is_backend_sock(s) || is_relay_sock(s) || is_cloud_target_sock(s);
}

static void drop_sock_redirect(SOCKET appSock)
{
    if (!gSockMapReady) return;
    SOCKET backendSock = INVALID_SOCKET;
    EnterCriticalSection(&gSockMapCs);
    auto it = g_sockRedirect.find(appSock);
    if (it != g_sockRedirect.end()) {
        backendSock = it->second;
        g_sockRedirect.erase(it);
    }
    LeaveCriticalSection(&gSockMapCs);
    if (backendSock != INVALID_SOCKET) {
        closesocket(backendSock);
        log_note("SOCK-REDIR drop app_sock=%u backend_sock=%u",
                 (unsigned)appSock, (unsigned)backendSock);
    }
}

static std::map<SOCKET, std::string> g_respBuffer;
static std::map<SOCKET, size_t>      g_respOffset;
static std::map<SOCKET, std::string> g_pendingTx;
static CRITICAL_SECTION              gRespCs;
static bool                          gRespReady = false;

static void respbuf_init()
{
    InitializeCriticalSection(&gRespCs);
    gRespReady = true;
}

static size_t respbuf_avail(SOCKET appSock)
{
    if (!gRespReady) return 0;
    size_t avail = 0;
    EnterCriticalSection(&gRespCs);
    auto it = g_respBuffer.find(appSock);
    if (it != g_respBuffer.end()) {
        size_t off = g_respOffset[appSock];
        if (it->second.size() > off)
            avail = it->second.size() - off;
    }
    LeaveCriticalSection(&gRespCs);
    return avail;
}

static bool respbuf_has(SOCKET appSock)
{
    return respbuf_avail(appSock) > 0;
}

static size_t respbuf_read(SOCKET appSock, char* buf, size_t buflen)
{
    if (!gRespReady || !buf || !buflen) return 0;
    size_t copied = 0;
    EnterCriticalSection(&gRespCs);
    auto it = g_respBuffer.find(appSock);
    if (it != g_respBuffer.end()) {
        size_t off = g_respOffset[appSock];
        size_t avail = it->second.size() - off;
        copied = avail < buflen ? avail : buflen;
        if (copied > 0) {
            memcpy(buf, it->second.data() + off, copied);
            g_respOffset[appSock] = off + copied;
        }
    }
    LeaveCriticalSection(&gRespCs);
    return copied;
}

static void complete_pending_recvs(SOCKET appSock);

static void flush_backend_response(SOCKET appSock)
{
    SOCKET rs = map_sock(appSock);
    if (rs == appSock || !gRealRecv) return;

    DWORD ms = 1000;
    setsockopt(rs, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof(ms));

    std::string resp;
    char buf[8192];
    for (;;) {
        int n = gRealRecv(rs, buf, sizeof(buf), 0);
        if (n > 0) {
            resp.append(buf, (size_t)n);
            continue;
        }
        if (n == 0) break;
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAETIMEDOUT) break;
        break;
    }
    if (resp.empty()) {
        log_note("SOCK-REDIR backend_sock=%u no response", (unsigned)rs);
        return;
    }

    rewrite_init();
    EnterCriticalSection(&gRespCs);
    g_respBuffer[appSock] = resp;
    g_respOffset[appSock] = 0;
    LeaveCriticalSection(&gRespCs);
    log_packet("RECV-BUF", appSock, resp.data(), resp.size(), "(from backend)");
    complete_pending_recvs(appSock);
}

static bool wait_for_respbuf(SOCKET s, int maxMs = 3000)
{
    for (int waited = 0; waited < maxMs; waited += 20) {
        if (respbuf_has(s)) return true;
        Sleep(20);
    }
    return respbuf_has(s);
}

static int relay_buffered_request(SOCKET appSock, const std::string& chunk)
{
    if (chunk.empty()) return 0;
    if (!ensure_sock_redirected(appSock)) return SOCKET_ERROR;

    EnterCriticalSection(&gRespCs);
    g_pendingTx[appSock] += chunk;
    std::string payload = g_pendingTx[appSock];
    LeaveCriticalSection(&gRespCs);

    if (payload.find("Machine_code=") == std::string::npos) {
        log_verbose("SOCK-REDIR buffer app_sock=%u bytes=%zu (waiting body)",
                 (unsigned)appSock, payload.size());
        return 0;
    }

    SOCKET rs = map_sock(appSock);
    if (!relay_send_all(rs, payload.data(), (int)payload.size())) {
        log_note("SOCK-REDIR backend send FAILED app_sock=%u err=%d",
                 (unsigned)appSock, WSAGetLastError());
        return SOCKET_ERROR;
    }
    log_verbose("SOCK-REDIR backend send OK app_sock=%u bytes=%zu",
             (unsigned)appSock, payload.size());

    EnterCriticalSection(&gRespCs);
    g_pendingTx.erase(appSock);
    LeaveCriticalSection(&gRespCs);

    flush_backend_response(appSock);
    return 0;
}

// ---- 已记录过 peer 的 socket 集合 (避免每次 send 都 log peer) ----------
static SOCKET gKnownPeers[64];
static int    gKnownPeerCount = 0;
static CRITICAL_SECTION gKnownPeerCs;
static bool             gKnownPeerReady = false;

static bool already_logged_peer(SOCKET s)
{
    if (!gKnownPeerReady) return false;
    bool found = false;
    EnterCriticalSection(&gKnownPeerCs);
    for (int i = 0; i < gKnownPeerCount; ++i) {
        if (gKnownPeers[i] == s) { found = true; break; }
    }
    if (!found && gKnownPeerCount < 64) {
        gKnownPeers[gKnownPeerCount++] = s;
    }
    LeaveCriticalSection(&gKnownPeerCs);
    return found;
}

static void log_socket_peer(SOCKET s)
{
    if (already_logged_peer(s)) return;
    // 直接走 ws2_32 原始 getpeername (此函数我们没 hook)
    sockaddr_in sa = {0};
    int len = sizeof(sa);
    int rc = getpeername(s, (sockaddr*)&sa, &len);
    if (rc == 0 && sa.sin_family == AF_INET) {
        unsigned char* b = (unsigned char*)&sa.sin_addr;
        log_verbose("PEER sock=%u TCP-connected-to %u.%u.%u.%u:%u",
                 (unsigned)s, b[0], b[1], b[2], b[3], ntohs(sa.sin_port));
    } else {
        log_note("PEER sock=%u getpeername FAILED rc=%d err=%d",
                 (unsigned)s, rc, WSAGetLastError());
    }
}

// ---- ws2_32!WSASend (rewrite + log) -----------------------------------
typedef int (WINAPI *PFN_WSASend)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD,
                                  LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static PFN_WSASend gRealWSASend = nullptr;
static BYTE*       gTrampolineWSASend = nullptr;
static thread_local std::string tls_send_buf;

static std::map<SOCKET, std::string> g_relaySendHold;

static int relay_coalesce_send(SOCKET s, const std::string& chunk,
                               LPWSABUF buffers, DWORD bufferCount,
                               LPDWORD bytesSent, DWORD flags,
                               LPWSAOVERLAPPED overlapped,
                               LPWSAOVERLAPPED_COMPLETION_ROUTINE completion)
{
    if (chunk.empty()) return 0;
    EnterCriticalSection(&gRespCs);
    g_pendingTx[s] += chunk;
    std::string payload = g_pendingTx[s];
    LeaveCriticalSection(&gRespCs);

    if (payload.find("Machine_code=") == std::string::npos) {
        log_verbose("RELAY-TX buffer sock=%u bytes=%zu (waiting body)",
                 (unsigned)s, payload.size());
        if (bytesSent) *bytesSent = (DWORD)chunk.size();
        return 0;
    }

    g_relaySendHold[s] = payload;
    WSABUF newBufs[8];
    if (bufferCount > 8) bufferCount = 8;
    memcpy(newBufs, buffers, sizeof(WSABUF) * bufferCount);
    newBufs[0].buf = const_cast<CHAR*>(g_relaySendHold[s].data());
    newBufs[0].len = (ULONG)g_relaySendHold[s].size();
    int rc = gRealWSASend(s, newBufs, bufferCount, bytesSent, flags,
                           overlapped, completion);
    EnterCriticalSection(&gRespCs);
    g_pendingTx.erase(s);
    LeaveCriticalSection(&gRespCs);
    g_relaySendHold.erase(s);
    log_verbose("RELAY-TX flush sock=%u bytes=%zu rc=%d",
             (unsigned)s, payload.size(), rc);
    return rc;
}

static int WINAPI MyWSASend(SOCKET s, LPWSABUF buffers, DWORD bufferCount,
                            LPDWORD bytesSent, DWORD flags,
                            LPWSAOVERLAPPED overlapped,
                            LPWSAOVERLAPPED_COMPLETION_ROUTINE completion)
{
    if (is_tls_sock(s) || !needs_http_rewrite_sock(s))
        return gRealWSASend(s, buffers, bufferCount, bytesSent, flags,
                            overlapped, completion);

    ensure_sock_redirected(s);
    bool remapped = (map_sock(s) != s);

    if (buffers && bufferCount >= 1 && buffers[0].buf && buffers[0].len > 0) {
        std::string body(buffers[0].buf, buffers[0].len);

        log_socket_peer(s);
        log_packet("SEND", s, body.data(), body.size());

        const char* why = nullptr;
        std::string rewritten;
        bool holdBack = false;
        if (rewrite_outbound(s, body, rewritten, why, holdBack)) {
            if (holdBack) {
                // Header chunk stashed pending its body; report full success
                // without touching the wire so AA.exe's own byte accounting
                // for this call stays happy.
                log_verbose("HOLD header sock=%u len=%zu awaiting body (%s)",
                         (unsigned)s, body.size(), why ? why : "");
                if (bytesSent) *bytesSent = (DWORD)body.size();
                return 0;
            }
            log_packet("SEND-RW", s, rewritten.data(), rewritten.size(), why);
            if (remapped) {
                int rc = relay_buffered_request(s, rewritten);
                if (bytesSent) *bytesSent = (DWORD)rewritten.size();
                return rc;
            }
            if (is_relay_sock(s)) {
                return relay_coalesce_send(s, rewritten, buffers, bufferCount,
                                           bytesSent, flags, overlapped, completion);
            }
            tls_send_buf = rewritten;
            WSABUF newBufs[8];
            if (bufferCount > 8) bufferCount = 8;
            memcpy(newBufs, buffers, sizeof(WSABUF) * bufferCount);
            newBufs[0].buf = const_cast<CHAR*>(tls_send_buf.data());
            newBufs[0].len = (ULONG)tls_send_buf.size();
            return gRealWSASend(s, newBufs, bufferCount, bytesSent, flags,
                                 overlapped, completion);
        }

        if (remapped) {
            int rc = relay_buffered_request(s, body);
            if (bytesSent) *bytesSent = (DWORD)body.size();
            return rc;
        }
        if (is_relay_sock(s)) {
            return relay_coalesce_send(s, body, buffers, bufferCount,
                                       bytesSent, flags, overlapped, completion);
        }
    }
    return gRealWSASend(s, buffers, bufferCount, bytesSent, flags, overlapped, completion);
}

// ---- Pending overlapped WSARecv table --------------------------------
// AA.exe issues WSARecv with overlapped != NULL && completion == NULL,
// i.e. the event-based async pattern. The buffer is filled by the kernel
// asynchronously, then the app calls (WSA)GetOverlappedResult to get
// the final byte count. We record each pending request here and, in the
// (WSA)GetOverlappedResult hook, look up the original buffer pointer to
// dump what arrived.
struct PendingRecv {
    LPWSAOVERLAPPED ov;
    SOCKET          s;
    char*           buf;
    ULONG           buflen;
    bool            blocked;
    bool            inject;
    bool            iocp_posted;
    bool            ready;
    DWORD           completedBytes;
};

struct IocpAssoc {
    HANDLE    port;
    ULONG_PTR key;
};
static std::map<SOCKET, IocpAssoc> g_sockIocp;
static CRITICAL_SECTION            gIocpCs;
static bool                        gIocpReady = false;
static HANDLE                      g_globalIocp = NULL;
static HANDLE                      g_cachedIocpPort = NULL;
static CRITICAL_SECTION            gIocpPortCs;
static std::map<SOCKET, WSAEVENT>  g_sockNetEvent;
static CRITICAL_SECTION            gNetEvtCs;
static bool                        gNetEvtReady = false;
static std::map<SOCKET, std::pair<HWND, u_int>> g_sockAsync;
static CRITICAL_SECTION            gAsyncCs;
static bool                        gAsyncReady = false;
static std::vector<HANDLE>         g_allIocpPorts;
static CRITICAL_SECTION            gAllIocpCs;
static bool                        gAllIocpReady = false;
static volatile long               gCompletionWorkerStarted = 0;

#ifndef ERROR_IO_PENDING
#define ERROR_IO_PENDING 997L
#endif

static void note_iocp_port(HANDLE port)
{
    if (!port || !gAllIocpReady) return;
    EnterCriticalSection(&gAllIocpCs);
    for (HANDLE h : g_allIocpPorts) {
        if (h == port) {
            LeaveCriticalSection(&gAllIocpCs);
            return;
        }
    }
    g_allIocpPorts.push_back(port);
    LeaveCriticalSection(&gAllIocpCs);
}

static void iocp_init()
{
    InitializeCriticalSection(&gIocpCs);
    InitializeCriticalSection(&gIocpPortCs);
    InitializeCriticalSection(&gAllIocpCs);
    gAllIocpReady = true;
    gIocpReady = true;
    InitializeCriticalSection(&gNetEvtCs);
    gNetEvtReady = true;
    InitializeCriticalSection(&gAsyncCs);
    gAsyncReady = true;
}

static void note_async_select(SOCKET s, HWND hwnd, u_int msg)
{
    if (!gAsyncReady || s == INVALID_SOCKET || !hwnd) return;
    EnterCriticalSection(&gAsyncCs);
    g_sockAsync[s] = std::make_pair(hwnd, msg);
    LeaveCriticalSection(&gAsyncCs);
}

static void signal_async_select(SOCKET s)
{
    if (!gAsyncReady) return;
    HWND hwnd = NULL;
    u_int msg = 0;
    EnterCriticalSection(&gAsyncCs);
    auto it = g_sockAsync.find(s);
    if (it != g_sockAsync.end()) {
        hwnd = it->second.first;
        msg = it->second.second;
    }
    LeaveCriticalSection(&gAsyncCs);
    if (hwnd && msg) {
        PostMessageA(hwnd, msg, (WPARAM)s, (LPARAM)FD_READ);
        log_verbose("PostMessage FD_READ sock=%u hwnd=%p msg=%u", (unsigned)s, hwnd, msg);
    }
}

static void note_net_event(SOCKET s, WSAEVENT ev)
{
    if (!gNetEvtReady || s == INVALID_SOCKET || ev == WSA_INVALID_EVENT) return;
    EnterCriticalSection(&gNetEvtCs);
    g_sockNetEvent[s] = ev;
    LeaveCriticalSection(&gNetEvtCs);
}

static void signal_net_event(SOCKET s)
{
    if (!gNetEvtReady) return;
    WSAEVENT ev = WSA_INVALID_EVENT;
    EnterCriticalSection(&gNetEvtCs);
    auto it = g_sockNetEvent.find(s);
    if (it != g_sockNetEvent.end()) ev = it->second;
    LeaveCriticalSection(&gNetEvtCs);
    if (ev != WSA_INVALID_EVENT) {
        WSASetEvent(ev);
        log_verbose("WSASetEvent sock=%u ev=%p (buffered response ready)",
                 (unsigned)s, ev);
    }
}

static bool lookup_iocp(SOCKET s, IocpAssoc& out)
{
    if (!gIocpReady) return false;
    bool found = false;
    EnterCriticalSection(&gIocpCs);
    auto it = g_sockIocp.find(s);
    if (it != g_sockIocp.end()) {
        out = it->second;
        found = true;
    }
    LeaveCriticalSection(&gIocpCs);
    return found;
}
static const int      kMaxPending = 256;
static PendingRecv    gPending[kMaxPending];
static CRITICAL_SECTION gPendingCs;
static bool             gPendingReady = false;

static void pending_init()
{
    InitializeCriticalSection(&gPendingCs);
    for (int i = 0; i < kMaxPending; ++i) {
        gPending[i].ov = nullptr;
        gPending[i].blocked = false;
        gPending[i].inject = false;
        gPending[i].iocp_posted = false;
        gPending[i].ready = false;
        gPending[i].completedBytes = 0;
    }
    gPendingReady = true;
    InitializeCriticalSection(&gKnownPeerCs);
    gKnownPeerReady = true;
    iocp_init();
    completion_worker_start();
}

static void pending_add(LPWSAOVERLAPPED ov, SOCKET s, char* buf, ULONG buflen,
                        bool blocked = false, bool inject = false)
{
    if (!gPendingReady || !ov) return;
    EnterCriticalSection(&gPendingCs);
    int empty = -1;
    for (int i = 0; i < kMaxPending; ++i) {
        if (gPending[i].ov == ov) { empty = i; break; }
        if (gPending[i].ov == nullptr && empty < 0) empty = i;
    }
    if (empty >= 0) {
        gPending[empty].ov = ov;
        gPending[empty].s = s;
        gPending[empty].buf = buf;
        gPending[empty].buflen = buflen;
        gPending[empty].blocked = blocked;
        gPending[empty].inject = inject;
        gPending[empty].iocp_posted = false;
        gPending[empty].ready = false;
        gPending[empty].completedBytes = 0;
    }
    LeaveCriticalSection(&gPendingCs);
}

static bool pending_find(LPWSAOVERLAPPED ov, PendingRecv& out)
{
    if (!gPendingReady || !ov) return false;
    bool found = false;
    EnterCriticalSection(&gPendingCs);
    for (int i = 0; i < kMaxPending; ++i) {
        if (gPending[i].ov == ov) {
            out = gPending[i];
            found = true;
            break;
        }
    }
    LeaveCriticalSection(&gPendingCs);
    return found;
}

static bool try_dequeue_synthetic_gqcs(HANDLE port, LPDWORD bytes,
                                       PULONG_PTR key, LPOVERLAPPED* ov);

static HANDLE pick_iocp_port(SOCKET appSock)
{
    IocpAssoc iocp = {0, 0};
    if (lookup_iocp(appSock, iocp) && iocp.port) return iocp.port;
    EnterCriticalSection(&gIocpPortCs);
    HANDLE port = g_cachedIocpPort;
    LeaveCriticalSection(&gIocpPortCs);
    if (port) return port;
    if (g_globalIocp) return g_globalIocp;
    if (gRealCreateIoCompletionPort) {
        HANDLE p = gRealCreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
        if (p) {
            g_globalIocp = p;
            note_iocp_port(p);
            log_note("Created helper IOCP port=%p (lazy)", p);
            return p;
        }
    }
    return NULL;
}

static bool try_post_iocp_completion(SOCKET s, LPWSAOVERLAPPED ov, DWORD bytes, ULONG_PTR keyHint)
{
    if (!ov) return false;
    CancelIoEx((HANDLE)s, ov);
    ov->Internal = 0;
    ov->InternalHigh = bytes;

    std::vector<HANDLE> ports;
    EnterCriticalSection(&gAllIocpCs);
    ports = g_allIocpPorts;
    LeaveCriticalSection(&gAllIocpCs);
    if (g_globalIocp) ports.push_back(g_globalIocp);
    EnterCriticalSection(&gIocpPortCs);
    if (g_cachedIocpPort) ports.push_back(g_cachedIocpPort);
    LeaveCriticalSection(&gIocpPortCs);
    IocpAssoc ia = {0, 0};
    lookup_iocp(s, ia);
    if (ia.port) ports.push_back(ia.port);

    ULONG_PTR key = keyHint ? keyHint : (ia.key ? ia.key : (ULONG_PTR)s);
    for (HANDLE port : ports) {
        if (!port) continue;
        if (PostQueuedCompletionStatus(port, bytes, key, ov)) {
            log_verbose("IOCP inject sock=%u port=%p key=%llu bytes=%u",
                     (unsigned)s, port, (unsigned long long)key, bytes);
            return true;
        }
    }
    return false;
}

static int try_inject_iocp_recvs(HANDLE portHint)
{
    if (!gPendingReady) return 0;
    int posted = 0;
    for (int i = 0; i < kMaxPending; ++i) {
        PendingRecv p;
        EnterCriticalSection(&gPendingCs);
        if (!gPending[i].ov || (!gPending[i].inject && !gPending[i].blocked)
            || gPending[i].iocp_posted || gPending[i].ready) {
            LeaveCriticalSection(&gPendingCs);
            continue;
        }
        p = gPending[i];
        LeaveCriticalSection(&gPendingCs);
        if (is_relay_sock(p.s) && !p.blocked) continue;
        if (!respbuf_has(p.s)) continue;

        size_t n = respbuf_read(p.s, p.buf, p.buflen);
        if (n == 0) continue;

        IocpAssoc ia = {0, 0};
        lookup_iocp(p.s, ia);
        ULONG_PTR iocpKey = ia.key ? ia.key : (ULONG_PTR)p.s;
        const char* tag = nullptr;
        bool iocpPosted = false;
        bool markReady = false;

        if (p.ov->hEvent) {
            SetEvent(p.ov->hEvent);
            tag = "(buffered/event-signal)";
            markReady = true;
        } else if (try_post_iocp_completion(p.s, p.ov, (DWORD)n, iocpKey)) {
            tag = "(buffered/iocp-post)";
            iocpPosted = true;
        } else {
            tag = "(buffered/internal-ready)";
            markReady = true;
        }

        EnterCriticalSection(&gPendingCs);
        if (gPending[i].ov == p.ov && !gPending[i].iocp_posted) {
            gPending[i].completedBytes = (DWORD)n;
            if (iocpPosted)
                gPending[i].iocp_posted = true;
            else if (markReady)
                gPending[i].ready = true;
        }
        LeaveCriticalSection(&gPendingCs);

        if (tag) {
            log_packet("RECV", p.s, p.buf, n, tag);
            ++posted;
        }
    }
    return posted;
}

static void complete_pending_recvs(SOCKET appSock)
{
    if (!gPendingReady) return;
    try_inject_iocp_recvs(pick_iocp_port(appSock));
    signal_net_event(appSock);
    signal_async_select(appSock);
}

static void relay_wake_recvs(SOCKET appSock)
{
    if (!gPendingReady || !gRespReady || appSock == INVALID_SOCKET) return;
    for (int i = 0; i < kMaxPending; ++i) {
        PendingRecv p;
        EnterCriticalSection(&gPendingCs);
        if (!gPending[i].ov || gPending[i].s != appSock || !gPending[i].blocked
            || gPending[i].ready || gPending[i].iocp_posted) {
            LeaveCriticalSection(&gPendingCs);
            continue;
        }
        p = gPending[i];
        LeaveCriticalSection(&gPendingCs);
        if (!respbuf_has(appSock)) {
            if (p.inject && !p.iocp_posted && !p.ready) {
                IocpAssoc ia = {0, 0};
                lookup_iocp(appSock, ia);
                ULONG_PTR key = ia.key ? ia.key : (ULONG_PTR)appSock;
                if (try_post_iocp_completion(appSock, p.ov, 0, key)) {
                    EnterCriticalSection(&gPendingCs);
                    if (gPending[i].ov == p.ov) {
                        gPending[i].completedBytes = 0;
                        gPending[i].iocp_posted = true;
                    }
                    LeaveCriticalSection(&gPendingCs);
                    log_verbose("relay_wake_recvs zero-byte sock=%u ov=%p", (unsigned)appSock, p.ov);
                }
            }
            continue;
        }

        size_t n = respbuf_read(appSock, p.buf, p.buflen);
        if (n == 0) continue;

        IocpAssoc ia = {0, 0};
        lookup_iocp(appSock, ia);
        ULONG_PTR key = ia.key ? ia.key : (ULONG_PTR)appSock;
        const char* tag = "(relay/ready)";
        if (p.ov->hEvent) {
            SetEvent(p.ov->hEvent);
            tag = "(relay/event)";
        } else if (try_post_iocp_completion(appSock, p.ov, (DWORD)n, key)) {
            tag = "(relay/iocp-post)";
        } else {
            p.ov->Internal = (ULONG_PTR)n;
            p.ov->InternalHigh = 0;
        }

        EnterCriticalSection(&gPendingCs);
        if (gPending[i].ov == p.ov) {
            gPending[i].completedBytes = (DWORD)n;
            if (strcmp(tag, "(relay/ready)") != 0)
                gPending[i].iocp_posted = true;
            else
                gPending[i].ready = true;
        }
        LeaveCriticalSection(&gPendingCs);
        log_packet("RECV", appSock, p.buf, n, tag);
    }
    signal_net_event(appSock);
    signal_async_select(appSock);
}

static bool relay_deliver_to_app(SOCKET client, const char* data, int len)
{
    if (!gRespReady || !data || len <= 0) return false;
    SOCKET appSock = INVALID_SOCKET;
    EnterCriticalSection(&gRelayMapCs);
    auto it = g_relayClientToApp.find(client);
    if (it != g_relayClientToApp.end()) appSock = it->second;
    LeaveCriticalSection(&gRelayMapCs);
    if (appSock == INVALID_SOCKET) return false;

    std::string chunk(data, (size_t)len);
    EnterCriticalSection(&gRespCs);
    if (g_respBuffer[appSock].empty())
        g_respBuffer[appSock] = chunk;
    else
        g_respBuffer[appSock] += chunk;
    if (g_respOffset[appSock] > g_respBuffer[appSock].size())
        g_respOffset[appSock] = 0;
    LeaveCriticalSection(&gRespCs);
    log_packet("RECV-BUF", appSock, chunk.data(), chunk.size(), "(relay/backend)");
    relay_wake_recvs(appSock);
    return true;
}

static bool pending_take(LPWSAOVERLAPPED ov, PendingRecv& out)
{
    if (!gPendingReady || !ov) return false;
    bool found = false;
    EnterCriticalSection(&gPendingCs);
    for (int i = 0; i < kMaxPending; ++i) {
        if (gPending[i].ov == ov) {
            out = gPending[i];
            gPending[i].ov = nullptr;
            found = true;
            break;
        }
    }
    LeaveCriticalSection(&gPendingCs);
    return found;
}

static bool finish_blocked_overlapped(PendingRecv& blocked, LPDWORD bytes,
                                      const char* tag);

// ---- ws2_32!WSARecv (log) --------------------------------------------
typedef int (WINAPI *PFN_WSARecv)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD,
                                  LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static PFN_WSARecv gRealWSARecv = nullptr;
static BYTE*       gTrampolineWSARecv = nullptr;

static int WINAPI MyWSARecv(SOCKET s, LPWSABUF buffers, DWORD bufferCount,
                            LPDWORD bytesRecv, LPDWORD flags,
                            LPWSAOVERLAPPED overlapped,
                            LPWSAOVERLAPPED_COMPLETION_ROUTINE completion)
{
    if (is_tls_sock(s))
        return gRealWSARecv(s, buffers, bufferCount, bytesRecv, flags,
                            overlapped, completion);

    if (gRelayReady && is_cloud_target_sock(s))
        ensure_socket_on_relay(s);

    if (respbuf_has(s) && buffers && bufferCount >= 1 && buffers[0].buf) {
        size_t n = respbuf_read(s, buffers[0].buf, buffers[0].len);
        if (n > 0) {
            if (bytesRecv) *bytesRecv = (DWORD)n;
            log_packet("RECV", s, buffers[0].buf, n,
                       overlapped ? "(buffered/overlapped)" : "(buffered/sync)");
            if (overlapped) {
                overlapped->Internal = 0;
                overlapped->InternalHigh = (DWORD)n;
                if (completion == NULL) {
                    if (overlapped->hEvent) {
                        SetEvent(overlapped->hEvent);
                    } else if (is_relay_sock(s)) {
                        IocpAssoc ia = {0, 0};
                        lookup_iocp(s, ia);
                        ULONG_PTR key = ia.key ? ia.key : (ULONG_PTR)s;
                        try_post_iocp_completion(s, overlapped, (DWORD)n, key);
                    }
                }
            }
            return 0;
        }
    }

    if (is_relay_sock(s)) {
        SOCKET rs = map_sock(s);
        int ret = gRealWSARecv(rs, buffers, bufferCount, bytesRecv, flags,
                                overlapped, completion);
        if (ret == 0 && buffers && bufferCount >= 1 && buffers[0].buf) {
            DWORD n = 0;
            if (bytesRecv && *bytesRecv > 0)
                n = *bytesRecv;
            else if (overlapped && overlapped->Internal > 0
                     && overlapped->Internal != (ULONG_PTR)ERROR_IO_PENDING)
                n = (DWORD)overlapped->Internal;
            if (n > 0) {
                if (n > buffers[0].len) n = buffers[0].len;
                log_packet("RECV", s, buffers[0].buf, (size_t)n,
                           overlapped ? "(relay/async)" : "(relay/sync)");
            }
            if (overlapped) {
                PendingRecv tmp;
                pending_take(overlapped, tmp);
            }
        } else if (ret == SOCKET_ERROR && overlapped
                   && WSAGetLastError() == WSA_IO_PENDING
                   && buffers && bufferCount >= 1 && buffers[0].buf) {
            pending_add(overlapped, s, buffers[0].buf, buffers[0].len, true, true);
            log_verbose("WSARecv relay IOCP pending sock=%u ov=%p", (unsigned)s, overlapped);
        }
        return ret;
    }

    if (is_cloud_target_sock(s)) {
        if (overlapped && completion == NULL && buffers && bufferCount >= 1
            && buffers[0].buf) {
            if (respbuf_has(s)) {
                size_t n = respbuf_read(s, buffers[0].buf, buffers[0].len);
                if (n > 0) {
                    if (bytesRecv) *bytesRecv = (DWORD)n;
                    overlapped->Internal = (ULONG_PTR)n;
                    overlapped->InternalHigh = 0;
                    if (overlapped->hEvent) SetEvent(overlapped->hEvent);
                    log_packet("RECV", s, buffers[0].buf, n, "(buffered/immediate-async)");
                    return 0;
                }
            }
            pending_add(overlapped, s, buffers[0].buf, buffers[0].len, false, true);
            log_verbose("WSARecv IOCP cloud sock=%u ov=%p hEvent=%p",
                     (unsigned)s, overlapped, overlapped->hEvent);
            if (map_sock(s) != s) {
                overlapped->Internal = (ULONG_PTR)ERROR_IO_PENDING;
                overlapped->InternalHigh = 0;
                try_inject_iocp_recvs(pick_iocp_port(s));
                WSASetLastError(WSA_IO_PENDING);
                return SOCKET_ERROR;
            }
            int ret = gRealWSARecv(s, buffers, bufferCount, bytesRecv, flags,
                                    overlapped, completion);
            if (ret == 0 && bytesRecv && *bytesRecv > 0) {
                log_packet("RECV", s, buffers[0].buf, (size_t)*bytesRecv, "(sync/cloud)");
                PendingRecv tmp;
                pending_take(overlapped, tmp);
            } else if (ret == SOCKET_ERROR && WSAGetLastError() == WSA_IO_PENDING) {
                try_inject_iocp_recvs(pick_iocp_port(s));
            }
            return ret;
        }
        if (wait_for_respbuf(s) && buffers && bufferCount >= 1 && buffers[0].buf) {
            size_t n = respbuf_read(s, buffers[0].buf, buffers[0].len);
            if (n > 0) {
                if (bytesRecv) *bytesRecv = (DWORD)n;
                log_packet("RECV", s, buffers[0].buf, n, "(buffered/wait-sync)");
                return 0;
            }
        }
        WSASetLastError(WSAETIMEDOUT);
        return SOCKET_ERROR;
    }

    SOCKET rs = map_sock(s);

    if (overlapped && completion == NULL && buffers && bufferCount >= 1
        && buffers[0].buf) {
        pending_add(overlapped, s, buffers[0].buf, buffers[0].len);
    }

    int ret = gRealWSARecv(rs, buffers, bufferCount, bytesRecv, flags,
                            overlapped, completion);

    // If the operation completed immediately (sync), the buffer already
    // holds the bytes. Log right away and drop the pending entry so it
    // doesn't double-log on a later GetOverlappedResult.
    if (ret == 0 && buffers && bufferCount >= 1 && buffers[0].buf) {
        DWORD n = 0;
        if (bytesRecv && *bytesRecv > 0)
            n = *bytesRecv;
        else if (overlapped && overlapped->Internal > 0
                 && overlapped->Internal != (ULONG_PTR)ERROR_IO_PENDING)
            n = (DWORD)overlapped->Internal;
        if (n > 0) {
            if (n > buffers[0].len) n = buffers[0].len;
            log_packet("RECV", s, buffers[0].buf, (size_t)n, "(sync)");
            if (overlapped) {
                PendingRecv tmp;
                pending_take(overlapped, tmp);
            }
        }
    } else if (ret == SOCKET_ERROR && overlapped
               && WSAGetLastError() == WSA_IO_PENDING) {
        log_verbose("WSARecv pending sock=%u ov=%p", (unsigned)s, overlapped);
    }
    return ret;
}

// ---- ws2_32!recv (log) -----------------------------------------------
static BYTE*    gTrampolineRecv = nullptr;

static int WINAPI Myrecv(SOCKET s, char* buf, int len, int flags)
{
    if (is_tls_sock(s))
        return gRealRecv(s, buf, len, flags);

    if (respbuf_has(s) && buf && len > 0) {
        size_t n = respbuf_read(s, buf, (size_t)len);
        if (n > 0) {
            log_packet("RECV", s, buf, n, "(buffered/recv)");
            return (int)n;
        }
    }

    if (is_cloud_target_sock(s) || is_relay_sock(s)) {
        if (wait_for_respbuf(s) && buf && len > 0) {
            size_t n = respbuf_read(s, buf, (size_t)len);
            if (n > 0) {
                log_packet("RECV", s, buf, n,
                           is_relay_sock(s) ? "(buffered/relay-recv-wait)"
                                            : "(buffered/recv-wait)");
                return (int)n;
            }
        }
        if (is_cloud_target_sock(s)) {
            WSASetLastError(WSAETIMEDOUT);
            return SOCKET_ERROR;
        }
        WSASetLastError(WSAEWOULDBLOCK);
        return SOCKET_ERROR;
    }

    SOCKET rs = map_sock(s);
    int n = gRealRecv(rs, buf, len, flags);
    if (n > 0 && buf) {
        log_packet("RECV", s, buf, (size_t)n, "(recv)");
    }
    return n;
}

// ---- ws2_32!send (log) -----------------------------------------------
static BYTE*    gTrampolineSend = nullptr;

static int WINAPI Mysend(SOCKET s, const char* buf, int len, int flags)
{
    if (is_tls_sock(s) || !needs_http_rewrite_sock(s))
        return gRealSend(s, buf, len, flags);

    ensure_sock_redirected(s);
    SOCKET rs = map_sock(s);
    if (buf && len > 0) {
        std::string body(buf, len);
        log_packet("SEND", s, body.data(), body.size(), "(send)");

        const char* why = nullptr;
        std::string rewritten;
        bool holdBack = false;
        if (rewrite_outbound(s, body, rewritten, why, holdBack)) {
            if (holdBack) {
                log_verbose("HOLD header sock=%u len=%zu awaiting body (%s)",
                         (unsigned)s, body.size(), why ? why : "");
                return len;
            }
            log_packet("SEND-RW", s, rewritten.data(), rewritten.size(), why);
            tls_send_buf = rewritten;
            return gRealSend(rs, tls_send_buf.data(), (int)tls_send_buf.size(), flags);
        }
    }
    return gRealSend(rs, buf, len, flags);
}

// ---- ws2_32!closesocket (cleanup socket remap) -----------------------
typedef int (WINAPI *PFN_closesocket)(SOCKET);
static PFN_closesocket gRealCloseSocket = nullptr;
static BYTE*           gTrampolineCloseSocket = nullptr;

static int WINAPI MyCloseSocket(SOCKET s)
{
    if (gRespReady) {
        EnterCriticalSection(&gRespCs);
        g_respBuffer.erase(s);
        g_respOffset.erase(s);
        g_pendingTx.erase(s);
        LeaveCriticalSection(&gRespCs);
    }
    drop_sock_redirect(s);
    // MyCloseSocket can be reentered from our OWN init-time code (e.g.
    // ensure_connectex()'s probe socket) before any real HTTP traffic has
    // ever gone through rewrite_outbound()/prepare_wininet_body(), i.e.
    // before gRewriteCs has been initialized. Entering an uninitialized
    // CRITICAL_SECTION is undefined behavior and was silently crashing
    // AA.exe right after hook install. rewrite_init() is idempotent, so
    // just make sure it has run first.
    rewrite_init();
    EnterCriticalSection(&gRewriteCs);
    g_pending_path.erase(s);
    LeaveCriticalSection(&gRewriteCs);
    return gRealCloseSocket(s);
}

// ---- ws2_32!select (AA.exe IAT-imports this for socket readability) --
typedef int (WINAPI *PFN_select)(int, fd_set*, fd_set*, fd_set*, const TIMEVAL*);
static PFN_select gRealSelect = nullptr;
static BYTE*      gTrampolineSelect = nullptr;
static void*      gExportSelect = nullptr;

static int WINAPI MySelect(int nfds, fd_set* readfds, fd_set* writefds,
                            fd_set* exceptfds, const TIMEVAL* timeout)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    ++depth;

    if (readfds) {
        for (u_int i = 0; i < readfds->fd_count; ++i) {
            SOCKET s = readfds->fd_array[i];
            if ((is_cloud_target_sock(s) || is_relay_sock(s)) && !respbuf_has(s))
                wait_for_respbuf(s);
            if (respbuf_has(s)) {
                log_verbose("select() fast-return buffered data sock=%u", (unsigned)s);
                --depth;
                return 1;
            }
        }
    }

    auto real = (PFN_select)hook_real_entry(
        gExportSelect, gTrampolineSelect,
        (void*)MySelect, (void*)gRealSelect);
    if (!real) {
        --depth;
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    int r = real(nfds, readfds, writefds, exceptfds, timeout);
    --depth;
    return r;
}

// ---- ws2_32!WSAEventSelect / WSAEnumNetworkEvents --------------------
typedef int (WINAPI *FnWSAEventSelect)(SOCKET, WSAEVENT, LONG);
typedef int (WINAPI *FnWSAEnumNetworkEvents)(SOCKET, WSAEVENT, LPWSANETWORKEVENTS);
static FnWSAEventSelect         gRealWSAEventSelect = nullptr;
static BYTE*                    gTrampolineWSAEventSelect = nullptr;
static void*                    gExportWSAEventSelect = nullptr;
static FnWSAEnumNetworkEvents   gRealWSAEnumNetworkEvents = nullptr;
static BYTE*                    gTrampolineWSAEnumNetworkEvents = nullptr;
static void*                    gExportWSAEnumNetworkEvents = nullptr;

static int WINAPI MyWSAEventSelect(SOCKET s, WSAEVENT hEventObject, LONG lNetworkEvents)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    ++depth;

    note_net_event(s, hEventObject);
    log_verbose("WSAEventSelect sock=%u ev=%p events=0x%lx",
             (unsigned)s, hEventObject, (unsigned long)lNetworkEvents);

    auto real = (FnWSAEventSelect)hook_real_entry(
        gExportWSAEventSelect, gTrampolineWSAEventSelect,
        (void*)MyWSAEventSelect, (void*)gRealWSAEventSelect);
    if (!real) {
        --depth;
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    int r = real(s, hEventObject, lNetworkEvents);
    --depth;
    return r;
}

static int WINAPI MyWSAEnumNetworkEvents(SOCKET s, WSAEVENT hEventObject,
                                          LPWSANETWORKEVENTS lpNetworkEvents)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    ++depth;

    if ((is_cloud_target_sock(s) || is_relay_sock(s)) && respbuf_has(s) && lpNetworkEvents) {
        memset(lpNetworkEvents, 0, sizeof(*lpNetworkEvents));
        lpNetworkEvents->lNetworkEvents = FD_READ;
        log_verbose("WSAEnumNetworkEvents sock=%u synthetic FD_READ", (unsigned)s);
        --depth;
        return 0;
    }

    auto real = (FnWSAEnumNetworkEvents)hook_real_entry(
        gExportWSAEnumNetworkEvents, gTrampolineWSAEnumNetworkEvents,
        (void*)MyWSAEnumNetworkEvents, (void*)gRealWSAEnumNetworkEvents);
    if (!real) {
        --depth;
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    int r = real(s, hEventObject, lpNetworkEvents);
    --depth;
    return r;
}

// ---- ws2_32!WSAAsyncSelect (Delphi/VCL window-message socket IO) ----
typedef int (WINAPI *FnWSAAsyncSelect)(SOCKET, HWND, u_int, LONG);
static FnWSAAsyncSelect gRealWSAAsyncSelect = nullptr;
static BYTE*            gTrampolineWSAAsyncSelect = nullptr;
static void*            gExportWSAAsyncSelect = nullptr;

static int WINAPI MyWSAAsyncSelect(SOCKET s, HWND hWnd, u_int wMsg, LONG lEvent)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    ++depth;

    note_async_select(s, hWnd, wMsg);
    log_verbose("WSAAsyncSelect sock=%u hwnd=%p msg=%u events=0x%lx",
             (unsigned)s, hWnd, wMsg, (unsigned long)lEvent);

    auto real = (FnWSAAsyncSelect)hook_real_entry(
        gExportWSAAsyncSelect, gTrampolineWSAAsyncSelect,
        (void*)MyWSAAsyncSelect, (void*)gRealWSAAsyncSelect);
    if (!real) {
        --depth;
        WSASetLastError(WSAEINVAL);
        return SOCKET_ERROR;
    }
    int r = real(s, hWnd, wMsg, lEvent);
    --depth;
    return r;
}

// ---- ws2_32!WSAGetOverlappedResult (log async completions) -----------
typedef BOOL (WINAPI *FnWSAGOR)(SOCKET, LPWSAOVERLAPPED, LPDWORD, BOOL, LPDWORD);
static FnWSAGOR gRealWSAGOR = nullptr;
static BYTE*    gTrampolineWSAGOR = nullptr;

static BOOL WINAPI MyWSAGOR(SOCKET s, LPWSAOVERLAPPED ov, LPDWORD bytes,
                             BOOL wait, LPDWORD flags)
{
    if (ov) {
        EnterCriticalSection(&gConnectOvCs);
        auto cit = g_pendingConnectOv.find(ov);
        if (cit != g_pendingConnectOv.end()) {
            if (bytes) *bytes = 0;
            log_verbose("WSAGOR connect complete sock=%u", (unsigned)cit->second.s);
            g_pendingConnectOv.erase(cit);
            LeaveCriticalSection(&gConnectOvCs);
            return TRUE;
        }
        LeaveCriticalSection(&gConnectOvCs);
    }
    if (is_relay_sock(s) || is_cloud_target_sock(s)) {
        PendingRecv peek;
        bool hasPending = ov && pending_find(ov, peek);
        log_verbose("WSAGOR sock=%u ov=%p wait=%d internal=%llu high=%llu pending=%d ready=%d",
                 (unsigned)s, ov, (int)wait,
                 ov ? (unsigned long long)ov->Internal : 0ULL,
                 ov ? (unsigned long long)ov->InternalHigh : 0ULL,
                 hasPending ? 1 : 0,
                 hasPending ? (peek.ready ? 1 : 0) : 0);
    }
    PendingRecv blocked;
    if (pending_find(ov, blocked) && (blocked.blocked || blocked.inject)) {
        if (wait && !blocked.ready) {
            if (blocked.ov->hEvent)
                WaitForSingleObject(blocked.ov->hEvent, INFINITE);
            else
                wait_for_respbuf(blocked.s, 5000);
            pending_find(ov, blocked);
        }
        if (finish_blocked_overlapped(blocked, bytes, "(buffered/gor)")) {
            pending_take(ov, blocked);
            return TRUE;
        }
        if (respbuf_has(s) && blocked.buf) {
            size_t n = respbuf_read(s, blocked.buf, blocked.buflen);
            if (n > 0) {
                if (bytes) *bytes = (DWORD)n;
                pending_take(ov, blocked);
                log_packet("RECV", s, blocked.buf, n, "(buffered/gor-fallback)");
                return TRUE;
            }
        }
        SetLastError(WSA_IO_INCOMPLETE);
        return FALSE;
    }

    ensure_sock_redirected(s);
    SOCKET rs = map_sock(s);
    if (rs != s) {
        if (respbuf_has(s)) {
            PendingRecv p;
            if (pending_take(ov, p) && p.buf) {
                size_t n = respbuf_read(s, p.buf, p.buflen);
                if (n > 0) {
                    if (bytes) *bytes = (DWORD)n;
                    log_packet("RECV", s, p.buf, n, "(buffered/gor-remap)");
                    return TRUE;
                }
            }
        }
        SetLastError(WSA_IO_INCOMPLETE);
        return FALSE;
    }
    BOOL r = gRealWSAGOR(s, ov, bytes, wait, flags);
    if (r && bytes && *bytes > 0) {
        PendingRecv p;
        if (pending_take(ov, p) && p.buf) {
            DWORD n = *bytes;
            if (n > p.buflen) n = p.buflen;
            log_packet("RECV", p.s, p.buf, (size_t)n, "(async)");
        }
    }
    return r;
}

// ---- kernel32!CreateIoCompletionPort / GetQueuedCompletionStatus ------
// AA.exe 登录响应用 IOCP 异步 WSARecv (overlapped!=NULL, completion==NULL,
// hEvent==NULL), 完成后走 GetQueuedCompletionStatus, 不走 SetEvent/GOR。
typedef BOOL (WINAPI *FnGQCS)(HANDLE, LPDWORD, PULONG_PTR, LPOVERLAPPED*, DWORD);
static FnGQCS                   gRealGQCS = nullptr;
static BYTE*                    gTrampolineCreateIoCompletionPort = nullptr;
static BYTE*                    gTrampolineGQCS = nullptr;

static HANDLE WINAPI MyCreateIoCompletionPort(HANDLE fileHandle, HANDLE existingPort,
                                               ULONG_PTR completionKey,
                                               DWORD concurrentThreads)
{
    HANDLE port = gRealCreateIoCompletionPort(fileHandle, existingPort,
                                              completionKey, concurrentThreads);
    log_verbose("CreateIoCompletionPort file=%p exist=%p key=%llu -> port=%p",
             fileHandle, existingPort, (unsigned long long)completionKey, port);
    if (port && (!fileHandle || fileHandle == INVALID_HANDLE_VALUE))
        g_globalIocp = port;
    note_iocp_port(port);
    if (port && fileHandle && fileHandle != INVALID_HANDLE_VALUE && gIocpReady) {
        int optType = 0;
        int optLen = sizeof(optType);
        if (getsockopt((SOCKET)fileHandle, SOL_SOCKET, SO_TYPE,
                       (char*)&optType, &optLen) == 0) {
            EnterCriticalSection(&gIocpCs);
            g_sockIocp[(SOCKET)fileHandle] = {port, completionKey};
            LeaveCriticalSection(&gIocpCs);
            log_verbose("IOCP assoc sock=%u port=%p key=%llu",
                     (unsigned)(SOCKET)fileHandle, port,
                     (unsigned long long)completionKey);
        } else {
            log_note("CreateIoCompletionPort getsockopt FAILED err=%d",
                     WSAGetLastError());
        }
    }
    return port;
}

static bool try_dequeue_connect_gqcs(HANDLE port, LPDWORD bytes,
                                     PULONG_PTR key, LPOVERLAPPED* ov)
{
    if (!ov) return false;
    EnterCriticalSection(&gConnectOvCs);
    for (auto it = g_pendingConnectOv.begin(); it != g_pendingConnectOv.end(); ++it) {
        if (it->second.port && port && it->second.port != port) continue;
        *ov = it->first;
        if (bytes) *bytes = 0;
        if (key) *key = it->second.key ? it->second.key : (ULONG_PTR)it->second.s;
        log_verbose("GQCS connect complete sock=%u port=%p",
                 (unsigned)it->second.s, port);
        g_pendingConnectOv.erase(it);
        LeaveCriticalSection(&gConnectOvCs);
        return true;
    }
    LeaveCriticalSection(&gConnectOvCs);
    return false;
}

static void queue_connect_completion(SOCKET s, LPOVERLAPPED ov)
{
    if (!ov) return;
    ov->Internal = 0;
    ov->InternalHigh = 0;
    IocpAssoc ia = {0, 0};
    lookup_iocp(s, ia);
    ULONG_PTR ckey = ia.key ? ia.key : (ULONG_PTR)s;
    HANDLE port = pick_iocp_port(s);
    if (try_post_iocp_completion(s, ov, 0, ckey)) {
        log_verbose("ConnectEx IOCP posted sock=%u port=%p", (unsigned)s, port);
        return;
    }
    EnterCriticalSection(&gConnectOvCs);
    g_pendingConnectOv[ov] = {s, ckey, port};
    LeaveCriticalSection(&gConnectOvCs);
    log_verbose("ConnectEx queued for GQCS sock=%u port=%p", (unsigned)s, port);
}

static bool try_dequeue_synthetic_gqcs(HANDLE port, LPDWORD bytes,
                                       PULONG_PTR key, LPOVERLAPPED* ov)
{
    if (!gPendingReady || !ov) return false;
    EnterCriticalSection(&gPendingCs);
    for (int i = 0; i < kMaxPending; ++i) {
        if (!gPending[i].ov || !(gPending[i].blocked || gPending[i].inject) || !gPending[i].ready)
            continue;
        IocpAssoc ia = {0, 0};
        lookup_iocp(gPending[i].s, ia);
        if (ia.port && port && ia.port != port) continue;
        *ov = gPending[i].ov;
        if (bytes) *bytes = gPending[i].completedBytes;
        if (key) *key = ia.key;
        char* buf = gPending[i].buf;
        DWORD n = gPending[i].completedBytes;
        SOCKET s = gPending[i].s;
        gPending[i].ov = nullptr;
        gPending[i].blocked = false;
        gPending[i].ready = false;
        LeaveCriticalSection(&gPendingCs);
        if (buf && n > 0)
            log_packet("RECV", s, buf, n, "(buffered/gqcs-dequeue)");
        return true;
    }
    LeaveCriticalSection(&gPendingCs);
    return false;
}

static bool finish_blocked_overlapped(PendingRecv& blocked, LPDWORD bytes,
                                      const char* tag)
{
    DWORD n = blocked.completedBytes;
    if (!n && blocked.ov) {
        if (blocked.ov->InternalHigh > 0)
            n = (DWORD)blocked.ov->InternalHigh;
        else if (blocked.ov->Internal > 0
                 && blocked.ov->Internal != (ULONG_PTR)ERROR_IO_PENDING)
            n = (DWORD)blocked.ov->Internal;
    }
    if (!n) return false;
    if (bytes) *bytes = n;
    if (blocked.buf)
        log_packet("RECV", blocked.s, blocked.buf, n, tag);
    return true;
}

static BOOL WINAPI MyGQCS(HANDLE port, LPDWORD bytes, PULONG_PTR key,
                          LPOVERLAPPED* ov, DWORD ms)
{
    if (port) {
        EnterCriticalSection(&gIocpPortCs);
        if (g_cachedIocpPort != port) {
            log_verbose("GQCS port=%p wait=%ums", port, ms);
            g_cachedIocpPort = port;
        }
        LeaveCriticalSection(&gIocpPortCs);
    }

    try_inject_iocp_recvs(port);

    if (try_dequeue_connect_gqcs(port, bytes, key, ov))
        return TRUE;

    if (try_dequeue_synthetic_gqcs(port, bytes, key, ov))
        return TRUE;

    if (ms == INFINITE) {
        for (;;) {
            try_inject_iocp_recvs(port);
            if (try_dequeue_connect_gqcs(port, bytes, key, ov))
                return TRUE;
            if (try_dequeue_synthetic_gqcs(port, bytes, key, ov))
                return TRUE;
            BOOL r = gRealGQCS(port, bytes, key, ov, 100);
            if (r) return TRUE;
            if (GetLastError() != WAIT_TIMEOUT) return FALSE;
        }
    }

    if (ms == 0) {
        BOOL r = gRealGQCS(port, bytes, key, ov, 0);
        if (r) return TRUE;
        if (GetLastError() != WAIT_TIMEOUT) return FALSE;
        SetLastError(WAIT_TIMEOUT);
        return FALSE;
    }

    DWORD elapsed = 0;
    while (elapsed < ms) {
        try_inject_iocp_recvs(port);
        if (try_dequeue_connect_gqcs(port, bytes, key, ov))
            return TRUE;
        if (try_dequeue_synthetic_gqcs(port, bytes, key, ov))
            return TRUE;
        DWORD slice = ms - elapsed;
        if (slice > 100) slice = 100;
        BOOL r = gRealGQCS(port, bytes, key, ov, slice);
        if (r) return TRUE;
        if (GetLastError() != WAIT_TIMEOUT) return FALSE;
        elapsed += slice;
    }
    SetLastError(WAIT_TIMEOUT);
    return FALSE;
}

// ---- kernel32!GetOverlappedResult (log async completions) ------------
typedef BOOL (WINAPI *FnGOR)(HANDLE, LPOVERLAPPED, LPDWORD, BOOL);
static FnGOR gRealGOR = nullptr;
static BYTE* gTrampolineGOR = nullptr;

static BOOL WINAPI MyGOR(HANDLE h, LPOVERLAPPED ov, LPDWORD bytes, BOOL wait)
{
    PendingRecv blocked;
    if (pending_find((LPWSAOVERLAPPED)ov, blocked) && (blocked.blocked || blocked.inject)) {
        if (wait && !blocked.ready) {
            if (blocked.ov->hEvent)
                WaitForSingleObject(blocked.ov->hEvent, INFINITE);
            else
                wait_for_respbuf(blocked.s, 5000);
            pending_find((LPWSAOVERLAPPED)ov, blocked);
        }
        if (finish_blocked_overlapped(blocked, bytes, "(buffered/gor-k32)")) {
            pending_take((LPWSAOVERLAPPED)ov, blocked);
            return TRUE;
        }
        SetLastError(WSA_IO_INCOMPLETE);
        return FALSE;
    }

    BOOL r = gRealGOR(h, ov, bytes, wait);
    if (r && bytes && *bytes > 0) {
        PendingRecv p;
        if (pending_take((LPWSAOVERLAPPED)ov, p) && p.buf) {
            DWORD n = *bytes;
            if (n > p.buflen) n = p.buflen;
            log_packet("RECV", p.s, p.buf, (size_t)n, "(async/k32)");
        }
    }
    return r;
}

// ---- wininet!InternetConnectA (WinINet TCP target redirection) --------
// AA.exe 通过 WinINet 建立 HTTP 连接; 不 hook 此函数时 TCP 仍直连真云端。
typedef void* HINTERNET;
typedef HINTERNET (WINAPI *FnInternetConnectA)(
    HINTERNET hInternet, LPCSTR lpszServerName, WORD nServerPort,
    LPCSTR lpszUserName, LPCSTR lpszPassword,
    DWORD dwService, DWORD dwFlags, DWORD_PTR dwContext);
static FnInternetConnectA gRealInternetConnectA = nullptr;

static HINTERNET WINAPI MyInternetConnectA(
    HINTERNET hInternet, LPCSTR lpszServerName, WORD nServerPort,
    LPCSTR lpszUserName, LPCSTR lpszPassword,
    DWORD dwService, DWORD dwFlags, DWORD_PTR dwContext)
{
    LPCSTR server = lpszServerName;
    WORD port = nServerPort;
    if (lpszServerName
        && _stricmp(lpszServerName, REDIR_ORIG_IP) == 0
        && nServerPort == REDIR_ORIG_PORT) {
        server = REDIR_NEW_IP;
        port = REDIR_NEW_PORT;
        log_note("InternetConnectA REDIR %s:%d -> %s:%d",
                 REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
                 REDIR_NEW_IP, (int)REDIR_NEW_PORT);
    } else if (lpszServerName) {
        log_note("InternetConnectA %s:%d", lpszServerName, (int)nServerPort);
    }
    return gRealInternetConnectA(hInternet, server, port,
                                 lpszUserName, lpszPassword,
                                 dwService, dwFlags, dwContext);
}

// ---- wininet!HttpOpenRequestA (log) -----------------------------------
// Lets us see the verb + object path AA.exe actually requests, in case the
// Machine_code/secret payload isn't going through HttpSendRequestA's
// lpOptional body at all (e.g. appended to the URL as a query string).
typedef HINTERNET (WINAPI *FnHttpOpenRequestA)(
    HINTERNET hConnect, LPCSTR lpszVerb, LPCSTR lpszObjectName,
    LPCSTR lpszVersion, LPCSTR lpszReferrer, LPCSTR* lplpszAcceptTypes,
    DWORD dwFlags, DWORD_PTR dwContext);
static FnHttpOpenRequestA gRealHttpOpenRequestA = nullptr;

static HINTERNET WINAPI MyHttpOpenRequestA(
    HINTERNET hConnect, LPCSTR lpszVerb, LPCSTR lpszObjectName,
    LPCSTR lpszVersion, LPCSTR lpszReferrer, LPCSTR* lplpszAcceptTypes,
    DWORD dwFlags, DWORD_PTR dwContext)
{
    log_note("HttpOpenRequestA verb=%s object=%.200s referrer=%s flags=0x%lX",
             lpszVerb ? lpszVerb : "(null)",
             lpszObjectName ? lpszObjectName : "(null)",
             lpszReferrer ? lpszReferrer : "(null)",
             (unsigned long)dwFlags);
    HINTERNET req = gRealHttpOpenRequestA(hConnect, lpszVerb, lpszObjectName, lpszVersion,
                                          lpszReferrer, lplpszAcceptTypes, dwFlags, dwContext);
    if (req && lpszObjectName && strstr(lpszObjectName, ".php")) {
        g_startupPendingHttpHandle[(uintptr_t)req] = lpszObjectName;
        startup_note_api_request(lpszObjectName, "");
    }
    return req;
}

// ---- wininet!InternetReadFile (log) ----------------------------------
// AA.exe reads HTTP response via WinINet. The underlying WSARecv uses IOCP
// async path, so the sync hook cannot see its buffer; InternetReadFile is
// the high-level sync API that delivers the decoded response body to the
// application, regardless of how the lower layer fetched it.
typedef BOOL (WINAPI *FnInternetReadFile)(HANDLE, LPVOID, DWORD, LPDWORD);
static FnInternetReadFile gRealInternetReadFile = nullptr;
static BYTE*              gTrampolineInternetReadFile = nullptr;

static BOOL WINAPI MyInternetReadFile(HANDLE hFile, LPVOID lpBuffer,
                                      DWORD dwNumberOfBytesToRead,
                                      LPDWORD lpdwNumberOfBytesRead)
{
    BOOL r = gRealInternetReadFile(hFile, lpBuffer, dwNumberOfBytesToRead,
                                    lpdwNumberOfBytesRead);
    if (r && lpBuffer && lpdwNumberOfBytesRead && *lpdwNumberOfBytesRead > 0) {
        char extra[64];
        _snprintf_s(extra, _TRUNCATE, "(InternetReadFile h=0x%p)", hFile);
        log_packet("HTTP-RX", (SOCKET)(uintptr_t)hFile,
                   (const char*)lpBuffer, (size_t)*lpdwNumberOfBytesRead, extra);
        startup_track_http_rx_handle((uintptr_t)hFile,
                                     (const char*)lpBuffer,
                                     (size_t)*lpdwNumberOfBytesRead);
    }
    return r;
}

// ---- wininet!HttpSendRequestA (log + Machine_code rewrite) -------------
typedef BOOL (WINAPI *FnHttpSendRequestA)(HANDLE, LPCSTR, DWORD, LPVOID, DWORD);
typedef BOOL (WINAPI *FnHttpSendRequestW)(HANDLE, LPCWSTR, DWORD, LPVOID, DWORD);
typedef BOOL (WINAPI *FnInternetWriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD);
static FnHttpSendRequestA gRealHttpSendRequestA = nullptr;
static FnHttpSendRequestW gRealHttpSendRequestW = nullptr;
static FnInternetWriteFile gRealInternetWriteFile = nullptr;
static thread_local std::string tls_http_body;

static bool prepare_wininet_body(HANDLE hRequest, const void* input, DWORD inputLen,
                                 const char* tag, LPVOID& bodyOut, DWORD& bodyLenOut)
{
    if (!input || inputLen == 0) return false;

    std::string orig((const char*)input, inputLen);
    char extra[96];
    _snprintf_s(extra, _TRUNCATE, "(%s h=0x%p)", tag, hRequest);
    log_packet("HTTP-TX", (SOCKET)(uintptr_t)hRequest,
               orig.data(), orig.size(), extra);

    rewrite_init();
    warn_winning_numbers_if_abnormal(orig, "");
    std::string rw = rewrite_body(orig);
    if (rw == orig) return false;

    tls_http_body = rw;
    bodyOut = (LPVOID)tls_http_body.data();
    bodyLenOut = (DWORD)tls_http_body.size();
    log_packet("HTTP-TX-RW", (SOCKET)(uintptr_t)hRequest,
               tls_http_body.data(), tls_http_body.size(),
               "(secret rewritten)");
    return true;
}

static BOOL WINAPI MyHttpSendRequestA(HANDLE hRequest, LPCSTR lpszHeaders,
                                       DWORD dwHeadersLength, LPVOID lpOptional,
                                       DWORD dwOptionalLength)
{
    // Unconditional entry log (regardless of whether an optional body is
    // present) so we can tell from the log alone whether AA.exe ever calls
    // this at all, and how it's calling it, even when there's no body to
    // rewrite.
    {
        DWORD hdrLen = dwHeadersLength;
        if (lpszHeaders && hdrLen == (DWORD)-1L) hdrLen = (DWORD)strlen(lpszHeaders);
        char extra[256];
        _snprintf_s(extra, _TRUNCATE,
                    "(HttpSendRequestA h=0x%p hdrLen=%lu optLen=%lu hdr=%.120s)",
                    hRequest, (unsigned long)hdrLen, (unsigned long)dwOptionalLength,
                    lpszHeaders ? lpszHeaders : "(null)");
        log_note("%s", extra);
    }
    LPVOID body = lpOptional;
    DWORD bodyLen = dwOptionalLength;
    prepare_wininet_body(hRequest, lpOptional, dwOptionalLength,
                         "HttpSendRequestA", body, bodyLen);
    return gRealHttpSendRequestA(hRequest, lpszHeaders, dwHeadersLength,
                                  body, bodyLen);
}

static BOOL WINAPI MyHttpSendRequestW(HANDLE hRequest, LPCWSTR lpszHeaders,
                                       DWORD dwHeadersLength, LPVOID lpOptional,
                                       DWORD dwOptionalLength)
{
    LPVOID body = lpOptional;
    DWORD bodyLen = dwOptionalLength;
    prepare_wininet_body(hRequest, lpOptional, dwOptionalLength,
                         "HttpSendRequestW", body, bodyLen);
    return gRealHttpSendRequestW(hRequest, lpszHeaders, dwHeadersLength,
                                  body, bodyLen);
}

static BOOL WINAPI MyInternetWriteFile(HANDLE hFile, LPCVOID lpBuffer,
                                       DWORD dwNumberOfBytesToWrite,
                                       LPDWORD lpdwNumberOfBytesWritten)
{
    LPVOID body = (LPVOID)lpBuffer;
    DWORD bodyLen = dwNumberOfBytesToWrite;
    prepare_wininet_body(hFile, lpBuffer, dwNumberOfBytesToWrite,
                         "InternetWriteFile", body, bodyLen);
    return gRealInternetWriteFile(hFile, body, bodyLen, lpdwNumberOfBytesWritten);
}

// ---- ws2_32!connect / WSAConnect (TCP target redirection) ------------
// 把所有发往原 cloud `REDIR_ORIG_IP:REDIR_ORIG_PORT` 的连接重写到
// `REDIR_NEW_IP:REDIR_NEW_PORT`。其它目标(比如 cwl.gov.cn:443 的 TLS)
// 一字节都不动, 直接放行。
static bool redirect_sockaddr(const sockaddr* name, int namelen,
                              sockaddr_in& out_patched)
{
    if (!name || namelen < (int)sizeof(sockaddr_in)) return false;
    if (name->sa_family != AF_INET) return false;
    const sockaddr_in* sa4 = (const sockaddr_in*)name;
    if (sa4->sin_addr.s_addr != redir_orig_addr()) return false;
    if (ntohs(sa4->sin_port) != REDIR_ORIG_PORT) return false;

    out_patched = *sa4;
    out_patched.sin_addr.s_addr = redir_new_addr();
    out_patched.sin_port = htons(REDIR_NEW_PORT);
    return true;
}

typedef int (WINAPI *PFN_connect)(SOCKET, const sockaddr*, int);
static BYTE*       gTrampolineConnect = nullptr;

static int WINAPI MyConnect(SOCKET s, const sockaddr* name, int namelen)
{
    if (name && namelen >= (int)sizeof(sockaddr_in) && name->sa_family == AF_INET) {
        const sockaddr_in* sa = (const sockaddr_in*)name;
        unsigned char* b = (unsigned char*)&sa->sin_addr;
        log_verbose("connect() sock=%u -> %u.%u.%u.%u:%u",
                 (unsigned)s, b[0], b[1], b[2], b[3], ntohs(sa->sin_port));
    } else {
        log_note("connect() sock=%u family=%d namelen=%d",
                 (unsigned)s, name ? name->sa_family : -1, namelen);
    }
    sockaddr_in patched;
    if (redirect_sockaddr(name, namelen, patched)) {
        log_note("connect REDIR sock=%u %s:%d -> %s:%d",
                 (unsigned)s,
                 REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
                 REDIR_NEW_IP, (int)REDIR_NEW_PORT);
        return gRealConnect(s, (const sockaddr*)&patched, sizeof(patched));
    }
    if (name && namelen >= (int)sizeof(sockaddr_in) && name->sa_family == AF_INET
        && gRelayReady) {
        const sockaddr_in* sa = (const sockaddr_in*)name;
        if (sa->sin_addr.s_addr == relay_listen_addr()
            && ntohs(sa->sin_port) == REDIR_ORIG_PORT) {
            patched = *sa;
            patched.sin_port = htons(RELAY_LISTEN_PORT);
            log_note("connect RELAY-PORT sock=%u %s:%d -> %s:%d",
                     (unsigned)s, RELAY_LISTEN_IP, (int)REDIR_ORIG_PORT,
                     RELAY_LISTEN_IP, (int)RELAY_LISTEN_PORT);
            return gRealConnect(s, (const sockaddr*)&patched, sizeof(patched));
        }
    }
    return gRealConnect(s, name, namelen);
}

typedef int (WINAPI *PFN_WSAConnect)(SOCKET, const sockaddr*, int,
                                     LPWSABUF, LPWSABUF, LPQOS, LPQOS);
static PFN_WSAConnect gRealWSAConnect = nullptr;
static BYTE*          gTrampolineWSAConnect = nullptr;

static int WINAPI MyWSAConnect(SOCKET s, const sockaddr* name, int namelen,
                                LPWSABUF lpCallerData, LPWSABUF lpCalleeData,
                                LPQOS lpSQOS, LPQOS lpGQOS)
{
    if (name && namelen >= (int)sizeof(sockaddr_in) && name->sa_family == AF_INET) {
        const sockaddr_in* sa = (const sockaddr_in*)name;
        unsigned char* b = (unsigned char*)&sa->sin_addr;
        log_verbose("WSAConnect() sock=%u -> %u.%u.%u.%u:%u",
                 (unsigned)s, b[0], b[1], b[2], b[3], ntohs(sa->sin_port));
    }
    sockaddr_in patched;
    if (redirect_sockaddr(name, namelen, patched)) {
        log_note("WSAConnect REDIR sock=%u %s:%d -> %s:%d",
                 (unsigned)s,
                 REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
                 REDIR_NEW_IP, (int)REDIR_NEW_PORT);
        return gRealWSAConnect(s, (const sockaddr*)&patched, sizeof(patched),
                                lpCallerData, lpCalleeData, lpSQOS, lpGQOS);
    }
    return gRealWSAConnect(s, name, namelen, lpCallerData, lpCalleeData,
                            lpSQOS, lpGQOS);
}

// ---- mswsock!ConnectEx (async connect path used by some Delphi stacks) -
static const GUID kConnectExGuid = {
    0x25a207b9, 0xddf3, 0x4660,
    {0x8e, 0xe9, 0x76, 0xe5, 0x8c, 0x74, 0x06, 0x3e}
};
static BYTE*         gTrampolineConnectEx = nullptr;

static BOOL connectex_sync_fallback(SOCKET s, const sockaddr* target, int targetLen,
                                    PVOID sendBuf, DWORD sendLen, LPDWORD bytesSent)
{
    if (!gRealConnect) return FALSE;
    int rc = gRealConnect(s, target, targetLen);
    if (rc != 0) {
        log_note("ConnectEx sync connect FAILED sock=%u err=%d",
                 (unsigned)s, WSAGetLastError());
        return FALSE;
    }
    DWORD sent = 0;
    if (sendLen > 0 && sendBuf) {
        int n = gRealSend ? gRealSend(s, (const char*)sendBuf, (int)sendLen, 0)
                          : send(s, (const char*)sendBuf, (int)sendLen, 0);
        if (n <= 0) {
            log_note("ConnectEx sync send FAILED sock=%u err=%d",
                     (unsigned)s, WSAGetLastError());
            return FALSE;
        }
        sent = (DWORD)n;
    }
    if (bytesSent) *bytesSent = sent;
    return TRUE;
}

#ifndef SO_UPDATE_CONNECT_CONTEXT
#define SO_UPDATE_CONNECT_CONTEXT 0x7010
#endif

static void fix_connectex_context(SOCKET s)
{
    setsockopt(s, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0);
}

static BOOL connectex_no_iocp_yet(SOCKET s)
{
    IocpAssoc ia = {0, 0};
    lookup_iocp(s, ia);
    return !ia.port && !g_globalIocp;
}

static BOOL WINAPI MyConnectEx(SOCKET s, const sockaddr* name, int namelen,
                               PVOID sendBuf, DWORD sendLen,
                               LPDWORD bytesSent, LPOVERLAPPED ov)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        PFN_ConnectEx real = gOrigConnectEx ? gOrigConnectEx : gRealConnectEx;
        return real
            ? real(s, name, namelen, sendBuf, sendLen, bytesSent, ov)
            : FALSE;
    }
    ++depth;
    const sockaddr* target = name;
    int targetLen = namelen;
    if (name && namelen >= (int)sizeof(sockaddr_in) && name->sa_family == AF_INET) {
        const sockaddr_in* sa = (const sockaddr_in*)name;
        unsigned char* b = (unsigned char*)&sa->sin_addr;
        log_verbose("ConnectEx() sock=%u -> %u.%u.%u.%u:%u",
                 (unsigned)s, b[0], b[1], b[2], b[3], ntohs(sa->sin_port));
    }
    sockaddr_in patched;
    if (redirect_sockaddr(name, namelen, patched)) {
        sockaddr_in relayAddr = {0};
        relayAddr.sin_family = AF_INET;
        relayAddr.sin_addr.s_addr = relay_listen_addr();
        relayAddr.sin_port = htons(RELAY_LISTEN_PORT);
        log_note("ConnectEx REDIR sock=%u %s:%d -> %s:%d",
                 (unsigned)s,
                 REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
                 RELAY_LISTEN_IP, (int)RELAY_LISTEN_PORT);
        g_relayLastAppSock = s;
        if (gRealConnect) {
            int rc = gRealConnect(s, (sockaddr*)&relayAddr, sizeof(relayAddr));
            if (rc == 0) {
                fix_connectex_context(s);
                DWORD sent = 0;
                if (sendLen > 0 && sendBuf && gRealSend) {
                    std::string chunk((const char*)sendBuf, sendLen);
                    const char* why = nullptr;
                    std::string rewritten;
                    bool holdBack = false;
                    const char* outData = (const char*)sendBuf;
                    int outLen = (int)sendLen;
                    if (rewrite_outbound(s, chunk, rewritten, why, holdBack)
                        && !holdBack && !rewritten.empty()) {
                        outData = rewritten.data();
                        outLen = (int)rewritten.size();
                        log_note("ConnectEx sendBuf rewrite sock=%u bytes=%d %s",
                                 (unsigned)s, outLen, why ? why : "");
                    }
                    int n = gRealSend(s, outData, outLen, 0);
                    if (n > 0) sent = (DWORD)n;
                }
                if (bytesSent) *bytesSent = sent;
                if (ov && !connectex_no_iocp_yet(s)) {
                    queue_connect_completion(s, ov);
                    WSASetLastError(WSA_IO_PENDING);
                    --depth;
                    return FALSE;
                }
                log_note("ConnectEx sync OK sock=%u (relay) send=%u",
                         (unsigned)s, (unsigned)sent);
                --depth;
                return TRUE;
            }
            log_note("ConnectEx-sync relay FAILED sock=%u err=%d",
                     (unsigned)s, WSAGetLastError());
            --depth;
            return FALSE;
        }
        target = (const sockaddr*)&patched;
        targetLen = (int)sizeof(patched);
    }
    if (name && namelen >= (int)sizeof(sockaddr_in)
        && name->sa_family == AF_INET
        && gOrigConnectEx) {
        const sockaddr_in* sa = (const sockaddr_in*)name;
        if (ntohs(sa->sin_port) == 443) {
            log_verbose("ConnectEx TLS passthrough sock=%u send=%u",
                     (unsigned)s, (unsigned)sendLen);
            BOOL ok = gOrigConnectEx(s, target, targetLen, sendBuf, sendLen,
                                     bytesSent, ov);
            if (ok) {
                log_note("ConnectEx TLS passthrough OK sock=%u", (unsigned)s);
            } else if (ov && WSAGetLastError() == WSA_IO_PENDING) {
                log_verbose("ConnectEx TLS passthrough pending sock=%u", (unsigned)s);
            } else {
                log_note("ConnectEx TLS passthrough FAILED sock=%u err=%d",
                         (unsigned)s, WSAGetLastError());
            }
            --depth;
            return ok;
        }
    }
    if (gOrigConnectEx) {
        DWORD sent = 0;
        log_verbose("ConnectEx passthrough begin sock=%u send=%u",
                 (unsigned)s, (unsigned)sendLen);
        BOOL ok = gOrigConnectEx(s, target, targetLen, sendBuf, sendLen, bytesSent, ov);
        if (ok) {
            log_note("ConnectEx passthrough OK sock=%u", (unsigned)s);
            --depth;
            return TRUE;
        }
        if (ov && WSAGetLastError() == WSA_IO_PENDING) {
            log_verbose("ConnectEx passthrough pending sock=%u", (unsigned)s);
            --depth;
            return FALSE;
        }
        log_note("ConnectEx passthrough FAILED sock=%u err=%d",
                 (unsigned)s, WSAGetLastError());
        --depth;
        return FALSE;
    }
    log_note("ConnectEx unavailable sock=%u", (unsigned)s);
    --depth;
    return FALSE;
}

static void ensure_connectex()
{
    if (gRealConnectEx) return;
    HMODULE hMsw = LoadLibraryA("mswsock.dll");
    void* pConnectEx = hMsw ? (void*)GetProcAddress(hMsw, "ConnectEx") : nullptr;
    if (!pConnectEx && gRealWSAIoctl) {
        SOCKET tmp = WSASocketA(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                                WSA_FLAG_OVERLAPPED);
        if (tmp != INVALID_SOCKET) {
            sockaddr_in any = {0};
            any.sin_family = AF_INET;
            any.sin_addr.s_addr = INADDR_ANY;
            bind(tmp, (sockaddr*)&any, sizeof(any));
            PFN_ConnectEx fn = nullptr;
            DWORD n = 0;
            if (call_orig_wsaiocl(tmp, SIO_GET_EXTENSION_FUNCTION_POINTER,
                              (LPVOID)&kConnectExGuid, sizeof(kConnectExGuid),
                              &fn, sizeof(fn), &n, NULL, NULL) == 0 && fn) {
                pConnectEx = (void*)fn;
                log_note("resolved ConnectEx @ %p (WSAIoctl)", fn);
            }
            closesocket(tmp);
        }
    }
    if (!pConnectEx) {
        log_note("ConnectEx resolve FAILED err=%d", WSAGetLastError());
        return;
    }
    gOrigConnectEx = (PFN_ConnectEx)pConnectEx;
    gRealConnectEx = (PFN_ConnectEx)pConnectEx;
    log_note("ConnectEx pointer captured @ %p (lazy)", pConnectEx);
    iat_hook_connectex_all(pConnectEx, (void*)MyConnectEx);
}

static DWORD WINAPI CompletionWorker(LPVOID)
{
    for (;;) {
        Sleep(20);
        try_inject_iocp_recvs(NULL);
    }
    return 0;
}

static void completion_worker_start()
{
    if (InterlockedCompareExchange(&gCompletionWorkerStarted, 1, 0) != 0)
        return;
    HANDLE ht = CreateThread(NULL, 0, CompletionWorker, NULL, 0, NULL);
    if (ht) CloseHandle(ht);
}

// ---- ws2_32!WSAIoctl (intercept ConnectEx pointer queries) ----------
static BYTE*        gTrampolineWSAIoctl = nullptr;

#ifndef FIONREAD
#define FIONREAD 0x4004667F
#endif

static int WINAPI MyWSAIoctl(SOCKET s, DWORD code, LPVOID inBuf, DWORD inLen,
                              LPVOID outBuf, DWORD outLen, LPDWORD retLen,
                              LPWSAOVERLAPPED ov,
                              LPWSAOVERLAPPED_COMPLETION_ROUTINE comp)
{
    static thread_local int depth = 0;
    if (depth > 0) {
        return call_orig_wsaiocl(s, code, inBuf, inLen, outBuf, outLen, retLen, ov, comp);
    }
    ++depth;
    if (code == FIONREAD && outBuf && outLen >= (int)sizeof(u_long)
        && (is_cloud_target_sock(s) || is_relay_sock(s) || respbuf_has(s))) {
        size_t avail = respbuf_avail(s);
        if (avail > 0) {
            *(u_long*)outBuf = (u_long)avail;
            if (retLen) *retLen = sizeof(u_long);
            log_verbose("WSAIoctl FIONREAD sock=%u avail=%zu (buffered)",
                     (unsigned)s, avail);
            --depth;
            return 0;
        }
    }
    int rc = call_orig_wsaiocl(s, code, inBuf, inLen, outBuf, outLen, retLen, ov, comp);
    if (rc == 0 && code == SIO_GET_EXTENSION_FUNCTION_POINTER
        && inBuf && outBuf && retLen && *retLen >= sizeof(void*)
        && inLen >= sizeof(GUID)) {
        const GUID* req = (const GUID*)inBuf;
        if (memcmp(req, &kConnectExGuid, sizeof(GUID)) == 0) {
            ensure_connectex();
            if (gRealConnectEx) {
                *(void**)outBuf = (void*)MyConnectEx;
                log_note("WSAIoctl returned MyConnectEx pointer");
            }
        }
    }
    --depth;
    return rc;
}

// ---- ws2_32!inet_addr (AA.exe IAT-imports this for cloud IP) --------
static BYTE*         gTrampolineInetAddr = nullptr;

static unsigned long WINAPI MyInetAddr(const char* cp)
{
    if (cp && strcmp(cp, REDIR_ORIG_IP) == 0) {
        log_note("inet_addr REDIR %s -> %s", REDIR_ORIG_IP, RELAY_LISTEN_IP);
        return gRealInetAddr(RELAY_LISTEN_IP);
    }
    return gRealInetAddr(cp);
}

// ---- ws2_32!ioctlsocket (FIONREAD polling) ---------------------------
typedef int (WINAPI *PFN_ioctlsocket)(SOCKET, long, u_long*);
static PFN_ioctlsocket gRealIoctlSocket = nullptr;
static BYTE*           gTrampolineIoctlSocket = nullptr;

static int WINAPI MyIoctlSocket(SOCKET s, long cmd, u_long* argp)
{
    if (cmd == FIONREAD && argp && (is_cloud_target_sock(s) || is_relay_sock(s) || respbuf_has(s))) {
        size_t avail = respbuf_avail(s);
        if (avail > 0) {
            *argp = (u_long)avail;
            log_verbose("ioctlsocket FIONREAD sock=%u avail=%zu (buffered)",
                     (unsigned)s, avail);
            return 0;
        }
    }
    return gRealIoctlSocket(s, cmd, argp);
}

// ---- kernel32!GetProcAddress (catch dynamic connect/ConnectEx) ------
typedef FARPROC (WINAPI *PFN_GetProcAddress)(HMODULE, LPCSTR);
static PFN_GetProcAddress gRealGetProcAddress = nullptr;
static BYTE*              gTrampolineGetProcAddress = nullptr;

static bool module_name_has(const char* path, const char* needle)
{
    if (!path || !needle) return false;
    char lower[MAX_PATH] = {0};
    lstrcpynA(lower, path, MAX_PATH);
    for (char* p = lower; *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    }
    return strstr(lower, needle) != nullptr;
}

static FARPROC WINAPI MyGetProcAddress(HMODULE hModule, LPCSTR lpProcName)
{
    FARPROC r = gRealGetProcAddress(hModule, lpProcName);
    if (!lpProcName) return r;

    char modPath[MAX_PATH] = {0};
    if (hModule) GetModuleFileNameA(hModule, modPath, MAX_PATH);

    if ((ULONG_PTR)lpProcName <= 0xFFFF) {
        USHORT ord = (USHORT)(ULONG_PTR)lpProcName;
        if (module_name_has(modPath, "ws2_32") && ord == 4 && gRealConnect) {
            log_note("GetProcAddress(ws2_32, ord_4/connect) -> MyConnect");
            return (FARPROC)MyConnect;
        }
        return r;
    }

    if (_stricmp(lpProcName, "WSAIoctl") == 0
        && module_name_has(modPath, "ws2_32") && gRealWSAIoctl) {
        return (FARPROC)MyWSAIoctl;
    }
    if (_stricmp(lpProcName, "inet_addr") == 0
        && module_name_has(modPath, "ws2_32") && gRealInetAddr) {
        return (FARPROC)MyInetAddr;
    }
    if (_stricmp(lpProcName, "connect") == 0
        && module_name_has(modPath, "ws2_32") && gRealConnect) {
        log_note("GetProcAddress(ws2_32, connect) -> MyConnect");
        return (FARPROC)MyConnect;
    }
    if (_stricmp(lpProcName, "WSAConnect") == 0
        && module_name_has(modPath, "ws2_32") && gRealWSAConnect) {
        log_note("GetProcAddress(ws2_32, WSAConnect) -> MyWSAConnect");
        return (FARPROC)MyWSAConnect;
    }
    if (_stricmp(lpProcName, "ConnectEx") == 0
        && module_name_has(modPath, "mswsock") && gRealConnectEx) {
        log_note("GetProcAddress(mswsock, ConnectEx) -> MyConnectEx");
        return (FARPROC)MyConnectEx;
    }
    if (_stricmp(lpProcName, "InternetConnectA") == 0
        && module_name_has(modPath, "wininet") && gRealInternetConnectA) {
        log_note("GetProcAddress(wininet, InternetConnectA) -> MyInternetConnectA");
        return (FARPROC)MyInternetConnectA;
    }
    if (_stricmp(lpProcName, "HttpSendRequestA") == 0
        && module_name_has(modPath, "wininet") && gRealHttpSendRequestA) {
        log_note("GetProcAddress(wininet, HttpSendRequestA) -> MyHttpSendRequestA");
        return (FARPROC)MyHttpSendRequestA;
    }
    if (_stricmp(lpProcName, "HttpSendRequestW") == 0
        && module_name_has(modPath, "wininet") && gRealHttpSendRequestW) {
        log_note("GetProcAddress(wininet, HttpSendRequestW) -> MyHttpSendRequestW");
        return (FARPROC)MyHttpSendRequestW;
    }
    if (_stricmp(lpProcName, "InternetWriteFile") == 0
        && module_name_has(modPath, "wininet") && gRealInternetWriteFile) {
        log_note("GetProcAddress(wininet, InternetWriteFile) -> MyInternetWriteFile");
        return (FARPROC)MyInternetWriteFile;
    }
    if (_stricmp(lpProcName, "HttpOpenRequestA") == 0
        && module_name_has(modPath, "wininet") && gRealHttpOpenRequestA) {
        log_note("GetProcAddress(wininet, HttpOpenRequestA) -> MyHttpOpenRequestA");
        return (FARPROC)MyHttpOpenRequestA;
    }
    return r;
}

// ---- IAT hook --------------------------------------------------------
// Match a target module's IAT entry by the *resolved* function address
// rather than by name. This avoids walking the import-name table, which
// is unreliable on some Delphi-built PEs that lack a usable
// OriginalFirstThunk (and whose FirstThunk has already been rewritten by
// the loader to absolute addresses). Wrapped in SEH so an unexpected
// pointer never brings the whole DllMain down.
static void* iat_hook_by_addr(HMODULE targetMod,
                              const char* importDll,
                              void* origAddr,
                              void* newFunc)
{
    if (!targetMod || !origAddr) return nullptr;

    void* prev = nullptr;
    __try {
        auto base = (BYTE*)targetMod;
        auto dos  = (IMAGE_DOS_HEADER*)base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
        auto nt   = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

        DWORD impRva = nt->OptionalHeader
                         .DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
        if (!impRva) return nullptr;
        auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + impRva);

        for (; imp->Name; ++imp) {
            const char* dllName = (const char*)(base + imp->Name);
            if (_stricmp(dllName, importDll) != 0) continue;

            auto thunk = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
            for (; thunk->u1.Function; ++thunk) {
                if ((void*)(uintptr_t)thunk->u1.Function != origAddr) continue;

                DWORD oldProt = 0;
                if (!VirtualProtect(&thunk->u1.Function, sizeof(void*),
                                     PAGE_READWRITE, &oldProt)) return nullptr;
                prev = (void*)(uintptr_t)thunk->u1.Function;
                thunk->u1.Function = (uintptr_t)newFunc;
                VirtualProtect(&thunk->u1.Function, sizeof(void*),
                                oldProt, &oldProt);
                return prev;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    return nullptr;
}

static void iat_hook_connect_all(void* pConnect, void* newFunc)
{
    if (!pConnect || !newFunc) return;
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                             pid);
    if (snap == INVALID_HANDLE_VALUE) return;

    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    int count = 0;
    if (Module32First(snap, &me)) {
        do {
            void* prev = iat_hook_by_addr(me.hModule, "ws2_32.dll",
                                           pConnect, newFunc);
            if (prev) ++count;
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    if (count) log_note("IAT-hooked ws2_32!connect on %d module(s)", count);
}

static void iat_hook_connectex_all(void* pConnectEx, void* newFunc)
{
    if (!pConnectEx || !newFunc) return;
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                             pid);
    if (snap == INVALID_HANDLE_VALUE) return;

    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    int count = 0;
    if (Module32First(snap, &me)) {
        do {
            void* prev = iat_hook_by_addr(me.hModule, "mswsock.dll",
                                           pConnectEx, newFunc);
            if (prev) ++count;
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    if (count) log_note("IAT-hooked mswsock!ConnectEx on %d module(s)", count);
}

static void iat_hook_gqcs_all(void* pGQCS, void* newFunc, const char* importDll)
{
    if (!pGQCS || !newFunc || !importDll) return;
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                             pid);
    if (snap == INVALID_HANDLE_VALUE) return;

    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    int count = 0;
    if (Module32First(snap, &me)) {
        do {
            void* prev = iat_hook_by_addr(me.hModule, importDll, pGQCS, newFunc);
            if (prev) ++count;
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    if (count) log_note("IAT-hooked %s!GetQueuedCompletionStatus on %d module(s)",
                        importDll, count);
}

static int iat_hook_export_all(const char* importDll, void* origAddr, void* newFunc,
                               const char* label)
{
    if (!importDll || !origAddr || !newFunc) return 0;
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                             pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    int count = 0;
    if (Module32First(snap, &me)) {
        do {
            void* prev = iat_hook_by_addr(me.hModule, importDll, origAddr, newFunc);
            if (prev) ++count;
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    if (count) log_note("IAT-hooked %s on %d module(s)", label, count);
    return count;
}

static int iat_hook_ws2_main(HMODULE mainMod, void* origAddr, void* hookFn,
                              const char* label)
{
    if (!mainMod || !origAddr || !hookFn) return 0;
    void* prev = iat_hook_by_addr(mainMod, "ws2_32.dll", origAddr, hookFn);
    if (prev) log_note("IAT-hooked ws2_32!%s on main module", label);
    return prev ? 1 : 0;
}

// ============================================================
// GDI print hook: silently corrects the 2D/1D 打印小票 row-text bug.
// AA.exe's own ticket-line concatenation garbles some rows (e.g. row 2's
// "1 2 -" becomes "1  1") even though the underlying edit boxes always
// hold the correct digits. Instead of binary-patching the closed-source
// EXE, we recompute each row's "d1 d2 d3" line straight from the live
// edit boxes and swap it in right before TextOutA draws it.
// ============================================================
typedef BOOL (WINAPI *PFN_TextOutA)(HDC, int, int, LPCSTR, int);
typedef BOOL (WINAPI *PFN_TextOutW)(HDC, int, int, LPCWSTR, int);
typedef BOOL (WINAPI *PFN_ExtTextOutA)(HDC, int, int, UINT, const RECT*, LPCSTR, UINT, const INT*);
typedef BOOL (WINAPI *PFN_ExtTextOutW)(HDC, int, int, UINT, const RECT*, LPCWSTR, UINT, const INT*);
typedef int  (WINAPI *PFN_StartDocA)(HDC, const DOCINFOA*);
typedef int  (WINAPI *PFN_StartPage)(HDC);
typedef int  (WINAPI *PFN_EndPage)(HDC);
typedef int  (WINAPI *PFN_EndDoc)(HDC);

static PFN_TextOutA    gRealTextOutA    = nullptr;
static PFN_TextOutW    gRealTextOutW    = nullptr;
static PFN_ExtTextOutA gRealExtTextOutA = nullptr;
static PFN_ExtTextOutW gRealExtTextOutW = nullptr;
typedef int  (WINAPI *PFN_AbortDoc)(HDC);

static PFN_StartDocA   gRealStartDocA   = nullptr;
static PFN_StartPage   gRealStartPage   = nullptr;
static PFN_EndPage     gRealEndPage     = nullptr;
static PFN_EndDoc      gRealEndDoc      = nullptr;
static PFN_AbortDoc    gRealAbortDoc    = nullptr;

// TextOutA/ExtTextOutA 是这个进程里所有 UI 重绘也会走的通用 GDI 函数, 不是
// 打印专属的。下面探针要用到的"当前是否在快乐8 Tab 上"判断需要枚举窗口,
// 比较重, 绝不能对着每一次普通界面重绘都跑一遍, 否则会拖慢整个客户端。
// 用这个标记把探针的枚举检查严格限制在 StartDocA~EndDoc/AbortDoc 这段
// 真正在走打印的窗口内 —— 一天也就打印几次, 完全没有性能风险。
static volatile long gInPrintJob = 0;

static void print_probe_ansi_to_utf8(const char* s, int len, char* out, int outCap)
{
    out[0] = 0;
    if (!s || len == 0) return;
    if (len < 0) len = (int)strlen(s);
    if (len > 512) len = 512;
    wchar_t wtext[520] = {0};
    int wn = MultiByteToWideChar(CP_ACP, 0, s, len, wtext, 519);
    if (wn < 0) wn = 0;
    wtext[wn] = 0;
    WideCharToMultiByte(CP_UTF8, 0, wtext, -1, out, outCap, NULL, NULL);
}

static void print_probe_wide_to_utf8(const wchar_t* s, int len, char* out, int outCap)
{
    out[0] = 0;
    if (!s || len == 0) return;
    wchar_t wtext[520] = {0};
    int wn = (len < 0) ? (int)wcslen(s) : len;
    if (wn > 519) wn = 519;
    memcpy(wtext, s, wn * sizeof(wchar_t));
    wtext[wn] = 0;
    WideCharToMultiByte(CP_UTF8, 0, wtext, -1, out, outCap, NULL, NULL);
}

// ---- 诊断专用: 记录快乐8打印过程中的 TextOut 调用, 方便核对票面 --------
// 只要当前在快乐8这个 Tab 上(不管选的是哪个子玩法), 就记录打印探针,
// 平时(其它玩法正常打印时)完全不影响, 也不会刷屏。
static bool kl8_print_probe_gate()
{
    if (InterlockedCompareExchange(&gKl8Xuan5Active, 0, 0) != 0) return true;
    // 枚举窗口找 Combo 这一步比较重, 只有确实在 StartDocA~EndDoc/AbortDoc
    // 这段真正的打印过程中才做, 避免拖慢日常界面重绘。
    if (!InterlockedCompareExchange(&gInPrintJob, 0, 0)) return false;
    HWND main = kl8_find_main_wnd();
    return main && kl8_find_visible_play_combo(main) != nullptr;
}

static void kl8_print_probe_log(const char* api, int x, int y, const char* utf8)
{
    if (!kl8_print_probe_gate()) return;
    // 有的字段(验票码这类十六进制串)是逐字符一次 TextOut 调用画出来的, 一张票
    // 就能触发几十次同步落盘日志, 拖慢实际打印节奏。这里只跳过"单字符"的调用
    // (校验码那种), 正常的整段文字(期号/金额/玩法/号码...)长度都 >= 2, 不受影响。
    if (!utf8 || strlen(utf8) <= 1) return;
    log_note("KL8 PRINT-PROBE %s (%d,%d) \"%s\"", api, x, y, utf8);
}

static void kl8_print_job_probe_log(const char* what)
{
    if (!kl8_print_probe_gate()) return;
    log_note("KL8 PRINT-JOB %s", what);
}

struct PrintFindMainWndCtx { DWORD pid; HWND hwnd; };
static BOOL CALLBACK PrintFindMainWndProc(HWND hwnd, LPARAM lp)
{
    auto* ctx = (PrintFindMainWndCtx*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    char cls[64] = {0};
    GetClassNameA(hwnd, cls, sizeof(cls));
    if (_stricmp(cls, "WTWindow") != 0) return TRUE;
    if (!ctx->hwnd || IsWindowVisible(hwnd)) ctx->hwnd = hwnd;
    return TRUE;
}

static HWND print_find_main_wnd()
{
    PrintFindMainWndCtx ctx = { GetCurrentProcessId(), nullptr };
    EnumWindows(PrintFindMainWndProc, (LPARAM)&ctx);
    return ctx.hwnd;
}

// ---- row text fixup -----------------------------------------------------
// Confirmed via the probe above: AA.exe's own ticket-line concatenation
// garbles row 2's line specifically ("1 2 -" becomes "1  1", "6 - 1"
// instead of "6 - -", etc.) in the "3D单选/组选/2D" tab's 2D/1D playtypes.
// Rows 1/3/4/5 were never observed to be wrong in that tab.
//
// IMPORTANT: this control-ID table was reverse engineered from that one
// tab/playtype only. Applying the same fixup to row 1 broke the separate
// "3D单选" playtype (id 570/480/470 resolve to different/unrelated
// controls there, e.g. a customer-name field), so the fixup below is
// intentionally restricted to row index 1 (②) -- the only row we have
// concrete evidence is actually broken. Do not widen this to other rows
// without fresh CTRL-dump evidence for that specific playtype.
static const int kFixupRowIdx = 1;  // ② only
static const int kPrintRowIds[5][3] = {
    {570, 480, 470},  // row 1 (①) -- unused, kept for reference
    {560, 490, 460},  // row 2 (②) -- the only row this fixup touches
    {550, 500, 450},  // row 3 (③) -- unused, kept for reference
    {540, 510, 440},  // row 4 (④) -- unused, kept for reference
    {530, 520, 430},  // row 5 (⑤) -- unused, kept for reference
};

static HWND gPrintMainWnd = nullptr;
static int  gPrintRowIdx  = -1;   // -1 = not currently expecting a digit line

struct PrintFindByIdCtx { int id; HWND result; };
static BOOL CALLBACK PrintFindByIdProc(HWND hwnd, LPARAM lp)
{
    auto* ctx = (PrintFindByIdCtx*)lp;
    if (GetDlgCtrlID(hwnd) == ctx->id) { ctx->result = hwnd; return FALSE; }
    return TRUE;
}

static HWND print_find_child_by_id(HWND parent, int id)
{
    if (!parent) return nullptr;
    PrintFindByIdCtx ctx = { id, nullptr };
    EnumChildWindows(parent, PrintFindByIdProc, (LPARAM)&ctx);
    return ctx.result;
}

static bool print_is_row_label(const char* utf8, int* outIdx)
{
    static const char* kLabels[5] = {
        "\xE2\x91\xA0", "\xE2\x91\xA1", "\xE2\x91\xA2", "\xE2\x91\xA3", "\xE2\x91\xA4",
    }; // UTF-8 for circled digits ①..⑤
    for (int i = 0; i < 5; ++i) {
        if (strcmp(utf8, kLabels[i]) == 0) { *outIdx = i; return true; }
    }
    return false;
}

// A ticket row's digit line only ever contains digits/spaces/dashes
// (e.g. "1 2 -", "3 4 5"); this is how we recognise it among the other
// text drawn on the same page (labels, "[1倍]", header fields, ...).
static bool print_looks_like_digit_row(const char* s)
{
    if (!s || !*s) return false;
    bool hasDigit = false;
    int len = 0;
    for (const char* p = s; *p; ++p, ++len) {
        char ch = *p;
        if (ch >= '0' && ch <= '9') { hasDigit = true; continue; }
        if (ch == ' ' || ch == '-') continue;
        return false;
    }
    return hasDigit && len > 0 && len <= 16;
}

static bool print_rebuild_row_text(int rowIdx, char* out, int outCap)
{
    if (rowIdx < 0 || rowIdx > 4 || !gPrintMainWnd) return false;
    char parts[3][32];
    for (int c = 0; c < 3; ++c) {
        HWND h = print_find_child_by_id(gPrintMainWnd, kPrintRowIds[rowIdx][c]);
        parts[c][0] = 0;
        // Only trust a control that is actually part of the currently
        // visible playtype panel; a hidden sibling panel can reuse the
        // same control ID for something unrelated (see kFixupRowIdx note).
        if (h && IsWindowVisible(h)) GetWindowTextA(h, parts[c], sizeof(parts[c]));
        if (!parts[c][0]) { parts[c][0] = '-'; parts[c][1] = 0; }
    }
    _snprintf_s(out, outCap, _TRUNCATE, "%s %s %s", parts[0], parts[1], parts[2]);
    return true;
}

static bool kl8_format_single_number_row(const char* text, int len, std::string& out)
{
    if (!text || len <= 0) return false;
    std::string token;
    std::string formatted;
    int numberCount = 0;
    bool hasPlus = false;

    for (int i = 0; i <= len; ++i) {
        char ch = i < len ? text[i] : '+';
        if (ch >= '0' && ch <= '9') {
            token += ch;
            continue;
        }
        if (ch != '+') return false;
        hasPlus = true;
        if (!token.empty()) {
            if (!formatted.empty()) formatted += ' ';
            formatted += token;
            token.clear();
            ++numberCount;
        }
    }

    if (!hasPlus || numberCount != 5) return false;
    out = formatted;
    return true;
}

static void kl8_replace_print_amount(std::string& text, bool contribution)
{
    size_t pos = text.find("0.00");
    if (pos == std::string::npos) return;
    long qty = InterlockedCompareExchange(&gKl8PrintQty, 0, 0);
    if (qty <= 0) qty = 1;
    char value[32];
    double amount = contribution ? qty * 0.60 : qty * 2.00;
    _snprintf_s(value, _TRUNCATE, "%.2f", amount);
    text.replace(pos, 4, value);
}

static BOOL WINAPI MyTextOutA(HDC hdc, int x, int y, LPCSTR lpString, int c)
{
    std::string replacedText;
    LPCSTR drawString = lpString;
    int drawCount = c;
    if (lpString) {
        int n = c >= 0 ? c : (int)strlen(lpString);
        std::string source(lpString, n);
        bool allDigits = !source.empty();
        for (char ch : source) {
            if (ch < '0' || ch > '9') {
                allDigits = false;
                break;
            }
        }
        if (allDigits && kl8_history_has_serial(source)) {
            kl8_history_add_row_y(y);
            kl8_history_reset_row(y);
        }
        bool trackedHistoryRow = kl8_history_has_row_y(y);
        if (trackedHistoryRow && kl8_history_looks_numeric(source))
            kl8_history_note_numeric(y, source);
        if (source == kGbkXuan5Fushi && trackedHistoryRow) {
            replacedText = kGbkXuan5Danshi;
            drawString = replacedText.c_str();
            drawCount = (int)replacedText.size();
            kl8_history_mark_anchor(y);
        } else if (trackedHistoryRow) {
            int zhu = 1;
            int col = kl8_history_next_col(y, zhu);
            std::string fixedCell;
            bool fixedNumberCell = col == 0 &&
                kl8_history_fix_number_cell(drawString, drawCount, zhu, fixedCell);
            if (fixedNumberCell) {
                replacedText = fixedCell;
                drawString = replacedText.c_str();
                drawCount = (int)replacedText.size();
            } else if (col == 2) {
                replacedText = std::to_string(zhu);
                drawString = replacedText.c_str();
                drawCount = (int)replacedText.size();
            }
        }
    }
    if (lpString && InterlockedCompareExchange(&gKl8NativePrintLabel, 0, 0)) {
        int n = c >= 0 ? c : (int)strlen(lpString);
        replacedText.assign(lpString, n);
        size_t pos = replacedText.find(kGbkXuan5Fushi);
        if (pos != std::string::npos) {
            replacedText.replace(pos, strlen(kGbkXuan5Fushi), kGbkXuan5Danshi);
            drawString = replacedText.c_str();
            drawCount = (int)replacedText.size();
        }
    }

    char utf8[600];
    print_probe_ansi_to_utf8(drawString, drawCount, utf8, sizeof(utf8));

    if (InterlockedCompareExchange(&gKl8NativePrintLabel, 0, 0) && drawString) {
        int n = drawCount >= 0 ? drawCount : (int)strlen(drawString);
        std::string numberRow;
        if (kl8_format_single_number_row(drawString, n, numberRow)) {
            static const char kGbkCircledOne[] = "\xA2\xD9";
            InterlockedExchange(&gKl8PrintNumberRowY, y);
            SIZE numberSize = {0};
            int multiplierX = 335;
            if (GetTextExtentPoint32A(hdc, numberRow.c_str(),
                                      (int)numberRow.size(), &numberSize))
                multiplierX = max(multiplierX, 100 + numberSize.cx + 30);
            InterlockedExchange(&gKl8PrintMultiplierX, multiplierX);
            char rowUtf8[128];
            print_probe_ansi_to_utf8(numberRow.c_str(), (int)numberRow.size(),
                                     rowUtf8, sizeof(rowUtf8));
            kl8_print_probe_log("TextOutA", 50, y + 9, "①");
            kl8_print_probe_log("TextOutA", 100, y, rowUtf8);
            if (gRealTextOutA)
                gRealTextOutA(hdc, 50, y + 9, kGbkCircledOne,
                              (int)strlen(kGbkCircledOne));
            return gRealTextOutA
                ? gRealTextOutA(hdc, 100, y, numberRow.c_str(),
                                (int)numberRow.size())
                : FALSE;
        }

        if (strncmp(utf8, "金额:", strlen("金额:")) == 0 ||
            strncmp(utf8, "感谢您为公益事业贡献", strlen("感谢您为公益事业贡献")) == 0) {
            if (replacedText.empty())
                replacedText.assign(drawString, n);
            kl8_replace_print_amount(
                replacedText,
                strncmp(utf8, "感谢您为公益事业贡献",
                        strlen("感谢您为公益事业贡献")) == 0);
            drawString = replacedText.c_str();
            drawCount = (int)replacedText.size();
            print_probe_ansi_to_utf8(drawString, drawCount, utf8, sizeof(utf8));
        }
    }

    if (InterlockedCompareExchange(&gKl8NativePrintLabel, 0, 0) &&
        strcmp(utf8, "[1倍]") == 0) {
        long rowY = InterlockedCompareExchange(&gKl8PrintNumberRowY, 0, 0);
        if (rowY >= 0) {
            x = (int)InterlockedCompareExchange(&gKl8PrintMultiplierX, 0, 0);
            y = (int)rowY + 9;
        }
    }
    kl8_print_probe_log("TextOutA", x, y, utf8);

    int labelIdx = -1;
    if (print_is_row_label(utf8, &labelIdx)) {
        gPrintRowIdx = labelIdx;
    } else if (gPrintRowIdx == kFixupRowIdx && drawString) {
        char raw[64] = {0};
        int n = (drawCount > 0) ? drawCount : (int)strlen(drawString);
        if (n > 63) n = 63;
        memcpy(raw, drawString, n);
        raw[n] = 0;
        if (print_looks_like_digit_row(raw)) {
            char fixed[64];
            // Re-validate the rebuilt text too: if the "real" control
            // turned out to hold something unexpected (see kFixupRowIdx
            // note), fall back to AA.exe's own (unmodified) string rather
            // than printing garbage.
            if (print_rebuild_row_text(gPrintRowIdx, fixed, sizeof(fixed)) &&
                print_looks_like_digit_row(fixed)) {
                int fixedLen = (int)strlen(fixed);
                gPrintRowIdx = -1;
                return gRealTextOutA ? gRealTextOutA(hdc, x, y, fixed, fixedLen) : FALSE;
            }
            gPrintRowIdx = -1;
        }
    } else if (gPrintRowIdx >= 0 && drawString) {
        // Some other row's digit line: leave gPrintRowIdx set only long
        // enough to skip past non-digit lines (e.g. "[1倍]"); once we hit
        // anything digit-row-shaped for a row we don't fix, stop tracking
        // it so we don't misattribute a later label's content.
        char raw[64] = {0};
        int n = (drawCount > 0) ? drawCount : (int)strlen(drawString);
        if (n > 63) n = 63;
        memcpy(raw, drawString, n);
        raw[n] = 0;
        if (print_looks_like_digit_row(raw)) gPrintRowIdx = -1;
    }

    return gRealTextOutA ? gRealTextOutA(hdc, x, y, drawString, drawCount) : FALSE;
}

static BOOL WINAPI MyTextOutW(HDC hdc, int x, int y, LPCWSTR lpString, int c)
{
    std::wstring replacedText;
    LPCWSTR drawString = lpString;
    int drawCount = c;
    if (lpString) {
        int n = c >= 0 ? c : (int)wcslen(lpString);
        if (kl8_wide_is_ascii_digits_dot(lpString, n)) {
            std::string source = kl8_wide_ascii_to_narrow(lpString, n);
            if (source.find('.') == std::string::npos &&
                kl8_history_has_serial(source)) {
                kl8_history_add_row_y(y);
                kl8_history_reset_row(y);
            }
            if (kl8_history_has_row_y(y))
                kl8_history_note_numeric(y, source);
        }
        bool trackedHistoryRow = kl8_history_has_row_y(y);
        if (trackedHistoryRow && n == (int)wcslen(kWideXuan5Fushi) &&
            wmemcmp(lpString, kWideXuan5Fushi, n) == 0) {
            replacedText = kWideXuan5Danshi;
            drawString = replacedText.c_str();
            drawCount = (int)replacedText.size();
            kl8_history_mark_anchor(y);
        } else if (trackedHistoryRow) {
            int zhu = 1;
            int col = kl8_history_next_col(y, zhu);
            std::wstring fixedCell;
            bool fixedNumberCell = col == 0 &&
                kl8_history_fix_number_cell_w(drawString, drawCount, zhu, fixedCell);
            if (fixedNumberCell) {
                replacedText = fixedCell;
                drawString = replacedText.c_str();
                drawCount = (int)replacedText.size();
            } else if (col == 2) {
                replacedText = std::to_wstring(zhu);
                drawString = replacedText.c_str();
                drawCount = (int)replacedText.size();
            }
        }
    }
    char utf8[600];
    print_probe_wide_to_utf8(drawString, drawCount, utf8, sizeof(utf8));
    kl8_print_probe_log("TextOutW", x, y, utf8);
    return gRealTextOutW ? gRealTextOutW(hdc, x, y, drawString, drawCount) : FALSE;
}

static BOOL WINAPI MyExtTextOutA(HDC hdc, int x, int y, UINT opt, const RECT* rc,
                                  LPCSTR lpString, UINT c, const INT* lpDx)
{
    std::string replacedText;
    LPCSTR drawString = lpString;
    UINT drawCount = c;
    if (lpString) {
        std::string source(lpString, c);
        bool allDigits = !source.empty();
        for (char ch : source) {
            if (ch < '0' || ch > '9') {
                allDigits = false;
                break;
            }
        }
        if (allDigits && kl8_history_has_serial(source)) {
            kl8_history_add_row_y(y);
            kl8_history_reset_row(y);
        }
        bool trackedHistoryRow = kl8_history_has_row_y(y);
        if (trackedHistoryRow && kl8_history_looks_numeric(source))
            kl8_history_note_numeric(y, source);
        if (source == kGbkXuan5Fushi && trackedHistoryRow) {
            replacedText = kGbkXuan5Danshi;
            drawString = replacedText.c_str();
            drawCount = (UINT)replacedText.size();
            kl8_history_mark_anchor(y);
        } else if (trackedHistoryRow) {
            int zhu = 1;
            int col = kl8_history_next_col(y, zhu);
            std::string fixedCell;
            // lpDx (若非空)是按原始长度分配的逐字符间距数组, 改变文本长度
            // 后继续原样传下去会越界读取, 所以只在没有自定义间距时才真正改写。
            bool fixedNumberCell = !lpDx && col == 0 &&
                kl8_history_fix_number_cell(drawString, (int)drawCount, zhu, fixedCell);
            if (fixedNumberCell) {
                replacedText = fixedCell;
                drawString = replacedText.c_str();
                drawCount = (UINT)replacedText.size();
            } else if (!lpDx && col == 2) {
                replacedText = std::to_string(zhu);
                drawString = replacedText.c_str();
                drawCount = (UINT)replacedText.size();
            }
        }
    }
    char utf8[600];
    print_probe_ansi_to_utf8(drawString, (int)drawCount, utf8, sizeof(utf8));
    kl8_print_probe_log("ExtTextOutA", x, y, utf8);
    return gRealExtTextOutA
        ? gRealExtTextOutA(hdc, x, y, opt, rc, drawString, drawCount, lpDx)
        : FALSE;
}

static BOOL WINAPI MyExtTextOutW(HDC hdc, int x, int y, UINT opt, const RECT* rc,
                                  LPCWSTR lpString, UINT c, const INT* lpDx)
{
    std::wstring replacedText;
    LPCWSTR drawString = lpString;
    UINT drawCount = c;
    if (lpString) {
        int n = (int)c;
        if (kl8_wide_is_ascii_digits_dot(lpString, n)) {
            std::string source = kl8_wide_ascii_to_narrow(lpString, n);
            if (source.find('.') == std::string::npos &&
                kl8_history_has_serial(source)) {
                kl8_history_add_row_y(y);
                kl8_history_reset_row(y);
            }
            if (kl8_history_has_row_y(y))
                kl8_history_note_numeric(y, source);
        }
        bool trackedHistoryRow = kl8_history_has_row_y(y);
        if (trackedHistoryRow && n == (int)wcslen(kWideXuan5Fushi) &&
            wmemcmp(lpString, kWideXuan5Fushi, n) == 0) {
            replacedText = kWideXuan5Danshi;
            drawString = replacedText.c_str();
            drawCount = (UINT)replacedText.size();
            kl8_history_mark_anchor(y);
        } else if (trackedHistoryRow) {
            int zhu = 1;
            int col = kl8_history_next_col(y, zhu);
            std::wstring fixedCell;
            // lpDx (若非空)是按原始长度分配的逐字符间距数组, 改变文本长度
            // 后继续原样传下去会越界读取, 所以只在没有自定义间距时才真正改写。
            bool fixedNumberCell = !lpDx && col == 0 &&
                kl8_history_fix_number_cell_w(drawString, (int)drawCount, zhu, fixedCell);
            if (fixedNumberCell) {
                replacedText = fixedCell;
                drawString = replacedText.c_str();
                drawCount = (UINT)replacedText.size();
            } else if (!lpDx && col == 2) {
                replacedText = std::to_wstring(zhu);
                drawString = replacedText.c_str();
                drawCount = (UINT)replacedText.size();
            }
        }
    }
    char utf8[600];
    print_probe_wide_to_utf8(drawString, (int)drawCount, utf8, sizeof(utf8));
    kl8_print_probe_log("ExtTextOutW", x, y, utf8);
    return gRealExtTextOutW ? gRealExtTextOutW(hdc, x, y, opt, rc, drawString, drawCount, lpDx) : FALSE;
}

// ------------------------------------------------------------------
// 探针实测证明: "打印历史"弹窗的表格文字(流水号/金额/玩法/号码/最高赔/
// 注数/已卖等)实际是靠 DrawTextA 画出来的(ANSI 原文, 未做任何字形转换);
// ExtTextOutW 那批看似乱码的调用是 comctl32 内部用 ETO_GLYPHINDEX 字形
// 索引重绘同一段文字的底层优化路径, 传的根本不是 Unicode 码点, 拿字面量
// 去比对永远比不中。玩法列命中"选五复式"那一刻起, 后续同一行的 DrawTextA
// 调用相对顺序固定: 第 0 次是号码, 第 1 次是最高赔, 第 2 次是注数, 用这个
// 相对计数代替坐标; 行号用 DrawTextA 的 lprc->top(而不是 TextOut 的 y)做键。
typedef int (WINAPI *PFN_DrawTextA)(HDC, LPCSTR, int, LPRECT, UINT);
static PFN_DrawTextA gRealDrawTextA = nullptr;

static int WINAPI MyDrawTextA(HDC hdc, LPCSTR lpchText, int cchText, LPRECT lprc, UINT format)
{
    std::string replacedText;
    LPCSTR drawText = lpchText;
    int drawCount = cchText;
    int rowKey = lprc ? lprc->top : 0;

    if (lpchText) {
        int n = cchText >= 0 ? cchText : (int)strlen(lpchText);
        drawCount = n;
        std::string source(lpchText, n);
        bool allDigits = !source.empty();
        for (char ch : source) {
            if (ch < '0' || ch > '9') { allDigits = false; break; }
        }
        if (allDigits && kl8_history_has_serial(source)) {
            kl8_history_add_row_y(rowKey);
            kl8_history_reset_row(rowKey);
        }
        bool trackedHistoryRow = kl8_history_has_row_y(rowKey);
        if (trackedHistoryRow && kl8_history_looks_numeric(source))
            kl8_history_note_numeric(rowKey, source);
        if (source == kGbkXuan5Fushi && trackedHistoryRow) {
            replacedText = kGbkXuan5Danshi;
            drawText = replacedText.c_str();
            drawCount = (int)replacedText.size();
            kl8_history_mark_anchor(rowKey);
        } else if (trackedHistoryRow) {
            int zhu = 1;
            int col = kl8_history_next_col(rowKey, zhu);
            std::string fixedCell;
            bool fixedNumberCell = col == 0 &&
                kl8_history_fix_number_cell(drawText, drawCount, zhu, fixedCell);
            if (fixedNumberCell) {
                replacedText = fixedCell;
                drawText = replacedText.c_str();
                drawCount = (int)replacedText.size();
            } else if (col == 1) {
                // 选五单式: 1 注命中 5 个号码全中(五中五)最高赔 1000 元/注,
                // 与选五复式池数=选数时的注数一样, 按 zhu 注折算。
                replacedText = std::to_string(zhu * 1000);
                drawText = replacedText.c_str();
                drawCount = (int)replacedText.size();
            } else if (col == 2) {
                replacedText = std::to_string(zhu);
                drawText = replacedText.c_str();
                drawCount = (int)replacedText.size();
            }
        }
    }

    return gRealDrawTextA ? gRealDrawTextA(hdc, drawText, drawCount, lprc, format) : 0;
}

static void install_history_fix_hook()
{
    HMODULE hUser = GetModuleHandleA("user32.dll");
    if (!hUser) return;

    void* addr = (void*)GetProcAddress(hUser, "DrawTextA");
    if (!addr) return;
    gRealDrawTextA = (PFN_DrawTextA)addr;
    iat_hook_export_all("user32.dll", addr, (void*)MyDrawTextA, "DrawTextA");
}

static int WINAPI MyStartDocA(HDC hdc, const DOCINFOA* lpdi)
{
    InterlockedExchange(&gInPrintJob, 1);
    InterlockedExchange(&gKl8PrintNumberRowY, -1);
    InterlockedExchange(&gKl8PrintMultiplierX, 335);
    gPrintMainWnd = print_find_main_wnd();
    gPrintRowIdx  = -1;
    char buf[80];
    _snprintf_s(buf, _TRUNCATE, "StartDocA hdc=%p doc=\"%s\"",
                (void*)hdc, (lpdi && lpdi->lpszDocName) ? lpdi->lpszDocName : "");
    kl8_print_job_probe_log(buf);
    return gRealStartDocA ? gRealStartDocA(hdc, lpdi) : SP_ERROR;
}

static int WINAPI MyStartPage(HDC hdc)
{
    char buf[40];
    _snprintf_s(buf, _TRUNCATE, "StartPage hdc=%p", (void*)hdc);
    kl8_print_job_probe_log(buf);
    return gRealStartPage ? gRealStartPage(hdc) : SP_ERROR;
}

static int WINAPI MyEndPage(HDC hdc)
{
    char buf[40];
    _snprintf_s(buf, _TRUNCATE, "EndPage hdc=%p", (void*)hdc);
    kl8_print_job_probe_log(buf);
    return gRealEndPage ? gRealEndPage(hdc) : SP_ERROR;
}

static int WINAPI MyEndDoc(HDC hdc)
{
    char buf[40];
    _snprintf_s(buf, _TRUNCATE, "EndDoc hdc=%p", (void*)hdc);
    kl8_print_job_probe_log(buf);
    InterlockedExchange(&gInPrintJob, 0);
    int result = gRealEndDoc ? gRealEndDoc(hdc) : SP_ERROR;
    if (InterlockedExchange(&gKl8NativePrintLabel, 0)) {
        HWND main = kl8_find_main_wnd();
        HWND combo = main ? kl8_find_visible_play_combo(main) : nullptr;
        int idx = kl8_get_fushi_redir_idx(combo);
        if (idx >= 0)
            kl8_replace_combo_item(combo, idx, kGbkXuan5Danshi);
        log_note("KL8 print finish: restored 选五单式 label");
    }
    return result;
}

static int WINAPI MyAbortDoc(HDC hdc)
{
    char buf[40];
    _snprintf_s(buf, _TRUNCATE, "AbortDoc hdc=%p", (void*)hdc);
    kl8_print_job_probe_log(buf);
    InterlockedExchange(&gInPrintJob, 0);
    int result = gRealAbortDoc ? gRealAbortDoc(hdc) : SP_ERROR;
    if (InterlockedExchange(&gKl8NativePrintLabel, 0)) {
        HWND main = kl8_find_main_wnd();
        HWND combo = main ? kl8_find_visible_play_combo(main) : nullptr;
        int idx = kl8_get_fushi_redir_idx(combo);
        if (idx >= 0)
            kl8_replace_combo_item(combo, idx, kGbkXuan5Danshi);
    }
    return result;
}

static void install_print_probe_hook()
{
    HMODULE hGdi = GetModuleHandleA("gdi32.dll");
    if (!hGdi) return;
    HMODULE mainMod = GetModuleHandleA(NULL);

    // TextOutA/StartDocA/... 只在 AA.exe 主模块自己的 IAT 里打(它自己手写的
    // 票面绘制代码走这条路径)。但"打印历史"这个表格实测两条 ANSI/Unicode
    // TextOut 探针都完全没命中过 —— 说明它的格子文字是由 comctl32.dll(标准
    // ListView 控件内部绘制逻辑)直接调用 gdi32 画的, 用的是 comctl32 自己
    // 的 IAT, 不经过 AA.exe 主模块的导入表, 补丁 mainMod 那份完全打不到。
    // TextOutW/ExtTextOutW 额外用 iat_hook_export_all 扫一遍所有已加载模块
    // 的 IAT(跟 wininet 那几个钩子一样的做法), 才能覆盖到 comctl32 这种
    // "系统 DLL 内部互相调用"的场景; 其它打印专用的 API 维持只打主模块。
    struct { const char* name; void** realSlot; void* hookFn; bool allModules; } items[] = {
        { "TextOutA",    (void**)&gRealTextOutA,    (void*)MyTextOutA,    false },
        { "TextOutW",    (void**)&gRealTextOutW,    (void*)MyTextOutW,    true  },
        { "ExtTextOutA", (void**)&gRealExtTextOutA, (void*)MyExtTextOutA, false },
        { "ExtTextOutW", (void**)&gRealExtTextOutW, (void*)MyExtTextOutW, true  },
        { "StartDocA",   (void**)&gRealStartDocA,   (void*)MyStartDocA,   false },
        { "StartPage",   (void**)&gRealStartPage,   (void*)MyStartPage,   false },
        { "EndPage",     (void**)&gRealEndPage,     (void*)MyEndPage,     false },
        { "EndDoc",      (void**)&gRealEndDoc,      (void*)MyEndDoc,      false },
        { "AbortDoc",    (void**)&gRealAbortDoc,    (void*)MyAbortDoc,    false },
    };

    for (auto& it : items) {
        void* addr = (void*)GetProcAddress(hGdi, it.name);
        if (!addr) continue;
        *it.realSlot = addr;
        if (it.allModules)
            iat_hook_export_all("gdi32.dll", addr, it.hookFn, it.name);
        else
            iat_hook_by_addr(mainMod, "gdi32.dll", addr, it.hookFn);
    }
}

// ---- one-shot installer ----------------------------------------------
static void install_network_hook()
{
    sockmap_init();

    WSADATA wsaProbe;
    WSAStartup(MAKEWORD(2, 2), &wsaProbe);

    HMODULE h = LoadLibraryA("ws2_32.dll");
    if (!h) { log_note("LoadLibrary ws2_32.dll failed"); return; }

    void* pSend       = (void*)GetProcAddress(h, "WSASend");
    void* pRecv       = (void*)GetProcAddress(h, "WSARecv");
    void* pSendStd    = (void*)GetProcAddress(h, "send");
    void* pRecvStd    = (void*)GetProcAddress(h, "recv");
    void* pConnect    = (void*)GetProcAddress(h, "connect");
    void* pWSAConnect = (void*)GetProcAddress(h, "WSAConnect");
    void* pWSAIoctl   = (void*)GetProcAddress(h, "WSAIoctl");
    void* pInetAddr   = (void*)GetProcAddress(h, "inet_addr");
    void* pClose      = (void*)GetProcAddress(h, "closesocket");
    void* pSelect     = (void*)GetProcAddress(h, "select");

    if (pSend) {
        gRealWSASend = (PFN_WSASend)pSend;
        log_note("WSASend bypass real=%p (IAT-only)", pSend);
    }
    if (pRecv) {
        gRealWSARecv = (PFN_WSARecv)pRecv;
        log_note("WSARecv bypass real=%p (IAT-only)", pRecv);
    }
    if (pClose) {
        gRealCloseSocket = (PFN_closesocket)pClose;
        log_note("closesocket bypass real=%p (IAT-only)", pClose);
    }

    // recv/send/select/WSA*Event*/inet_addr/connect: IAT-hook AA.exe only.
    // Global inline hooks here break webio.dll / WINHTTP.dll (startup AV).
    // recv/send: IAT-hook AA.exe only. Global send inline hook crashes webio.
    if (pSendStd) {
        gRealSend = (PFN_send)pSendStd;
        log_note("send bypass real=%p (relay rewrite path)", pSendStd);
    }
    if (pRecvStd) {
        gRealRecv = (PFN_recv)pRecvStd;
        log_note("recv bypass real=%p (IAT-only)", pRecvStd);
    }
    if (pSelect) {
        gExportSelect = pSelect;
        gRealSelect = (PFN_select)pSelect;
        log_note("select bypass real=%p (IAT-only)", pSelect);
    }
    void* pEvtSel = (void*)GetProcAddress(h, "WSAEventSelect");
    void* pEnumEvt = (void*)GetProcAddress(h, "WSAEnumNetworkEvents");
    if (pEvtSel) {
        gExportWSAEventSelect = pEvtSel;
        gRealWSAEventSelect = (FnWSAEventSelect)pEvtSel;
        log_note("WSAEventSelect bypass real=%p (IAT-only)", pEvtSel);
    }
    if (pEnumEvt) {
        gExportWSAEnumNetworkEvents = pEnumEvt;
        gRealWSAEnumNetworkEvents = (FnWSAEnumNetworkEvents)pEnumEvt;
        log_note("WSAEnumNetworkEvents bypass real=%p (IAT-only)", pEnumEvt);
    }
    void* pAsyncSel = (void*)GetProcAddress(h, "WSAAsyncSelect");
    if (pAsyncSel) {
        gExportWSAAsyncSelect = pAsyncSel;
        gRealWSAAsyncSelect = (FnWSAAsyncSelect)pAsyncSel;
        log_note("WSAAsyncSelect bypass real=%p (IAT-only)", pAsyncSel);
    }
    if (pConnect) {
        gRealConnect = (PFN_connect)pConnect;
        log_note("connect bypass real=%p (IAT-only)", pConnect);
    }
    if (pWSAConnect) {
        gRealWSAConnect = (PFN_WSAConnect)pWSAConnect;
        log_note("WSAConnect bypass real=%p (IAT-only)", pWSAConnect);
    }
    if (pInetAddr) {
        gRealInetAddr = (PFN_inet_addr)pInetAddr;
        log_note("inet_addr bypass real=%p (IAT-only)", pInetAddr);
        init_redir_addrs();
        relay_start();
    }
    if (pWSAIoctl) {
        gExportWSAIoctl = pWSAIoctl;
        if (install_inline_hook(pWSAIoctl, (void*)MyWSAIoctl, gTrampolineWSAIoctl)) {
            gRealWSAIoctl = (PFN_WSAIoctl)pWSAIoctl;
            log_note("hooked WSAIoctl @ %p (orig-bytes passthrough)", pWSAIoctl);
        } else {
            gRealWSAIoctl = (PFN_WSAIoctl)pWSAIoctl;
            log_note("WARN WSAIoctl inline hook failed real=%p", pWSAIoctl);
        }
    }
    void* pIoctlSock = (void*)GetProcAddress(h, "ioctlsocket");
    if (pIoctlSock) {
        gRealIoctlSocket = (PFN_ioctlsocket)pIoctlSock;
        log_note("ioctlsocket bypass real=%p (IAT-only)", pIoctlSock);
    }

    HMODULE hMsw = LoadLibraryA("mswsock.dll");
    void* pConnectEx = hMsw ? (void*)GetProcAddress(hMsw, "ConnectEx") : nullptr;
    if (pConnectEx) {
        gOrigConnectEx = (PFN_ConnectEx)pConnectEx;
        gRealConnectEx = (PFN_ConnectEx)pConnectEx;
        log_note("ConnectEx pointer captured @ %p (IAT/WSAIoctl path active)",
                 pConnectEx);
        iat_hook_connectex_all(pConnectEx, (void*)MyConnectEx);
    } else {
        log_note("ConnectEx export not found");
    }

    void* pWSAGOR = (void*)GetProcAddress(h, "WSAGetOverlappedResult");
    if (pWSAGOR) {
        gRealWSAGOR = (FnWSAGOR)pWSAGOR;
        log_note("WSAGetOverlappedResult bypass real=%p (IAT-only)", pWSAGOR);
    }

    HMODULE hK32 = GetModuleHandleA("kernel32.dll");
    if (hK32) {
        void* pGOR = (void*)GetProcAddress(hK32, "GetOverlappedResult");
        if (pGOR)
            gRealGOR = (FnGOR)pGOR;
    }
    HMODULE hKb  = LoadLibraryA("kernelbase.dll");
    HMODULE kmods[2] = { hK32, hKb };
    for (int ki = 0; ki < 2; ++ki) {
        HMODULE mod = kmods[ki];
        if (!mod) continue;
        void* pCIOCP = (void*)GetProcAddress(mod, "CreateIoCompletionPort");
        if (pCIOCP && !gRealCreateIoCompletionPort)
            gRealCreateIoCompletionPort = (FnCreateIoCompletionPort)pCIOCP;
        void* pGQCS = (void*)GetProcAddress(mod, "GetQueuedCompletionStatus");
        if (pGQCS && !gRealGQCS)
            gRealGQCS = (FnGQCS)pGQCS;
    }

    ensure_connectex();

    // Belt-and-suspenders: also rewrite AA.exe's IAT entries for ws2_32!recv
    // and ws2_32!send so even if the inline trampoline at ws2_32 is bypassed
    // for any reason, the direct call through AA.exe's IAT lands in us.
    HMODULE mainModWs = GetModuleHandleA(NULL);
    if (pRecvStd && mainModWs) {
        void* prev = iat_hook_by_addr(mainModWs, "ws2_32.dll", pRecvStd,
                                       (void*)Myrecv);
        if (prev) log_note("IAT-hooked ws2_32!recv on main module");
    }
    if (pSendStd && mainModWs) {
        void* prev = iat_hook_by_addr(mainModWs, "ws2_32.dll", pSendStd,
                                       (void*)Mysend);
        if (prev) log_note("IAT-hooked ws2_32!send on main module");
    }
    if (pSend && mainModWs) {
        iat_hook_ws2_main(mainModWs, pSend, (void*)MyWSASend, "WSASend");
    }
    if (pRecv && mainModWs) {
        iat_hook_ws2_main(mainModWs, pRecv, (void*)MyWSARecv, "WSARecv");
    }
    if (pClose && mainModWs) {
        iat_hook_ws2_main(mainModWs, pClose, (void*)MyCloseSocket, "closesocket");
    }
    if (pIoctlSock && mainModWs) {
        iat_hook_ws2_main(mainModWs, pIoctlSock, (void*)MyIoctlSocket, "ioctlsocket");
    }
    if (pWSAGOR && mainModWs) {
        iat_hook_ws2_main(mainModWs, pWSAGOR, (void*)MyWSAGOR, "WSAGetOverlappedResult");
    }
    if (pConnect && mainModWs) {
        void* prev = iat_hook_by_addr(mainModWs, "ws2_32.dll", pConnect,
                                       (void*)MyConnect);
        if (prev) log_note("IAT-hooked ws2_32!connect on main module");
    }
    if (pConnect) {
        iat_hook_connect_all(pConnect, (void*)MyConnect);
    }
    if (pWSAConnect && mainModWs) {
        void* prev = iat_hook_by_addr(mainModWs, "ws2_32.dll", pWSAConnect,
                                       (void*)MyWSAConnect);
        if (prev) log_note("IAT-hooked ws2_32!WSAConnect on main module");
    }

    if (pInetAddr && mainModWs) {
        void* prev = iat_hook_by_addr(mainModWs, "ws2_32.dll", pInetAddr,
                                       (void*)MyInetAddr);
        if (prev) log_note("IAT-hooked ws2_32!inet_addr on main module");
    }
    if (pSelect && mainModWs) {
        iat_hook_ws2_main(mainModWs, pSelect, (void*)MySelect, "select");
    }
    if (pEvtSel && mainModWs) {
        iat_hook_ws2_main(mainModWs, pEvtSel, (void*)MyWSAEventSelect, "WSAEventSelect");
    }
    if (pEnumEvt && mainModWs) {
        iat_hook_ws2_main(mainModWs, pEnumEvt, (void*)MyWSAEnumNetworkEvents,
                          "WSAEnumNetworkEvents");
    }
    if (pAsyncSel && mainModWs) {
        iat_hook_ws2_main(mainModWs, pAsyncSel, (void*)MyWSAAsyncSelect, "WSAAsyncSelect");
    }

    // wininet: use IAT hook on the main executable. AA.exe's IAT directly
    // calls these wininet exports; patching the IAT entry is independent
    // of the wininet entry-point byte layout (which is NOT hot-patch
    // friendly and thus breaks 5-byte inline hooks).
    HMODULE hWinInet = LoadLibraryA("wininet.dll");
    if (!hWinInet) {
        log_note("LoadLibrary wininet.dll FAILED");
        return;
    }
    HMODULE mainMod = GetModuleHandleA(NULL);

    void* addrICA = (void*)GetProcAddress(hWinInet, "InternetConnectA");
    if (addrICA) {
        gRealInternetConnectA = (FnInternetConnectA)addrICA;
        if (iat_hook_export_all("wininet.dll", addrICA, (void*)MyInternetConnectA,
                                "wininet!InternetConnectA")) {
        } else {
            void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrICA,
                                           (void*)MyInternetConnectA);
            if (prev) {
                log_note("IAT-hooked InternetConnectA (orig=%p)", addrICA);
            } else {
                log_note("IAT hook InternetConnectA FAILED");
            }
        }
    }

    void* addrIRF = (void*)GetProcAddress(hWinInet, "InternetReadFile");
    if (addrIRF) {
        gRealInternetReadFile = (FnInternetReadFile)addrIRF;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrIRF,
                                       (void*)MyInternetReadFile);
        if (prev) {
            log_note("IAT-hooked InternetReadFile (orig=%p)", addrIRF);
        } else {
            log_note("IAT hook InternetReadFile FAILED");
        }
    }

    void* addrHSRA = (void*)GetProcAddress(hWinInet, "HttpSendRequestA");
    if (addrHSRA) {
        gRealHttpSendRequestA = (FnHttpSendRequestA)addrHSRA;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrHSRA,
                                       (void*)MyHttpSendRequestA);
        if (prev) {
            log_note("IAT-hooked HttpSendRequestA (orig=%p)", addrHSRA);
        } else {
            log_note("IAT hook HttpSendRequestA FAILED");
        }
    }

    void* addrHSRW = (void*)GetProcAddress(hWinInet, "HttpSendRequestW");
    if (addrHSRW) {
        gRealHttpSendRequestW = (FnHttpSendRequestW)addrHSRW;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrHSRW,
                                       (void*)MyHttpSendRequestW);
        if (prev) {
            log_note("IAT-hooked HttpSendRequestW (orig=%p)", addrHSRW);
        } else {
            log_note("IAT hook HttpSendRequestW FAILED");
        }
    }

    void* addrIWF = (void*)GetProcAddress(hWinInet, "InternetWriteFile");
    if (addrIWF) {
        gRealInternetWriteFile = (FnInternetWriteFile)addrIWF;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrIWF,
                                       (void*)MyInternetWriteFile);
        if (prev) {
            log_note("IAT-hooked InternetWriteFile (orig=%p)", addrIWF);
        } else {
            log_note("IAT hook InternetWriteFile FAILED");
        }
    }

    if (hK32) {
        void* pGPA = (void*)GetProcAddress(hK32, "GetProcAddress");
        if (pGPA) {
            gRealGetProcAddress = (PFN_GetProcAddress)pGPA;
            iat_hook_export_all("kernel32.dll", pGPA, (void*)MyGetProcAddress,
                                "kernel32!GetProcAddress");
        }
    }

    init_redir_addrs();
    if (!gRelayReady)
        relay_start();
    ensure_disconnectex(INVALID_SOCKET);
    ensure_connectex();
}

static void install_wininet_hook_only()
{
    HMODULE hWinInet = LoadLibraryA("wininet.dll");
    if (!hWinInet) {
        log_note("LoadLibrary wininet.dll FAILED");
        return;
    }

    HMODULE mainMod = GetModuleHandleA(NULL);
    void* addrICA = (void*)GetProcAddress(hWinInet, "InternetConnectA");
    if (addrICA) {
        gRealInternetConnectA = (FnInternetConnectA)addrICA;
        if (iat_hook_export_all("wininet.dll", addrICA, (void*)MyInternetConnectA,
                                "wininet!InternetConnectA")) {
        } else {
            void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrICA,
                                           (void*)MyInternetConnectA);
            if (prev) {
                log_note("IAT-hooked InternetConnectA (orig=%p)", addrICA);
            } else {
                log_note("IAT hook InternetConnectA FAILED");
            }
        }
    }

    void* addrIRF = (void*)GetProcAddress(hWinInet, "InternetReadFile");
    if (addrIRF) {
        gRealInternetReadFile = (FnInternetReadFile)addrIRF;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrIRF,
                                       (void*)MyInternetReadFile);
        if (prev) {
            log_note("IAT-hooked InternetReadFile (orig=%p)", addrIRF);
        } else {
            log_note("IAT hook InternetReadFile FAILED");
        }
    }

    void* addrHSRA = (void*)GetProcAddress(hWinInet, "HttpSendRequestA");
    if (addrHSRA) {
        gRealHttpSendRequestA = (FnHttpSendRequestA)addrHSRA;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrHSRA,
                                       (void*)MyHttpSendRequestA);
        if (prev) {
            log_note("IAT-hooked HttpSendRequestA (orig=%p)", addrHSRA);
        } else {
            log_note("IAT hook HttpSendRequestA FAILED");
        }
    }

    void* addrHSRW = (void*)GetProcAddress(hWinInet, "HttpSendRequestW");
    if (addrHSRW) {
        gRealHttpSendRequestW = (FnHttpSendRequestW)addrHSRW;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrHSRW,
                                       (void*)MyHttpSendRequestW);
        if (prev) {
            log_note("IAT-hooked HttpSendRequestW (orig=%p)", addrHSRW);
        } else {
            log_note("IAT hook HttpSendRequestW FAILED");
        }
    }

    void* addrIWF = (void*)GetProcAddress(hWinInet, "InternetWriteFile");
    if (addrIWF) {
        gRealInternetWriteFile = (FnInternetWriteFile)addrIWF;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrIWF,
                                       (void*)MyInternetWriteFile);
        if (prev) {
            log_note("IAT-hooked InternetWriteFile (orig=%p)", addrIWF);
        } else {
            log_note("IAT hook InternetWriteFile FAILED");
        }
    }

    void* addrHORA2 = (void*)GetProcAddress(hWinInet, "HttpOpenRequestA");
    if (addrHORA2 && !gRealHttpOpenRequestA) {
        gRealHttpOpenRequestA = (FnHttpOpenRequestA)addrHORA2;
        void* prev = iat_hook_by_addr(mainMod, "wininet.dll", addrHORA2,
                                       (void*)MyHttpOpenRequestA);
        if (prev) {
            log_note("IAT-hooked HttpOpenRequestA (orig=%p)", addrHORA2);
        } else {
            log_note("IAT hook HttpOpenRequestA FAILED");
        }
    }

    HMODULE hK32 = GetModuleHandleA("kernel32.dll");
    if (hK32) {
        void* pGPA = (void*)GetProcAddress(hK32, "GetProcAddress");
        if (pGPA) {
            gRealGetProcAddress = (PFN_GetProcAddress)pGPA;
            iat_hook_export_all("kernel32.dll", pGPA, (void*)MyGetProcAddress,
                                "kernel32!GetProcAddress");
        }
    }

    log_note("stable WinINet-only hook active (redir %s:%d -> %s:%d)",
             REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
             REDIR_NEW_IP, (int)REDIR_NEW_PORT);
}

static void install_socket_redirect_only()
{
    WSADATA wsaProbe;
    WSAStartup(MAKEWORD(2, 2), &wsaProbe);
    init_redir_addrs();

    HMODULE h = LoadLibraryA("ws2_32.dll");
    if (!h) {
        log_note("LoadLibrary ws2_32.dll failed");
        return;
    }

    void* pConnect = (void*)GetProcAddress(h, "connect");
    if (pConnect && install_inline_hook(pConnect, (void*)MyConnect, gTrampolineConnect)) {
        gRealConnect = (PFN_connect)gTrampolineConnect;
        log_note("hooked connect @ %p (redir %s:%d -> %s:%d)",
                 pConnect, REDIR_ORIG_IP, (int)REDIR_ORIG_PORT,
                 REDIR_NEW_IP, (int)REDIR_NEW_PORT);
    } else {
        log_note("hook connect FAILED");
    }

    void* pWSAConnect = (void*)GetProcAddress(h, "WSAConnect");
    if (pWSAConnect && install_inline_hook(pWSAConnect, (void*)MyWSAConnect,
                                            gTrampolineWSAConnect)) {
        gRealWSAConnect = (PFN_WSAConnect)gTrampolineWSAConnect;
        log_note("hooked WSAConnect @ %p", pWSAConnect);
    } else {
        log_note("hook WSAConnect FAILED");
    }

    log_note("stable socket-only hook active");
}

// ============================================================
// DLL entry
// ============================================================
// The launcher creates AA.exe CREATE_SUSPENDED, injects us, then must wait
// until hook installation actually finishes before resuming AA.exe's main
// thread -- otherwise AA.exe can start running (and calling into ws2_32 /
// wininet) while we are still mid-install, racing with (or crashing on)
// partially-patched code. A blind Sleep() in the launcher is not a real
// guarantee, so we signal a named event once install is complete and the
// launcher waits on it instead.
static void signal_hook_ready()
{
    char name[64];
    _snprintf_s(name, _TRUNCATE, "Local\\ThemeHookReady_%lu", GetCurrentProcessId());
    HANDLE ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
    if (ev) {
        SetEvent(ev);
        CloseHandle(ev);
    }
}

static DWORD WINAPI InitThread(LPVOID)
{
    log_init();
    startup_install_handlers();
    log_note("theme_hook attached to pid=%lu", GetCurrentProcessId());
    startup_log("INIT", "theme_hook attached pid=%lu", GetCurrentProcessId());
    // The real Machine_code/secret POST goes out over a raw ws2_32 socket
    // (send/recv), not WinINet -- confirmed by logs showing zero WinINet
    // hook hits even while the backend visibly received (and rejected) the
    // request. WinINet-only hooking can never see or rewrite that traffic.
    // The previous crash from the full hook was a resume-before-hooks-ready
    // race, which launcher.cpp now fixes via ThemeHookReady_<pid> event
    // synchronization, so it's safe to re-enable full coverage here.
    install_network_hook();
    install_print_probe_hook();
    install_history_fix_hook();
    log_note("hook install complete, signaling launcher");
    startup_log("PHASE", "HOOKS_READY");
    signal_hook_ready();
    HANDLE hMonitor = CreateThread(nullptr, 0, StartupMonitorThread, nullptr, 0, nullptr);
    if (hMonitor) CloseHandle(hMonitor);
    HANDLE hScrub = CreateThread(nullptr, 0, ScrubberThread, nullptr, 0, nullptr);
    if (hScrub) CloseHandle(hScrub);
    HANDLE hCodeFix = CreateThread(nullptr, 0, CodeFixerThread, nullptr, 0, nullptr);
    if (hCodeFix) CloseHandle(hCodeFix);
    HANDLE hKl8 = CreateThread(nullptr, 0, Kl8Xuan5Thread, nullptr, 0, nullptr);
    if (hKl8) CloseHandle(hKl8);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        gSelfInstance = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE hi = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (hi) CloseHandle(hi);
    }
    return TRUE;
}

#pragma comment(linker, "/EXPORT:ThemeHookInit=_ThemeHookInit")
extern "C" __declspec(dllexport) int __cdecl ThemeHookInit(void)
{
    return 1;
}
