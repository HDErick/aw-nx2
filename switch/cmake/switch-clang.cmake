# clang targeting Horizon (aarch64-none-elf) with devkitA64's newlib and
# libstdc++ headers. Used only for the recompiled guest code (switch/ppc/),
# which uses clang builtins and has no thread-local storage; the runtime,
# which does, is built by devkitA64 GCC (switch/cmake/switch-devkitA64.cmake),
# whose -mtp=soft is how libnx provides TLS.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED ENV{DEVKITPRO})
    set(DEVKITPRO /opt/devkitpro)
else()
    set(DEVKITPRO $ENV{DEVKITPRO})
endif()
set(DKA "${DEVKITPRO}/devkitA64")
set(AW_NX_CLANG_VERSION 18 CACHE STRING "clang major version")

set(CMAKE_C_COMPILER   clang-${AW_NX_CLANG_VERSION})
set(CMAKE_CXX_COMPILER clang++-${AW_NX_CLANG_VERSION})
set(CMAKE_AR           llvm-ar-${AW_NX_CLANG_VERSION} CACHE FILEPATH "")
set(CMAKE_RANLIB       llvm-ranlib-${AW_NX_CLANG_VERSION} CACHE FILEPATH "")
set(CMAKE_C_COMPILER_TARGET   aarch64-none-elf)
set(CMAKE_CXX_COMPILER_TARGET aarch64-none-elf)

execute_process(COMMAND clang-${AW_NX_CLANG_VERSION} -print-resource-dir
                OUTPUT_VARIABLE AW_NX_CLANG_RESOURCE OUTPUT_STRIP_TRAILING_WHITESPACE)
file(GLOB AW_NX_GCC_VERSIONS LIST_DIRECTORIES true "${DKA}/aarch64-none-elf/include/c++/*")
list(GET AW_NX_GCC_VERSIONS 0 AW_NX_LIBSTDCXX)

set(AW_NX_ARCH "-mcpu=cortex-a57+crc+crypto -fPIE -ffunction-sections -fdata-sections -fno-addrsig -D__SWITCH__")
set(AW_NX_INCLUDES "-nostdinc -nostdinc++ -isystem ${AW_NX_CLANG_RESOURCE}/include -isystem ${AW_NX_LIBSTDCXX} -isystem ${AW_NX_LIBSTDCXX}/aarch64-none-elf -isystem ${DKA}/aarch64-none-elf/include -isystem ${DEVKITPRO}/libnx/include")
set(CMAKE_C_FLAGS_INIT   "${AW_NX_ARCH} ${AW_NX_INCLUDES}")
set(CMAKE_CXX_FLAGS_INIT "${AW_NX_ARCH} ${AW_NX_INCLUDES}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
