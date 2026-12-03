/* SPDX-License-Identifier: GPL-3.0-only */
/* MiniWebEngine module: mwe_types
 * shared constants and the S / Len / St / N types.
 * Not a standalone translation unit: mwe.c includes the modules in dependency order (unity build). */
#include "../mwe.h"
#include "mwe_font.h"
/* ---- memory (v0.12): the engine has no big static buffers; the host lends memory through mwe_set_alloc() ---- */
static void*(*mem_a)(unsigned long);static void(*mem_f)(void*);
void mwe_set_alloc(void*(*alloc)(unsigned long),void(*release)(void*)){mem_a=alloc;mem_f=release;}
static void*mem_get(unsigned long n){return mem_a?mem_a(n):0;}     /* zero-filled, or 0 */
static void mem_rel(void*p){if(p&&mem_f)mem_f(p);}
#define MI_ALLOC(n) mem_get((unsigned long)(n))
#define MI_FREE(p) mem_rel(p)
#include "mwe_img.h"
#ifdef MWE_NO_CJK
#undef MF_CJ_N
#define MF_CJ_N 0
#endif

typedef unsigned char u8;
typedef unsigned int u32;
#define AU (-32768)
#define MC 80000
#define MR 1024
#define IN (1<<20)

typedef struct{char*p;int n;}S;
typedef struct{int px,pc,k;}Len; /* px + pc% ; k: 0 length, 1 auto, 2 invalid, 3 plain number (px = value*1000) */
enum{D_NONE,D_BLOCK,D_INLINE,D_IB,D_X4,D_TABLE,D_ROW,D_CELL,D_LI,D_RG};
typedef struct{
 int disp,fx,gr,col,bg,fs,bold,it,ul,al,tt,ws,wb,ti,of,tov,ls,va,vaa,lh,lst,vis,op,bs,ov,fl,clr,pos,bsp,bcol,fdir,fwrap,jc,ai,as,fgrow,fshr,ord,hascont,gtn,gtauto,gtmin,gcs,zi,zset,stk,
     shx,shy,shb,shs,shc,gk,ga,gn,tsx,tsy,tsc;

 float ar;
 S crn[3],cin[3];int crv[3],civ[3],ncr,ncin,crset;   /* counter-reset / counter-set / counter-increment */
 S garea,gta[8];int gtan,gc0,gce,gr0,gre,grs;Len gar;   /* grid: area name, template areas, explicit column/row lines, spans, auto-row height */
 S bim;Len ibw,ibh,ibx,iby;int ibs,ibr;   /* background-image url(), size, position, repeat */
 Len tx,ty,m[4],p[4],w,h,mnw,mxw,mnh,mxh,top,rt,bot,lf,rad[4],fb,gx,gy,gt[12];
 int gtk[12],bw[4],bc[4],bst[4],gcol[6],gpos[6],gpx[6];
 S cont;
 S anm;int adur,adel,aiter,adir,afill;float aez[4];   /* animation (v0.14): name, ms, ms, iterations*1000 (-1 = infinite), direction, fill-mode (1 backwards, 2 forwards), timing function */
 float tm[6];int tmf,tpcx,tpcy,toset;Len tox,toy;   /* 2D transform (v0.14): matrix a b c d e f (tmf = a non-translate function is present), percent translate, transform-origin */
 int trn,trm[2],trd[2],trl[2];float trz[2][4];            /* transition (v0.14): entries, property masks, ms, delay ms, timing function */
}St;
typedef struct N N;
static N*focn;static int focpos,fanc=-1;   /* fanc: selection anchor in the focused field (-1 none) */   /* focused form control and caret (byte offset into its value) */
struct N{N*par,*kid,*last,*nx,*pv,*lel;S tag,txt,id,cls,sty,href,at;St*s;int det,gen,x0,y0,x1,y1;void*jw;};
static int imfor(N*n);
