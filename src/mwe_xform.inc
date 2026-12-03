/* SPDX-License-Identifier: GPL-3.0-only */
/* MiniWebEngine module: mwe_xform (new in v0.14)
 * 2D matrix transforms (rotate, scale, skew, matrix, and translate mixed with them; transform-origin).
 * Layout puts all paint commands of a transformed element in a group (Cmd.tg). Painting a group renders it twice into offscreen buffers (on
 * white and on black, which gives colour and alpha of any content) and resamples the result bilinearly through the inverse matrix, so edges are
 * smooth and text is rotated as pixels. Hit tests map the point back through the inverse matrices.
 * Limits: absolutely positioned descendants are laid out later and do not move with their transformed ancestor; z-index inside a transformed
 * element is flattened (the group is painted where its first command sorts); a group needs offscreen memory for the part that is visible
 * (at most 1.5 million pixels, twice), else it is drawn untransformed; text selection and form caret hit tests ignore transforms.
 * Not a standalone translation unit: mwe.c includes the modules in dependency order (unity build). */
typedef struct{float a,b,c,d,e,f,ox,oy;int par,done;}Tf;
static Tf tfs[64];static int ntf;
static int ci(float f){if(!(f>-1e8f))return-100000000;if(f>1e8f)return 100000000;return(int)f;}   /* float -> int without undefined behaviour */
static void paint_cmds(int gid,int x,int y,int w,int h);   /* mwe_api.inc */

static void tf_add(St*s,int c0,int x0,int top,int tw,int th){
 int i,id;Tf*t;
 if(ntf>=64)return;
 t=&tfs[ntf];id=++ntf;
 t->a=s->tm[0];t->b=s->tm[1];t->c=s->tm[2];t->d=s->tm[3];
 t->e=s->tm[4]+(float)s->tpcx*tw/100.0f;t->f=s->tm[5]+(float)s->tpcy*th/100.0f;
 t->ox=(float)(x0+rl(s->tox,tw));t->oy=(float)(top+rl(s->toy,th));
 t->par=0;t->done=0;
 for(i=c0;i<nc;i++){
  int g=cm[i].tg;
  if(!g){cm[i].tg=id;continue;}
  while(tfs[g-1].par)g=tfs[g-1].par;
  if(g!=id)tfs[g-1].par=id;}}
static int tf_in(int g,int root){   /* group g is root or lies inside it */
 int n=0;
 while(g&&n++<64){if(g==root)return 1;g=tfs[g-1].par;}
 return 0;}
static void tf_fwd(const Tf*t,float x,float y,float*ox,float*oy){
 float u=x-t->ox,v=y-t->oy;
 *ox=t->ox+t->a*u+t->c*v+t->e;*oy=t->oy+t->b*u+t->d*v+t->f;}
static int tf_inv(const Tf*t,float x,float y,float*ox,float*oy){
 float det=t->a*t->d-t->b*t->c,u=x-t->ox-t->e,v=y-t->oy-t->f;
 if(!(det>1e-6f||det<-1e-6f))return 0;
 *ox=t->ox+(t->d*u-t->c*v)/det;*oy=t->oy+(t->a*v-t->b*u)/det;return 1;}
/* a point on screen -> the coordinates the group's commands were laid out in */
static int cmd_hit(const Cmd*k,int x,int y){
 if(k->tg){
  int chain[8],n=0,g=k->tg,i;float fx=x+0.5f,fy=y+0.5f;
  while(g&&n<8){chain[n++]=g;g=tfs[g-1].par;}
  for(i=n-1;i>=0;i--){float nx,ny;if(!tf_inv(&tfs[chain[i]-1],fx,fy,&nx,&ny))return 0;fx=nx;fy=ny;}
  x=ci(fx<0?fx-1:fx);y=ci(fy<0?fy-1:fy);}
 return x>=k->x&&x<k->x+k->w&&y>=k->y&&y<k->y+k->h;}

static int tf_depth;   /* nested groups each hold two offscreen buffers: beyond three levels they are drawn untransformed */
static void paint_group(int gid,int x,int y,int w,int h){
 Tf*t=&tfs[gid-1];
 int i,sx0=1<<30,sy0=1<<30,sx1=-(1<<30),sy1=-(1<<30),gx0,gy0,gx1,gy1,gw,gh,pass;
 unsigned*bw,*bb;
 /* saved paint target */
 unsigned*spb=pb;int spst=pst,spx=px0,spy=py0,swx0=wx0,swy0=wy0,swx1=wx1,swy1=wy1,skx0=kx0,sky0=ky0,skx1=kx1,sky1=ky1,sgop=gop;
 float cx[4],cy[4],fx0=1e30f,fy0=1e30f,fx1=-1e30f,fy1=-1e30f,det=t->a*t->d-t->b*t->c;
 if(!(det>1e-6f||det<-1e-6f)||det>1e18f||det<-1e18f)return;   /* scale(0), NaN, overflow: nothing sensible to draw */
 for(i=0;i<nc;i++){
  const Cmd*k=&cm[i];int m;
  if(!k->tg||!tf_in(k->tg,gid)||k->k==3)continue;
  m=k->ex+8;
  if(k->x-m<sx0)sx0=k->x-m;
  if(k->y-m<sy0)sy0=k->y-m;
  if(k->x+k->w+m>sx1)sx1=k->x+k->w+m;
  if(k->y+k->h+m>sy1)sy1=k->y+k->h+m;}
 if(sx0>=sx1||sy0>=sy1)return;
 /* the part of the source that can reach the window: inverse-map its corners */
 {float px[4]={(float)x,(float)(x+w),(float)x,(float)(x+w)},py[4]={(float)y,(float)y,(float)(y+h),(float)(y+h)};
  for(i=0;i<4;i++){tf_inv(t,px[i],py[i],&cx[i],&cy[i]);if(cx[i]<fx0)fx0=cx[i];if(cx[i]>fx1)fx1=cx[i];if(cy[i]<fy0)fy0=cy[i];if(cy[i]>fy1)fy1=cy[i];}}
 gx0=ci(fx0)-2;gy0=ci(fy0)-2;gx1=ci(fx1)+3;gy1=ci(fy1)+3;
 if(gx0<sx0)gx0=sx0;
 if(gy0<sy0)gy0=sy0;
 if(gx1>sx1)gx1=sx1;
 if(gy1>sy1)gy1=sy1;
 gw=gx1-gx0;gh=gy1-gy0;
 if(gw<=0||gh<=0)return;                                /* nothing of it is in the window */
 bw=bb=0;
 if(tf_depth>=3){paint_cmds(gid,x,y,w,h);return;}
 if((long long)gw*gh<=1500000){bw=(unsigned*)mem_get((unsigned long)gw*(unsigned long)gh*4UL);bb=(unsigned*)mem_get((unsigned long)gw*(unsigned long)gh*4UL);}
 if(!bw||!bb){mem_rel(bw);mem_rel(bb);paint_cmds(gid,x,y,w,h);return;}   /* no memory / too big: draw it untransformed */
 for(pass=0;pass<2;pass++){
  unsigned*bf=pass?bb:bw;int q;
  for(q=0;q<gw*gh;q++)bf[q]=pass?0u:0xFFFFFFu;
  for(q=0;q<ntf;q++)if(q+1!=gid&&tf_in(q+1,gid))tfs[q].done=0;
  tgt(bf,gw,gx0,gy0,gw,gh);
  tf_depth++;paint_cmds(gid,gx0,gy0,gw,gh);tf_depth--;}
 pb=spb;pst=spst;px0=spx;py0=spy;wx0=swx0;wy0=swy0;wx1=swx1;wy1=swy1;kx0=skx0;ky0=sky0;kx1=skx1;ky1=sky1;gop=sgop;
 /* destination box of the source rectangle, clipped to the window */
 {float qx[4]={(float)gx0,(float)gx1,(float)gx0,(float)gx1},qy[4]={(float)gy0,(float)gy0,(float)gy1,(float)gy1};
  int dx0,dy0,dx1,dy1,X,Y;
  fx0=fy0=1e30f;fx1=fy1=-1e30f;
  for(i=0;i<4;i++){float ox,oy;tf_fwd(t,qx[i],qy[i],&ox,&oy);if(ox<fx0)fx0=ox;if(ox>fx1)fx1=ox;if(oy<fy0)fy0=oy;if(oy>fy1)fy1=oy;}
  dx0=ci(fx0)-1;dy0=ci(fy0)-1;dx1=ci(fx1)+2;dy1=ci(fy1)+2;
  if(dx0<wx0)dx0=wx0;
  if(dy0<wy0)dy0=wy0;
  if(dx1>wx1)dx1=wx1;
  if(dy1>wy1)dy1=wy1;
  for(Y=dy0;Y<dy1;Y++)for(X=dx0;X<dx1;X++){
   float u,v,fu,fv,ca[3]={0,0,0},aa=0;int i0,j0,tx,ty;
   if(!tf_inv(t,X+0.5f,Y+0.5f,&u,&v))continue;
   u-=gx0+0.5f;v-=gy0+0.5f;
   i0=ci(u);if(u<(float)i0)i0--;j0=ci(v);if(v<(float)j0)j0--;
   fu=u-(float)i0;fv=v-(float)j0;
   for(ty=0;ty<2;ty++)for(tx=0;tx<2;tx++){
    int ii=i0+tx,jj=j0+ty;float wgt=(tx?fu:1-fu)*(ty?fv:1-fv);
    unsigned pw,pk;int al;
    if(ii<0||jj<0||ii>=gw||jj>=gh||wgt<=0)continue;     /* outside the source: transparent */
    pw=bw[jj*gw+ii];pk=bb[jj*gw+ii];
    al=255-(int)((((pw>>16&255)-(pk>>16&255))+((pw>>8&255)-(pk>>8&255))+((pw&255)-(pk&255)))/3);
    if(al<0)al=0;
    if(al>255)al=255;
    ca[0]+=wgt*(float)(pk>>16&255);ca[1]+=wgt*(float)(pk>>8&255);ca[2]+=wgt*(float)(pk&255);aa+=wgt*(float)al;}
   if(aa<=0.5f)continue;
   {unsigned*d=&pb[(Y-py0)*pst+(X-px0)],o=*d;float inv=1-aa/255.0f;int r,g,b;
    r=(int)(ca[0]+(float)(o>>16&255)*inv+0.5f);g=(int)(ca[1]+(float)(o>>8&255)*inv+0.5f);b=(int)(ca[2]+(float)(o&255)*inv+0.5f);
    if(r>255)r=255;
    if(g>255)g=255;
    if(b>255)b=255;
    *d=(unsigned)((r<<16)|(g<<8)|b);}}}
 mem_rel(bw);mem_rel(bb);}
