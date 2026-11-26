// Horizon has no mmap. XenonRecomp's MemoryMappedFile (the patcher's
// file-path overload, which awmp17 does not call) maps with it; here a
// "mapping" is the file read into the heap (runtime/switch/mman_switch.cpp).
// Renamed: NVK's archive already has a munmap stub of its own.
#pragma once
#include <stddef.h>
#include <sys/types.h>

#define PROT_READ 1
#define MAP_PRIVATE 2
#define MAP_FAILED ((void*)-1)
#define mmap aw_nx_mmap
#define munmap aw_nx_munmap

#ifdef __cplusplus
extern "C" {
#endif
void* aw_nx_mmap(void* address, size_t length, int protection, int flags, int descriptor, off_t offset);
int aw_nx_munmap(void* address, size_t length);
#ifdef __cplusplus
}
#endif
