cmake_minimum_required(VERSION 3.20)
project(TSReader C CXX)

# ============================================================
# TSReader - Full Build using pre-built libs + source
# Build: cmake -G "Visual Studio 18 2026" -A Win32 -B build
#        cmake --build build --config Release
# ============================================================

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 14)

# ============================================================
# Options
# ============================================================
option(TSREADER_LITE "Build LITE version" OFF)
option(TSREADER_PRO "Build PRO version" OFF)

# ============================================================
# Global compile settings
# ============================================================
if(MSVC)
    add_compile_definitions(
        WIN32
        _WINDOWS
        NONOEM
        _CRT_SECURE_NO_WARNINGS
        _CRT_NONSTDC_NO_DEPRECATE
        _WINSOCK_DEPRECATED_NO_WARNINGS
    )

    if(TSREADER_LITE)
        add_compile_definitions(LITE)
    endif()
    if(TSREADER_PRO)
        add_compile_definitions(PRO)
    endif()

    add_compile_options(
        /W3
        /wd4996 /wd4013 /wd4244 /wd4267 /wd4101 /wd4018
        /wd4047 /wd4024 /wd4133 /wd4028 /wd4005 /wd4090
        /wd4305 /wd4334 /wd5287
    )

    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ============================================================
# TSReader_SourceHelper — built from source
# Ordinals 1-48 come from the in-repo C source, the functions added
# between 2008 and 2018 are in helper_257.c. Building it
# ourselves means the VARIABLES struct layout always matches the host
# regardless of MAX_SOURCE_MODULES, fixing KNOWN_ISSUES BA-1.
# ============================================================
add_library(TSReader_SourceHelper SHARED
    TSReader_SourceHelper/TSReader_SourceHelper.c
    TSReader_SourceHelper/helper_257.c
    satposition_ce.c
    TSReader_SourceHelper/serial.c
    TSReader_SourceHelper/crc.c
    TSReader_SourceHelper/TSReader_SourceHelper.rc
    TSReader_SourceHelper/TSReader_SourceHelper.def
)
target_include_directories(TSReader_SourceHelper PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs
    ${CMAKE_CURRENT_SOURCE_DIR}/TSReader_SourceHelper
    ${CMAKE_CURRENT_SOURCE_DIR}/Md/MULTIDEC
)
target_link_libraries(TSReader_SourceHelper PRIVATE
    kernel32 user32 gdi32 advapi32 shell32
    ole32 oleaut32 comctl32 comdlg32 ws2_32 winmm
)

# ============================================================
# TSReader_VLC: HTTP server the players read the stream from. Shares
# VARIABLES with the host like TSReader_SourceHelper, so it has to be
# built with it too: the TSReader_VLC.dll in the repo is older
# ============================================================
add_library(TSReader_VLC SHARED
    TSReader_VLC/TSReader_VLC.cpp
    TSReader_VLC/TSReader_VLC.rc
    TSReader_VLC/TSReader_VLC.def
)
target_include_directories(TSReader_VLC PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs
    ${CMAKE_CURRENT_SOURCE_DIR}/Md/MULTIDEC
)
target_link_libraries(TSReader_VLC PRIVATE kernel32 user32 ws2_32)

# ============================================================
# Source modules for all tuners that StreamReader.dll knows: one DLL for
# each kind of signal. The program looks for them in its folder Sources
# ============================================================
set(SR_KINDS DVBS DVBT DVBC DVBC2)
set(SR_KIND 1)
foreach(KIND ${SR_KINDS})
    add_library(TSReader_StreamReader${KIND} SHARED TSReader_StreamReader/streamreader_ce.c)
    target_include_directories(TSReader_StreamReader${KIND} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(TSReader_StreamReader${KIND} PRIVATE SR_KIND=${SR_KIND})
    target_link_libraries(TSReader_StreamReader${KIND} PRIVATE TSReader_SourceHelper kernel32 user32 ole32)
    set_target_properties(TSReader_StreamReader${KIND} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:TSReader>/Sources")
    math(EXPR SR_KIND "${SR_KIND} + 1")
endforeach()

# ============================================================
# Source module for the ASI inputs of DekTec devices. It needs DTAPI.h and
# the 32 bit DTAPIMT.lib of the Windows SDK from https://www.dektec.com, so
# it's off by default:
#   cmake ... -DTSREADER_DEKTEC=ON -DDTAPI_INCLUDE_DIR=... -DDTAPI_LIBRARY=...
# ============================================================
option(TSREADER_DEKTEC "Build the source module for DekTec ASI inputs" OFF)
set(DTAPI_INCLUDE_DIR "" CACHE PATH "The folder with DTAPI.h")
set(DTAPI_LIBRARY "" CACHE FILEPATH "The 32 bit DTAPIMT.lib")
if(TSREADER_DEKTEC)
    if(NOT EXISTS "${DTAPI_INCLUDE_DIR}/DTAPI.h" OR NOT EXISTS "${DTAPI_LIBRARY}")
        message(FATAL_ERROR "TSREADER_DEKTEC needs DTAPI_INCLUDE_DIR (folder with DTAPI.h) and DTAPI_LIBRARY (32 bit DTAPIMT.lib).")
    endif()
    add_library(TSReader_DektecASI SHARED TSReader_DektecASI/dektec_asi_ce.cpp)
    # The one with DTAPI.h has to come first: there's an old one in TSReader_Dektec
    target_include_directories(TSReader_DektecASI PRIVATE "${DTAPI_INCLUDE_DIR}" ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(TSReader_DektecASI PRIVATE _DTAPI_DISABLE_AUTO_LINK)
    target_link_libraries(TSReader_DektecASI PRIVATE TSReader_SourceHelper "${DTAPI_LIBRARY}"
        kernel32 user32 ws2_32 iphlpapi setupapi comctl32 wbemuuid psapi ole32 oleaut32 advapi32 winmm cfgmgr32)
    target_link_options(TSReader_DektecASI PRIVATE /SAFESEH:NO)     # parts of the DTAPI don't have it
    set_target_properties(TSReader_DektecASI PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:TSReader>/Sources")
endif()

# ============================================================
# CCW: plugin for constant code words (BISS), goes to MDPlugins
# ============================================================
add_library(CCW SHARED
    CCW/CCW.c
    CCW/CCW.rc
    CCW/CCW.def
)
target_link_libraries(CCW PRIVATE kernel32 user32)

# ============================================================
# libfaad2 (pre-built DLL + import library)
# ============================================================
add_library(libfaad2_import SHARED IMPORTED)
set_target_properties(libfaad2_import PROPERTIES
    IMPORTED_IMPLIB "${CMAKE_CURRENT_SOURCE_DIR}/libfaad2.lib"
    IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/libfaad2.dll"
)

# ============================================================
# libmad (MPEG audio decoder - build from source)
# ============================================================
add_library(libmad STATIC
    libmad-0.15.1b/bit.c
    libmad-0.15.1b/decoder.c
    libmad-0.15.1b/fixed.c
    libmad-0.15.1b/frame.c
    libmad-0.15.1b/huffman.c
    libmad-0.15.1b/layer12.c
    libmad-0.15.1b/layer3.c
    libmad-0.15.1b/stream.c
    libmad-0.15.1b/synth.c
    libmad-0.15.1b/timer.c
    libmad-0.15.1b/version.c
)
target_include_directories(libmad PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libmad-0.15.1b
    ${CMAKE_CURRENT_SOURCE_DIR}/libmad-0.15.1b/msvc++
)
target_compile_definitions(libmad PRIVATE
    WIN32 _WINDOWS NDEBUG _CRT_SECURE_NO_WARNINGS
    HAVE_CONFIG_H FPM_INTEL ASO_ZEROCHECK
)
target_compile_options(libmad PRIVATE /wd4996 /wd4244 /wd4305)

# ============================================================
# liba52 + libao (AC3 decoder + audio output - build from source)
# ============================================================
add_library(liba52 STATIC
    a52dec-0.7.4/liba52/bit_allocate.c
    a52dec-0.7.4/liba52/bitstream.c
    a52dec-0.7.4/liba52/downmix.c
    a52dec-0.7.4/liba52/imdct.c
    a52dec-0.7.4/liba52/parse.c
)
target_include_directories(liba52 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/include
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/liba52
)
target_compile_definitions(liba52 PRIVATE
    WIN32 _WINDOWS NDEBUG _CRT_SECURE_NO_WARNINGS
)
target_compile_options(liba52 PRIVATE /wd4996 /wd4244)

add_library(libao STATIC
    a52dec-0.7.4/libao/audio_out.c
    a52dec-0.7.4/libao/audio_out_aif.c
    a52dec-0.7.4/libao/audio_out_float.c
    a52dec-0.7.4/libao/audio_out_null.c
    a52dec-0.7.4/libao/audio_out_peak.c
    a52dec-0.7.4/libao/audio_out_wav.c
    a52dec-0.7.4/libao/audio_out_win.c
    a52dec-0.7.4/libao/float2s16.c
)
target_include_directories(libao PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/include
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/libao
)
target_compile_definitions(libao PRIVATE
    WIN32 _WINDOWS NDEBUG _CRT_SECURE_NO_WARNINGS
    LIBAO_WIN
)
target_compile_options(libao PRIVATE /wd4996 /wd4244)

# ============================================================
# h264decoder (build from source)
# ============================================================
file(GLOB H264_SOURCES h264decoder/src/*.c)
add_library(h264decoder STATIC ${H264_SOURCES})
target_include_directories(h264decoder PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/h264decoder/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/h264decoder/src
)
target_compile_definitions(h264decoder PRIVATE WIN32 _WINDOWS NDEBUG _CRT_SECURE_NO_WARNINGS)
target_compile_options(h264decoder PRIVATE /wd4996 /wd4244 /wd4334 /wd5287)

# ============================================================
# VC1 reference decoder (build from source)
# ============================================================
file(GLOB VC1_DEC_SRC VC1_reference_decoder/decoder/*.c)
file(GLOB VC1_SHARED_SRC VC1_reference_decoder/shared/*.c)
add_library(vc1decoder STATIC ${VC1_DEC_SRC} ${VC1_SHARED_SRC})
target_include_directories(vc1decoder PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/VC1_reference_decoder/decoder
    ${CMAKE_CURRENT_SOURCE_DIR}/VC1_reference_decoder/shared
)
target_compile_definitions(vc1decoder PRIVATE WIN32 _WINDOWS NDEBUG _CRT_SECURE_NO_WARNINGS)
target_compile_options(vc1decoder PRIVATE /wd4996 /wd4244)

# ============================================================
# Pre-built libraries (from original VC6 build)
# ============================================================
add_library(libmpeg2_prebuilt STATIC IMPORTED)
set_target_properties(libmpeg2_prebuilt PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/libmpeg2.lib")

add_library(libmpeg2convert_prebuilt STATIC IMPORTED)
set_target_properties(libmpeg2convert_prebuilt PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/libmpeg2convert.lib")

add_library(libvo_prebuilt STATIC IMPORTED)
set_target_properties(libvo_prebuilt PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/libvo.lib")

add_library(PEGRPCS STATIC IMPORTED)
set_target_properties(PEGRPCS PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/PEGRPCS.lib")

# ============================================================
# Main TSReader executable
# ============================================================
set(TSREADER_SOURCES
    TSReader.c
    parser.c
    formatter.c
    formatter_257.c
    crashlog.c
    export.c
    settings.c
    util.c
    archive.c
    archive_257.c
    charting.c
    ControlServer.c
    EITServer.c
    email.c
    EPGGrid.c
    Forwarder.c
    GPSSignal.c
    mosaic.c
    ProfileBrowser.c
    reed-solomon.c
    RokuTelnetInterface.c
    sky_epg.c
    charset_257.c
    epg_257.c
    ui_257.c
    dark_ce.c
    record_257.c
    switches_257.c
    sky_huffman.c
    StreamMonitor.c
    TitleThumbnails.c
    ATSC_huffman.c
    bcdmux.c
    dn_huffman.c
    CCDecoder.c
    CI-CAM.c
    MDInterface.c
    MDI/mdi.c
    AACAudioDecoder.c
    AC3AudioDecoder.c
    MPEGAudio.c
    MPEG2Decoder.c
    H264Decoder.c
    H265Decoder.c
    es_parse.c
    scte35.c
    scte104.c
    scte_app.c
    charting_257.c
    viewers_257.c
    network_257.c
    signal_ce.c
    tuner_ce.c
    fastscan_ce.c
    fastmontage_ce.c
    psi_ce.c
    blindscan_ce.c
    arcscan_ce.c
    mdfilters_ce.c
    livewall_ce.c
    arcwindow_ce.c
    arclink_ce.c
    devicepick_ce.c
    arcpicture_ce.c
    remote_stream_ce.c
    positioner_ce.c
    satposition_ce.c
    record_ce.c
    remote_ce.c
    TSReader_Remote/json_ce.c
    TSReader_Remote/frame_ce.c
    live_video_ce.c
    live_audio_ce.c
    player_ce.c
    still_ce.c
    dolbye_ce.c
    source_257.c
    stats_257.c
    t2mi.c
    cs_257.c
    MPEG4Decoder.c
    VC1Decoder.c
    SoftCSA.c
    stubs/link_stubs.c
    stubs/isource_impl.c
    splash.c
)

add_executable(TSReader WIN32
    ${TSREADER_SOURCES}
    TSReader.rc
    # Embedded, for version 6 of the common controls. The linker embeds a manifest of its own, so
    # Windows ignores the file next to the program. With version 5 the profile browser has no toolbar
    # and tooltips don't work: the structures of today's SDK are too large for it
    TSReaderPro.exe.manifest
)

target_include_directories(TSReader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/stubs
    ${CMAKE_CURRENT_SOURCE_DIR}/libfaad/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libfaad
    ${CMAKE_CURRENT_SOURCE_DIR}/h264decoder/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/VC1_reference_decoder/decoder
    ${CMAKE_CURRENT_SOURCE_DIR}/VC1_reference_decoder/shared
    ${CMAKE_CURRENT_SOURCE_DIR}/Md/MULTIDEC
    ${CMAKE_CURRENT_SOURCE_DIR}/TSReader_Stradis
    ${CMAKE_CURRENT_SOURCE_DIR}/TSReader_SourceHelper
    ${CMAKE_CURRENT_SOURCE_DIR}/libmad-0.15.1b/msvc++
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/include
    ${CMAKE_CURRENT_SOURCE_DIR}/a52dec-0.7.4/libao
)

set_target_properties(TSReader PROPERTIES OUTPUT_NAME "TSReaderPro")
# Linker map file: lets crash addresses from crashlog.c be resolved to functions
# 4 GB of address space with 64 bit Windows instead of 2: the plugins, the players and long recordings of tables share it
target_link_options(TSReader PRIVATE /MAP /LARGEADDRESSAWARE)

# STANDARD_ICON gates the VS_VERSION_INFO block in TSReader.rc.
# Without it, rc.exe preprocesses the entire VERSIONINFO out and the
# resulting exe ships with FileVersion 0.0.0.0. CMake's MSVC generator
# propagates target_compile_definitions to rc.exe as well as cl.exe.
target_compile_definitions(TSReader PRIVATE STANDARD_ICON)

target_link_libraries(TSReader PRIVATE
    TSReader_SourceHelper
    h264decoder
    vc1decoder
    libfaad2_import
    libmad
    liba52
    libao
    libmpeg2_prebuilt
    libmpeg2convert_prebuilt
    libvo_prebuilt
    PEGRPCS
    kernel32 user32 gdi32 advapi32 shell32
    ole32 oleaut32 uuid mfuuid setupapi comctl32 uxtheme
    winmm ws2_32 wininet comdlg32 winspool
    odbc32 odbccp32
)

add_dependencies(TSReader TSReader_VLC CCW)

# TSReaderRemote.exe: the program on the PC that the Android app connects to
add_subdirectory(TSReader_Remote)

# Copy runtime DLLs (TSReader_SourceHelper.dll is now built directly
# into $<TARGET_FILE_DIR:TSReader> by its own CMake target above)
foreach(DLL libfaad2.dll PEGRPCS.DLL)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${DLL}")
        add_custom_command(TARGET TSReader POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/${DLL}"
                "$<TARGET_FILE_DIR:TSReader>/${DLL}"
        )
    endif()
endforeach()

# TSReader_SRT.dll and TSReader_Airwavz.dll need the Visual C++ runtime, which isn't part of
# Windows: installer.iss puts these two next to the program
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
include(InstallRequiredSystemLibraries)
foreach(DLL ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
    get_filename_component(DLL_NAME "${DLL}" NAME)
    if(DLL_NAME STREQUAL "vcruntime140.dll" OR DLL_NAME STREQUAL "msvcp140.dll")
        add_custom_command(TARGET TSReader POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${DLL}" "$<TARGET_FILE_DIR:TSReader>/${DLL_NAME}"
        )
    endif()
endforeach()

install(TARGETS TSReader RUNTIME DESTINATION bin)
