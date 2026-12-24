/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "dv_host.h"
#include <string.h>

void cb1_host_init(struct cb1_host *s)
{
    memset(s, 0, sizeof(*s));
    s->epoch = 1;
}
void cb1_host_discontinuity(struct cb1_host *s)
{
    s->active = false;
    if (s->epoch == UINT64_MAX) {
        s->failed = true;
        return;
    }
    ++s->epoch;
    s->sequence = 0;
}
enum cb1_host_result cb1_host_prepare(struct cb1_host *s,
    enum cb1_host_mode mode, const struct cb1_host_frame *f,
    const struct cb1_host_caps *c, struct cb1_host_ticket *t)
{
    if (!s || !f || !c || !t || !s->epoch || s->failed ||
        mode < CB1_HOST_NATIVE || mode > CB1_HOST_TV_LED ||
        f->source < CB1_HOST_HDR10 || f->source > CB1_HOST_DV_FEL ||
        f->encoding != CB1_HOST_SOURCE_ENCODED ||
        (f->matched_el && f->source != CB1_HOST_DV_FEL))
        return CB1_HOST_INVALID;
    if (s->active)
        return CB1_HOST_BUSY;
    switch (mode) {
    case CB1_HOST_NATIVE:
        /* Native renderer owns its own explicit BL/native DV policy.
         * Admission doesn't claim FEL reconstructed or HDR signaled. */
        if (!c->native_renderer) return CB1_HOST_UNSUPPORTED;
        break;
    case CB1_HOST_MADVR:
        /* This contract does not authorize a second mapping of DV pixels. */
        if (!c->madvr_hdr10_renderer || f->source != CB1_HOST_HDR10)
            return CB1_HOST_UNSUPPORTED;
        break;
    case CB1_HOST_REFERENCE:
        if (!c->reference_abi_verified || f->source == CB1_HOST_HDR10 ||
            !f->valid_rpu ||
            (f->source == CB1_HOST_DV_FEL &&
                (!f->matched_el || !c->reference_fel_supported)))
            return CB1_HOST_UNSUPPORTED;
        break;
    case CB1_HOST_TV_LED:
        /* There is no TV-led output implementation in this host adapter. */
        return CB1_HOST_UNSUPPORTED;
    }
    if (s->sequence == UINT64_MAX) {
        cb1_host_discontinuity(s);
        if (s->failed) return CB1_HOST_INVALID;
    }
    s->pending = (struct cb1_host_ticket){s->epoch, ++s->sequence, mode};
    s->active = true;
    *t = s->pending;
    return CB1_HOST_OK;
}
bool cb1_host_finish(struct cb1_host *s, struct cb1_host_ticket t,
    bool presented)
{
    if (!s || !s->active || t.epoch != s->pending.epoch ||
        t.sequence != s->pending.sequence || t.mode != s->pending.mode)
        return false;
    s->active = false;
    /* Only the matching, presented candidate authorizes host commit.
     * Rendering/cancellation/retirement still belong to the real bridge. */
    return presented;
}
