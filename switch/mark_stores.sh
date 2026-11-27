#!/usr/bin/env bash
# The guest's stores keep the Switch's memory watch (runtime/mmio_hook.h,
# gpu/memory_watch.cpp): the ones XenonRecomp writes as plain calls -- stvx
# and its kind, stwcx./stdcx. and dcbz -- are made to go through its macros,
# as the stores it writes as PPC_STORE_* already do. Idempotent.
#   switch/mark_stores.sh ppc_aw [ppc_aw_mp ...]
set -euo pipefail
unmarked='simde_mm_store_si128\(\(simde__m128i\*\)\(base|__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base|(^|[^A-Za-z_0-9:])memset\(base'
for dir in "$@"; do
    # Only the files with a store still to mark: sed -i on the rest would
    # change nothing but their times, and build_ppc.sh would compile them all.
    mapfile -t files < <(grep -lE "$unmarked" "$dir"/ppc_recomp.*.cpp || true)
    if ((${#files[@]})); then
        sed -i -E \
            -e 's/simde_mm_store_si128\(\(simde__m128i\*\)\(base \+ /PPC_STORE_V128((simde__m128i*)(base + /g' \
            -e 's/__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base \+ /PPC_CAS_U\1(reinterpret_cast<uint\1_t*>(base + /g' \
            -e 's/(^|[^A-Za-z_0-9:])memset\(base \+ /\1PPC_ZERO(base + /g' \
            "${files[@]}"
    fi
    left=$(cat "$dir"/ppc_recomp.*.cpp | grep -cE "$unmarked" || true)
    echo "$dir: ${#files[@]} files marked now, $(cat "$dir"/ppc_recomp.*.cpp | grep -cE 'PPC_STORE_V128|PPC_CAS_U|PPC_ZERO') lines through the macros, $left left"
    # What the Switch runtime links against (gpu/memory_watch.cpp): a library
    # built from sources this has not been through fails to link rather than
    # drawing from memory the watch never saw written.
    marker="$dir/ppc_stores_marked.cpp"
    [[ -f "$marker" ]] || printf '%s\n' \
        '// Written by switch/mark_stores.sh: these stores keep the Switch'"'"'s memory watch.' \
        'extern "C" const int mw2_ppc_stores_marked = 1;' > "$marker"
done
