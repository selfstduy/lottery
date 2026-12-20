QT += widgets printsupport

CONFIG += c++17
TEMPLATE = lib
CONFIG += shared
TARGET = PrintPlugin

# 公开头文件路径
INCLUDEPATH += include
# 复用 new 工程的打印源文件，避免代码重复
INCLUDEPATH += ../new/src

DEFINES += PRINT_PLUGIN_EXPORTS

# Windows：生成 .dll + .lib（导入库）
win32 {
    DEFINES += NOMINMAX WIN32_LEAN_AND_MEAN
    CONFIG(release, debug|release) {
        DESTDIR = $$PWD/release
    } else {
        DESTDIR = $$PWD/debug
    }
}

SOURCES += \
    src/PrintPlugin.cpp \
    ../new/src/print/PrintService.cpp \
    ../new/src/print/ZintShim.cpp

HEADERS += \
    include/PrintPlugin.h \
    ../new/src/print/PrintService.h \
    ../new/src/print/ZintShim.h

# 链接 zint（可选；ZintShim 在库缺失时自动降级）
win32:LIBS += -L$$PWD/../new/release -lzint64
