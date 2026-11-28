cmake_minimum_required(VERSION 3.21)

# The one place the version is written. A release is tagged v and this, and
# the Windows installer and the program's file details take it from here.
project(trance VERSION 0.3.5 LANGUAGES CXX)

# Popups drawn inside the window (Popup.popupType) came in Qt 6.8, and the
# smooth icons (Shape.CurveRenderer) in 6.6; QML a Qt before them can't load.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 OpenGL Network)
if(Qt6_VERSION VERSION_LESS 6.8.0)
    message(FATAL_ERROR "Trance needs Qt 6.8 or newer; this is Qt ${Qt6_VERSION}.")
endif()
if(UNIX)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Release unless asked otherwise" FORCE)
endif()

# build/compile_commands.json, from which editors (clangd) know the flags.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
# C++20 on Windows, for C++/WinRT, which the media controls are asked
# through: under C++17 it leans on a coroutine header Microsoft is taking
# away.
set(CMAKE_CXX_STANDARD 17)
if(WIN32)
    set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Not with -ffast-math or /fp:fast: the engine and formulas rely on NaN
# comparing unequal to everything, as the standard has it. -O2, as qmake
# built it, rather than CMake's -O3.
if(MSVC)
    # Every core, which Microsoft's compiler keeps to one of unless asked.
    add_compile_options(/W3 /MP)
else()
    add_compile_options(-Wall -Wextra)
    string(REPLACE "-O3" "-O2" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
endif()

# A sanitizer build, as the presets in CMakePresets.json make: thread, or
# address;undefined. Not with MSVC.
set(TRANCE_SANITIZE "" CACHE STRING "Sanitizers to build with: thread, or address;undefined")
if(TRANCE_SANITIZE AND NOT MSVC)
    list(JOIN TRANCE_SANITIZE "," TRANCE_SANITIZE_FLAGS)
    add_compile_options(-fsanitize=${TRANCE_SANITIZE_FLAGS} -fno-omit-frame-pointer)
    add_link_options(-fsanitize=${TRANCE_SANITIZE_FLAGS})
endif()
# Built against a Qt made for ThreadSanitizer, Qt's own handoffs are checked
# rather than announced (see src/tsan.h).
option(TRANCE_TSAN_ANNOTATIONS "Announce Qt's handoffs to ThreadSanitizer" ON)
if(NOT TRANCE_TSAN_ANNOTATIONS)
    add_compile_definitions(TRANCE_NO_TSAN_ANNOTATIONS)
endif()

# Everything but main(), built once for the program and the tests. An object
# library rather than a static one, so that the resources, which nothing
# refers to by name, aren't dropped by the linker.
add_library(trance_core OBJECT
    src/audio.cpp src/audio.h
    src/audiocapture.cpp src/audiocapture.h
    src/backend.cpp src/backend.h
    src/cli.cpp src/cli.h
    src/engine.cpp src/engine.h
    src/expr.cpp src/expr.h
    src/library.cpp src/library.h
    src/nowplaying.h
    src/preset.cpp src/preset.h
    src/presetdocs.cpp
    src/remote.cpp src/remote.h
    src/rotation.cpp src/rotation.h
    src/shaderworker.cpp src/shaderworker.h
    src/theme.cpp src/theme.h
    src/tsan.h
    src/visualizeritem.cpp src/visualizeritem.h
    src/resources.qrc)
target_include_directories(trance_core PUBLIC src)
target_link_libraries(trance_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Network)

# What differs by system: how the music is heard, who says what is playing,
# and the desktop the corners are taken from.
if(WIN32)
    target_sources(trance_core PRIVATE src/audiocapture_wasapi.cpp src/nowplaying_smtc.cpp)
    # What Windows' sound is reached through, and its media controls.
    target_link_libraries(trance_core PUBLIC ole32 mmdevapi avrt oleaut32 runtimeobject user32 shell32)
    # M_PI and its like, which Microsoft's <cmath> keeps back unless asked,
    # and no min and max macros from its windows.h.
    target_compile_definitions(trance_core PUBLIC _USE_MATH_DEFINES NOMINMAX)
else()
    target_sources(trance_core PRIVATE
        src/audiocapture_pipewire.cpp src/nowplaying_mpris.cpp src/theme_hyprland.cpp)
    target_link_libraries(trance_core PUBLIC Qt6::DBus)
endif()

# A stock Qt's thread joins, made visible to ThreadSanitizer (see the file).
if("thread" IN_LIST TRANCE_SANITIZE)
    target_sources(trance_core PRIVATE src/tsan_shim.cpp)
endif()

add_executable(trance src/main.cpp)
target_link_libraries(trance PRIVATE trance_core)
target_compile_definitions(trance PRIVATE TRANCE_VERSION="${PROJECT_VERSION}")
if(WIN32)
    # A console program, so that a shell waits for a command and gets its
    # output; the manifest keeps Windows from opening a console for the
    # window. The icon and what Explorer's Details tab and Task Manager call
    # the program come from the resource script.
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/pkgbuild/trance.ico" TRANCE_ICON_RC)
    string(REPLACE "\\" "\\\\" TRANCE_ICON_RC "${TRANCE_ICON_RC}")
    configure_file(pkgbuild/trance.rc.in trance.rc @ONLY)
    target_sources(trance PRIVATE pkgbuild/trance.manifest "${CMAKE_BINARY_DIR}/trance.rc")
endif()

# make install, for where there is no package: cmake --install build, with
# CMAKE_INSTALL_PREFIX=/usr to move it from /usr/local.
install(TARGETS trance RUNTIME DESTINATION bin)
if(UNIX)
    install(FILES pkgbuild/trance.desktop DESTINATION share/applications)
    install(FILES pkgbuild/trance.svg DESTINATION share/icons/hicolor/scalable/apps)
endif()

# The package builds without them.
option(BUILD_TESTING "Build the tests" ON)
if(BUILD_TESTING)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(trance_tests tests/trance_tests.cpp)
    target_link_libraries(trance_tests PRIVATE trance_core Qt6::Test)
    # Where the README is, so the counts it gives can be checked.
    target_compile_definitions(trance_tests PRIVATE TRANCE_ROOT="${CMAKE_SOURCE_DIR}")
    set_target_properties(trance_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME trance_tests COMMAND trance_tests)
    set_tests_properties(trance_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endif()
