/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "dv_host.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct cb1_host s;
    cb1_host_init(&s);
    struct cb1_host_frame f = {CB1_HOST_DV_FEL, CB1_HOST_SOURCE_ENCODED, true, true};
    struct cb1_host_caps c = {true, true, false, false};
    struct cb1_host_ticket a, b;
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    c.reference_abi_verified = true;
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    c.reference_fel_supported = true;
    f.matched_el = false;
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    f.matched_el = true;
    f.valid_rpu = false;
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    f.valid_rpu = true;
    assert(cb1_host_prepare(&s, CB1_HOST_TV_LED, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    assert(cb1_host_prepare(&s, CB1_HOST_MADVR, &f, &c, &a) == CB1_HOST_UNSUPPORTED);
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &a) == CB1_HOST_OK);
    assert(cb1_host_prepare(&s, CB1_HOST_NATIVE, &f, &c, &b) == CB1_HOST_BUSY);
    cb1_host_discontinuity(&s);
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &b) == CB1_HOST_OK);
    assert(!cb1_host_finish(&s, a, true));
    assert(s.active);
    assert(!cb1_host_finish(&s, b, false));
    assert(!cb1_host_finish(&s, b, true));
    assert(cb1_host_prepare(&s, CB1_HOST_NATIVE, &f, &c, &b) == CB1_HOST_OK);
    assert(cb1_host_finish(&s, b, true));
    f.encoding = CB1_HOST_MAPPED;
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &b) == CB1_HOST_INVALID);
    f = (struct cb1_host_frame){CB1_HOST_HDR10, CB1_HOST_SOURCE_ENCODED, false, false};
    assert(cb1_host_prepare(&s, CB1_HOST_MADVR, &f, &c, &b) == CB1_HOST_OK);
    assert(cb1_host_finish(&s, b, true));
    f = (struct cb1_host_frame){CB1_HOST_DV_MEL, CB1_HOST_SOURCE_ENCODED, true, false};
    assert(cb1_host_prepare(&s, CB1_HOST_REFERENCE, &f, &c, &b) == CB1_HOST_OK);
    assert(cb1_host_finish(&s, b, true));
    s.epoch = UINT64_MAX;
    cb1_host_discontinuity(&s);
    assert(cb1_host_prepare(&s, CB1_HOST_NATIVE, &f, &c, &b) == CB1_HOST_INVALID);
    puts("CB1 host admission/epoch tests passed");
}
