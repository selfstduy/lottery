cmake_minimum_required(VERSION 3.21)

project(AsaCleanClient VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Sql PrintSupport)

qt_add_executable(AsaCleanClient
    src/main.cpp
    src/ui/MainWindow.cpp
    src/db/DatabaseManager.cpp
    src/db/SettingsRepository.cpp
    src/db/NumberCompareRepository.cpp
    src/net/ApiClient.cpp
    src/print/PrintService.cpp
    src/print/ZintShim.cpp
)

target_include_directories(AsaCleanClient PRIVATE
    src
)

target_link_libraries(AsaCleanClient PRIVATE
    Qt6::Widgets
    Qt6::Network
    Qt6::Sql
    Qt6::PrintSupport
)

if(WIN32)
    target_compile_definitions(AsaCleanClient PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
