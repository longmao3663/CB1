/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <libplacebo/d3d11.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <libplacebo/dispatch.h>
#include <libplacebo/shaders/colorspace.h>
#include <libplacebo/shaders/custom.h>

int main(void)
{
    pl_log log=pl_log_create(PL_API_VER,pl_log_params(.log_cb=pl_log_simple,.log_priv=stderr,.log_level=PL_LOG_INFO));
    pl_d3d11 dx = pl_d3d11_create(log, pl_d3d11_params(.allow_software=false));
    assert(dx && !dx->software);
    pl_dispatch dispatch = pl_dispatch_create(NULL, dx->gpu);
    assert(dispatch);
    pl_fmt format = pl_find_fmt(dx->gpu, PL_FMT_FLOAT, 4, 32, 32, PL_FMT_CAP_RENDERABLE);
    if (!format) {
        for (int i = 0; i < dx->gpu->num_formats; ++i) {
            pl_fmt f = dx->gpu->formats[i];
            fprintf(stderr, "%s type=%d depth=%d host=%d caps=%x\n", f->name,
                    f->type, f->component_depth[0], f->host_bits[0], f->caps);
        }
    }
    assert(format);
    pl_tex output = pl_tex_create(dx->gpu, pl_tex_params(
        .w = 64, .h = 1, .format = format, .renderable = true, .host_readable = true));
    assert(output);
    unsigned samples = 0;
    for (int iteration = 0; iteration < 6; ++iteration) {
        bool quadratic = iteration % 2;
        struct pl_dovi_metadata dovi = {0};
        for (int c = 0; c < 3; ++c) {
            dovi.comp[c].num_pivots = 2;
            dovi.comp[c].pivots[1] = 1.0f;
            dovi.comp[c].poly_coeffs[0][quadratic ? 2 : 1] = 1.0f;
        }
        pl_shader shader = pl_dispatch_begin(dispatch);
        assert(pl_shader_custom(shader, &(struct pl_custom_shader){
            .input = PL_SHADER_SIG_NONE, .output = PL_SHADER_SIG_COLOR,
            .body = "color = vec4(gl_FragCoord.x / 64.0, 0.25, 0.75, 1.0);"}));
        pl_shader_dovi_reshape(shader, &dovi);
        assert(pl_dispatch_finish(dispatch, pl_dispatch_params(.shader = &shader, .target = output)));
        float pixels[64][4];
        assert(pl_tex_download(dx->gpu, pl_tex_transfer_params(.tex = output, .ptr = pixels)));
        for (int x = 0; x < 64; ++x) {
            float expected[] = {(x + 0.5f) / 64, .25f, .75f, 1};
            for (int c = 0; c < 4; ++c) {
                float value = quadratic && c != 3 ? expected[c] * expected[c] : expected[c];
                assert(isfinite(pixels[x][c]) && fabsf(pixels[x][c] - value) <= 1e-6f);
                ++samples;
            }
        }
    }
    pl_tex_destroy(dx->gpu, &output);
    pl_fmt rgb8=pl_find_fmt(dx->gpu,PL_FMT_UNORM,4,8,8,
                            PL_FMT_CAP_RENDERABLE|PL_FMT_CAP_BLITTABLE);
    assert(rgb8 && rgb8->texel_size==4);
    uint8_t codes[64][4],copied[64][4];
    for(int x=0;x<64;x++){
        codes[x][0]=x*3;codes[x][1]=255-x;codes[x][2]=x+32;codes[x][3]=255;
    }
    pl_tex source=pl_tex_create(dx->gpu,pl_tex_params(.w=64,.h=1,.format=rgb8,
        .renderable=true,.blit_src=true,.initial_data=codes));
    pl_tex dest=pl_tex_create(dx->gpu,pl_tex_params(.w=64,.h=1,.format=rgb8,
        .renderable=true,.blit_dst=true,.host_readable=true));
    assert(source && dest);
    pl_tex_blit(dx->gpu,pl_tex_blit_params(.src=source,.dst=dest));
    pl_gpu_finish(dx->gpu);
    assert(!pl_gpu_is_failed(dx->gpu));
    assert(pl_tex_download(dx->gpu,pl_tex_transfer_params(.tex=dest,.ptr=copied)));
    assert(!memcmp(codes,copied,sizeof(codes)));
    printf("PASS: D3D11 %s exact same-format RGB cache copy, %zu bytes\n",rgb8->name,sizeof(codes));
    pl_tex_destroy(dx->gpu,&source);pl_tex_destroy(dx->gpu,&dest);
    pl_dispatch_destroy(&dispatch);
    pl_d3d11_destroy(&dx);
    pl_log_destroy(&log);
    printf("PASS: D3D11 hardware DV polynomial reshaping, %u scalar comparisons, alternating metadata\n", samples);
}
