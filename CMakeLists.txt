cmake_minimum_required(VERSION 3.20)
project(echo-ps1-emulator)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Link-time optimization: lets the compiler inline across .cpp files (e.g. Bus::advanceClock into the CPU loop)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
if(ipo_supported)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
else()
    message(STATUS "LTO not supported, skipping: ${ipo_error}")
endif()

list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew" "/usr/local")

find_package(SDL3 REQUIRED CONFIG)

# libchdr reads CHD disc images. Its own tests are not part of our build.
# CACHE ... FORCE: libchdr declares its option with an older CMake policy, which would otherwise ignore a plain set().
set(CHDR_WANT_TESTS OFF CACHE BOOL "Build libchdr tests" FORCE)
add_subdirectory(thirdParty/libchdr EXCLUDE_FROM_ALL)


# Compiles a file into a target as a byte array (extern const unsigned char <symbol>[] and <symbol>Size)
function(embed_file target file symbol)
    set(out ${CMAKE_BINARY_DIR}/generated/${symbol}.cpp)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
    if(${file} IS_NEWER_THAN ${out})
        file(READ ${file} hex HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
        file(WRITE ${out}
            "#include <cstddef>\n"
            "extern const unsigned char ${symbol}[] = {${bytes}};\n"
            "extern const std::size_t ${symbol}Size = sizeof(${symbol});\n")
    endif()
    target_sources(${target} PRIVATE ${out})
endfunction()


# Everything that makes up the emulated console, with no window of its own (PlayStation::runFrame, VideoOutput).
# The Echo app (frontend/) and the headless test runner both link this.
add_library(echo_core STATIC
    emulator/cdrom/Disc.cpp
    emulator/cdrom/CDROM.cpp

    emulator/core/Bus.cpp
    emulator/core/DMA.cpp
    emulator/core/PlayStation.cpp
    emulator/core/Timers.cpp
    emulator/core/VideoOutput.cpp

    emulator/cpu/CPU.cpp
    emulator/cpu/GTE.cpp

    emulator/gpu/GPU.cpp
    emulator/gpu/Rasterizer.cpp

    emulator/io/DualShock.cpp
    emulator/io/SIO0.cpp
    emulator/io/SIO1.cpp
    emulator/io/MemoryCard.cpp

    emulator/savedata/MemoryCardFormat.cpp

    emulator/mdec/MDEC.cpp

    emulator/spu/SPU.cpp
    
    emulator/core/EmulatorFatal.cpp)


embed_file(echo_core ${CMAKE_SOURCE_DIR}/emulator/io/gamecontrollerdb.txt kGameControllerDb)
embed_file(echo_core ${CMAKE_SOURCE_DIR}/emulator/core/openbios/openbios.bin kOpenBios)
embed_file(echo_core ${CMAKE_SOURCE_DIR}/emulator/core/openbios/OPENBIOS-LICENSE.txt kOpenBiosLicense)

target_include_directories(echo_core PUBLIC emulator)
target_link_libraries(echo_core PUBLIC SDL3::SDL3 chdr-static)

# Windowless runner used by ps1-unit-tester/run_tests.py
add_executable(echo-headless ps1-unit-tester/runner/echo_headless.cpp)
target_link_libraries(echo-headless PRIVATE echo_core)

# Component tests: every ps1-unit-tester/echo-tests/*.cpp becomes its own executable (echo-test-<name>) linked against echo_core.
# They are not part of the normal build; run_tests.py builds them through the `echo-tests` target and runs them.
# Adding a test is just adding a .cpp file there (CMake notices on the next build).
file(GLOB ECHO_UNIT_TEST_SOURCES CONFIGURE_DEPENDS ps1-unit-tester/echo-tests/*.cpp)
set(ECHO_UNIT_TEST_TARGETS)
foreach(unitTestSource ${ECHO_UNIT_TEST_SOURCES})
    get_filename_component(unitTestName ${unitTestSource} NAME_WE)
    add_executable(echo-test-${unitTestName} EXCLUDE_FROM_ALL ${unitTestSource})
    target_link_libraries(echo-test-${unitTestName} PRIVATE echo_core)
    set_target_properties(echo-test-${unitTestName} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/echo-tests
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "/opt/homebrew/lib;/usr/local/lib;/Library/Frameworks"
    )
    list(APPEND ECHO_UNIT_TEST_TARGETS echo-test-${unitTestName})
endforeach()
add_custom_target(echo-tests)
if(ECHO_UNIT_TEST_TARGETS)
    add_dependencies(echo-tests ${ECHO_UNIT_TEST_TARGETS})
endif()

set_target_properties(echo-headless PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "/opt/homebrew/lib;/usr/local/lib;/Library/Frameworks"
)

# The app: the dashboard and the emulator in one window. Without this there is no way to play, so it's on by default.
option(ECHO_BUILD_DASHBOARD "Build the Echo app (SDL3 dashboard + emulator)" ON)
if(ECHO_BUILD_DASHBOARD)
    # SDL3_image and SDL3_ttf are built from source and linked into Echo, instead of using Homebrew's copies. That drops Homebrew's whole chain of image and text libraries from the app.
    # Echo only loads pictures (PNG comes from macOS ImageIO, SVG from NanoSVG inside SDL3_image), so every codec and every "save" option is off.
    # CACHE ... FORCE for the same reason as CHDR_WANT_TESTS above: these projects declare their options with an older CMake policy.
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Link SDL3_image and SDL3_ttf into Echo" FORCE)
    set(SDLTTF_VENDORED ON CACHE BOOL "Build FreeType from source" FORCE)

    foreach(sdlOption
        SDLIMAGE_AVIF SDLIMAGE_TIF SDLIMAGE_WEBP SDLIMAGE_JXL SDLIMAGE_PNG_LIBPNG
        SDLIMAGE_ANI_SAVE SDLIMAGE_AVIF_SAVE SDLIMAGE_BMP_SAVE SDLIMAGE_GIF_SAVE SDLIMAGE_JPG_SAVE SDLIMAGE_PNG_SAVE SDLIMAGE_TGA_SAVE SDLIMAGE_WEBP_SAVE
        SDLTTF_HARFBUZZ SDLTTF_PLUTOSVG)
        set(${sdlOption} OFF CACHE BOOL "" FORCE)
    endforeach()

    add_subdirectory(thirdParty/SDL_image EXCLUDE_FROM_ALL)
    add_subdirectory(thirdParty/SDL_ttf EXCLUDE_FROM_ALL)

    # FreeType's bundled zlib defines OS_CODE twice for macOS. Harmless, so hide it.
    if(TARGET freetype)
        target_compile_options(freetype PRIVATE -Wno-macro-redefined)
    endif()

    # Apple deprecated some of the type-identifier APIs that SDL_image's ImageIO backend uses. It's their code and it works, so hide the warnings.
    foreach(thirdPartyTarget SDL3_image-static SDL3_image-shared)
        if(TARGET ${thirdPartyTarget})
            target_compile_options(${thirdPartyTarget} PRIVATE -Wno-deprecated-declarations)
        endif()
    endforeach()

    add_subdirectory(frontend)
endif()