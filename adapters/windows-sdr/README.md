# D3D11 CB1 staged reference: SDR and HDR10

This default-off adapter uses the same device and libplacebo ABI as the host.
It implements the CB1 staged reference reconstruction and a separate final
resolve, not the Master Reference or Expert HDR10 algorithms. SDR supports
20–500 nit BT.709 gamma 2.2 (default 80), full/limited codes, software decoder
uploads, original validated metadata, and exactly associated FEL. No WARP, hardware-frame acquire/release, ICC/LUT,
overlays, interpolation, or TV-led. A missing or mismatched FEL is an error,
not a BL fallback. The caller must not combine the CB1 route with MADVR.

The first stage mirrors the non-Master default `render_picture` recipe in
`src/dvbridge_render.c` (integer code reshape/NLQ, L1 metadata via
`dvbridge_map_color`, L5 active area, FP32 intermediate, no dither), then the
default `render_sdr_resolve` (BT.709 SDR target, FP32, final quantization/dither).
The original plain SDR path does not execute separate creative L2/L8
adjustments; this adapter likewise does not claim CMv4 creative rendering or
support any advanced policy. Expert modes are not admitted. L1 is preserved
through the existing libplacebo metadata mapping; L5 blanking is applied
before final target mapping. Do not label this path as complete Dolby Vision
or licensed Dolby output.

## Windows picture placement and L5

The host supplies the full coded BL raster, the exact half-open destination
rectangle in physical pixels, and the actual swapchain size. The host owns
display aspect (including sample aspect ratio); the adapter never rescales
BL or EL to infer it, or recenters the host rectangle. The FP32 picture is
rendered at destination-picture size. The final resolve places it 1:1 into the
output target and clears the unused border to opaque black. Odd window sizes
are valid: RGB SDR/PQ does not have the even-width constraint of a DV tunnel.
Crop, rotation and placement outside the target remain unsupported.

L5 is optional, from the decoded RPU, in coded BL pixel units. Each active
edge is rounded once to a picture edge. The same FP32 shader graph is used
for L5 and encoded-raster (off), without moving or scaling the picture.
Absent or all-zero L5 is not a mask. The receipt distinguishes metadata
present from a mask applied; even with the mask off it retains valid source
margins (left, right, top, bottom). A repeated block or contradictory offsets
reject the frame rather than inventing a picture. The adapter reports its
resolve rectangle, actual surface and target but cannot attest HDMI or
Present. A host must require the active-area link contract and keep its
output receipt provisional until a successful, matching swapchain Present.

Build with the exact CB1-patched FFmpeg and libplacebo from the same stack:
`cmake -S adapters/windows-sdr -B <build> -G Ninja` with the MinGW UCRT C
compiler, matching pkg-config search paths, and `-DCMAKE_INSTALL_PREFIX=<prefix>`; then `cmake --build <build>`
and `cmake --install <build> --prefix <prefix>`. Run
`cb1-d3d11-reshape.exe` for hardware scalar and exact cache-copy tests,
`cb1-d3d11-sdr-decode.exe fixture.mp4 [--el]` for actual software decode,
metadata, GPU staged reconstruction and readback. Supply legal synthetic
fixtures independently; `--el` invokes FFmpeg's enhancement
layer bitstream filter and requires the matching original decoded timestamp.
Add `--area` on a non-black synthetic test pattern to exercise pillarbox,
letterbox and scope placement, odd target sizes, asymmetric L5 masked/unmasked
and restored pixels, absent/zero/invalid/duplicate metadata and distinct SDR8
and PQ10 resolve. The oracle injects test L5 into a *private copy of decoded
metadata*, not an RPU bitstream encoder, and checks actual GPU readback.
The test never reports a swapchain presentation; the host's submitted
receipt is separate and required for playback acceptance.

Both the FFmpeg metadata ABI markers and all six CB1 libplacebo ABI markers
must match. This separate static-library target does not alter the existing
Linux GLES renderer or install a global dependency. A caller enabling the
adapter must use GPL-enabled mpv.

Windows source-referenced HDR10 is distinct from SDR, Expert, Master and TV-led. An admitted Dolby picture (including exact EL for FEL) reconstructs to FP32 PQ, then resolves directly to full-range RGB10A2 BT.2020/PQ. Nominal HDR mastering peak comes from the validated RPU (L6 first, otherwise source_max_pq); CLL/FALL are unknown. The 20-500 nit SDR profile does not govern this route. D3D11 shader readback does not attest physical display signalling.
