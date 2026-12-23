cmake_minimum_required(VERSION 3.20)
project(BSIM LANGUAGES C CXX ASM)

# Blade Strangers is a 32-bit game, so this must build as 32-bit x86.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    # A build folder keeps the compiler of its first run, so without --fresh the right command fails too.
    message(FATAL_ERROR "The mod must be built for 32-bit x86, but this build folder was started with another "
        "compiler, and it remembers that. To start over, on Linux and WSL:\n"
        "  cmake --fresh -G Ninja -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Release\n"
        "If your CMake is older than 3.24, delete the build folder and leave out --fresh.")
endif()
if(MSVC)
    message(FATAL_ERROR "Visual Studio can't build the mod: it has assembly for GCC. On Windows, use WSL. See README.md.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG 6c159f4e551edaff1bc00b4dd267fa53bfabca74)
# Rollback netcode. Its packets go over Steam, so its own UDP code is left out.
FetchContent_Declare(gekkonet
    GIT_REPOSITORY https://github.com/HeatXD/GekkoNet.git
    GIT_TAG 14cbd83db794049fab0ab7940d83345298117b7d)
# The in-game menu. It has no CMakeLists.txt, so its files are built as part of the DLL.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG 1ddd7ee13d12cf2663ca175141e38398fab39711)  # v1.93.1
# The source package of a release has the libraries in third_party, so it builds without the network.
foreach(lib minhook gekkonet imgui)
    string(TOUPPER ${lib} LIB)
    if(EXISTS ${CMAKE_SOURCE_DIR}/third_party/${lib} AND NOT FETCHCONTENT_SOURCE_DIR_${LIB})
        set(FETCHCONTENT_SOURCE_DIR_${LIB} ${CMAKE_SOURCE_DIR}/third_party/${lib})
    endif()
endforeach()
set(NO_ASIO_BUILD ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(minhook gekkonet imgui)

# The test keys (F3 to F9), the menu's Tests tab, probes, input logging and slow self-checks.
# Turn it off for releases. Online play, its desync check and the crash and freeze logs stay.
option(BSR_TESTS "Build the test tools into the DLL" ON)
# Used by tools/lint.py. It doesn't change a normal build.
option(BSR_LINT "Stricter compiler warnings for the files in src/" OFF)

add_library(bsrollback SHARED
    src/main.cpp
    src/log.cpp
    src/rtti.cpp
    src/state.cpp
    src/crash.cpp
    src/freeze.cpp
    src/buttons.cpp
    src/inputs.cpp
    src/fight.cpp
    src/watched_memory.cpp
    src/graphics.cpp
    src/voices.cpp
    src/sounds.cpp
    src/textures.cpp
    src/settings.cpp
    src/lobby.cpp
    src/online.cpp
    src/online_round.cpp
    src/shared_state.cpp
    src/network_memory.cpp
    src/match_session.cpp
    src/spectators.cpp
    src/rematch.cpp
    src/match_wins.cpp
    src/menu.cpp
    src/controllers.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    src/proxy/winmm_proxy.cpp
    src/proxy/winmm.def)
if(BSR_TESTS)
    target_sources(bsrollback PRIVATE
        src/probe.cpp
        src/input_log.cpp
        src/synctest.cpp
        src/rng_trace.cpp
        src/stack.cpp
        src/watch.cpp
        src/stress.cpp
        src/netplay.cpp)
endif()
target_compile_definitions(bsrollback PRIVATE BSR_TESTS=$<BOOL:${BSR_TESTS}>)
target_link_libraries(bsrollback PRIVATE minhook GekkoNet opengl32 gdi32)
target_include_directories(bsrollback PRIVATE ${imgui_SOURCE_DIR})
target_compile_definitions(bsrollback PRIVATE IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
    IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
# The output must be called winmm.dll so game.exe loads it.
set_target_properties(bsrollback PROPERTIES OUTPUT_NAME winmm PREFIX "")

target_compile_options(bsrollback PRIVATE -Wall -fno-omit-frame-pointer)
# No build time in the DLL, so that the same source always gives the same file.
# Self-contained DLL: no libgcc/libstdc++/winpthread DLLs to ship.
target_link_options(bsrollback PRIVATE -static -static-libgcc -static-libstdc++
    -Wl,--enable-stdcall-fixup -Wl,--no-insert-timestamp)

if(BSR_LINT)
    # Only our own files: the libraries' headers count as system headers, which give no warnings.
    get_target_property(own_sources bsrollback SOURCES)
    list(FILTER own_sources INCLUDE REGEX "^src/.*\\.cpp$")
    set_source_files_properties(${own_sources} PROPERTIES COMPILE_OPTIONS
        "-Wextra;-Wpedantic;-Wconversion;-Wshadow")
    target_include_directories(bsrollback SYSTEM PRIVATE ${imgui_SOURCE_DIR})
    foreach(lib minhook GekkoNet)
        get_target_property(dirs ${lib} INTERFACE_INCLUDE_DIRECTORIES)
        target_include_directories(bsrollback SYSTEM PRIVATE ${dirs})
    endforeach()
endif()
