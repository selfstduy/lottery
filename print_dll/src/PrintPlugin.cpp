/**
 * PrintPlugin.cpp  —  C API 桥接层实现
 *
 * 打印策略（优先级由高到低）：
 *   1. 管道桥 (PrintBridge.exe)：若 \\.\pipe\AsaPrintBridge 可达，
 *      通过 32 位桥接进程驱动 ASA.exe 完成原始渲染路径打印。
 *   2. Qt 降级路径：管道不可用时，使用本地 PrintService（逆向还原版）。
 *
 * 注意：Qt 的 UI 类（QPrinter、QPainter 等）必须在创建 QApplication 的
 *       同一线程（主线程）上使用。
 */

#include "../include/PrintPlugin.h"
#include "../../print_bridge/protocol.h"

#include "print/PrintService.h"

#include <QApplication>
#include <QCoreApplication>
#include <QPrinterInfo>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <QDateTime>

#ifdef _WIN32
#  include <windows.h>
#endif

/* ------------------------------------------------------------------ */
/*  内部日志                                                            */
/* ------------------------------------------------------------------ */

namespace {

static char g_lastError[1024] = {};

static void writeLog(const char *tag, const char *msg)
{
#ifdef _WIN32
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    wchar_t *last = wcsrchr(exePath, L'\\');
    if (last) *(last + 1) = L'\0';
    wchar_t logPath[MAX_PATH] = {};
    wcscpy_s(logPath, exePath);
    wcscat_s(logPath, L"PrintPlugin.log");
    FILE *f = nullptr;
    _wfopen_s(&f, logPath, L"a");
    if (f) {
        const QByteArray ts = QDateTime::currentDateTime()
                              .toString("yyyy-MM-dd HH:mm:ss").toUtf8();
        fprintf(f, "[%s] [%s] %s\n", ts.constData(), tag, msg);
        fclose(f);
    }
#else
    Q_UNUSED(tag) Q_UNUSED(msg)
#endif
}

static void setLastError(const QString &msg)
{
    const QByteArray utf8 = msg.toUtf8();
    const int len = qMin(static_cast<int>(utf8.size()),
                         static_cast<int>(sizeof(g_lastError) - 1));
    memcpy(g_lastError, utf8.constData(), static_cast<size_t>(len));
    g_lastError[len] = '\0';
}

static void clearLastError() { g_lastError[0] = '\0'; }

static QString fromUtf8(const char *s)
{
    return (s && *s) ? QString::fromUtf8(s) : QString();
}

/* ------------------------------------------------------------------ */
/*  管道客户端                                                          */
/* ------------------------------------------------------------------ */

// 尝试连接管道，发送消息，读取回应。
// 返回 true 且 outReply 以 "OK" 开头表示成功。
static bool pipeCall(const char *msg, std::string &outReply)
{
    HANDLE pipe = CreateFileA(
        BRIDGE_PIPE_NAME,
        GENERIC_READ | GENERIC_WRITE,
        0, nullptr,
        OPEN_EXISTING,
        0, nullptr);

    if (pipe == INVALID_HANDLE_VALUE) {
        return false;  // 管道不存在，Bridge 未启动
    }

    DWORD mode = PIPE_READMODE_BYTE;
    SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);

    DWORD written = 0;
    WriteFile(pipe, msg, (DWORD)strlen(msg), &written, nullptr);

    char reply[512] = {};
    DWORD read = 0;
    ReadFile(pipe, reply, sizeof(reply) - 1, &read, nullptr);
    reply[read] = '\0';

    CloseHandle(pipe);
    outReply = reply;
    return true;
}

// 将 PrintTicketParams 序列化为管道协议文本
static std::string paramsToMsg(const char *cmd, const PrintTicketParams *p)
{
    auto s = [](const char *v) -> std::string { return v ? v : ""; };
    auto i2s = [](int v) { char buf[16]; sprintf_s(buf, "%d", v); return std::string(buf); };

    std::string msg;
    msg += std::string("CMD=") + cmd + "\n";
    msg += "printer="     + s(p->printerName)      + "\n";
    msg += "saleIssue="   + s(p->saleIssue)         + "\n";
    msg += "flowSerial="  + s(p->flowSerial)         + "\n";
    msg += "saleNumber="  + s(p->saleNumber)         + "\n";
    msg += "saleTime="    + s(p->saleTime)           + "\n";
    msg += "drawNumber="  + s(p->drawNumber)         + "\n";
    msg += "verifyCode="  + s(p->verificationCode)   + "\n";
    msg += "address="     + s(p->address)            + "\n";
    msg += "playType="    + s(p->playType)           + "\n";
    msg += "price="       + s(p->multiplier)         + "\n";
    msg += "activity="    + s(p->activity)           + "\n";
    msg += "width="       + i2s(p->pageWidth > 0 ? p->pageWidth : 803) + "\n";
    msg += "rightOffset=" + i2s(p->rightOffset)      + "\n";
    msg += "topOffset="   + i2s(p->topOffset)        + "\n";

    for (int i = 0; i < p->numberCount && i < 10; ++i) {
        if (p->numbers && p->numbers[i]) {
            char k[8]; sprintf_s(k, "num%d", i);
            msg += std::string(k) + "=" + p->numbers[i] + "\n";
        }
    }
    msg += "END\n";
    return msg;
}

// 通过管道桥调用打印/预览。
// 返回 true = 桥接成功并调用了 ASA 打印；false = 桥未可用。
static bool tryBridgePrint(const char *cmd, const PrintTicketParams *params,
                           QString &errOut)
{
    if (!params) return false;

    const std::string msg = paramsToMsg(cmd, params);
    std::string reply;

    if (!pipeCall(msg.c_str(), reply)) {
        // Bridge 未运行，尝试启动它
        wchar_t exeDir[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
        wchar_t *sl = wcsrchr(exeDir, L'\\');
        if (sl) *(sl + 1) = L'\0';

        wchar_t bridgePath[MAX_PATH] = {};
        wcscpy_s(bridgePath, exeDir);
        wcscat_s(bridgePath, L"PrintBridge.exe");

        if (GetFileAttributesW(bridgePath) == INVALID_FILE_ATTRIBUTES) {
            writeLog("Bridge", "PrintBridge.exe not found, falling back to Qt");
            return false;  // Bridge 不存在，降级
        }

        writeLog("Bridge", "starting PrintBridge.exe");
        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(bridgePath, nullptr, nullptr, nullptr,
                            FALSE, 0, nullptr, nullptr, &si, &pi)) {
            writeLog("Bridge", "CreateProcess failed");
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        // 等待管道就绪
        for (int i = 0; i < 30; ++i) {
            Sleep(200);
            if (pipeCall(msg.c_str(), reply)) break;
        }
        if (reply.empty()) {
            writeLog("Bridge", "pipe timeout, falling back");
            return false;
        }
    }

    writeLog("Bridge", reply.c_str());

    if (reply.compare(0, 2, "OK") == 0) {
        return true;
    }
    errOut = QString::fromUtf8(reply.c_str());
    return true;  // 桥调用了但返回了错误，仍视为"走了桥"不降级
}

/* ------------------------------------------------------------------ */
/*  Qt 降级路径辅助                                                     */
/* ------------------------------------------------------------------ */

static TicketPrintData paramsToTicketData(const PrintTicketParams *p)
{
    TicketPrintData d;
    d.printerName      = fromUtf8(p->printerName);
    d.saleIssue        = fromUtf8(p->saleIssue);
    d.flowSerial       = fromUtf8(p->flowSerial);
    d.saleNumber       = fromUtf8(p->saleNumber);
    d.saleTime         = fromUtf8(p->saleTime);
    d.drawNumber       = fromUtf8(p->drawNumber);
    d.verificationCode = fromUtf8(p->verificationCode);
    d.address          = fromUtf8(p->address);
    d.playType         = fromUtf8(p->playType);
    d.multiplier       = fromUtf8(p->multiplier);
    d.activity         = fromUtf8(p->activity);
    d.width            = (p->pageWidth > 0) ? p->pageWidth : 803;
    d.rightOffset      = p->rightOffset;
    d.topOffset        = p->topOffset;
    if (p->numbers && p->numberCount > 0) {
        d.numbers.reserve(p->numberCount);
        for (int i = 0; i < p->numberCount; ++i) {
            if (p->numbers[i])
                d.numbers.append(fromUtf8(p->numbers[i]));
        }
    }
    return d;
}

static QWidget *hwndToWidget(void *hwnd)
{
    if (!hwnd) return nullptr;
#ifdef _WIN32
    return QWidget::find(reinterpret_cast<WId>(hwnd));
#else
    Q_UNUSED(hwnd) return nullptr;
#endif
}

/* ------------------------------------------------------------------ */
/*  QApplication 管理                                                  */
/* ------------------------------------------------------------------ */

static QApplication *g_app      = nullptr;
static bool          g_ownedApp = false;

} // namespace

/* ------------------------------------------------------------------ */
/*  DLL 入口                                                           */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE /*hInst*/, DWORD reason, LPVOID /*reserved*/)
{
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        wchar_t *last = wcsrchr(exePath, L'\\');
        if (last) *(last + 1) = L'\0';
        wchar_t logPath[MAX_PATH] = {};
        wcscpy_s(logPath, exePath);
        wcscat_s(logPath, L"PrintPlugin.log");
        FILE *f = nullptr;
        _wfopen_s(&f, logPath, L"a");
        if (f) {
            fprintf(f, "--- PrintPlugin.dll LOADED ---\n");
            fclose(f);
        }
    }
    if (reason == DLL_PROCESS_DETACH && g_app && g_ownedApp) {
        delete g_app;
        g_app = nullptr; g_ownedApp = false;
    }
    return TRUE;
}
#endif

/* ------------------------------------------------------------------ */
/*  公开 API 实现                                                       */
/* ------------------------------------------------------------------ */

PRINT_API int PrintPlugin_Init(void)
{
    clearLastError();
    if (QCoreApplication::instance()) {
        writeLog("Init", "reusing host QApplication");
        return 1;
    }
    static int   fakeArgc   = 1;
    static char  fakeArgv0[] = "PrintPlugin";
    static char *fakeArgv[]  = { fakeArgv0, nullptr };
    g_app      = new QApplication(fakeArgc, fakeArgv);
    g_ownedApp = true;
    return 1;
}

PRINT_API void PrintPlugin_Shutdown(void)
{
    if (g_app && g_ownedApp) {
        delete g_app; g_app = nullptr; g_ownedApp = false;
    }
}

PRINT_API int PrintPlugin_EnumPrinters(PrinterEntry *outEntries, int maxCount)
{
    if (!outEntries || maxCount <= 0) return 0;
    const QList<QPrinterInfo> list = QPrinterInfo::availablePrinters();
    const QString defaultName      = QPrinterInfo::defaultPrinter().printerName();
    const int count = qMin(list.size(), maxCount);
    for (int i = 0; i < count; ++i) {
        const QByteArray utf8 = list.at(i).printerName().toUtf8();
        const int len = qMin(static_cast<int>(utf8.size()),
                             static_cast<int>(sizeof(outEntries[i].name) - 1));
        memcpy(outEntries[i].name, utf8.constData(), static_cast<size_t>(len));
        outEntries[i].name[len] = '\0';
        outEntries[i].isDefault = (list.at(i).printerName() == defaultName) ? 1 : 0;
    }
    return count;
}

PRINT_API int PrintPlugin_Print(const PrintTicketParams *params)
{
    clearLastError();
    writeLog("Print", params ? params->printerName : "(null)");

    if (!params) { setLastError("params 为 NULL"); return 0; }

    // 1. 优先走 PrintBridge → ASA.exe 原始渲染
    QString bridgeErr;
    if (tryBridgePrint("PRINT", params, bridgeErr)) {
        if (!bridgeErr.isEmpty()) setLastError(bridgeErr);
        return bridgeErr.isEmpty() ? 1 : 0;
    }

    // 2. 降级：Qt PrintService
    writeLog("Print", "bridge unavailable, using Qt fallback");
    if (!QCoreApplication::instance()) {
        setLastError("Qt 应用未初始化");
        return 0;
    }
    PrintService svc;
    const bool ok = svc.print(paramsToTicketData(params), hwndToWidget(params->parentHwnd));
    if (!ok) setLastError(svc.lastError().isEmpty() ? "打印失败" : svc.lastError());
    return ok ? 1 : 0;
}

PRINT_API int PrintPlugin_Preview(const PrintTicketParams *params)
{
    clearLastError();
    writeLog("Preview", params ? params->printerName : "(null)");

    if (!params) { setLastError("params 为 NULL"); return 0; }

    // 预览走 Qt（ASA.exe 的预览窗口无法嵌入到当前进程）
    if (!QCoreApplication::instance()) {
        setLastError("Qt 应用未初始化");
        return 0;
    }
    PrintService svc;
    const bool ok = svc.printPreview(paramsToTicketData(params),
                                     hwndToWidget(params->parentHwnd));
    if (!ok) setLastError(svc.lastError().isEmpty() ? "预览失败" : svc.lastError());
    return ok ? 1 : 0;
}

PRINT_API const char *PrintPlugin_GetLastError(void)
{
    return g_lastError;
}
