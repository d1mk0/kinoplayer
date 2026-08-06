cmake_minimum_required(VERSION 3.16)
project(kinoplayer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network)

# QOpenGLWidget живёт в Qt5::Widgets, а в Qt6 вынесен в отдельный модуль OpenGLWidgets
if(QT_VERSION_MAJOR EQUAL 6)
    find_package(Qt6 REQUIRED COMPONENTS OpenGLWidgets)
    set(QT_GL_LIB Qt6::OpenGLWidgets)
else()
    set(QT_GL_LIB "")
endif()


# libmpv: на Linux — через pkg-config (обычный путь), на Windows готового pkg-config
# пакета нет — используем dev-архив (заголовки + import lib + dll), путь к распакованной
# папке передаётся через -DMPV_DEV_DIR=... (см. .github/workflows/build.yml, job build-windows)
if(WIN32)
    if(NOT MPV_DEV_DIR)
        set(MPV_DEV_DIR "$ENV{MPV_DEV_DIR}")
    endif()
    if(NOT MPV_DEV_DIR)
        message(FATAL_ERROR "Windows: укажи -DMPV_DEV_DIR=<путь к распакованному mpv-dev-x86_64-*.7z>")
    endif()

    find_library(MPV_LIBRARY NAMES mpv PATHS "${MPV_DEV_DIR}" "${MPV_DEV_DIR}/lib" NO_DEFAULT_PATH)
    if(NOT MPV_LIBRARY)
        message(FATAL_ERROR "не нашёл mpv.lib в ${MPV_DEV_DIR}")
    endif()

    add_library(PkgConfig::MPV INTERFACE IMPORTED)
    set_target_properties(PkgConfig::MPV PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${MPV_DEV_DIR}/include"
        INTERFACE_LINK_LIBRARIES "${MPV_LIBRARY}"
    )
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
endif()

add_executable(kinoplayer
    src/main.cpp
    src/MainWindow.cpp
    src/MainWindow.h
    src/MpvWidget.cpp
    src/MpvWidget.h
    src/KinoApiClient.cpp
    src/KinoApiClient.h
    src/AuthManager.cpp
    src/AuthManager.h
    src/DeviceAuthDialog.cpp
    src/DeviceAuthDialog.h
    src/AppSettings.cpp
    src/AppSettings.h
    src/ClickableSlider.cpp
    src/ClickableSlider.h
)

target_link_libraries(kinoplayer PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Network
    ${QT_GL_LIB}
    PkgConfig::MPV
)
