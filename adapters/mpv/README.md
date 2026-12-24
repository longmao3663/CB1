# mpv host-side integration board (first stage)

This optional C11 module is an admission and transaction contract, not a Dolby
Vision renderer. It does not modify the existing CB1 engine, project build,
decoder or shader. It has no dependencies and cannot enable CB1 accidentally.
All caller facts must come from actual decoder/renderer state, not container
declarations. The Linux adapter intentionally declines TV-led signaling.

## Build and check

From CB1 root:

```sh
cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
  adapters/mpv/dv_host.c adapters/mpv/test_dv_host.c -o /path/to/test_dv_host
/path/to/test_dv_host
cc -std=c11 -Wall -Wextra -Werror -Isrc tests/trim_contract.c -lm -o /path/to/trim_contract
/path/to/trim_contract
```

Use a separate build directory. The second command runs the project's existing
standalone scalar trim contract, not its GPU tests. Neither command qualifies
Dolby Vision reconstruction precision, output, or performance.

## Integration boundary

- Native mpv: upstream's decoded-frame/EL association and libplacebo rendering
  own the entire mapping. Native admission makes no assertion about successful
  RPU processing, EL reconstruction or HDMI signaling.
- MADVR: this adapter admits only original HDR10 source pixels and an available
  MADVR renderer. Do not route CB1-mapped output through its mapping filter. No
  private implementation or binary is incorporated.
- CB1 Reference (display-domain RGB/PQ path, not Master TV-led tunneling):
  admission requires the *matched* dependency ABI and GPU qualification,
  bounds-checked decoded RPU and, for FEL, a matching decoded EL in the same
  playback epoch. A host must preserve all other CB1 geometry, supported
  format, metadata, color-domain and capability checks. REFERENCE admission
  alone cannot bypass or replace real preparation. A failed CB1 preparation
  remains a failure; if offering a fallback, explicitly select native and
  restart from original unconsumed source pixels.
- TV-led: unsupported; no RGB8 tunnel/VSIF signaling is implemented here.
  Master Reference's source-domain/12-bit transport is distinct from the
  Reference display path and must not be represented as HDR10 or SDR output.

Existing engine preparation in `src/dvbridge_render.h` owns the rendering
candidate, including Pending/Ready, resolve, actual presentation, serial,
commit/cancel and GPU retirement. Reference curve preparation is the candidate
for a future display adapter. The host ticket is only a guard for those calls:
reserve once, prepare, poll, resolve, present, then consume the exact ticket.
A discontinuity (seek, decoder restart, stream switch, mode/backend change)
invalidates old tickets. Cancel/retire the engine candidate and preserve its
source leases until GPU retirement regardless of ticket invalidation; the host
guard does not release GPU resources. A caller must still pass the real CB1
identity and resolve serial to engine commit and handle its result. For a
cancelled or stale ticket, no presentation commit is authorized.

## Why the current native mpv build cannot activate CB1 yet

CB1 2.4 at 44d3efa2 (`config/dependencies.json`) locks CroqueMr/FFmpeg
189ee04ca4af58b4dce084dc3828d119aedc862d (9.0.2-derived) and
CroqueMr/libplacebo ef58dedc46e2e9bceb09afdd72fd75325d862249 (7.387.0).
The root CMake and src/CMakeLists check the modified
AVDOVIDmData raw extension and original byte fields, policy sampling/scaler/PQ
fields, CB1 curve ABI 17, expert-tone ABI 5, processing ABI 10 and FEL-filter ABI 2
with function symbols. Native recent upstream headers do not supply those
interfaces. Copying either an opaque structure or the old patched shader
wholesale is unsafe. Complete ports need coordinated current FFmpeg/libplacebo
branches, matched runtime ABI, and numerical comparison against CB1's locked
tests (particularly integer luma/chroma/NLQ, mixed chroma phase, P5 IPT and FEL).

The existing bridge also requires EGL/OpenGL(ES), DRM and VAAPI. Do not call
its GL packing or texture operations on a Vulkan renderer. First qualify the
libplacebo-native Reference reconstruction and display-domain mapping in a
compatible, explicit backend; TV-led transport is separate. Use
`docs/MASTER-REFERENCE.md`, `docs/API.md` and the upstream CMake checks
as the actual implementation authority, not this host contract.

Original code in this directory is GPL-2.0-or-later; preserve all CB1 and
dependency licenses. No CB1 algorithm or third-party patch has been copied into
mpv, and no private SDK files belong in a public branch.

### Separate current-version port qualification

The original `CB1_BUILD_TESTS=ON` path retains pinned producer-source hashes,
original 9.0.2 stock header rejection, cumulative Kodi extraction identity and
historical frozen native/Basic reference requirements. For a separately
validated FFmpeg port, `-DCB1_BUILD_TESTS=ON -DCB1_PORT_TESTS=ON
-DCB1_PORT_STOCK_INCLUDE=/path/to/current-version/stock/include` expressly
does **not** run pinned producer-source identity/layout, cumulative extraction
identity, or frozen historical-reference qualification. It instead requires
matching actual libavcodec/libavutil/header CB1 ABI markers at configure and
at runtime and checks that installed current-version stock headers reject the
three CB1 metadata fields. Every existing numerical, shader, image and other
runtime test remains registered. The port producer must be qualified
independently on real packets/metadata; passing the marker test is insufficient.

The optional `-DCB1_INSTALL_SDK=ON` installs a static PIC archive and
`dvbridge-core.pc`. Because the core is archive-only, the normal PC public
link interface includes all required transitive libraries. Link ordinary shared
FFmpeg/libplacebo dependencies from the same isolated matched prefix rather than
pulling unrelated static dependencies. Verify the actual loaded library paths
and runtime markers. In particular, the patched libplacebo 7.420 public
structure ABI is different from native 7.420 despite a matching API number.
