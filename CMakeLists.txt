cmake_minimum_required(VERSION 3.30)

project(Clavix
    VERSION 0.1.0
    DESCRIPTION "Terminal editor with a backend-agnostic canvas front-end"
    LANGUAGES C CXX
)

# ---------------------------------------------------------------------------
# Global settings
# ---------------------------------------------------------------------------
# MSVC has no /std:c++26 switch: all C++26 work lives behind /std:c++latest,
# and CMake's MSVC module has no mapping for CXX_STANDARD 26 yet. So MSVC is
# driven by an explicit /std:c++latest below, while other compilers get the
# regular CMAKE_CXX_STANDARD 26 machinery.
if(NOT MSVC)
    set(CMAKE_CXX_STANDARD 26)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# Single-file goal: link the MSVC runtime statically (/MT, /MTd) everywhere,
# third-party libraries included.
option(CLAVIX_STATIC_RUNTIME "Link the MSVC runtime statically (/MT, /MTd)" ON)
if(MSVC AND CLAVIX_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Keep all binaries under build/bin; multi-config generators append the
# configuration name (build/bin/Debug, build/bin/Release) automatically.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# ---------------------------------------------------------------------------
# Shared compile options
# ---------------------------------------------------------------------------
add_library(clavix_build_options INTERFACE)
add_library(Clavix::build_options ALIAS clavix_build_options)

if(MSVC)
    # /std:c++latest is the C++26 mode of the toolset (MSVC 19.44 = VS 2022 17.14).
    target_compile_options(clavix_build_options INTERFACE
        /std:c++latest
        /W4
        /permissive-
        /utf-8
        /Zc:__cplusplus
        /Zc:preprocessor
        /Zc:inline
        /EHsc
        /MP
        /bigobj
        # Third-party headers are exposed as SYSTEM includes; keep them quiet.
        /external:W0
        /external:anglebrackets
        # Unreferenced formal parameters are common in event callbacks.
        /wd4100
    )
    target_compile_definitions(clavix_build_options INTERFACE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
else()
    target_compile_features(clavix_build_options INTERFACE cxx_std_26)
    target_compile_options(clavix_build_options INTERFACE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Third-party dependencies
# ---------------------------------------------------------------------------
add_subdirectory(thirdparty)

# ---------------------------------------------------------------------------
# Editor core: every layer except main()
#
#   async/     asio runtime, coroutine helpers, file IO
#   text/      UTF-8 and display-width primitives shared by every layer
#   surface/   the cell grid a frame is made of (pure data, no platform code)
#   core/      buffer, operation tree, editor session, renderer, view snapshots
#   ops/       operation registry exposed to scripts and the command line
#   script/    scripting control layer (engine probing, operation bindings)
#   config/    settings model (glaze, JSON)
#   lsp/       LSP protocol model (glaze)
#   protocol/  the command layer: operations in, frames out
#   server/    the back-end: owns the document and drives the renderer
#   ui/        the front-end: terminal raw mode, input decoding, painting
#   platform/  logging (quill) and platform plumbing
# ---------------------------------------------------------------------------
add_library(clavix_core STATIC
    src/async/Runtime.cpp
    src/async/FileIO.cpp
    src/text/Utf8.cpp
    src/surface/Canvas.cpp
    src/core/Motion.cpp
    src/core/TextLayout.cpp
    src/core/TextBuffer.cpp
    src/core/Command.cpp
    src/core/History.cpp
    src/core/Renderer.cpp
    src/core/Session.cpp
    src/ops/Registry.cpp
    src/ops/Builtin.cpp
    src/script/Engines.cpp
    src/script/Control.cpp
    src/config/Config.cpp
    src/lsp/Protocol.cpp
    src/protocol/Endpoint.cpp
    src/protocol/MemoryEndpoint.cpp
    src/protocol/Codec.cpp
    src/protocol/Framing.cpp
    src/server/Server.cpp
    src/ui/Terminal.cpp
    src/ui/App.cpp
    src/platform/Log.cpp
    src/platform/Clipboard.cpp
)
add_library(Clavix::core ALIAS clavix_core)

target_include_directories(clavix_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

target_link_libraries(clavix_core
    PUBLIC Clavix::build_options
    PRIVATE Clavix::thirdparty)

target_compile_definitions(clavix_core PUBLIC
    CLAVIX_VERSION="${PROJECT_VERSION}")

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(Clavix src/main.cpp)
target_link_libraries(Clavix PRIVATE clavix_core Clavix::thirdparty)

set_target_properties(Clavix PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

# ---------------------------------------------------------------------------
# Tests (doctest, run through ctest or directly)
#
#   build/bin/Debug/clavix_tests.exe                 all suites
#   build/bin/Debug/clavix_tests.exe --test-suite=protocol
#   ctest --test-dir build -C Debug
# ---------------------------------------------------------------------------
enable_testing()

add_executable(clavix_tests
    tests/main.cpp
    tests/Support.cpp
    tests/FoundationTests.cpp
    tests/CanvasTests.cpp
    tests/EditingTests.cpp
    tests/HistoryTests.cpp
    tests/CommandLayerTests.cpp
    tests/ProtocolTests.cpp
    tests/ViewTests.cpp
    tests/RuntimeTests.cpp
    tests/EndpointTests.cpp)
target_link_libraries(clavix_tests PRIVATE
    clavix_core
    Clavix::thirdparty
    Clavix::doctest)

add_test(NAME clavix_tests COMMAND clavix_tests)
