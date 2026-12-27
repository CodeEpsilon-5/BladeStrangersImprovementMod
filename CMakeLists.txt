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

# winmm.dll and its extensions. winmm.dll (src/loader) loads the mod and has everything that also works without
# rollback. The rollback and the others in src/extensions are extensions in the bsim/extensions folder.
# src/shared/bsim_extension.h is the link between them, and nothing else. Files in src/shared can be in all of them.
set(BOTH_SOURCES
    src/shared/log.cpp
    src/shared/match_session.cpp
    src/shared/rtti.cpp)

set(IMGUI_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)

add_library(bsrollback SHARED
    ${BOTH_SOURCES}
    src/loader/main.cpp
    src/loader/controllers.cpp
    src/loader/crash.cpp
    src/loader/dll_hash.cpp
    src/loader/download.cpp
    src/loader/early_start.cpp
    src/loader/extensions.cpp
    src/loader/frame_times.cpp
    src/loader/freeze.cpp
    src/loader/game_tick.cpp
    src/loader/hook_minhook.cpp
    src/loader/late_messages.cpp
    src/loader/load_check.cpp
    src/loader/lobby.cpp
    src/loader/log_file.cpp
    src/loader/match_wins.cpp
    src/loader/menu.cpp
    src/loader/rematch.cpp
    src/loader/settings.cpp
    src/loader/update_check.cpp
    ${IMGUI_SOURCES}
    src/loader/proxy/winmm_proxy.cpp
    src/loader/proxy/winmm.def)
add_library(bsim_rollback SHARED
    ${BOTH_SOURCES}
    src/extensions/rollback/rollback_main.cpp
    src/extensions/rollback/rollback_link.cpp
    src/extensions/rollback/buttons.cpp
    src/extensions/rollback/fight.cpp
    src/extensions/rollback/graphics.cpp
    src/extensions/rollback/inputs.cpp
    src/extensions/rollback/network_memory.cpp
    src/extensions/rollback/online.cpp
    src/extensions/rollback/online_round.cpp
    src/extensions/rollback/shared_state.cpp
    src/extensions/rollback/sounds.cpp
    src/extensions/rollback/spectators.cpp
    src/extensions/rollback/state.cpp
    src/extensions/rollback/textures.cpp
    src/extensions/rollback/voices.cpp
    src/extensions/rollback/watched_memory.cpp)
add_library(bsim_display SHARED
    src/shared/log.cpp
    src/shared/match_session.cpp
    src/extensions/display/display_main.cpp)
add_library(bsim_drawing SHARED
    src/shared/log.cpp
    src/extensions/drawing/drawing_main.cpp
    src/extensions/drawing/driver_questions.cpp)
add_library(bsim_training SHARED
    src/shared/canvas.cpp
    src/shared/key.cpp
    src/shared/log.cpp
    src/extensions/training/training_main.cpp
    src/extensions/training/boxes.cpp
    src/extensions/training/devices.cpp
    src/extensions/training/fighters.cpp
    src/extensions/training/keys.cpp
    src/extensions/training/overlay.cpp
    ${IMGUI_SOURCES})
set(REPLAY_SOURCES
    src/shared/log.cpp
    src/shared/replay_file.cpp
    src/shared/replay_folder.cpp
    src/shared/replay_game.cpp)
add_library(bsim_recorder SHARED
    ${REPLAY_SOURCES}
    src/shared/match_session.cpp
    src/extensions/recorder/recorder_main.cpp)
add_library(bsim_viewer SHARED
    ${REPLAY_SOURCES}
    src/shared/canvas.cpp
    src/shared/key.cpp
    src/extensions/viewer/viewer_main.cpp
    src/extensions/viewer/playback.cpp
    ${IMGUI_SOURCES})
if(BSR_TESTS)
    target_sources(bsrollback PRIVATE
        src/loader/input_log.cpp
        src/loader/probe.cpp)
    target_sources(bsim_rollback PRIVATE
        src/extensions/rollback/netplay.cpp
        src/extensions/rollback/rng_trace.cpp
        src/extensions/rollback/stack.cpp
        src/extensions/rollback/stress.cpp
        src/extensions/rollback/synctest.cpp
        src/extensions/rollback/watch.cpp)
endif()
target_link_libraries(bsrollback PRIVATE minhook opengl32 gdi32 bcrypt)
target_link_libraries(bsim_rollback PRIVATE GekkoNet)
target_link_libraries(bsim_drawing PRIVATE opengl32)
target_link_libraries(bsim_training PRIVATE opengl32 gdi32)
target_link_libraries(bsim_viewer PRIVATE opengl32 gdi32)
foreach(dll bsrollback bsim_training bsim_viewer)
    target_include_directories(${dll} PRIVATE ${imgui_SOURCE_DIR})
    target_compile_definitions(${dll} PRIVATE IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
        IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
endforeach()
# The output must be called winmm.dll so game.exe loads it.
set_target_properties(bsrollback PROPERTIES OUTPUT_NAME winmm PREFIX "")
set_target_properties(bsim_rollback bsim_display bsim_drawing bsim_training bsim_recorder bsim_viewer PROPERTIES
    PREFIX "" RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bsim/extensions)

foreach(dll bsrollback bsim_rollback bsim_display bsim_drawing bsim_training bsim_recorder bsim_viewer)
    # Not each other's folders, so that neither can include a header of the other by accident.
    target_include_directories(${dll} PRIVATE src/shared)
    target_compile_definitions(${dll} PRIVATE BSR_TESTS=$<BOOL:${BSR_TESTS}>)
    target_compile_options(${dll} PRIVATE -Wall -fno-omit-frame-pointer)
    # No build time in the DLL, so that the same source always gives the same file.
    # Self-contained DLL: no libgcc/libstdc++/winpthread DLLs to ship.
    target_link_options(${dll} PRIVATE -static -static-libgcc -static-libstdc++
        -Wl,--enable-stdcall-fixup -Wl,--no-insert-timestamp)
endforeach()

if(BSR_LINT)
    # Only our own files: the libraries' headers count as system headers, which give no warnings.
    set(own_sources)
    foreach(dll bsrollback bsim_rollback bsim_display bsim_drawing bsim_training bsim_recorder bsim_viewer)
        get_target_property(sources ${dll} SOURCES)
        list(APPEND own_sources ${sources})
    endforeach()
    list(FILTER own_sources INCLUDE REGEX "^src/.*\\.cpp$")
    list(REMOVE_DUPLICATES own_sources)
    set_source_files_properties(${own_sources} PROPERTIES COMPILE_OPTIONS
        "-Wextra;-Wpedantic;-Wconversion;-Wshadow")
    target_include_directories(bsrollback SYSTEM PRIVATE ${imgui_SOURCE_DIR})
    target_include_directories(bsim_training SYSTEM PRIVATE ${imgui_SOURCE_DIR})
    target_include_directories(bsim_viewer SYSTEM PRIVATE ${imgui_SOURCE_DIR})
    get_target_property(minhook_dirs minhook INTERFACE_INCLUDE_DIRECTORIES)
    get_target_property(gekkonet_dirs GekkoNet INTERFACE_INCLUDE_DIRECTORIES)
    target_include_directories(bsrollback SYSTEM PRIVATE ${minhook_dirs})
    target_include_directories(bsim_rollback SYSTEM PRIVATE ${gekkonet_dirs})
endif()
