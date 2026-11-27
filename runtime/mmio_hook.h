#pragma once
// Force-included into every recompiled translation unit (see CMakeLists.txt).
//
// The recompiler emits PPC_MM_STORE_* for a store it can tell is aimed at a
// hardware register -- one followed by eieio. In this runtime those registers
// are ordinary memory, so the store still lands there (the title reads some of
// them back), and the XMA decoder's window is additionally reported to the
// runtime: its kick, lock and clear registers are commands, not state, and
// nothing could poll a bit mask for a second write of the same value.
//
// `value` is what the guest's stw would write, i.e. before the byte swap. Only
// 32-bit stores are hooked; the title issues no other width at the window.
#include <cstdint>

extern "C" void mw2_xma_register_store(uint32_t address, uint32_t value);

#define PPC_MM_STORE_U32(x, y)                                              \
    do {                                                                    \
        const uint32_t mw2_ea = (x);                                        \
        const uint32_t mw2_value = (y);                                     \
        PPC_STORE_U32(mw2_ea, mw2_value);                                   \
        if ((mw2_ea & 0xFFFF0000u) == 0x7FEA0000u)                          \
            mw2_xma_register_store(mw2_ea, mw2_value);                      \
    } while (0)

// The other guest stores, as switch/recomp.sh rewrites them: stvx and its
// kind (PPC_STORE_V128), stwcx./stdcx. (PPC_CAS_U32/U64) and dcbz (PPC_ZERO).
//
// Horizon cannot make guest memory read-only, so the write watch there
// (gpu/memory_watch.h) is kept by the stores themselves: each one, after its
// data, clears the byte of mw2_dirty for its 4 KB page, and the watch arms a
// page by setting that byte. Two instructions a store. A store that spans
// two pages marks the first: the title's own are aligned, and none of the
// pages a reader watches is written by an unaligned store across its end.
#if defined(__SWITCH__)
extern "C" __attribute__((visibility("hidden"))) uint8_t mw2_dirty[];
#define MW2_MARK_EA(ea) (((volatile uint8_t*)mw2_dirty)[uint32_t(ea) >> 12] = 0)
#define MW2_MARK_AT(p) MW2_MARK_EA((const uint8_t*)(p) - base)
#define PPC_STORE_U8(x, y)                                                  \
    do { const uint32_t mw2_sea = (x);                                      \
         *(volatile uint8_t*)(base + mw2_sea) = (y);                        \
         MW2_MARK_EA(mw2_sea); } while (0)
#define PPC_STORE_U16(x, y)                                                 \
    do { const uint32_t mw2_sea = (x);                                      \
         *(volatile uint16_t*)(base + mw2_sea) = __builtin_bswap16(y);      \
         MW2_MARK_EA(mw2_sea); } while (0)
#define PPC_STORE_U32(x, y)                                                 \
    do { const uint32_t mw2_sea = (x);                                      \
         *(volatile uint32_t*)(base + mw2_sea) = __builtin_bswap32(y);      \
         MW2_MARK_EA(mw2_sea); } while (0)
#define PPC_STORE_U64(x, y)                                                 \
    do { const uint32_t mw2_sea = (x);                                      \
         *(volatile uint64_t*)(base + mw2_sea) = __builtin_bswap64(y);      \
         MW2_MARK_EA(mw2_sea); } while (0)
#define PPC_STORE_V128(p, v)                                                \
    do { simde__m128i* mw2_sp = (p);                                        \
         simde_mm_store_si128(mw2_sp, v);                                   \
         MW2_MARK_AT(mw2_sp); } while (0)
#define PPC_CAS_U32(p, expected, wanted)                                    \
    ({ uint32_t* mw2_cp = (p);                                              \
       const bool mw2_ok = __sync_bool_compare_and_swap(mw2_cp, expected, wanted); \
       MW2_MARK_AT(mw2_cp); mw2_ok; })
#define PPC_CAS_U64(p, expected, wanted)                                    \
    ({ uint64_t* mw2_cp = (p);                                              \
       const bool mw2_ok = __sync_bool_compare_and_swap(mw2_cp, expected, wanted); \
       MW2_MARK_AT(mw2_cp); mw2_ok; })
#define PPC_ZERO(p, value, bytes)                                           \
    do { uint8_t* mw2_zp = (p);                                             \
         memset(mw2_zp, value, bytes);                                      \
         MW2_MARK_AT(mw2_zp); } while (0)
#else
#define PPC_STORE_V128(p, v) simde_mm_store_si128(p, v)
#define PPC_CAS_U32(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_CAS_U64(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_ZERO(p, value, bytes) memset(p, value, bytes)
#endif
