QT += widgets network sql printsupport

CONFIG += c++17
TEMPLATE = app
TARGET = AsaCleanClient

INCLUDEPATH += src

SOURCES += \
    src/main.cpp \
    src/ui/MainWindow.cpp \
    src/db/DatabaseManager.cpp \
    src/db/SettingsRepository.cpp \
    src/db/NumberCompareRepository.cpp \
    src/net/ApiClient.cpp \
    src/print/PrintService.cpp \
    src/print/ZintShim.cpp

HEADERS += \
    src/ui/MainWindow.h \
    src/db/DatabaseManager.h \
    src/db/SettingsRepository.h \
    src/db/NumberCompareRepository.h \
    src/net/ApiClient.h \
    src/print/TicketData.h \
    src/print/PrintService.h \
    src/print/ZintShim.h

win32 {
    DEFINES += NOMINMAX WIN32_LEAN_AND_MEAN
}
