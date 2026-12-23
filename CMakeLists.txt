cmake_minimum_required(VERSION 3.20)
project(BSRollback LANGUAGES C CXX ASM)

# Blade Strangers is a 32-bit game, so this must build as 32-bit x86.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "BSRollback must be built for 32-bit x86. "
        "Linux: cmake -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake  "
        "Windows: cmake -B build -A Win32")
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

if(MSVC)
    target_compile_options(bsrollback PRIVATE /W3)
    # Don't depend on the VC++ runtime being installed.
    set_property(TARGET bsrollback minhook GekkoNet PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    target_compile_options(bsrollback PRIVATE -Wall -fno-omit-frame-pointer)
    # Self-contained DLL: no libgcc/libstdc++/winpthread DLLs to ship.
    target_link_options(bsrollback PRIVATE -static -static-libgcc -static-libstdc++
        -Wl,--enable-stdcall-fixup)
endif()
