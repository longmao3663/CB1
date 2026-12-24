/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A live ABI identity test, not a substitute for pinned producer raw fixtures. */
#include <stdint.h>
#include <stdio.h>
#include <libavutil/dovi_meta.h>
#include <libavcodec/avcodec.h>

int main(void)
{
    const uint64_t expected = av_dovi_cb1_metadata_abi_expected();
    if (!expected || av_dovi_cb1_metadata_abi() != expected ||
        avcodec_dovi_cb1_metadata_abi() != expected)
        return 1;
    printf("Matched port producer ABI: 0x%016llx\n", (unsigned long long)expected);
    return 0;
}
