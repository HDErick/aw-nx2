# The launcher: the one homebrew menu entry, which starts the campaign or
# multiplayer (sdmc:/aw-nx/bin/*.nro) with the player's settings.
#
#   cmake -S switch/launcher -B out/switch-launcher -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
#   ninja -C out/switch-launcher        # out/switch-launcher/aw-nx.nro
cmake_minimum_required(VERSION 3.20)
project(aw_nx_launcher CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(AW_NX_VERSION "0.1.0" CACHE STRING "The NRO's version")

add_executable(launcher main.cpp content.cpp)
target_compile_definitions(launcher PRIVATE AW_NX_VERSION="${AW_NX_VERSION}")
target_compile_options(launcher PRIVATE -Wall -Wextra)
target_link_options(launcher PRIVATE "LINKER:--gc-sections")

set(NRO_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../icon.jpg")
if(NOT EXISTS "${NRO_ICON}")
    set(NRO_ICON "${NX_DEFAULT_ICON}")
endif()
nx_generate_nacp(OUTPUT "${CMAKE_BINARY_DIR}/aw-nx.nacp"
    NAME "Call of Duty: Advanced Warfare" AUTHOR "aw-nx" VERSION "${AW_NX_VERSION}")
nx_create_nro(launcher
    OUTPUT "${CMAKE_BINARY_DIR}/aw-nx.nro"
    NACP "${CMAKE_BINARY_DIR}/aw-nx.nacp"
    ICON "${NRO_ICON}")
