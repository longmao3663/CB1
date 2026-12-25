/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DVBRIDGE_SDR_D3D11_H
#define DVBRIDGE_SDR_D3D11_H
#include <libplacebo/renderer.h>
#include "dvbridge_core.h"
#include "dvbridge_policy.h"

/* Restricted reference SDR staged renderer, sharing CB1 metadata mapping,
 * frame-area admission and render parameters. Render thread only. No GL,
 * VAAPI, transport signalling, interpolation, overlays, or foreign devices.
 * Caller supplies already mapped BL/EL pl_tex on this exact pl_gpu and leases
 * until finish. Commit only after successful presentation; readback is not
 * a display acknowledgement. */
struct dvbridge_sdr_d3d11;
struct dvbridge_sdr_d3d11_receipt {
    struct dvbridge_identity identity;
    struct pl_color_space container;
    pl_tex target;
    bool fel_reconstructed;
    /* L5 metadata is in coded BL coordinates regardless of policy. Applied
     * means the shader actually masked at least one destination pixel. */
    bool l5_present, l5_applied;
    unsigned l5_margins[4]; /* left, right, top, bottom, before scaling */
    int video_rect[4];       /* half-open physical output rectangle */
    int surface[2];          /* actual resolve target width, height */
};
// Bumped independently of the .420 placebo ABI. An old SDR-only static
// archive cannot satisfy this link symbol.
unsigned dvbridge_d3d11_reference_hdr10_contract(void);
unsigned dvbridge_d3d11_active_area_contract(void);
struct dvbridge_sdr_d3d11 *dvbridge_sdr_d3d11_create(pl_gpu gpu);
void dvbridge_sdr_d3d11_destroy(struct dvbridge_sdr_d3d11 *s);
void dvbridge_sdr_d3d11_reset(struct dvbridge_sdr_d3d11 *s);
bool dvbridge_sdr_d3d11_prepare(struct dvbridge_sdr_d3d11 *s,
    const struct dvbridge_policy *policy, const struct dvbridge_identity *id,
    const struct pl_frame *source, const void *metadata, size_t bytes,
    double pts, double el_pts, struct dvbridge_geometry geometry);
bool dvbridge_sdr_d3d11_resolve(struct dvbridge_sdr_d3d11 *s, pl_tex dst,
    bool flipped, bool limited, unsigned bits);
const struct dvbridge_sdr_d3d11_receipt *dvbridge_sdr_d3d11_output(const struct dvbridge_sdr_d3d11 *s);
bool dvbridge_sdr_d3d11_commit(struct dvbridge_sdr_d3d11 *s,
    const struct dvbridge_identity *id, pl_tex target);
void dvbridge_sdr_d3d11_cancel(struct dvbridge_sdr_d3d11 *s);
#endif
