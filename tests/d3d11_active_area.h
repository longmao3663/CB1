/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DVBRIDGE_D3D11_AREA_TEST
#define DVBRIDGE_D3D11_AREA_TEST
/* In-process pixel oracle. Only run with a generated non-black test pattern.
 * Alter L5 in a private copy of decoded RPU metadata; never alter BL, EL,
 * timestamps, or the player's saved state. No window or physical Present. */
static unsigned rgb_code(uint32_t p, int c, bool pq) {
    return (p >> (c * (pq ? 10 : 8))) & (pq ? 1023 : 255);
}
static bool rgb_layout_trial(pl_gpu gpu, struct dvbridge_sdr_d3d11 *s,
                             const struct pl_frame *image, const AVFrameSideData *sd,
                             bool fel, bool pq, int tw, int th, double aspect)
{
    bool ok=false;
    struct dvbridge_policy policy={.revision=44,.mode=pq?DVBRIDGE_MODE_STANDARD:DVBRIDGE_MODE_SDR};
    if (!pq) { policy.sdr.preset=DVBRIDGE_SDR_CUSTOM; policy.sdr.peak_nits=80;
        policy.sdr.gamma=2.2; policy.sdr.gamut=DVBRIDGE_GAMUT_BT709; }
    const AVDOVIMetadata *orig=(const AVDOVIMetadata*)sd->data;
    int sw=image->crop.x1, sh=image->crop.y1;
    int w=tw,h=(int)(tw/aspect+.5);
    if(h>th){h=th;w=(int)(th*aspect+.5);}
    int x=(tw-w)/2,y=(th-h)/2;
    struct dvbridge_geometry g={.source_width=sw,.source_height=sh,.x=x,.y=y,.width=w,.height=h,.target_width=tw,.target_height=th};
    size_t bytes=orig->ext_block_offset+(size_t)orig->ext_block_size*(orig->num_ext_blocks+2);
    if (bytes<sd->size) bytes=sd->size;
    AVDOVIMetadata *m=malloc(bytes);
    pl_fmt fmt=pq?pl_find_named_fmt(gpu,"rgb10a2"):pl_find_fmt(gpu,PL_FMT_UNORM,4,8,8,PL_FMT_CAP_RENDERABLE);
    pl_tex dst=NULL;
    const size_t count=(size_t)tw*th;
    uint32_t *a=calloc(count,sizeof(*a)),*b=calloc(count,sizeof(*b));
#define ASSERT_AREA(v) do { if (!(v)){fprintf(stderr,"area FAIL line %d: %s\n",__LINE__,#v); goto end;} }while(0)
    ASSERT_AREA(m && a && b && fmt && fmt->texel_size==4 && orig->ext_block_size>=sizeof(AVDOVIDmData));
    memcpy(m,orig,sd->size);
    /* Remove previous L5 blocks while preserving L1/L6 etc. */
    m->num_ext_blocks=0;
    for(int i=0;i<orig->num_ext_blocks;i++) if(av_dovi_get_ext(orig,i)->level!=5){
        memcpy(av_dovi_get_ext(m,m->num_ext_blocks++),av_dovi_get_ext(orig,i),orig->ext_block_size);}
    ASSERT_AREA(m->num_ext_blocks+2<=AV_DOVI_MAX_EXT_BLOCKS);
    const unsigned l=sw/7,r=sw/10,t=sh/8,bot=sh/5;
    AVDOVIDmData *e=av_dovi_get_ext(m,m->num_ext_blocks);
    *e=(AVDOVIDmData){.level=5,.l5={.left_offset=l,.right_offset=r,.top_offset=t,.bottom_offset=bot}};
    dst=pl_tex_create(gpu,pl_tex_params(.w=tw,.h=th,.format=fmt,.renderable=true,.host_readable=true,.blit_dst=true));
    ASSERT_AREA(dst && dvbridge_d3d11_active_area_contract()==1);
    for(int step=0;step<5;step++){
        /* absent, L5 off, L5 on, restored off, zero-valued L5 */
        if(step==1) m->num_ext_blocks++;
        if(step==4) *e=(AVDOVIDmData){.level=5};
        g.ignore_l5=step==1 || step==3;
        const struct dvbridge_identity id={20+step,1,44};
        ASSERT_AREA(dvbridge_sdr_d3d11_prepare(s,&policy,&id,image,m,bytes,0,0,g));
        pl_tex_clear(gpu,dst,(float[4]){.9,.8,.7,1}); /* prove every display bar is cleared every frame */
        ASSERT_AREA(dvbridge_sdr_d3d11_resolve(s,dst,false,false,pq?10:8));
        const struct dvbridge_sdr_d3d11_receipt *receipt=dvbridge_sdr_d3d11_output(s);
        ASSERT_AREA(receipt && receipt->target==dst && receipt->fel_reconstructed==fel &&
            receipt->l5_present==(step!=0) && receipt->l5_applied==(step==2) &&
            receipt->video_rect[0]==x && receipt->video_rect[1]==y &&
            receipt->video_rect[2]==x+w && receipt->video_rect[3]==y+h &&
            receipt->surface[0]==tw && receipt->surface[1]==th &&
            receipt->container.transfer==(pq?PL_COLOR_TRC_PQ:PL_COLOR_TRC_GAMMA22));
        const unsigned expected[4]={l,r,t,bot};
        for(int c=0;c<4;c++) ASSERT_AREA(receipt->l5_margins[c]==((step>0&&step<4)?expected[c]:0));
        ASSERT_AREA(pl_tex_download(gpu,pl_tex_transfer_params(.tex=dst,.ptr=b)));
        int edged[4]={0},center=0,outer=0;
        const int x0=x+(int)lround((double)l*w/sw),x1=x+(int)lround((double)(sw-r)*w/sw);
        const int y0=y+(int)lround((double)t*h/sh),y1=y+(int)lround((double)(sh-bot)*h/sh);
        for(int j=0;j<th;j++)for(int i=0;i<tw;i++){
            size_t pos=(size_t)j*tw+i;
            bool border=i<x || i>=x+w || j<y || j>=y+h;
            int edge=i<x0?0:i>=x1?1:j<y0?2:j>=y1?3:-1;
            int maxval=0, maxdiff=0;
            for(int c=0;c<3;c++){
                int cv=(int)rgb_code(b[pos],c,pq), av=(int)rgb_code(a[pos],c,pq);
                if(cv>maxval)maxval=cv;
                if(abs(cv-av)>maxdiff)maxdiff=abs(cv-av);
            }
            if(border){ASSERT_AREA(maxval==0);outer++;continue;}
            if(step==2 && edge>=0){if(maxval>1) fprintf(stderr,"masked edge pos=%d,%d value=%d edge=%d act=%d,%d,%d,%d\n",i,j,maxval,edge,x0,y0,x1,y1); ASSERT_AREA(maxval<=1); if(maxdiff>4)edged[edge]++;}
            else if(step){if(maxdiff>2) fprintf(stderr,"unchanged pos=%d,%d step=%d diff=%d base=%08x current=%08x active=%d,%d,%d,%d\n",i,j,step,maxdiff,a[pos],b[pos],x0,y0,x1,y1); ASSERT_AREA(maxdiff<=2);}
            if(edge<0 && maxval>4)center++;
        }
        ASSERT_AREA(outer>0 && center>0);
        if(step==2){
            for(int k=0;k<4;k++) ASSERT_AREA(edged[k]>0);
            printf("RGB %s FEL=%d src=%dx%d rect=%d,%d,%d,%d surface=%dx%d L5=%u,%u,%u,%u black_border=%d illuminated_center=%d edge_AB=%d,%d,%d,%d\n",
                    pq?"PQ10":"SDR8",fel,sw,sh,x,y,x+w,y+h,tw,th,l,r,t,bot,outer,center,edged[0],edged[1],edged[2],edged[3]);
        }
        if(!step)memcpy(a,b,count*sizeof(*a));
        dvbridge_sdr_d3d11_cancel(s);
    }
    const struct dvbridge_identity bad={40,1,44};
    e->l5.left_offset=sw;
    for(int ignore=0;ignore<=1;ignore++){g.ignore_l5=ignore;
        ASSERT_AREA(!dvbridge_sdr_d3d11_prepare(s,&policy,&bad,image,m,bytes,0,0,g));}
    e->l5.left_offset=0; *av_dovi_get_ext(m,m->num_ext_blocks++)=*e;
    ASSERT_AREA(!dvbridge_sdr_d3d11_prepare(s,&policy,&bad,image,m,bytes,0,0,g));
    m->num_ext_blocks--; g.x=tw;
    ASSERT_AREA(!dvbridge_sdr_d3d11_prepare(s,&policy,&bad,image,m,bytes,0,0,g));
    ok=true;
end:
    dvbridge_sdr_d3d11_cancel(s); pl_tex_destroy(gpu,&dst); free(m);free(a);free(b);
    return ok;
#undef ASSERT_AREA
}
#endif
