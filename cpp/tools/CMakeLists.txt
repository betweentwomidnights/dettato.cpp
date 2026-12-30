# The command line tool uses the public API only. Its WAV reader and MIDI writer (io/) are its own, not the library's.
add_executable(dettato_cli
    cli.cpp
    io/midi.cpp
    io/wav.cpp
)
target_link_libraries(dettato_cli PRIVATE dettato_ggml)
target_include_directories(dettato_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(dettato_cli PRIVATE DETTATO_VERSION="${PROJECT_VERSION}")
if(MSVC)
    # arguments and file names in UTF-8, so any path works (Windows 10 1903 and later)
    target_sources(dettato_cli PRIVATE utf8.manifest)
endif()

# The benchmark and the parity tools run the stages one by one, which the public API does not expose, so they include
# the library's internal headers (../src).
# They also call the CPU backend directly, which a build with run-time backends cannot link.
if(GGML_BACKEND_DL)
    return()
endif()
set(DETTATO_STAGE_TOOLS
    bench
    parity
    parity_evidence
    parity_grouper
    parity_drums
    resample_test
)
foreach(name ${DETTATO_STAGE_TOOLS})
    add_executable(dettato_${name} ${name}.cpp)
    target_link_libraries(dettato_${name} PRIVATE dettato_ggml)
    target_include_directories(dettato_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
endforeach()
