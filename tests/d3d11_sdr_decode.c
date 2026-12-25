/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Actual software-decoder -> D3D11 GPU staged CB1 SDR -> readback smoke.
 * Inputs must be independently supplied lawful video fixtures. No window,
 * display mode, audio device, user configuration, or network access. */
#include "dvbridge_sdr_d3d11.h"
#include <libplacebo/d3d11.h>
#include <libplacebo/utils/libav.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavutil/opt.h>
#include "dvbridge_core.h"
#include "dvbridge_metadata_bounds.h"
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>

static AVFrame *decode_first(const char *filename, bool enhancement)
{
    AVFormatContext *f=NULL;AVCodecContext *c=NULL;AVBSFContext *bsf=NULL;
    AVPacket *pkt=av_packet_alloc(),*out=av_packet_alloc();
    AVFrame *frame=av_frame_alloc();const AVCodec *codec=NULL;int stream=-1;bool ok=false;
    if(!pkt||!out||!frame||avformat_open_input(&f,filename,NULL,NULL)<0 ||
       avformat_find_stream_info(f,NULL)<0)goto done;
    stream=av_find_best_stream(f,AVMEDIA_TYPE_VIDEO,-1,-1,&codec,0);
    if(stream<0 || !codec || !(c=avcodec_alloc_context3(codec)))goto done;
    const AVCodecParameters *par=f->streams[stream]->codecpar;
    if(enhancement){
        const AVBitStreamFilter *filter=av_bsf_get_by_name("dovi_split");
        if(!filter||av_bsf_alloc(filter,&bsf)<0||avcodec_parameters_copy(bsf->par_in,par)<0)goto done;
        bsf->time_base_in=f->streams[stream]->time_base;
        if(av_opt_set(bsf,"mode","el",AV_OPT_SEARCH_CHILDREN)<0 || av_bsf_init(bsf)<0)goto done;
        par=bsf->par_out;
    }
    if(avcodec_parameters_to_context(c,par)<0)goto done;
    c->thread_count=1;
    c->pkt_timebase=f->streams[stream]->time_base;
    if(avcodec_open2(c,codec,NULL)<0)goto done;
    while(av_read_frame(f,pkt)>=0){
        if(pkt->stream_index==stream){
            if(bsf && av_bsf_send_packet(bsf,pkt)<0)goto done;
            do {
                int r=bsf?av_bsf_receive_packet(bsf,out):0;
                if(r==AVERROR(EAGAIN)||r==AVERROR_EOF)break;
                if(r<0)goto done;
                r=avcodec_send_packet(c,bsf?out:pkt);
                av_packet_unref(out);
                if(r<0)goto done;
                r=avcodec_receive_frame(c,frame);
                if(r==0){ok=true;goto done;}
                if(r!=AVERROR(EAGAIN) && r!=AVERROR_EOF)goto done;
            }while(bsf);
        }
        av_packet_unref(pkt);
    }
    if(bsf && av_bsf_send_packet(bsf,NULL)>=0){
        while(av_bsf_receive_packet(bsf,out)==0){
            int r=avcodec_send_packet(c,out);
            av_packet_unref(out);
            if(r<0)goto done;
            if(avcodec_receive_frame(c,frame)==0){ok=true;goto done;}
        }
    }
    if(avcodec_send_packet(c,NULL)>=0 && avcodec_receive_frame(c,frame)==0)ok=true;
done:
    av_packet_free(&out);av_packet_free(&pkt);av_bsf_free(&bsf);
    avcodec_free_context(&c);avformat_close_input(&f);
    if(!ok)av_frame_free(&frame);
    return frame;
}

#include <math.h>
#include <string.h>
#include "d3d11_active_area.h"

#define CHECK(c) do { if(!(c)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#c);goto done;} } while(0)
int main(int argc,char **argv)
{
    bool want_el=false,area=false;
    for(int i=2;i<argc;i++){
        if(!strcmp(argv[i],"--el"))want_el=true;
        else if(!strcmp(argv[i],"--area"))area=true;
        else return 2;
    }
    if(argc<2){fprintf(stderr,"Usage: d3d11-sdr-decode fixture.mp4 [--el] [--area]\n");return 2;}
    AVFrame *av=decode_first(argv[1],false),*el=want_el?decode_first(argv[1],true):NULL;
    AVFrameSideData *sd=av?av_frame_get_side_data(av,AV_FRAME_DATA_DOVI_METADATA):NULL;
    if(!sd && el)sd=av_frame_get_side_data(el,AV_FRAME_DATA_DOVI_METADATA);
    pl_d3d11 dx=NULL;pl_tex uploaded[4]={0},el_uploaded[4]={0},out=NULL;
    struct pl_frame image={0},el_image={0};
    struct dvbridge_sdr_d3d11 *s=NULL;uint8_t *pixels=NULL;bool mapped=false,el_mapped=false;int ret=1;
    pl_log log=pl_log_create(PL_API_VER,pl_log_params(.log_cb=pl_log_simple,.log_priv=stderr,.log_level=PL_LOG_INFO));
    CHECK(av && sd && (!want_el || el));
    CHECK(dvbridge_metadata_bounds(sd->data,sd->size));
    const bool fel=!av_dovi_get_header((const AVDOVIMetadata*)sd->data)->disable_residual_flag &&
                   !dvbridge_dv_is_mel((const AVDOVIMetadata*)sd->data);
    printf("decoded %dx%d pixfmt=%s, original metadata bytes=%zu\n",av->width,av->height,av_get_pix_fmt_name(av->format),sd->size);
    dx=pl_d3d11_create(log,pl_d3d11_params(.allow_software=false));CHECK(dx&&!dx->software);
    CHECK(pl_map_avframe_ex(dx->gpu,&image,pl_avframe_params(.frame=av,.tex=uploaded)));
    mapped=true;
    struct pl_dovi_metadata paired_dovi;
    if(!image.repr.dovi){
        pl_map_avdovi_metadata(&image.color,&image.repr,&paired_dovi,(const AVDOVIMetadata*)sd->data);
    }
    CHECK(image.repr.dovi && image.repr.sys==PL_COLOR_SYSTEM_DOLBYVISION);
    if(el){
        CHECK(av->best_effort_timestamp!=AV_NOPTS_VALUE &&
              av->best_effort_timestamp==el->best_effort_timestamp);
        CHECK(pl_map_avframe_ex(dx->gpu,&el_image,pl_avframe_params(.frame=el,.tex=el_uploaded,.map_dovi=false)));
        el_mapped=true;
        printf("matched BL/EL PTS=%" PRId64 ", EL=%dx%d\n",av->best_effort_timestamp,el->width,el->height);
    }
    s=dvbridge_sdr_d3d11_create(dx->gpu);CHECK(s);
    const int w=av->width,h=av->height;
    const struct dvbridge_geometry g={.source_width=w,.source_height=h,.width=w,.height=h,.target_width=w,.target_height=h};
    const struct dvbridge_policy policy={.revision=1,.mode=DVBRIDGE_MODE_SDR,.sdr={.preset=DVBRIDGE_SDR_CUSTOM,
        .peak_nits=80,.gamma=2.2,.black_nits=0,.gamut=DVBRIDGE_GAMUT_BT709}};
    const struct dvbridge_identity id={1,1,1};
    CHECK(!dvbridge_sdr_d3d11_prepare(s,&policy,&id,&image,sd->data,1,0,0,g));
    if(fel)CHECK(!dvbridge_sdr_d3d11_prepare(s,&policy,&id,&image,sd->data,sd->size,0,0,g));
    image.enhancement_layer=el?&el_image:NULL;
    if(fel)CHECK(!dvbridge_sdr_d3d11_prepare(s,&policy,&id,&image,sd->data,sd->size,0,1,g));
    CHECK(dvbridge_sdr_d3d11_prepare(s,&policy,&id,&image,sd->data,sd->size,0,0,g));
    CHECK(!dvbridge_sdr_d3d11_prepare(s,&policy,&id,&image,sd->data,sd->size,0,0,g));
    pl_fmt fmt=pl_find_fmt(dx->gpu,PL_FMT_UNORM,4,8,8,PL_FMT_CAP_RENDERABLE);
    CHECK(fmt && fmt->texel_size==4);
    out=pl_tex_create(dx->gpu,pl_tex_params(.w=w,.h=h,.format=fmt,.renderable=true,.host_readable=true));CHECK(out);
    CHECK(dvbridge_sdr_d3d11_resolve(s,out,false,false,8));
    const struct dvbridge_sdr_d3d11_receipt *receipt=dvbridge_sdr_d3d11_output(s);
    CHECK(receipt && receipt->target==out && receipt->container.primaries==PL_COLOR_PRIM_BT_709 &&
          receipt->fel_reconstructed==fel && receipt->container.transfer==PL_COLOR_TRC_GAMMA22 && receipt->container.hdr.max_luma==80);
    pixels=malloc((size_t)w*h*4);CHECK(pixels);
    CHECK(pl_tex_download(dx->gpu,pl_tex_transfer_params(.tex=out,.ptr=pixels)));
    uint8_t lo=255,hi=0;uint64_t hash=UINT64_C(14695981039346656037);
    for(size_t i=0;i<(size_t)w*h*4;i++){
        hash=(hash^pixels[i])*UINT64_C(1099511628211);
        if(i%4!=3){if(pixels[i]<lo)lo=pixels[i];if(pixels[i]>hi)hi=pixels[i];}
    }
    printf("D3D11 SDR readback RGB range=%u..%u hash=%016" PRIx64 " FEL=%d\n",lo,hi,hash,receipt->fel_reconstructed);
    /* Do not fake presentation: offscreen GPU readback is not display commit. */
    CHECK(!dvbridge_sdr_d3d11_commit(s,&(struct dvbridge_identity){2,1,1},out));
    dvbridge_sdr_d3d11_cancel(s);CHECK(!dvbridge_sdr_d3d11_output(s));
    dvbridge_sdr_d3d11_reset(s);
    const struct dvbridge_identity next={2,1,1};
    CHECK(dvbridge_sdr_d3d11_prepare(s,&policy,&next,&image,sd->data,sd->size,0,0,g));
    CHECK(dvbridge_sdr_d3d11_resolve(s,out,false,false,8));
    CHECK(dvbridge_sdr_d3d11_output(s));dvbridge_sdr_d3d11_cancel(s);

    /* The Windows renderer still accepts only SDR BT.709 gamma 2.2, black 0.
     * Verify peak admission, actual target receipt and cancel for each value. */
    const double peaks[]={19,20,120,500,501};
    for(size_t i=0;i<sizeof(peaks)/sizeof(peaks[0]);i++){
        struct dvbridge_policy tuned=policy;
        tuned.revision=i+2;
        tuned.sdr.peak_nits=peaks[i];
        const struct dvbridge_identity trial={3,i+1,tuned.revision};
        bool supported=peaks[i]>=20 && peaks[i]<=500;
        CHECK(dvbridge_sdr_d3d11_prepare(s,&tuned,&trial,&image,sd->data,sd->size,0,0,g)==supported);
        if(supported){
            CHECK(dvbridge_sdr_d3d11_resolve(s,out,false,false,8));
            receipt=dvbridge_sdr_d3d11_output(s);
            CHECK(receipt && receipt->target==out && receipt->container.hdr.max_luma==peaks[i] &&
                  receipt->container.primaries==PL_COLOR_PRIM_BT_709 &&
                  receipt->container.transfer==PL_COLOR_TRC_GAMMA22 &&
                  receipt->fel_reconstructed==fel);
            CHECK(pl_tex_download(dx->gpu,pl_tex_transfer_params(.tex=out,.ptr=pixels)));
            printf("D3D11 SDR requested=%.0f accepted=%.0f nits\n",peaks[i],receipt->container.hdr.max_luma);
            dvbridge_sdr_d3d11_cancel(s);
        }
        CHECK(!dvbridge_sdr_d3d11_output(s));
    }
    // Offscreen 10-bit output proof, not a display acknowledgement.
    const struct dvbridge_policy hdr={.revision=20,.mode=DVBRIDGE_MODE_STANDARD};
    const struct dvbridge_identity hid={4,1,20};
    CHECK(dvbridge_d3d11_reference_hdr10_contract()==1);
    CHECK(dvbridge_sdr_d3d11_prepare(s,&hdr,&hid,&image,sd->data,sd->size,0,0,g));
    CHECK(!dvbridge_sdr_d3d11_resolve(s,out,false,false,8));
    pl_tex_destroy(dx->gpu,&out);
    pl_fmt pqfmt=pl_find_named_fmt(dx->gpu,"rgb10a2"); CHECK(pqfmt);
    out=pl_tex_create(dx->gpu,pl_tex_params(.w=w,.h=h,.format=pqfmt,.renderable=true,.host_readable=true));
    CHECK(out && !dvbridge_sdr_d3d11_resolve(s,out,false,true,10));
    CHECK(dvbridge_sdr_d3d11_resolve(s,out,false,false,10));
    receipt=dvbridge_sdr_d3d11_output(s);
    CHECK(receipt && receipt->fel_reconstructed==fel && receipt->container.transfer==PL_COLOR_TRC_PQ &&
          receipt->container.primaries==PL_COLOR_PRIM_BT_2020 && receipt->container.hdr.max_luma>=1 &&
          receipt->target==out && pl_tex_download(dx->gpu,pl_tex_transfer_params(.tex=out,.ptr=pixels)));
    const uint32_t *px=(const uint32_t*)pixels;
    unsigned min10=1023,max10=0; uint64_t qhash=UINT64_C(14695981039346656037);
    for(size_t i=0;i<(size_t)w*h;i++){uint32_t v=px[i]&0x3fffffffu;qhash=(qhash^v)*UINT64_C(1099511628211);
        for(int k=0;k<3;k++){unsigned c=v>>(k*10)&1023;if(c<min10)min10=c;if(c>max10)max10=c;}}
    // A known solid black test image is legitimately constant in both outputs.
    CHECK((max10>min10 || (hi==0 && max10==0)) && dvbridge_sdr_d3d11_commit(s,&hid,out));
    printf("PQ packed reference min=%u max=%u hash=%016llx\n",min10,max10,(unsigned long long)qhash);
    if (area) {
        // Odd-sized swapchains, pillarbox and letterbox. Last case is the
        // display ratio of an anamorphic scope picture supplied by the host.
        double dar=(double)w/h;
        for(int pq=0;pq<=1;pq++){
            CHECK(rgb_layout_trial(dx->gpu,s,&image,sd,fel,pq,321,149,dar));
            CHECK(rgb_layout_trial(dx->gpu,s,&image,sd,fel,pq,321,241,dar));
            CHECK(rgb_layout_trial(dx->gpu,s,&image,sd,fel,pq,319,211,2.39));
        }
    }
    ret=0;
    puts("PASS: D3D11 staged SDR, actual decoded metadata, peak bounds/output readback, cancel/reset identity");
done:
    free(pixels);dvbridge_sdr_d3d11_destroy(s);
    if(dx){if(mapped)pl_unmap_avframe(dx->gpu,&image);
        if(el_mapped)pl_unmap_avframe(dx->gpu,&el_image);
        for(int n=0;n<4;n++){pl_tex_destroy(dx->gpu,&uploaded[n]);pl_tex_destroy(dx->gpu,&el_uploaded[n]);}
        pl_tex_destroy(dx->gpu,&out);pl_d3d11_destroy(&dx);}
    pl_log_destroy(&log);av_frame_free(&el);av_frame_free(&av);return ret;
}
