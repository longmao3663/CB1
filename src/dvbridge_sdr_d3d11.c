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
unsigned dvbridge_d3d11_active_area_contract(void) { return 1; }

/* Round source edge positions once, not the two widths independently.
 * Coordinates describe edges, not pixel indices. Use 64-bit arithmetic. */
static int mapped_edge(int edge, int source, int target)
{
    return ((int64_t)edge * target + source / 2) / source;
}

static bool reference_layout(struct dvbridge_sdr_d3d11_receipt *r,
                            struct area_mask *mask, const AVDOVIMetadata *m,
                            struct dvbridge_geometry g)
{
    int tw, th, sw=g.source_width, sh=g.source_height;
    float crop[4];
    if (g.target_width<=0 || g.target_height<=0 || !dvbridge_geometry_raster(g,&tw,&th) ||
        !dvbridge_geometry_source(g,crop) || crop[0]!=0 || crop[1]!=0 ||
        crop[2]!=sw || crop[3]!=sh || g.x<0 || g.y<0 || g.width<=0 || g.height<=0 ||
        g.x>tw-g.width || g.y>th-g.height ||
        g.placement[0] || g.placement[1] || g.placement[2] || g.placement[3] ||
        g.linear_zoom || g.full_source_zoom) return false;
    /* mpv determines the presentation aspect including SAR. Never infer it
     * from coded BL size here, or recalculate a different rectangle. */
    r->surface[0]=tw; r->surface[1]=th;
    r->video_rect[0]=g.x; r->video_rect[1]=g.y;
    r->video_rect[2]=g.x+g.width; r->video_rect[3]=g.y+g.height;
    for (int i=0;i<m->num_ext_blocks;i++) {
        const AVDOVIDmData *e=av_dovi_get_ext(m,i);
        if (e->level!=5) continue;
        if (r->l5_present) return false;  /* ambiguous source metadata */
        r->l5_present=true;
        unsigned *a=r->l5_margins;
        a[0]=e->l5.left_offset; a[1]=e->l5.right_offset;
        a[2]=e->l5.top_offset; a[3]=e->l5.bottom_offset;
        if (a[0]>=(unsigned)sw || a[1]>=(unsigned)sw-a[0] ||
            a[2]>=(unsigned)sh || a[3]>=(unsigned)sh-a[2]) return false;
        if (g.ignore_l5) continue;
        int x0=mapped_edge(a[0],sw,g.width), x1=mapped_edge(sw-a[1],sw,g.width);
        int y0=mapped_edge(a[2],sh,g.height), y1=mapped_edge(sh-a[3],sh,g.height);
        if (x0>=x1 || y0>=y1) return false;
        mask->rect[0]=x0; mask->rect[1]=y0; mask->rect[2]=x1; mask->rect[3]=y1;
        r->l5_applied=x0>0 || y0>0 || x1<g.width || y1<g.height;
    }
    return true;
}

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
    const int sw=geometry.source_width, sh=geometry.source_height;
    const int w=geometry.width, h=geometry.height;
    /* Retain the identical FP32 render graph in both modes. Changing hook
     * presence can change the renderer's filter/pass fusion, invalidating a
     * same-picture A/B even in the area common to both masks. */
    struct area_mask mask={.rect={0,0,w,h}};
    struct dvbridge_sdr_d3d11_receipt pending={.identity=*id,.container=container};
    const AVDOVIMetadata *m=metadata;
    if (!reference_layout(&pending,&mask,m,geometry) || !frame_valid(source,sw,sh) ||
        source->repr.sys!=PL_COLOR_SYSTEM_DOLBYVISION ||
        source->color.transfer!=PL_COLOR_TRC_PQ || !source->repr.dovi) return false;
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
    const struct pl_hook hook={.stages=PL_HOOK_OUTPUT,.input=PL_HOOK_SIG_COLOR,
        .priv=&mask,.hook=mask_l5,.signature=0x445642524c350001ULL};
    const struct pl_hook *hooks[]={&hook};
    struct pl_render_params params=pl_render_default_params;
    params.cb1_fast_chroma=true;params.cb1_fel_filter=0;params.min_fbo_precision=32;
    params.peak_detect_params=NULL;params.dither_params=NULL;params.frame_mixer=NULL;
    params.skip_caching_single_frame=true;params.border=PL_CLEAR_SKIP;
    params.hooks=hooks; params.num_hooks=1;
    pl_renderer_reset_errors(s->renderer,NULL);
    if(!checked_render(s,&image,&target,&params) || !mask.called || mask.failed)return false;
    pending.fel_reconstructed=fel; s->pending=pending;
    s->reconstructed=mapped.color;s->ready=true;return true;
}

bool dvbridge_sdr_d3d11_resolve(struct dvbridge_sdr_d3d11 *s,pl_tex dst,bool flipped,bool limited,unsigned bits)
{
    if(!s || s->failed || !s->ready || s->resolved || !dst || dst==s->intermediate ||
       bits<8 || bits>16 || !dst->params.renderable || !dst->params.format ||
       dst->params.format->num_components<3 || dst->params.w!=s->pending.surface[0] ||
       dst->params.h!=s->pending.surface[1])return false;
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
    /* The FP32 stage is picture-sized. Map it 1:1 into the exact display
     * rectangle and clear any unused surface to opaque encoded black via
     * libplacebo (including limited-range SDR). Never scale authored L5
     * black bars or use a BL-only shortcut to create display letterboxes. */
    const int *rect=s->pending.video_rect;
    target.crop=(pl_rect2df){rect[0],rect[1],rect[2],rect[3]};
    target.color=s->pending.container;target.repr.levels=limited?PL_COLOR_LEVELS_LIMITED:PL_COLOR_LEVELS_FULL;
    target.repr.bits.sample_depth=target.repr.bits.color_depth=bits;
    struct pl_render_params params=pl_render_default_params;
    params.min_fbo_precision=32;params.peak_detect_params=NULL;params.frame_mixer=NULL;
    params.dither_params=&pl_dither_default_params;params.skip_caching_single_frame=true;
    params.cb1_stable_pq=false; params.border=PL_CLEAR_COLOR;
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
