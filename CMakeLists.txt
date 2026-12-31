cmake_minimum_required(VERSION 3.16)
project(photon CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets Concurrent DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED mpv)

# Split into per-area TUs (was one 18k-line main.cpp): parallel clean
# build, one-area edit recompiles one TU. No LTO (no win).
# -O1 default: measured -20-25% compile CPU vs -O2 per TU, slightly
# lower peak RSS; hot paths are codecs/paint, runtime delta small.
# PHOTON_O2=1 ./build.sh for max runtime. Header parse is ~8s/TU
# (Qt includes); PCH measured marginal (254MB .gch, HDD read) — no.
option(PHOTON_O2 "Optimise -O2 (slower, hotter compile)" OFF)
option(PHOTON_LTO "Link-time optimisation (slow link)" OFF)
# Release defaults inject -O3; ours below must be the only -O.
set(CMAKE_CXX_FLAGS_RELEASE "-DNDEBUG")
# tests.cpp is the slowest/heaviest TU (0.82GB peak); user builds skip it.
option(PHOTON_TESTS "Build --test-transfer suite" OFF)
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

add_executable(photon
    src/main.cpp src/core.cpp src/preview.cpp src/transfer.cpp
    src/fileview.cpp src/fileview2.cpp src/focus.cpp src/quickedit.cpp
    src/mainwindow.cpp src/mainwindow2.cpp src/bench.cpp
    src/photon_internal.h src/mpvwidget.cpp src/embed.cpp)
if(PHOTON_TESTS)
    target_sources(photon PRIVATE src/tests.cpp)
    set_source_files_properties(src/main.cpp PROPERTIES
        COMPILE_DEFINITIONS PHOTON_TESTS)
endif()
target_include_directories(photon PRIVATE ${MPV_INCLUDE_DIRS})
target_link_libraries(photon PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::DBus ${CMAKE_DL_LIBS})
if(PHOTON_O2)
    set(PHOTON_OPT -O2)
else()
    set(PHOTON_OPT -O1)
endif()
target_compile_options(photon PRIVATE -Wall -Wextra -Wno-unused-parameter -pipe
    $<$<CONFIG:Release>:${PHOTON_OPT}> $<$<CONFIG:Release>:-g0>)
# Crash backtrace symbols (main.cpp crashHandler).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(photon PRIVATE -rdynamic)
endif()
if(PHOTON_LTO)
    set_property(TARGET photon PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    find_program(MOLD_PROGRAM mold)
    find_program(LLD_PROGRAM ld.lld)
    if(MOLD_PROGRAM)
        target_link_options(photon PRIVATE -fuse-ld=mold)
    elseif(LLD_PROGRAM)
        target_link_options(photon PRIVATE -fuse-ld=lld)
    endif()
endif()
install(TARGETS photon RUNTIME DESTINATION bin)

if(PHOTON_TESTS)
    enable_testing()
    add_test(NAME transfer COMMAND photon --test-transfer)
    set_tests_properties(transfer PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
