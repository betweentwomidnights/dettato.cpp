include(FetchContent)

# Pinned by commit, like ggml: a tag can move.
FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        b3fb4b9feafcd8d91c5cb510a4775143fdbef02f   # v3.11.0
)
set(BUILD_SHARED_LIBS OFF) # a GGML_BACKEND_DL build turns it on for ggml
FetchContent_MakeAvailable(Catch2)

add_executable(dettato_tests
    test_api.cpp
    test_corrections.cpp
    test_decode.cpp
    test_dsp.cpp
    test_io.cpp
    test_parallel.cpp
    # what test_io.cpp tests: the command line tool's WAV reader and MIDI writer
    ../tools/io/midi.cpp
    ../tools/io/wav.cpp
)
target_link_libraries(dettato_tests PRIVATE dettato_ggml Catch2::Catch2WithMain)
# ../src: what test_decode.cpp, test_dsp.cpp and test_parallel.cpp test is not in the public API.
# ../tools: the tool's io/.
target_include_directories(dettato_tests
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CMAKE_CURRENT_SOURCE_DIR}/../tools
)

# The [model] tests run when DETTATO_TEST_MODEL names a dettato GGUF (environment variable), and skip otherwise.
add_test(NAME dettato_tests COMMAND dettato_tests --skip-benchmarks)
set_tests_properties(dettato_tests PROPERTIES SKIP_RETURN_CODE 4)

# The C ABI, from a C program that loads the library the way a plugin does. With a model it also transcribes:
# ci/ runs it on a staged package from outside its folder.
if(DETTATO_SHARED)
    add_executable(dettato_abi_test abi_test.c)
    set_target_properties(dettato_abi_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    target_include_directories(dettato_abi_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
    target_link_libraries(dettato_abi_test PRIVATE ${CMAKE_DL_LIBS})
    if(UNIX)
        target_link_libraries(dettato_abi_test PRIVATE m)
    endif()
    if(MSVC)
        target_compile_definitions(dettato_abi_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_dependencies(dettato_abi_test dettato)
    add_test(NAME dettato_abi_test COMMAND dettato_abi_test $<TARGET_FILE:dettato> ${PROJECT_VERSION})
endif()
