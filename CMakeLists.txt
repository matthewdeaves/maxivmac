cmake_minimum_required(VERSION 3.20)

project(maxivmac VERSION 37.03 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# C++23
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Version from git
# ---------------------------------------------------------------------------
execute_process(
    COMMAND git describe --tags --match "v*" --always
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE GIT_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE GIT_RESULT
)
if(NOT GIT_RESULT EQUAL 0 OR GIT_VERSION STREQUAL "")
    set(GIT_VERSION "dev-unknown")
elseif(NOT GIT_VERSION MATCHES "^v")
    set(GIT_VERSION "dev-${GIT_VERSION}")
endif()
message(STATUS "Version: ${GIT_VERSION}")

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

# Debug
set(MINIVMAC_ABNORMAL_REPORTS "0" CACHE STRING "Enable abnormal reports (1/0)")
set(MINIVMAC_LOCALTALK "0" CACHE STRING "Enable LocalTalk (1/0)")

# ---------------------------------------------------------------------------
# Source files
# ---------------------------------------------------------------------------
set(MINIVMAC_SOURCES
    # Core
    src/core/machine_config.cpp
    src/core/model_defs.cpp
    src/core/config_loader.cpp
    src/config/mac_file.cpp
    src/core/wire_bus.cpp
    src/core/ict_scheduler.cpp
    src/core/rig.cpp
    src/core/machine.cpp
    src/core/extn_clip.cpp
    src/core/guest_log_format.cpp
    src/core/pict_convert.cpp
    src/core/extn_clip_pict.cpp
    src/core/extn_extfs.cpp
    src/core/extn_system.cpp
    src/core/extfs_log.cpp
    src/core/diag.cpp
    src/core/state_recorder.cpp
    src/core/end_run.cpp

    # Utility
    src/util/macroman.cpp
    src/util/data_path.cpp

    # Storage
    src/storage/appledouble.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/storage/host_volume.cpp
    src/storage/drive_manager.cpp
    src/storage/icon_builder.cpp
    src/storage/startup_disks.cpp
    src/storage/disk_snapshot.cpp

    # Language / type system
    src/lang/type_registry.cpp
    src/lang/global_registry.cpp

    # CPU
    src/cpu/m68k_tables.cpp
    src/cpu/m68k.cpp
    src/cpu/trap_counter.cpp
    src/cpu/trap_defs.cpp
    src/cpu/trap_tracer.cpp
    src/cpu/debug_read.cpp
    src/cpu/cpu.cpp
    src/cpu/disasm.cpp

    # Debugger
    src/debugger/debugger.cpp
    src/debugger/dbg_io.cpp
    src/debugger/dbg_client.cpp
    src/debugger/cmd_parser.cpp
    src/debugger/cmd_exec.cpp
    src/debugger/cmd_break.cpp
    src/debugger/cmd_memory.cpp
    src/debugger/cmd_trace.cpp
    src/debugger/cmd_diag.cpp
    src/debugger/cmd_info.cpp
    src/debugger/cmd_help.cpp
    src/debugger/cmd_drive.cpp
    src/debugger/symbols.cpp
    src/debugger/expr.cpp
    src/debugger/bp_text.cpp
    src/debugger/text_history.cpp
    src/debugger/script_cond.cpp
    src/debugger/script_tokens.cpp
    src/debugger/bp_power.cpp
    src/debugger/bp_screen.cpp
    src/debugger/cmd_script.cpp
    src/debugger/script_mouse.cpp
    src/debugger/script_paths.cpp
    src/debugger/script_keymap.cpp
    src/debugger/settings.cpp
    src/debugger/duration.cpp

    # Guest memory introspection
    src/guest/guest_dialog.cpp
    src/guest/guest_where.cpp

    # Devices
    src/devices/device.cpp
    src/devices/via_base.cpp
    src/devices/via.cpp
    src/devices/via2.cpp
    src/devices/iwm.cpp
    src/devices/scc.cpp
    src/devices/serial_factory.cpp
    src/devices/rtc.cpp
    src/devices/rom.cpp
    src/devices/scsi.cpp
    src/devices/scsi_daynaport.cpp
    src/devices/scsi_factory.cpp
    src/devices/eth_spec.cpp
    src/devices/eth_factory.cpp
    src/devices/ncr5380.cpp
    src/devices/ncr5380_legacy.cpp
    src/devices/sony.cpp
    src/devices/screen.cpp
    src/devices/video.cpp
    src/devices/mouse.cpp
    src/devices/adb.cpp
    src/devices/asc.cpp
    src/devices/sound.cpp
    src/devices/keyboard.cpp
    src/devices/pmu.cpp

    # Platform — common
    src/core/main.cpp
    src/platform/common/osglu_common.cpp
    src/platform/common/event_queue.cpp
    src/platform/common/param_buffers.cpp
    src/platform/common/keyboard_map.cpp
    src/platform/common/path_utils.cpp
    src/platform/common/dbglog_platform.cpp
    src/platform/common/tick_timer.cpp
    src/platform/common/disk_io.cpp
    src/platform/common/rom_loader.cpp
    src/platform/screen_convert.cpp
    src/platform/emulator_shell.cpp

    # Platform — SDL (windowing, audio, keyboard)
    src/platform/sdl_sound.cpp
    src/platform/sdl_keyboard.cpp

    # Platform — ImGui backend
    src/platform/imgui_backend.cpp
    src/platform/crt_effect.cpp
    src/platform/gl_texture.cpp
    src/platform/imgui_launcher.cpp
    src/platform/imgui_overlay.cpp
    src/platform/lomem_globals.cpp
    src/platform/host_pasteboard.cpp
    src/platform/stb_impl.cpp

    # Platform — Headless backend
    src/platform/headless_backend.cpp

    # Unified entry point
    src/platform/app_main.cpp
)

add_executable(maxivmac ${MINIVMAC_SOURCES})

# macOS pasteboard change counter (Objective-C++)
if(APPLE)
    target_sources(maxivmac PRIVATE src/platform/platform_macos.mm)
    target_link_libraries(maxivmac PRIVATE "-framework AppKit")
endif()

# ---------------------------------------------------------------------------
# SDL3 (always required — headless mode uses null stubs at runtime)
# ---------------------------------------------------------------------------
find_package(SDL3 REQUIRED)
message(STATUS "Found SDL3")
target_link_libraries(maxivmac PRIVATE SDL3::SDL3)

# ---------------------------------------------------------------------------
# ImGui
# ---------------------------------------------------------------------------
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/libs/imgui")
if(NOT EXISTS "${IMGUI_DIR}/imgui.h")
    message(FATAL_ERROR "ImGui not found at ${IMGUI_DIR}. "
        "Please vendor Dear ImGui into libs/imgui/.")
endif()
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_sources(maxivmac PRIVATE ${IMGUI_SOURCES})
target_include_directories(maxivmac PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
find_package(OpenGL REQUIRED)
target_link_libraries(maxivmac PRIVATE OpenGL::GL)

# On Linux, we may need X11
if(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_link_libraries(maxivmac PRIVATE X11::X11)
    endif()
endif()

# On Windows, link winsock etc. if needed
if(WIN32)
    target_link_libraries(maxivmac PRIVATE winmm)
endif()

# ---------------------------------------------------------------------------
# Common settings
# ---------------------------------------------------------------------------

# Include paths: src/ for source headers.
target_include_directories(maxivmac PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/stb"
)

# Build-time definitions: version string and optional feature toggles
target_compile_definitions(maxivmac PRIVATE
    "MAXIVMAC_VERSION=\"${GIT_VERSION}\""
    "WantAbnormalReports=${MINIVMAC_ABNORMAL_REPORTS}"
    "EmLocalTalk=${MINIVMAC_LOCALTALK}"
    "HAVE_SDL=1"
)

# Last-resort data/ lookup for binaries built out of tree (see util/data_path.h)
set_source_files_properties(src/util/data_path.cpp PROPERTIES
    COMPILE_DEFINITIONS "MAXIVMAC_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

# Compiler flags matching the original Xcode project
target_compile_options(maxivmac PRIVATE
    -Wall
    -Wextra
    -Werror
    -Wundef
    -Wno-write-strings
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(maxivmac PRIVATE -Wconditional-uninitialized)
endif()
# Every target that prints: %zu and %lld as C99 has them, not as msvcrt does
if(MINGW)
    add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
endif()

# Third-party code: suppress warnings-as-errors
set_source_files_properties(src/platform/stb_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)
set_source_files_properties(${IMGUI_SOURCES} PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)

# Optimization: Release uses -Os (optimize for size), matching the original
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_FLAGS_RELEASE "-Os -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# Code coverage (clang source-based)
# ---------------------------------------------------------------------------
option(MAXIVMAC_COVERAGE "Build with code coverage instrumentation" OFF)
if(MAXIVMAC_COVERAGE)
    target_compile_options(maxivmac PRIVATE
        -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(maxivmac PRIVATE
        -fprofile-instr-generate -fcoverage-mapping)
endif()

# ---------------------------------------------------------------------------
# Sanitizers (ASan + UBSan)
# ---------------------------------------------------------------------------
option(MAXIVMAC_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(MAXIVMAC_SANITIZE)
    target_compile_options(maxivmac PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(maxivmac PRIVATE
        -fsanitize=address,undefined)
    # Also every target defined below (tests, eth-hub-it, icon-extract, ad2bin, imgutil, ethhub):
    # `ctest` under the macos-asan preset otherwise runs the unit tests unsanitized.
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# ---------------------------------------------------------------------------
# Networking (auto-detected: uses libslirp when available)
# ---------------------------------------------------------------------------
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SLIRP IMPORTED_TARGET slirp>=4.9)   # slirp_stack.cpp needs the 4.9 API (slirp_os_socket); Debian 13 has 4.8
endif()
if(SLIRP_FOUND)
    target_sources(maxivmac PRIVATE src/devices/slirp_stack.cpp src/devices/serial_slirp.cpp
        src/devices/eth_slirp.cpp)
    target_link_libraries(maxivmac PRIVATE PkgConfig::SLIRP)
    target_compile_definitions(maxivmac PRIVATE "HAVE_SLIRP=1")
    message(STATUS "Networking: enabled (libslirp ${SLIRP_VERSION})")
else()
    target_compile_definitions(maxivmac PRIVATE "HAVE_SLIRP=0")
    message(STATUS "Networking: disabled (libslirp >= 4.9 not found)")
endif()
# --eth=hub:HOST:PORT (UDP to an ethhub; POSIX sockets)
if(UNIX)
    target_sources(maxivmac PRIVATE src/devices/eth_hub.cpp src/devices/eth_hub_auth.cpp)
    target_compile_definitions(maxivmac PRIVATE "HAVE_ETH_HUB=1")
else()
    target_compile_definitions(maxivmac PRIVATE "HAVE_ETH_HUB=0")
endif()

# ---------------------------------------------------------------------------
# Icon extraction tool
# ---------------------------------------------------------------------------
add_executable(icon-extract
    tools/icon_extract/icon_extract.cpp
    tools/icon_extract/resource_fork.cpp
    tools/icon_extract/icon_decode.cpp
    tools/icon_extract/icns_decode.cpp
    tools/icon_extract/png_text.cpp
    tools/icon_extract/stb_impl.cpp
    src/storage/appledouble.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/util/macroman.cpp
)
target_include_directories(icon-extract PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/tools/icon_extract"
    "${CMAKE_SOURCE_DIR}/libs/stb"
    "${CMAKE_SOURCE_DIR}/libs"
)
target_compile_options(icon-extract PRIVATE -Wall -Wextra -Werror)
set_source_files_properties(tools/icon_extract/stb_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)

# ---------------------------------------------------------------------------
# AppleDouble → MacBinary converter
# ---------------------------------------------------------------------------
add_executable(ad2bin
    tools/ad2bin/ad2bin.cpp
    src/storage/appledouble.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/util/macroman.cpp
)
target_include_directories(ad2bin PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_options(ad2bin PRIVATE -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# Disk image utility
# ---------------------------------------------------------------------------
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/driver43_data.h"
    COMMAND ${CMAKE_COMMAND}
        -DIN=${CMAKE_SOURCE_DIR}/tools/imgutil/driver43.bin
        -DOUT=${CMAKE_BINARY_DIR}/driver43_data.h
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_driver.cmake
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/imgutil/driver43.bin"
            "${CMAKE_SOURCE_DIR}/cmake/embed_driver.cmake"
    COMMENT "Embedding driver43.bin"
)
add_executable(imgutil
    tools/imgutil/imgutil.cpp
    "${CMAKE_BINARY_DIR}/driver43_data.h"
)
target_include_directories(imgutil PRIVATE "${CMAKE_BINARY_DIR}")
target_compile_options(imgutil PRIVATE -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# ethhub: virtual Ethernet hub/switch over UDP (optional, POSIX only)
# See docs/features/ETHHUB.md.  Standalone build: make -C tools/ethhub
# ---------------------------------------------------------------------------
option(MAXIVMAC_ETHHUB "Build the ethhub virtual LAN hub tool and its tests" ON)
if(MAXIVMAC_ETHHUB AND UNIX)
    add_executable(ethhub tools/ethhub/ethhub.c)
    set_target_properties(ethhub PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(ethhub PRIVATE -Wall -Wextra -Werror)
    # The tests compile the hub into themselves and run it in child processes, so
    # that the sanitizers and the mutation run see its code.  Not part of the
    # default build: a host without a sanitizer runtime still builds; the test
    # run builds it on demand.
    add_executable(ethhub-tests EXCLUDE_FROM_ALL tools/ethhub/test/test_ethhub.c)
    set_target_properties(ethhub-tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(ethhub-tests PRIVATE -Wall -Wextra -Werror -g -O1
        -fsanitize=address,undefined -fno-sanitize-recover=undefined)
    target_link_options(ethhub-tests PRIVATE -fsanitize=address,undefined)
    add_test(NAME ethhub_tests_build
        COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ethhub-tests --config $<CONFIG>)
    set_tests_properties(ethhub_tests_build PROPERTIES FIXTURES_SETUP ethhub_tests TIMEOUT 600)
    add_test(NAME ethhub COMMAND ethhub-tests)
    # about 55 s of waiting spread over eight processes; the mutation run needs more than its 2 s
    set_tests_properties(ethhub PROPERTIES FIXTURES_REQUIRED ethhub_tests TIMEOUT 600)
    # EthHub backend against the real hub: three backends, unicast + broadcast.
    add_executable(eth-hub-it test/eth_hub_it.cpp src/devices/eth_hub.cpp src/devices/eth_hub_auth.cpp
        src/devices/eth_spec.cpp src/debugger/duration.cpp)
    target_include_directories(eth-hub-it PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_compile_options(eth-hub-it PRIVATE -Wall -Wextra -Werror)
    add_test(NAME eth_hub_ethhub COMMAND eth-hub-it "$<TARGET_FILE:ethhub>")
    set_tests_properties(eth_hub_ethhub PROPERTIES TIMEOUT 120)
    # A frame from a booted guest to the host and its answer back, through the
    # SCSI chip, the DaynaPORT and ethhub.  Needs no software of Dayna's.
    add_test(NAME guest_packet COMMAND eth-hub-it "$<TARGET_FILE:ethhub>" "$<TARGET_FILE:maxivmac>"
        "${CMAKE_SOURCE_DIR}/data/roms/MacPlus.ROM" "${CMAKE_SOURCE_DIR}/test/scripts/guest_packet.dbg")
    set_tests_properties(guest_packet PROPERTIES TIMEOUT 120)
endif()

# ---------------------------------------------------------------------------
# Unit tests
# ---------------------------------------------------------------------------
enable_testing()

# An optional suite that is not built still appears in every test run, under
# "The following tests did not run", so that nothing is left out in silence.
function(maxivmac_suite_left_out name why)
    add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}" -E echo "not built: ${why}")
    set_tests_properties(${name} PROPERTIES DISABLED TRUE)
    message(STATUS "Tests left out: ${name} (${why})")
endfunction()
if(NOT SLIRP_FOUND)
    maxivmac_suite_left_out(slirp_tests_need_libslirp_4_9 "libslirp >= 4.9 not found")
endif()
if(NOT (MAXIVMAC_ETHHUB AND UNIX))
    maxivmac_suite_left_out(ethhub_tests_need_unix "needs a POSIX host and MAXIVMAC_ETHHUB")
endif()
add_executable(tests
    test/test_main.cpp
    test/test_slip.cpp
    test/test_tracing.cpp
    test/test_debugger.cpp
    test/test_appledouble.cpp
    test/test_host_volume.cpp
    test/test_stubs.cpp
    test/test_resource_fork.cpp
    test/test_guest_where.cpp
    test/test_debug_read.cpp
    src/guest/guest_where.cpp
    test/test_event_queue.cpp
    src/platform/common/event_queue.cpp
    src/cpu/trap_defs.cpp
    src/cpu/trap_tracer.cpp
    src/cpu/debug_read.cpp
    src/cpu/trap_counter.cpp
    src/platform/lomem_globals.cpp
    src/debugger/symbols.cpp
    src/debugger/expr.cpp
    src/debugger/cmd_parser.cpp
    src/debugger/dbg_io.cpp
    src/debugger/settings.cpp
    src/debugger/duration.cpp
    src/debugger/script_mouse.cpp
    src/debugger/script_paths.cpp
    src/debugger/text_history.cpp
    src/debugger/script_tokens.cpp
    src/debugger/script_keymap.cpp
    test/test_script_mouse.cpp
    test/test_script_text.cpp
    test/test_script_keys.cpp
    test/test_script_paths.cpp
    test/test_slirp_timers.cpp
    src/storage/appledouble.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/storage/host_volume.cpp
    src/storage/drive_manager.cpp
    src/storage/icon_builder.cpp
    src/core/diag.cpp
    src/lang/type_registry.cpp
    src/lang/global_registry.cpp
    src/util/macroman.cpp
    src/util/data_path.cpp
    tools/icon_extract/resource_fork.cpp
    tools/icon_extract/icon_decode.cpp
    test/test_drive_manager.cpp
    src/storage/startup_disks.cpp
    src/storage/disk_snapshot.cpp
    test/test_startup_disks.cpp
    test/test_disk_snapshot.cpp
    test/test_types.cpp
    test/test_ui.cpp
    test/test_model_defs.cpp
    test/test_mac_file.cpp
    test/test_launch_options.cpp
    test/test_values.cpp
    src/core/model_defs.cpp
    src/core/machine_config.cpp
    src/core/config_loader.cpp
    src/config/mac_file.cpp
    src/guest/guest_dialog.cpp
    test/test_guest_dialog.cpp
    test/test_clip_pict.cpp
    src/core/pict_convert.cpp
    test/test_stb_image_impl.cpp
    src/devices/ncr5380.cpp
    src/devices/ncr5380_legacy.cpp
    test/test_ncr5380.cpp
    test/test_eth.cpp
    src/devices/scsi_daynaport.cpp
    test/test_daynaport.cpp
    src/devices/eth_spec.cpp
    src/devices/eth_factory.cpp
    src/devices/scsi_factory.cpp
    test/test_scsi_factory.cpp
    test/test_eth_spec.cpp
    test/test_eth_latency.cpp
    src/core/guest_log_format.cpp
    test/test_guest_log_format.cpp
    test/test_extfs_limits.cpp
    src/core/extn_extfs.cpp
    src/core/extn_clip.cpp
    src/core/extn_clip_pict.cpp
    test/test_extn_clip.cpp
)
target_include_directories(tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/libs" "${CMAKE_SOURCE_DIR}/libs/stb" "${CMAKE_SOURCE_DIR}/tools/icon_extract")
target_compile_options(tests PRIVATE -Wall -Wextra -Werror -UNDEBUG)
set_source_files_properties(test/test_stb_image_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)
if(SLIRP_FOUND)
    # EthSlirp is tested against libslirp itself (offline exchanges only).
    target_sources(tests PRIVATE
        src/devices/slirp_stack.cpp
        src/devices/eth_slirp.cpp
        test/test_eth_slirp.cpp)
    target_link_libraries(tests PRIVATE PkgConfig::SLIRP)
    target_compile_definitions(tests PRIVATE "HAVE_SLIRP=1")
endif()
if(UNIX)
    target_sources(tests PRIVATE src/devices/eth_hub.cpp src/devices/eth_hub_auth.cpp test/test_eth_hub.cpp)
    target_compile_definitions(tests PRIVATE "HAVE_ETH_HUB=1")
else()
    target_compile_definitions(tests PRIVATE "HAVE_ETH_HUB=0")
endif()
target_compile_definitions(tests PRIVATE "MAXIVMAC_TEST_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")
# Every test has a time limit: without one a hang holds the run until something else stops it.
add_test(NAME tests COMMAND tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# A tool that did not run has found nothing: the analysis must say so, not "0 findings".
if(UNIX AND NOT APPLE)
    add_test(NAME static_analysis_blind
        COMMAND "${CMAKE_COMMAND}" -E env SHELLCHECK=false
            tools/static-analysis.sh --steps shell --out "${CMAKE_BINARY_DIR}/sa-blind"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(static_analysis_blind PROPERTIES
        PASS_REGULAR_EXPRESSION "ERROR: shellcheck failed")
endif()
set_tests_properties(tests PROPERTIES TIMEOUT 300)

# End-to-end MacTCP ping over the emulated DaynaPORT (test/net, docs/features/
# NETWORKING_TESTING.md).  Needs software that is not in the repository, named by
# environment variables; without it the test is SKIPPED (exit code 77).
find_program(BASH_PROGRAM bash)
if(BASH_PROGRAM AND UNIX)
    # Headless scripting tests (test/scripts). They use the ROMs in data/roms and
    # extras/disks/608.hfs, as test/verify.sh does; skipped without the ROM.
    add_test(NAME script_tests
        COMMAND "${BASH_PROGRAM}" "${CMAKE_SOURCE_DIR}/test/run_script_tests.sh" "$<TARGET_FILE:maxivmac>"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(script_tests PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 LABELS "script")
    add_test(NAME net_ping
        COMMAND "${BASH_PROGRAM}" "${CMAKE_SOURCE_DIR}/test/net/run-ping.sh" "$<TARGET_FILE:maxivmac>"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(net_ping PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 LABELS "net" RESOURCE_LOCK net_disk)
    # The same flow on the Mac SE (ROM: data/roms/MacSE.ROM or $MAXIVMAC_ROM_SE; skipped without it).  It runs
    # at real-time speed (FINDINGS F41), about 5 minutes.
    add_test(NAME net_ping_se
        COMMAND "${CMAKE_COMMAND}" -E env MODEL=MacSE "${BASH_PROGRAM}" "${CMAKE_SOURCE_DIR}/test/net/run-ping.sh" "$<TARGET_FILE:maxivmac>"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(net_ping_se PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500 LABELS "net" RESOURCE_LOCK net_disk)
endif()

# cmake --build <dir> --target health: the code health gate (tools/health.sh)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND BASH_PROGRAM AND UNIX)
    add_custom_target(health COMMAND "${BASH_PROGRAM}" tools/health.sh --out "${CMAKE_BINARY_DIR}/health"
                      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" USES_TERMINAL)
endif()

# cmake --build <dir> --target mutants: mutation testing of the fork's own lines
# (tools/mutants_fork.cmake, mull.yml); needs a git checkout with history.
# mutants.cmake is shared between repositories and sets the C compiler only; C++ comes from here.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    add_custom_target(mutants
        COMMAND ${CMAKE_COMMAND} -E env CXX=clang++-19
                "CXXFLAGS=-O2 -g -grecord-command-line -fpass-plugin=/usr/lib/mull-ir-frontend-19"
                CMAKE_BUILD_PARALLEL_LEVEL=2
                ${CMAKE_COMMAND} -DBIN=${CMAKE_BINARY_DIR}/mutants -DMIN=80 -P tools/mutants_fork.cmake
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} USES_TERMINAL VERBATIM)
endif()
