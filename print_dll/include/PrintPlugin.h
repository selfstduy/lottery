/**
 * PrintPlugin.h  —  票据打印插件公开 C API
 *
 * 纯 C 接口，无 Qt 依赖，可从 C / C++ / Delphi / C# P/Invoke 等任意宿主调用。
 * 内部使用 Qt PrintSupport 完成实际渲染，宿主进程无需感知 Qt 的存在。
 *
 * 使用流程：
 *   1. 调用 PrintPlugin_Init()  （进程级，只需一次）
 *   2. 填充 PrintTicketParams 结构体
 *   3. 调用 PrintTicket() 或 PrintTicketPreview()
 *   4. 失败时用 PrintPlugin_GetLastError() 取错误文本
 *   5. 进程退出前调用 PrintPlugin_Shutdown()
 */
#pragma once

#ifdef _WIN32
#  ifdef PRINT_PLUGIN_EXPORTS
#    define PRINT_API __declspec(dllexport)
#  else
#    define PRINT_API __declspec(dllimport)
#  endif
#else
#  define PRINT_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 票据打印所需的全部字段。
 * 所有字符串均为 UTF-8 编码的 C 字符串（以 '\0' 结尾）。
 * 若某字段不适用，传 NULL 或空字符串。
 */
typedef struct PrintTicketParams
{
    /* 打印机 */
    const char *printerName;      /* 设备名称，如 "XP-80C" */
    int         pageWidth;        /* 票面逻辑宽度（像素），默认 803 */
    int         rightOffset;      /* 水平右偏移，默认 30 */
    int         topOffset;        /* 垂直顶偏移，默认 0 */

    /* 订单信息 */
    const char *saleIssue;        /* 期号，如 "2026157-64" */
    const char *flowSerial;       /* 流水号，如 "64"，为空时从 saleIssue 分割 */
    const char *saleNumber;       /* 串码（条形码内容） */
    const char *saleTime;         /* 销售时间，如 "2026/06/16-22:57:49" */
    const char *drawNumber;       /* 开奖号，如 "3 2 7" */
    const char *verificationCode; /* 验票码，含连字符，如 "A824454C-ED24422B-..." */
    const char *address;          /* 销售点地址 */
    const char *playType;         /* 玩法，如 "3D单选" */
    const char *multiplier;       /* 金额文本，如 "2.00" */
    const char *activity;         /* 活动文本（可空） */

    /* 号码行：每行为一个 C 字符串，如 "1 2 3  数量 1" */
    const char *const *numbers;   /* 字符串数组指针 */
    int                numberCount;

    /* 宿主窗口句柄（PrintPreview 时用，可为 NULL） */
    void *parentHwnd;
} PrintTicketParams;

/**
 * 可用打印机列表条目。
 */
typedef struct PrinterEntry
{
    char  name[256];   /* 打印机名称 (UTF-8) */
    int   isDefault;   /* 1 = 系统默认打印机 */
} PrinterEntry;

/* ------------------------------------------------------------------ */
/*  生命周期                                                            */
/* ------------------------------------------------------------------ */

/**
 * 初始化打印插件。
 * 若宿主进程已有 QApplication 实例，直接复用；否则插件内部创建。
 * @return 1 成功，0 失败
 */
PRINT_API int PrintPlugin_Init(void);

/**
 * 释放插件占用的资源。调用后不得再调用其他接口。
 */
PRINT_API void PrintPlugin_Shutdown(void);

/* ------------------------------------------------------------------ */
/*  打印机枚举                                                          */
/* ------------------------------------------------------------------ */

/**
 * 枚举当前系统可用打印机。
 * @param outEntries  调用方分配的缓冲区
 * @param maxCount    缓冲区最多容纳的条目数
 * @return 实际写入的条目数；若系统打印机数超过 maxCount，仍只写 maxCount 条
 */
PRINT_API int PrintPlugin_EnumPrinters(PrinterEntry *outEntries, int maxCount);

/* ------------------------------------------------------------------ */
/*  打印操作                                                            */
/* ------------------------------------------------------------------ */

/**
 * 直接发送到打印机（无预览）。
 * @return 1 成功，0 失败（调用 PrintPlugin_GetLastError() 获取原因）
 */
PRINT_API int PrintPlugin_Print(const PrintTicketParams *params);

/**
 * 弹出打印预览对话框。
 * 需要宿主进程具有消息循环（即 Qt 或 Win32 窗口程序）。
 * @return 1 成功打开预览，0 失败
 */
PRINT_API int PrintPlugin_Preview(const PrintTicketParams *params);

/* ------------------------------------------------------------------ */
/*  错误信息                                                            */
/* ------------------------------------------------------------------ */

/**
 * 返回最近一次失败操作的 UTF-8 错误描述字符串。
 * 返回值指向插件内部静态缓冲区，下次调用任何打印接口前有效。
 */
PRINT_API const char *PrintPlugin_GetLastError(void);

/* ------------------------------------------------------------------ */
/*  便利宏：构造零初始化的 params                                        */
/* ------------------------------------------------------------------ */
#ifdef __cplusplus
inline PrintTicketParams MakePrintTicketParams()
{
    PrintTicketParams p = {};
    p.pageWidth    = 803;
    p.rightOffset  = 30;
    p.topOffset    = 0;
    return p;
}
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif
