cmake_minimum_required(VERSION 3.24)
project(dettato_ggml VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(DETTATO_BUILD_TOOLS "Build the CLI, parity and benchmark tools" ${PROJECT_IS_TOP_LEVEL})
option(DETTATO_BUILD_TESTS "Build the test suite (fetches Catch2)" ${PROJECT_IS_TOP_LEVEL})
option(DETTATO_SHARED "Build libdettato, the C ABI library (include/dettato/libdettato_v1.h)" ${PROJECT_IS_TOP_LEVEL})
option(DETTATO_NATIVE "Optimize ggml for the build machine's CPU (never for a shipped build)" OFF)

# ggml's asserts put __FILE__ in the binary: a path from the repository's root, not from the build machine's home folder.
# MSVC has no documented option for this.
if(PROJECT_IS_TOP_LEVEL AND NOT MSVC)
    get_filename_component(DETTATO_REPOSITORY "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-ffile-prefix-map=${DETTATO_REPOSITORY}/=>")
endif()

# --- ggml -----------------------------------------------------------------
#
# The ggml submodule: betweentwomidnights/ggml, at the commit mrt.cpp pins. It descends from ggml v1.0.0, which upstream
# dettato.cpp builds on. Another checkout can stand in for it with -DDETTATO_GGML_DIR=/path/to/ggml, and a host that
# already has a ggml target keeps its own: a binary can only hold one ggml.
#
# By default ggml is linked statically, so libdettato is one file. A release package (ci/) builds with
# GGML_BACKEND_DL=ON instead: ggml's backends are then libraries loaded at run time, so the GPU backend is one more file
# in the folder. They are named dettato-ggml* (GGML_LIBRARY_PREFIX): a DAW hands a plugin whatever ggml.dll another
# plugin has already loaded, and this name cannot be that one.
if(NOT TARGET ggml)
    set(DETTATO_OWN_GGML ON)
    set(DETTATO_GGML_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../ggml" CACHE PATH "The ggml source to build")
    if(NOT EXISTS "${DETTATO_GGML_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "There is no ggml in ${DETTATO_GGML_DIR}. Run: git submodule update --init ggml")
    endif()

    if(GGML_BACKEND_DL)
        set(BUILD_SHARED_LIBS ON)
        set(GGML_STATIC OFF CACHE BOOL "" FORCE)
        set(GGML_LIBRARY_PREFIX "dettato-" CACHE STRING "prefix for ggml's shared library file names")
        # One folder for everything, so the tools find the libraries.
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    else()
        set(BUILD_SHARED_LIBS OFF)
        set(GGML_STATIC ON CACHE BOOL "" FORCE)
    endif()

    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(GGML_OPENMP       OFF CACHE BOOL "" FORCE)
    set(GGML_BLAS         OFF CACHE BOOL "" FORCE)
    set(GGML_ACCELERATE   OFF CACHE BOOL "" FORCE)
    set(GGML_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GGML_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GGML_NATIVE ${DETTATO_NATIVE} CACHE BOOL "" FORCE)
    set(GGML_LLAMAFILE    ON  CACHE BOOL "" FORCE) # 2-4x faster small-K f32 matmuls on the CPU (drum and grouper graphs)

    if(APPLE)
        set(DETTATO_METAL_DEFAULT ON)
        set(DETTATO_VULKAN_DEFAULT OFF)
    else()
        set(DETTATO_METAL_DEFAULT OFF)
        find_package(Vulkan QUIET COMPONENTS glslc)
        set(DETTATO_VULKAN_DEFAULT ${Vulkan_FOUND})
    endif()
    option(DETTATO_METAL  "Build the ggml Metal backend"  ${DETTATO_METAL_DEFAULT})
    option(DETTATO_VULKAN "Build the ggml Vulkan backend" ${DETTATO_VULKAN_DEFAULT})
    set(GGML_METAL  ${DETTATO_METAL}  CACHE BOOL "" FORCE)
    set(GGML_VULKAN ${DETTATO_VULKAN} CACHE BOOL "" FORCE)
    if(DETTATO_METAL)
        set(GGML_METAL_EMBED_LIBRARY ON CACHE BOOL "" FORCE)
    endif()

    add_subdirectory("${DETTATO_GGML_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/ggml" EXCLUDE_FROM_ALL)
endif()

# --- the library ----------------------------------------------------------
# What a transcription needs at run time and nothing else, in the order the stages run. The tools and the tests have
# their own lists (tools/, tests/).
add_library(dettato_ggml STATIC
    src/pipeline.cpp
    src/error.cpp
    src/log.cpp
    src/backend.cpp
    src/backend_loader.cpp
    src/graph.cpp
    src/model_file.cpp
    src/dsp/resample.cpp
    src/dsp/stft.cpp
    src/transcriber/hcqt.cpp
    src/transcriber/lanenet.cpp
    src/transcriber/transcriber.cpp
    src/transcriber/decode.cpp
    src/evidence/hidden_store.cpp
    src/evidence/features.cpp
    src/evidence/net.cpp
    src/evidence/repair.cpp
    src/evidence/evidence.cpp
    src/grouper/retune.cpp
    src/grouper/front.cpp
    src/grouper/notenet.cpp
    src/grouper/decode.cpp
    src/grouper/grouper.cpp
    src/drums/features.cpp
    src/drums/gru_host.cpp
    src/drums/nets.cpp
    src/drums/decode.cpp
    src/drums/drums.cpp
    src/corrections/corrections.cpp
)
target_include_directories(dettato_ggml
    PUBLIC  include
    PRIVATE src third_party/pocketfft)
target_link_libraries(dettato_ggml PUBLIC ggml ${CMAKE_DL_LIBS})
set_target_properties(dettato_ggml PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(dettato_ggml PUBLIC cxx_std_23)

# pocketfft transforms frames several at a time and the rest one by one. Where the CPU always has fused multiply-adds
# (ARM64), GCC fuses the two differently, and a frame's last bits then depend on the frames computed with it.
if(NOT MSVC)
    set_source_files_properties(src/dsp/stft.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# The GPU backend of the ggml in use (the host's or the fetched one) that needs care on Windows.
if(GGML_BACKEND_DL)
    target_compile_definitions(dettato_ggml PRIVATE DETTATO_BACKEND_DL)

    # nothing links a backend that is loaded at run time, so nothing else would build them
    get_property(DETTATO_GGML_TARGETS DIRECTORY "${DETTATO_GGML_DIR}/src" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target ${DETTATO_GGML_TARGETS})
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "MODULE_LIBRARY")
            add_dependencies(dettato_ggml ${target})
        endif()
    endforeach()
elseif(TARGET ggml-vulkan)
    target_compile_definitions(dettato_ggml PRIVATE DETTATO_HAS_VULKAN)

    # With this project's own ggml: delay-load vulkan-1.dll, so a binary still starts on a machine without Vulkan
    # (Backend::deviceCount checks for the loader before the first Vulkan call). INTERFACE, so the flags reach the
    # executable. A host that provides ggml decides this itself; muscriptor.cpp does the same. MinGW has no delay-load.
    if(DETTATO_OWN_GGML AND WIN32 AND NOT MINGW)
        target_link_libraries(dettato_ggml INTERFACE delayimp)
        if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            target_link_options(dettato_ggml INTERFACE /DELAYLOAD:vulkan-1.dll)
        else()
            target_link_options(dettato_ggml INTERFACE -Wl,/DELAYLOAD:vulkan-1.dll)
        endif()
    endif()
endif()
if(MSVC)
    target_compile_options(dettato_ggml PRIVATE /W4 /utf-8 /bigobj)
    target_compile_definitions(dettato_ggml PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(dettato_ggml PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# --- libdettato: the C ABI library ----------------------------------------
# Only dettato_get_api is exported, so a ggml linked into it stays private to it.
if(DETTATO_SHARED)
    add_library(dettato SHARED src/libdettato.cpp)
    target_link_libraries(dettato PRIVATE dettato_ggml)
    target_compile_definitions(dettato PRIVATE DETTATO_VERSION="${PROJECT_VERSION}")
    set_target_properties(dettato PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
                          VISIBILITY_INLINES_HIDDEN ON)
    if(APPLE)
        target_link_options(dettato PRIVATE "LINKER:-exported_symbol,_dettato_get_api")
    elseif(UNIX)
        target_link_options(dettato PRIVATE "LINKER:--exclude-libs,ALL")
    elseif(MSVC)
        target_compile_options(dettato PRIVATE /W4 /utf-8)
        target_compile_definitions(dettato PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    endif()
endif()

if(DETTATO_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

if(DETTATO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
