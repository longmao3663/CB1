/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Native D3D11 candidate for the default, staged CB1 SDR recipe. This is not
 * the Master/Expert/TV-led renderer. Texture conversion stays within placebo;
 * CPU uploads and D3D11 wraps must originate on the caller's exact pl_gpu. */
#include "dvbridge_sdr_d3d11.h"
#include "dvbridge_placebo.h"
#include "dvbridge_metadata_bounds.h"
#include <libplacebo/d3d11.h>
#include <libplacebo/shaders/colorspace.h>
#include <libplacebo/shaders/custom.h>
#include <libavcodec/avcodec.h>
#include <libplacebo/utils/libav.h>
#include <stdlib.h>
#include <math.h>

struct dvbridge_sdr_d3d11 {
    pl_gpu gpu;
    pl_renderer renderer;
    pl_tex intermediate;
    struct pl_color_space reconstructed;
    struct dvbridge_sdr_d3d11_receipt pending;
    bool ready, resolved, failed;
};

/* Same L5 active-picture mask as dvbridge_render.c's default SDR reconstruction.
 * No optional source-domain, packed carrier or authored transport branches. */
struct area_mask { float rect[4]; bool called, failed; };
static struct pl_hook_res mask_l5(void *priv, const struct pl_hook_params *p)
{
    struct area_mask *m=priv;
    m->called=true;
    const struct pl_shader_var v={.var=pl_var_vec4("dvbridge_active"),.data=m->rect,.dynamic=true};
    m->failed=p->stage!=PL_HOOK_OUTPUT || !pl_shader_custom(p->sh,&(struct pl_custom_shader){
        .input=PL_SHADER_SIG_COLOR,.output=PL_SHADER_SIG_COLOR,
        .body="vec2 active_pos=gl_FragCoord.xy;\n"
              "if(active_pos.x<dvbridge_active.x || active_pos.x>=dvbridge_active.z || "
              "active_pos.y<dvbridge_active.y || active_pos.y>=dvbridge_active.w) "
              "color=vec4(0.0,0.0,0.0,1.0);\n",
        .variables=&v,.num_variables=1,.description="DV active picture blanking"});
    return (struct pl_hook_res){.failed=m->failed,.output=PL_HOOK_SIG_NONE};
}

unsigned dvbridge_d3d11_reference_hdr10_contract(void) { return 1; }

static bool frame_valid(const struct pl_frame *f,int w,int h)
{
    if (!f || f->num_planes<1 || f->num_planes>4 || f->rotation || f->num_overlays ||
        f->icc || f->profile.len || f->lut || f->acquire || f->release ||
        f->crop.x0 || f->crop.y0 || f->crop.x1!=w || f->crop.y1!=h) return false;
    for(int n=0;n<f->num_planes;n++)
        if(!f->planes[n].texture || !f->planes[n].texture->params.sampleable) return false;
    return true;
}

struct dvbridge_sdr_d3d11 *dvbridge_sdr_d3d11_create(pl_gpu gpu)
{
    pl_d3d11 device=gpu?pl_d3d11_get(gpu):NULL;
    if(!device || device->software || pl_gpu_is_failed(gpu) ||
       pl_cb1_curve_abi()!=PL_CB1_CURVE_ABI || pl_cb1_processing_abi()!=PL_CB1_PROCESSING_ABI ||
       pl_cb1_chroma_filter_abi()!=PL_CB1_CHROMA_FILTER_API ||
       pl_cb1_expert_tone_abi()!=PL_CB1_EXPERT_TONE_ABI ||
       pl_cb1_dovi_reference_abi()!=PL_CB1_DOVI_REFERENCE_ABI ||
       pl_cb1_fel_filter_abi()!=PL_CB1_FEL_FILTER_API ||
       av_dovi_cb1_metadata_abi()!=av_dovi_cb1_metadata_abi_expected() ||
       avcodec_dovi_cb1_metadata_abi()!=av_dovi_cb1_metadata_abi_expected())return NULL;
    struct dvbridge_sdr_d3d11 *s=calloc(1,sizeof(*s));
    if(!s)return NULL;
    s->gpu=gpu;s->renderer=pl_renderer_create(NULL,gpu);
    if(!s->renderer){free(s);return NULL;}
    return s;
}
void dvbridge_sdr_d3d11_cancel(struct dvbridge_sdr_d3d11 *s)
{
    if(s){s->ready=s->resolved=false;s->pending=(struct dvbridge_sdr_d3d11_receipt){0};}
}
void dvbridge_sdr_d3d11_reset(struct dvbridge_sdr_d3d11 *s)
{
    if(!s)return;
    dvbridge_sdr_d3d11_cancel(s);
    if(!s->failed){pl_renderer_flush_cache(s->renderer);pl_renderer_reset_errors(s->renderer,NULL);}
}
void dvbridge_sdr_d3d11_destroy(struct dvbridge_sdr_d3d11 *s)
{
    if(!s)return;
    pl_tex_destroy(s->gpu,&s->intermediate);pl_renderer_destroy(&s->renderer);free(s);
}
static bool checked_render(struct dvbridge_sdr_d3d11 *s,const struct pl_frame *image,
                           const struct pl_frame *target,const struct pl_render_params *params)
{
    bool ok=pl_render_image(s->renderer,image,target,params);
    pl_gpu_finish(s->gpu);
    if(pl_gpu_is_failed(s->gpu)){s->failed=true;return false;}
    struct pl_render_errors err=pl_renderer_get_errors(s->renderer);
    return ok && !err.errors && !err.num_disabled_hooks;
}

bool dvbridge_sdr_d3d11_prepare(struct dvbridge_sdr_d3d11 *s,
    const struct dvbridge_policy *policy,const struct dvbridge_identity *id,
    const struct pl_frame *source,const void *metadata,size_t bytes,double pts,double el_pts,
    struct dvbridge_geometry geometry)
{
    if(!s || s->failed || s->ready || !policy || !id || !id->revision ||
       id->revision!=policy->revision ||
       (policy->mode!=DVBRIDGE_MODE_SDR && policy->mode!=DVBRIDGE_MODE_STANDARD) ||
       dvbridge_policy_validate(policy)!=DVBRIDGE_POLICY_VALID ||
       !dvbridge_metadata_bounds(metadata,bytes) || !isfinite(pts) || !isfinite(el_pts))return false;
    struct pl_color_space container;
    if (policy->mode==DVBRIDGE_MODE_STANDARD) {
        // Source-referenced HDR10; no SDR detour and no invented target peak.
        // This is not a calibrated Expert mapping or Dolby HDMI transport.
        if (!dvbridge_hdr10_target(&container,metadata,bytes)) return false;
        container.hdr.prim=*pl_raw_primaries_get(PL_COLOR_PRIM_BT_2020);
    } else {
        double peak,gamma,black;
        if(!dvbridge_sdr_target(&policy->sdr,&peak,&gamma,&black) ||
           black!=0 || gamma!=2.2 || policy->sdr.gamut!=DVBRIDGE_GAMUT_BT709)return false;
        container=(struct pl_color_space){.primaries=PL_COLOR_PRIM_BT_709,.transfer=PL_COLOR_TRC_GAMMA22,
            .hdr={.min_luma=fmax(black,PL_COLOR_HDR_BLACK),.max_luma=peak}};
    }
    int sw=geometry.source_width,sh=geometry.source_height,w,h;
    float crop[4],dest[4];unsigned margins[4];
    if(!dvbridge_geometry_raster(geometry,&w,&h) || !dvbridge_geometry_source(geometry,crop) ||
       !dvbridge_geometry_destination(geometry,dest) || crop[0] || crop[1] || crop[2]!=sw || crop[3]!=sh ||
       dest[0] || dest[1] || dest[2]!=w || dest[3]!=h || (int64_t)sw*h!=(int64_t)sh*w ||
       !frame_valid(source,sw,sh) || source->repr.sys!=PL_COLOR_SYSTEM_DOLBYVISION ||
       source->color.transfer!=PL_COLOR_TRC_PQ || !source->repr.dovi ||
       !dvbridge_frame_area(margins,metadata,bytes,geometry))return false;
    const AVDOVIMetadata *m=metadata;
    const AVDOVIRpuDataHeader *header=av_dovi_get_header(m);
    bool fel=!header->disable_residual_flag && !dvbridge_dv_is_mel(m);
    if(fel){
        const struct pl_frame *el=source->enhancement_layer;
        if(pts!=el_pts || !el || el->enhancement_layer || !el->planes[0].texture ||
           !frame_valid(el,el->planes[0].texture->params.w,el->planes[0].texture->params.h))return false;
    }
    struct dvbridge_color mapped;
    if(!dvbridge_map_color(&mapped,m,bytes,fel) || mapped.dovi.nlq_active!=fel)return false;
    /* Identical integer-code map rule from render_picture/map_display_codes. */
    const struct pl_bit_encoding bits=source->repr.bits;
    unsigned depth=bits.color_depth?bits.color_depth:bits.sample_depth;
    if(depth!=header->bl_bit_depth)return false;
    pl_map_dovi_metadata(&mapped.dovi,m);
    mapped.repr.bits=bits;mapped.repr.alpha=source->repr.alpha;
    struct pl_frame image=*source;image.repr=mapped.repr;image.color=mapped.color;
    image.enhancement_layer=fel?source->enhancement_layer:NULL;
    pl_fmt fmt=pl_find_fmt(s->gpu,PL_FMT_FLOAT,4,32,32,PL_FMT_CAP_RENDERABLE|PL_FMT_CAP_SAMPLEABLE);
    if(!fmt || !pl_tex_recreate(s->gpu,&s->intermediate,pl_tex_params(.w=w,.h=h,.format=fmt,
             .sampleable=true,.renderable=true,.blit_dst=true)))return false;
    struct pl_frame target={.num_planes=1,.planes={{.texture=s->intermediate,.components=4,
            .component_mapping={0,1,2,3}}},.repr=pl_color_repr_rgb,.color=mapped.color,
            .crop={0,0,w,h}};
    struct area_mask mask={.rect={margins[0],margins[2],w-margins[1],h-margins[3]}};
    const struct pl_hook hook={.stages=PL_HOOK_OUTPUT,.input=PL_HOOK_SIG_COLOR,
        .priv=&mask,.hook=mask_l5,.signature=0x445642524c350001ULL};
    const struct pl_hook *hooks[]={&hook};
    struct pl_render_params params=pl_render_default_params;
    params.cb1_fast_chroma=true;params.cb1_fel_filter=0;params.min_fbo_precision=32;
    params.peak_detect_params=NULL;params.dither_params=NULL;params.frame_mixer=NULL;
    params.skip_caching_single_frame=true;params.border=PL_CLEAR_SKIP;
    params.hooks=hooks;params.num_hooks=1;
    pl_renderer_reset_errors(s->renderer,NULL);
    if(!checked_render(s,&image,&target,&params) || !mask.called || mask.failed)return false;
    s->pending=(struct dvbridge_sdr_d3d11_receipt){.identity=*id,.fel_reconstructed=fel,
        .container=container};
    s->reconstructed=mapped.color;s->ready=true;return true;
}

bool dvbridge_sdr_d3d11_resolve(struct dvbridge_sdr_d3d11 *s,pl_tex dst,bool flipped,bool limited,unsigned bits)
{
    if(!s || s->failed || !s->ready || s->resolved || !dst || dst==s->intermediate ||
       bits<8 || bits>16 || !dst->params.renderable || !dst->params.format ||
       dst->params.format->num_components<3 || dst->params.w!=s->intermediate->params.w ||
       dst->params.h!=s->intermediate->params.h)return false;
    const bool hdr=s->pending.container.transfer==PL_COLOR_TRC_PQ;
    if(hdr && (bits!=10 || limited || dst->params.format->type!=PL_FMT_UNORM ||
       dst->params.format->num_components!=4 ||
       dst->params.format->component_depth[3]!=2))return false;
    for(int c=0;c<3;c++)
        if(dst->params.format->component_depth[c]<(int)bits ||
           (hdr && dst->params.format->component_depth[c]!=10))return false;
    struct pl_frame source={.num_planes=1,.planes={{.texture=s->intermediate,.components=4,
            .component_mapping={0,1,2,3}}},.repr=pl_color_repr_rgb,.color=s->reconstructed};
    // Source and destination share the resolved absolute luminance envelope;
    // only gamut/encoding/quantization remain, never a second display map.
    if(hdr)source.color.hdr=s->pending.container.hdr;
    struct pl_frame target=source;target.planes[0].texture=dst;target.planes[0].flipped=flipped;
    target.color=s->pending.container;target.repr.levels=limited?PL_COLOR_LEVELS_LIMITED:PL_COLOR_LEVELS_FULL;
    target.repr.bits.sample_depth=target.repr.bits.color_depth=bits;
    struct pl_render_params params=pl_render_default_params;
    params.min_fbo_precision=32;params.peak_detect_params=NULL;params.frame_mixer=NULL;
    params.dither_params=&pl_dither_default_params;params.skip_caching_single_frame=true;
    params.cb1_stable_pq=false;
    if(!checked_render(s,&source,&target,&params)){dvbridge_sdr_d3d11_cancel(s);return false;}
    s->pending.target=dst;s->resolved=true;return true;
}
const struct dvbridge_sdr_d3d11_receipt *dvbridge_sdr_d3d11_output(const struct dvbridge_sdr_d3d11 *s)
{return s && s->resolved && !s->failed?&s->pending:NULL;}
bool dvbridge_sdr_d3d11_commit(struct dvbridge_sdr_d3d11 *s,const struct dvbridge_identity *id,pl_tex target)
{
    if(!s || !s->resolved || s->failed || !id || target!=s->pending.target ||
       !dvbridge_identity_equal(id,&s->pending.identity))return false;
    dvbridge_sdr_d3d11_cancel(s);return true;
}
