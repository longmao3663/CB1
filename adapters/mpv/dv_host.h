/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CB1_MPV_DV_HOST_H
#define CB1_MPV_DV_HOST_H
#include <stdbool.h>
#include <stdint.h>

/* Host-only admission contract, deliberately independent of GL and FFmpeg ABI.
 * A decoder adapter supplies verified facts, never container guesses.
 * No reconstruction, display-signal programming or render preparation occurs here.
 * Use one state per render stream. Only the render thread owns this state. */
enum cb1_host_mode { CB1_HOST_NATIVE, CB1_HOST_MADVR, CB1_HOST_REFERENCE, CB1_HOST_TV_LED };
enum cb1_host_result { CB1_HOST_OK, CB1_HOST_INVALID, CB1_HOST_UNSUPPORTED, CB1_HOST_BUSY };
enum cb1_host_source { CB1_HOST_HDR10, CB1_HOST_DV_SINGLE, CB1_HOST_DV_MEL, CB1_HOST_DV_FEL };
enum cb1_host_encoding { CB1_HOST_SOURCE_ENCODED, CB1_HOST_MAPPED };
struct cb1_host_frame {
    enum cb1_host_source source;
    enum cb1_host_encoding encoding;
    bool valid_rpu; /* parsed and bounds checked on the decoded picture */
    bool matched_el; /* decoded and associated with this BL in this epoch */
};
struct cb1_host_caps {
    bool native_renderer;
    bool madvr_hdr10_renderer;
    /* Set only after verifying the actual linked CB1 ABI and GPU capabilities. */
    bool reference_abi_verified;
    bool reference_fel_supported;
};
struct cb1_host_ticket {
    uint64_t epoch, sequence;
    enum cb1_host_mode mode;
};
struct cb1_host {
    uint64_t epoch, sequence;
    bool active;
    bool failed; /* exhausted identity space; fail closed */
    struct cb1_host_ticket pending;
};
void cb1_host_init(struct cb1_host *state);
void cb1_host_discontinuity(struct cb1_host *state);
enum cb1_host_result cb1_host_prepare(struct cb1_host *state,
    enum cb1_host_mode mode, const struct cb1_host_frame *frame,
    const struct cb1_host_caps *caps, struct cb1_host_ticket *ticket);
bool cb1_host_finish(struct cb1_host *state, struct cb1_host_ticket ticket,
    bool presented);
#endif
