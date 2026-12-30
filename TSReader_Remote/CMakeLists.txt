cmake_minimum_required(VERSION 3.20)

# TSReaderRemote.exe: lets the Android app control TSReader, see PROTOCOL.md
# On its own:   cmake -G "Visual Studio 18 2026" -A Win32 -S TSReader_Remote -B <folder>
#               cmake --build <folder> --config Release
# With the rest: add_subdirectory(TSReader_Remote) in the main CMakeLists.txt
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(TSReaderRemote C)
endif()

# The warnings that are switched off for the old sources stay on here
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
set_property(DIRECTORY PROPERTY COMPILE_DEFINITIONS "")

add_executable(TSReaderRemote WIN32
    main.c
    window.c
    server.c
    stream.c
    instances.c
    pipe.c
    devices.c
    settings.c
    crypto.c
    tls_ce.c
    json_ce.c
    frame_ce.c
    qr_ce.c
    ../dark_ce.c
    TSReaderRemote.rc
    TSReaderRemote.exe.manifest
)

set_target_properties(TSReaderRemote PROPERTIES
    C_STANDARD 11
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    # Next to TSReaderPro.exe, that is where it looks for it
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
target_compile_definitions(TSReaderRemote PRIVATE WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(TSReaderRemote PRIVATE /W4 /we4013 /sdl /guard:cf)
# DEPENDENTLOADFLAG: DLLs come only from the Windows folder, never from the folder of the program
target_link_options(TSReaderRemote PRIVATE /guard:cf /DEPENDENTLOADFLAG:0x800)
target_link_libraries(TSReaderRemote PRIVATE
    kernel32 user32 gdi32 advapi32 shell32 shlwapi comctl32 uxtheme
    ws2_32 iphlpapi crypt32 bcrypt ncrypt secur32
)
