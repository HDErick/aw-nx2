# Renut at Advanced Warfare's Direct3D (R3)

The campaign's `default.xex` links XDK 2.0.21256's Direct3D with link-time code generation (D3D9LTCG). The base's
Renut stands at Beautiful Katamari's XDK 2.0.5632, 369 hook lines. No tree of a game Renut already runs is on this PC
(the base carries signature tables, not images), so `tools/d3d_match.py`, `d3d_align.py` and `arg_regs_compare.py`,
which compare two generated trees, have no reference: the hooks are placed from this executable alone, each with its
evidence, and their argument registers are read by hand.

State on 2026-11-29, third pass: **298 of 379 hook lines placed** (222 state functions, 76 by hand; ten lines were
added for this XDK's forms), 81 unhooked; `tools/post_codegen.py` ran in full and `tools/hook_bypass_check.py` reads
"328 hooked addresses, 0 bypassed". **Renut draws the title, the menus and Seoul on the PC** with
`--banjo_renderer=renut` (`out/pc_runs/rn9/sheet.jpg`); what is still wrong in its picture is in "The third pass" below.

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

## The device layout: asura-nx's

asura-nx (github.com/BanhMi93P/asura-nx at `8c329d3`, Asura's Wrath, XDK 2.0.20871, also D3D9LTCG, the same
0x6080-byte device) binds Renut two XDK builds before this one. Its offsets were tested against this executable
before any was taken: for each one the function of this library that stores it was found (a table of every
function's stores and loads at device displacements, made from the generator's comments) and read.

| Offset (asura-nx) | Here |
|---|---|
| creation thread +11016, title process +11020, behaviour flags +24392 | `Direct3D_CreateDevice` (820DFAB0) stores all three |
| vertex declaration +0x2FD0, index buffer +0x320C, depth +0x3220, pixel / vertex shader +0x330C / +0x3310 | one setter each (820DB9C8, 820D6390, 820D67B8, 820DB3E0, 820DB7C0) |
| render targets +0x3210, stream sources +0x3224, textures +0x3278 | `(index + 3204) * 4`, `(stream + 3209) * 4`, `(sampler + 3230) * 4` in 820D6428, 820D61E8, 820D1F28 |
| stream strides +0x3268, vertices' ring end +0x3614 | `D3DDevice_BeginVertices` (820D98F0) |
| viewport +0x32E0, scissor +0x32FC, scissor test +0x3000 | 820D3B00, 820D6070 |
| swap count +0x4248, swap fence +0x2B30, present fence +0x3BF0, fence tag +0x2B1C | `D3DDevice_Swap` (820D9030); the resource fence checks |
| command buffer +0x3660 | 820E0748 loads it first |
| present interval +0x36B0 | aw-recomp's +14000 |
| `D3D_InitializeApiState`'s fields (+0x3118, +0x311C, +0x3130, +0x3134, +0x3148 to +0x3160, +0x3208) | 820EC168 stores exactly these |
| blend +0x2FF8 / +0x2FFC, colour write +0x3004, Z +0x3014, stencil +0x3018, point +0x301C to +0x302C, high precision blend +0x3078, mip levels +0x3044 / +0x305E | the state table's setters |

None disagreed, so the layout is taken whole. `tools/renut_layout_port.py --from <asura-nx>/app/src/renut_engine/gpu`
does it: the base's lines marked `katamari-nx: <N&B's>-><Katamari's>` take asura-nx's line of the same code (127
lines), then the lines the base does not mark, by position (32 lines: the public part's +0x80, the delta chain's
private bounds 11008 / 12224, the device's own declaration +0x3118). By hand: `kStateTagChunks`, the 40 read chunks,
the scaler parameters +0x3730, the gamma update word +0x42DC.

Game addresses, each from this image: the state tables (render `0x82836708`, entered as record 0's place 120 bytes
before it, as asura-nx does; sampler `0x82836B50`), the format table `0x82081280` (64 words: 0001 0001 2008 2010 ...;
the surface lock reads it as `lis -32248; addi 4736`), the full viewport `0x82081304` (the only
`{0, 0, 0xFFFF, 0xFFFF, 0.0, 1.0}` in the image), the global qword `0x82836D10`, the `VdGlobalDevice` import slot
`0x82000A08` (`0x82000A04` for process type 2), the HiZ owner word `0x84CFDE18`. Not looked for: the D3DCAPS9
constant and XPhysicalAlloc's large-page word (both 0: unused).

## The second pass: 51 more by hand

`tools/renut_hook_map_aw.txt` has each with its evidence and argument registers. The setters, draws, the clear and
the resolve, the ring (`KickOff`, `BeginRingBig`, `AllocateInlineData`, `BlockOnFence`, `IsFencePending`,
`BlockUntilIdle`), the device's three initialisers, the creates, the reference counts and the layout helpers. Forms
LTCG left as the handlers take them: `DrawIndexedVertices` has its base vertex (asura-nx's has not), `Resolve` all
12 arguments, `ClearF` its stencil, `CreateTexture` 8. `SetTexture` and `SetStreamSource` carry a tag mask in one more
register, which the handlers do not take.

Found and **not** hooked, because the form differs from the handler's and needs a wrapper first:

| Function | Here | Handler |
|---|---|---|
| `D3D_LockResource` 820D23B0 | (resource, mip lock, base address, mip address, address, size, flags) | 9 arguments (type and cache flags too) |
| `D3D_LockSurface` 820D1358 | (texture, level, flags, address, row pitch, slice bytes, tail): the slice is always 0 | 8 |
| `D3D_Lock2DSurface` 820D1410 | (texture, level, locked rect, rect, flags) | 6 (slice) |
| `D3DDevice_BeginIndexedVertices` 820D9DF8 | (device, primitive, base vertex, vertices, indices, index format, stride, two out pointers) | a raw hook at Katamari's registers |
| `D3DDevice_BeginCommandBuffer` 820E01D8, `EndCommandBuffer` 820E0748, the two runners 820E0B80 / 820E1758, the buffer's creator 820E0158 | the game records and runs command buffers (callers 8258EAA0, 8258EB10, 825F1058, 825F0178) | the base's are `_SHARED` forms (N&B's own renderer hooked them too), registered by nothing here |
| `D3DDevice_InsertFence` 820DF128, the surface header 820D1838, `D3D_SetSurfaceInfo` + clip in one (820D3788) | | no handler of that shape |

The game's draws do not all come through `DrawIndexedVertices`: 820E1DF8 has ten callers in the game's renderer
and one function calls `DrawIndexedVertices` (825D64F0). It was not read.

## Next, in order

1. The command buffers: this engine draws through them, so Renut's `guest/command_buffers.cpp` has to be bound
   (Begin, End, Run at this XDK's forms and the buffer's layout) before a frame can be right.
2. The wrappers of the table above, then 820E1DF8 and the other callers of the ring from the game's side
   (820E22F8, 820E25A8, 820DFC88).
3. The 88 unhooked that this library has at all (the constants' setters are inline in the game: Renut reads the
   device's deltas for those).
4. Renut on the PC behind `--banjo_renderer=renut`, against the Xenos picture; then the signature table for this XDK
   (`tools/xdk_sigmatch.py hooks ... --xdk 2.0.21256`) for the multiplayer's executable and title update 17.

## The third pass: the command buffers, the wrappers, what the game calls besides

`out/callers.py` lists the library's functions called from outside it; 43 were unhooked. Each was read; the ones that
matter are bound (`tools/renut_hook_map_aw.txt`, third pass), the rest run as the game's own code on the device Renut
keeps (state setters that write the device and set a dirty tag, getters, the query's Create and Issue, InsertFence,
the clear and resolve thunks).

| What | How |
|---|---|
| Command buffers | Begin `820E01D8` keeps pPersistTags (seven arguments: a wrapper), End `820E0748`, Run `820E0B80`. The game creates one hardware device and 32 recording devices (`825ABD18`) and records with no flags and no tags |
| Locks | `D3D_LockResource` `820D23B0` (7 arguments), `D3D_LockSurface` `820D1358` and `D3D_Lock2DSurface` `820D1410` without the array index: wrappers in `resource.cpp` |
| `D3DDevice_BeginIndexedVertices` `820D9DF8` | asura-nx's raw form fits as it is |
| `D3DVertexShader_Bind` `820E6CB0` | the five-argument form |
| Shader constants written into the stream | `820E1DF8` reserves a SET_SHADER_CONSTANTS packet and the model draws fill it themselves (the bones, the world matrix), after clearing the registers' dirty bits. The hook hands out scratch memory; a draw runs with those values over the device's constants and puts the device's back (`draw.cpp`, DirectConstants) |
| Queries | GetData `820E25A8` answers through the base's AnswerOcclusionQuery |
| The swap callback | `820D9888` stores it at +0x4230; the library's swap interrupt calls it, and the game counts shown frames there. Renut's Swap calls it and counts the swaps shown (+0x4250), which `D3DDevice_QuerySwapStatus` reads |
| A declaration read from a file | the start-up screen sets a D3DVertexDeclaration it loaded itself: taken from guest memory (`render/draw.cpp`, GuestDeclarationLocked) |
| Memory | Renut's own blocks (the record heap, the devices, the sinks) come from the guest's virtual heap: the game takes 16 + 428.5 MiB of physical memory and 3.5 MiB were left |
| Exposure | the 16x16 `k_32_FLOAT` resolve is read back to guest memory (the base read back 1x1 only) |

Seen on the PC (D3D12, 62 fps at the frame cap, the render thread 4 to 5.6 ms a frame, about 1,700 draws a frame in
Seoul): the title, the menus, the loading film, the drop pod and the fall into the city. Wrong still: the soldiers and
some props are black or carry coloured noise, a capture in five is black, and the pad script loses the pod's
button prompts (its timing is the emulated run's). Not compared frame by frame with the emulated path.

## R4: the shaders

No fastfile finder yet: the shaders are the ones Renut captured in PC runs (the title, the menus, Seoul's start),
4,210 containers. XenosRecomp translates them in 79 s (DXIL and SPIR-V); one fails (`vs_67984546499D1B2A`, the first
shader the game makes: "partial explicit stage input location assignment via vk::location(X) unsupported") and is
left out. For the Switch: SPIR-V per shader in 73 s, then in WSL SPIRV-Cross, `deko3d_glsl.py` and uam: **4,209 of
4,209 compile, 0 failures, no uam warning**, 98 s on 28 jobs; `deko3d_glsl_opt.py` 19 s; the package 13.8 MB
(158 MB of GLSL), the DKSH of the default variants 68 MB (vertex median 3.3 KB, pixel median 15.9 KB, largest 125 KB).
No DKSH cache from a pipeline list was made: the console compiles at first use.
