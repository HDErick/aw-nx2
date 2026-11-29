# Renut at Advanced Warfare's Direct3D (R3)

The campaign's `default.xex` links XDK 2.0.21256's Direct3D with link-time code generation (D3D9LTCG). The base's
Renut stands at Beautiful Katamari's XDK 2.0.5632, 369 hook lines. No tree of a game Renut already runs is on this PC
(the base carries signature tables, not images), so `tools/d3d_match.py`, `d3d_align.py` and `arg_regs_compare.py`,
which compare two generated trees, have no reference: the hooks are placed from this executable alone, each with its
evidence, and their argument registers are read by hand.

State on 2026-11-29: **230 of the 369 hook lines placed** (222 state functions, 8 by hand), 139 unhooked. Nothing
is registered yet: the build still has `KATAMARI_RENUT_HOOKS=OFF`, and the PC runs use `--gpu_plugin=xenos
--banjo_renderer=emulated`.

## How a hook is placed

`tools/renut_hook_remap_aw.py` rewrites the hook lines of `app/src/renut_engine/gpu/d3d/hooks/*.cpp` and
`gpu/guest/*.cpp`. A hook is known by the Direct3D name in its line's comment, so the tool can run again at any
time. Its sources:

1. `tools/renut_hook_map_aw.txt`, written by hand: name, address, evidence.
2. The game's own state tables (below).

Every other hook becomes its `BANJO_RENUT_UNHOOKED_` form: compiled, registered nowhere. Katamari's own game hooks
(`guest/widescreen.cpp`, `guest/photo_capture.cpp`) are among them and stay there.

`tools/hook_collisions.py --only-starts` after the first run: no hook outside this list sits on a function start of
this game in a compiled source (the two files that do, `me/banjo_me_hooks.cpp` and `native/banjo_d3d_hooks.cpp`, are
not built).

## The Direct3D library in this executable

`0x820A0000` to about `0x820F2000` [INFERENCE from the addresses below; the bounds are not measured]. Anchors:

| What | Address | Evidence |
|---|---|---|
| Render state table | `0x82836708`, 91 records | the only run of more than 20 `{getter, setter, default}` records (12 bytes each) whose two pointers lie in the library; defaults read as Direct3D's (ZEnable 1, ZFunc 3, CullMode 6, ...) |
| Sampler state table | `0x82836B50`, 20 records | the run after it |
| The only caller of each import | `VdSwap` `820D9030`; `VdInitializeRingBuffer` and `VdEnableRingBufferRPtrWriteBack` `820DF1F0`; `VdInitializeEngines` and `VdIsHSIOTrainingSucceeded` `820ECC88`; `VdRetrainEDRAM` `820F0910`; `VdSetDisplayMode` `820EC9E0`; `VdGetCurrentDisplayGamma` `820E72C0`; `VdInitializeScalerCommandBuffer` `820E9FF8`; `VdQueryVideoFlags` `820E9ED0`; `VdEnableDisableClockGating` `820F0638` | `__imp__Vd*(ctx, base)` in `app/generated` |
| `VdShutdownEngines` | `820ECBF8`, `820ECF70` (the second also sets the interrupt callback) | the same |
| From aw-recomp's `runtime/title.h` (block `AW_TITLE`, found there against Modern Warfare 3 and 2) | the arena wait `820DD7F8` (first load `[device + 11024]`), the GPU wait poll `820DF6B0`, the pixel shader's header init `820DB2B8`, the vertex fetch patch `820E54C0`, the flip packet writer `820D82E8`; device fields: present interval `+14000`, the arena progress block `+11024` | read there, not again here |

## The state functions: 222 hooks

Renut's `SetRenderStateHook<N>` / `GetRenderStateHook<N>` number a state by Katamari's table. This game's render
table has 91 records where Katamari's has 101; record `N - 10` here is Katamari's `N`. The evidence:
`tools/xdk_sigmatch.py find` with Katamari's and Poker Smash's tables (their `struct` mask keeps a function's field
offsets) finds 109 render state functions and 11 sampler state functions in this executable by exact signature, the
same address from both tables, and every one of the 120 is the getter or setter of record `N - 10` (render) or `N`
(sampler). None disagrees. So the device's render state words sit where Katamari's do (the base's notes say the same
of ilomilo's 2.0.20209: no shift below offset 10944).

Renut's hooks number the render states 10 to 100 and the sampler states 0 to 19, so no hook names Katamari's ten
records before ZEnable, and all 222 state hooks are placed. Not yet checked: the hooks' bodies
(`d3d_native_state.cpp` reads Katamari's table address and device offsets: the next step).

## Placed by hand: 8

In `tools/renut_hook_map_aw.txt`, each with its evidence: `D3DDevice_Swap`, `D3DDevice_SetRingBufferParameters` and
`D3D_CDevice_Uninitialize` by the imports they call; `D3DBaseTexture_GetLevelCount`, `D3DResource_GetType`,
`D3DArrayTexture_UnlockRect` and `D3D_BlockSizeOfGpuFormat` by exact signature in both tables and their code read.
The three found by imports keep the registers their handlers take (the entries' instructions are in the map file):
Swap (device, front buffer, parameters), SetRingBufferParameters (device, parameters), Uninitialize (device). LTCG
dropped none of these; it does drop constant arguments elsewhere (Sonic 4's and Asura's CreateDevice and Present take
none or one, `docs/xdk-notes.md`), so every further hook gets the same check.

`Direct3D_CreateDevice` is `820DFAB0`: the one function of the library that allocates 24832 bytes; it aligns the
block to 128 and zeroes 24704 bytes, so **the device is 0x6080 bytes** here (Katamari 0x5700; Asura's 2.0.20871 and
rehatched-nx's 2.0.9407 are 0x6080 too, `docs/xdk-notes.md`). Its entry reads r4, r6, r7 and r8, the handler's type,
flags, parameters and out pointer in the handler's order. `d3d.h`'s `kDeviceAllocSize` is still Katamari's: step 1
below.

## Next, in order

1. The device layout into `d3d.h` / `d3d_native.h` (the snapshot size, the declaration, viewport, targets, shaders,
   textures, streams): from the functions already placed and aw-recomp's two fields, a source for every offset.
2. The 140 unhooked: device and ring (`CreateDevice`, `KickOff`, `BeginRing*`, `BlockOnFence`, ...), draws, resources
   (`CreateTexture`, the locks, `Resolve`, `Clear`), shaders, the setters that are not state records (`SetTexture`,
   `SetStreamSource`, `SetIndices`, `SetVertexDeclaration`, `SetViewport`, `SetRenderTarget`, the constants).
   bo2-360-nx's `bo2zm_d3d_native.cpp` describes the same LTCG forms in Black Ops II (SetTexture(device, stage,
   texture, dirty bit), DrawIndexedVertices(device, type, base vertex, start index, count), SetVertexShader /
   SetPixelShader(device, shader)): shapes to look for, not addresses.
3. Each placed hook's argument registers against its handler's signature, before `KATAMARI_RENUT_HOOKS=ON`.
4. Then `tools/post_codegen.py` in full and `tools/hook_bypass_check.py` (0 bypassed), Renut on the PC behind
   `--banjo_renderer`, against the Xenos picture.
5. A signature table for this XDK (`tools/xdk_sigmatch.py hooks ... --xdk 2.0.21256`) once the hooks run, for the
   multiplayer's executable and title update 17.
