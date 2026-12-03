/* SPDX-License-Identifier: GPL-3.0-only */
/* MiniWebEngine module: mwe_anim (new in v0.14)
 * CSS @keyframes + animation-*, and transition-*. Style is recomputed from scratch on every layout (restyle), so an animation is an overlay:
 * after the normal cascade of a node, styleone() calls animapply() / transapply(), which write the interpolated values into its St. The host
 * drives time with mwe_anim_tick(now): it records start times, and tells the host to lay out again while something runs.
 * Animated/transitioned properties: opacity, color, background-color, transform (translate), width, height (transitions); in @keyframes also
 * any property whose value is numbers with matching units (margins, padding, left/top, font-size, border-radius, ...) and colors.
 * Not done: animation-play-state, several comma separated animations/more than two transitions, steps() (treated as linear), implicit keyframes for
 * properties other than opacity/color/background-color/width/height/transform, transitions of anything else, transitionend/animationend events.
 * Not a standalone translation unit: mwe.c includes the modules in dependency order (unity build). */

#define AN_NA 0x7fffffff
typedef struct{S name;int n;float pct[10];S d[10];}Kf;
typedef struct{N*n;long long t0;int live;S nm;}Av;                 /* a node with an animation: start time (-1 = not started yet) */
typedef struct{N*n;int tv[7];}Pv;                                  /* last target values of a node that has transitions */
typedef struct{N*n;int prop,from,to,live,dur,del;long long t0;float z[4];}Tr;
static Kf kfs[24];static int nkf;
static Av avs[64];static int nav_;
static Pv pvs[96];static int npv;
static Tr trs[64];static int ntr;
static long long an_now;
static int an_live;                                                /* something is running: the next tick asks for a new layout */
static void an_reset(void){nkf=nav_=npv=ntr=0;an_now=0;an_live=0;}

/* ---- small helpers ---- */
static int nump(const char*p,int n,float*o){   /* [+-]digits[.digits]: chars used, 0 if no number here */
 int i=0,neg=0,dg=0;float v=0,f=0.1f;
 if(i<n&&(p[i]=='-'||p[i]=='+')){neg=p[i]=='-';i++;}
 while(i<n&&p[i]>='0'&&p[i]<='9'){v=v*10+(p[i]-'0');i++;dg++;}
 if(i<n&&p[i]=='.'){i++;while(i<n&&p[i]>='0'&&p[i]<='9'){v+=(p[i]-'0')*f;f/=10;i++;dg++;}}
 if(!dg)return 0;
 *o=neg?-v:v;return i;}
static int tparse(S t,int*ms){   /* "2s", "300ms", ".5s" */
 float x;int k=nump(t.p,t.n,&x);
 if(!k)return 0;
 if(k+1==t.n&&lc(t.p[k])=='s'){*ms=(int)(x*1000+(x<0?-0.5f:0.5f));return 1;}
 if(k+2==t.n&&lc(t.p[k])=='m'&&lc(t.p[k+1])=='s'){*ms=(int)(x+(x<0?-0.5f:0.5f));return 1;}
 return 0;}
static int tfparse(S t,float*z){   /* timing function -> cubic bezier control points */
 static const float T[5][4]={{.25f,.1f,.25f,1},{0,0,1,1},{.42f,0,1,1},{0,0,.58f,1},{.42f,0,.58f,1}};
 static const char*N5[]={"ease","linear","ease-in","ease-out","ease-in-out"};
 int i;
 for(i=0;i<5;i++)if(seq(t,N5[i])){int k;for(k=0;k<4;k++)z[k]=T[i][k];return 1;}
 if(seq(t,"step-start")||seq(t,"step-end")||starts(t,"steps(")){z[0]=0;z[1]=0;z[2]=1;z[3]=1;return 1;}   /* approximated as linear */
 if(starts(t,"cubic-bezier(")){
  int p=13,k;float o[4];
  for(k=0;k<4;k++){int u;while(p<t.n&&isws(t.p[p]))p++;u=nump(t.p+p,t.n-p,&o[k]);if(!u)return 0;p+=u;while(p<t.n&&(isws(t.p[p])||t.p[p]==','))p++;}
  for(k=0;k<4;k++)z[k]=o[k];
  return 1;}
 return 0;}
static float bez(const float*z,float x){   /* progress after the timing function */
 float lo=0,hi=1,t=x;int i;
 if(x<=0)return 0;
 if(x>=1)return 1;
 for(i=0;i<22;i++){
  float u=1-t,cx=3*u*u*t*z[0]+3*u*t*t*z[2]+t*t*t;
  if(cx<x)lo=t;else hi=t;
  t=(lo+hi)*0.5f;}
 {float u=1-t;return 3*u*u*t*z[1]+3*u*t*t*z[3]+t*t*t;}}
static void cdec(int c,int*r,int*g,int*b,int*a){
 if(c<0){*r=*g=*b=*a=0;return;}
 *r=c>>16&255;*g=c>>8&255;*b=c&255;*a=(c>>24)?(127-(c>>24))*2:255;}
static int cmix(int c0,int c1,float t){   /* premultiplied interpolation, like CSS */
 int r0,g0,b0,a0,r1,g1,b1,a1;float a;
 cdec(c0,&r0,&g0,&b0,&a0);cdec(c1,&r1,&g1,&b1,&a1);
 a=a0+(a1-a0)*t;
 if(a<0.5f)return-1;
 {float pr=r0*a0+(r1*a1-r0*a0)*t,pg=g0*a0+(g1*a1-g0*a0)*t,pb=b0*a0+(b1*a1-b0*a0)*t;
  return mkc((int)(pr/a+0.5f),(int)(pg/a+0.5f),(int)(pb/a+0.5f),(int)(a+0.5f));}}
static void fmtnum(char*o,int*w,float v){
 long q=(long)(v*1000+(v<0?-0.5f:0.5f));
 long ip,fr;
 if(q<0){o[(*w)++]='-';q=-q;}
 ip=q/1000;fr=q%1000;
 {char tmp[12];int n=0;if(!ip)tmp[n++]='0';while(ip){tmp[n++]=(char)('0'+ip%10);ip/=10;}while(n)o[(*w)++]=tmp[--n];}
 if(fr){int d3=(int)(fr%10),d2=(int)(fr/10%10),d1=(int)(fr/100);o[(*w)++]='.';o[(*w)++]=(char)('0'+d1);if(d2||d3)o[(*w)++]=(char)('0'+d2);if(d3)o[(*w)++]=(char)('0'+d3);}}
/* value normalisation for interpolation: no blanks after commas; translateX(v)/translateY(v)/translate(v) -> translate(x,y) */
static int vnorm(S v,char*o,int cap){
 int i=0,w=0;
 while(i<v.n&&w<cap-24){
  if(v.p[i]==','){o[w++]=',';i++;while(i<v.n&&isws(v.p[i]))i++;continue;}
  if(starts((S){v.p+i,v.n-i},"translatex(")||starts((S){v.p+i,v.n-i},"translatey(")||starts((S){v.p+i,v.n-i},"translate(")){
   int ax=lc(v.p[i+9])=='x',ay=lc(v.p[i+9])=='y',a0,e,comma=-1,d=0;
   a0=i+(ax||ay?11:10);
   for(e=a0;e<v.n;e++){if(v.p[e]=='(')d++;else if(v.p[e]==')'){if(!d)break;d--;}else if(v.p[e]==','&&!d&&comma<0)comma=e;}
   if(e<v.n){
    S x1={v.p+a0,(comma<0?e:comma)-a0},y1={comma<0?(char*)"0px":v.p+comma+1,comma<0?3:e-comma-1};
    int k;
    x1=trim(x1);y1=trim(y1);
    if(ax){y1=(S){(char*)"0px",3};}
    else if(ay){y1=x1;x1=(S){(char*)"0px",3};}
    {const char*h="translate(";for(k=0;h[k];k++)o[w++]=h[k];}
    for(k=0;k<x1.n&&w<cap-12;k++)o[w++]=x1.p[k];
    o[w++]=',';
    for(k=0;k<y1.n&&w<cap-4;k++)o[w++]=y1.p[k];
    o[w++]=')';i=e+1;continue;}}
  o[w++]=v.p[i++];}
 o[w]=0;return w;}
/* a and b have the same shape (same text around the numbers, same units): the interpolated text, else 0 */
static int interp(S a,S b,float t,char*o,int cap){
 int i=0,j=0,w=0;
 while(i<a.n&&j<b.n&&w<cap-16){
  float x,y;int ni=nump(a.p+i,a.n-i,&x),nj=nump(b.p+j,b.n-j,&y);
  if(ni&&nj&&!(i>0&&isa(a.p[i-1]))){
   int ua,ub,la,lb;
   i+=ni;j+=nj;ua=i;ub=j;
   while(i<a.n&&(isa(a.p[i])||a.p[i]=='%'))i++;
   while(j<b.n&&(isa(b.p[j])||b.p[j]=='%'))j++;
   la=i-ua;lb=j-ub;
   if(la==lb){int k;for(k=0;k<la;k++)if(lc(a.p[ua+k])!=lc(b.p[ub+k]))return 0;}
   else if(!(la==0&&x==0)&&!(lb==0&&y==0))return 0;
   fmtnum(o,&w,x+(y-x)*t);
   {int k;const char*u=la?a.p+ua:b.p+ub;int ul=la?la:lb;for(k=0;k<ul;k++)o[w++]=u[k];}}
  else if(a.p[i]==b.p[j]){o[w++]=a.p[i];i++;j++;}
  else return 0;}
 if(i!=a.n||j!=b.n)return 0;
 o[w]=0;return w;}

/* ---- tracked values: opacity, color, background-color, translate x/y, width, height ---- */
static const int an_bit[7]={1,2,4,8,8,16,32};
static int tv_get(const St*s,int i){
 switch(i){
 case 0:return s->op;
 case 1:return s->col;
 case 2:return s->gk?AN_NA:s->bg;
 case 3:return s->tx.k==0&&!s->tx.pc?s->tx.px:AN_NA;
 case 4:return s->ty.k==0&&!s->ty.pc?s->ty.px:AN_NA;
 case 5:return s->w.k==0&&!s->w.pc?s->w.px:AN_NA;
 default:return s->h.k==0&&!s->h.pc?s->h.px:AN_NA;}}
static void tv_set(St*s,int i,int v){
 switch(i){
 case 0:s->op=v<0?0:v>255?255:v;break;
 case 1:s->col=v;break;
 case 2:s->bg=v;break;
 case 3:s->tx=(Len){v,0,0};break;
 case 4:s->ty=(Len){v,0,0};break;
 case 5:s->w=(Len){v<0?0:v,0,0};break;
 default:s->h=(Len){v<0?0:v,0,0};break;}}
static int tv_mix(int i,int a,int b,float t){
 if(i==1||i==2)return cmix(a,b,t);
 return(int)((float)a+((float)b-(float)a)*t+((float)b>=(float)a?0.5f:-0.5f));}

/* ---- @keyframes ---- */
static int kfpct(S t,float*o){   /* from / to / N% */
 float x;int k;
 t=trim(t);
 if(seq(t,"from")){*o=0;return 1;}
 if(seq(t,"to")){*o=1;return 1;}
 k=nump(t.p,t.n,&x);
 if(!k||k+1!=t.n||t.p[k]!='%'||x<0||x>100)return 0;
 *o=x/100;return 1;}
static void kfparse(S name,S body){
 Kf*k;int i=0,j;
 name=trim(name);
 if(!name.n)return;
 for(j=0;j<nkf;j++)if(seqs(kfs[j].name,name))break;
 if(j==nkf){if(nkf>=24)return;nkf++;}
 k=&kfs[j];k->name=name;k->n=0;
 while(i<body.n&&k->n<10){
  int a=i,b;S sel,dc,it[6];int m,q;
  while(i<body.n&&body.p[i]!='{')i++;
  if(i>=body.n)break;
  sel=trim((S){body.p+a,i-a});i++;b=i;
  while(i<body.n&&body.p[i]!='}')i++;
  dc=trim((S){body.p+b,i-b});i++;
  m=splitc(sel,it,6);
  for(q=0;q<m&&k->n<10;q++){
   float p;int at;
   if(!kfpct(it[q],&p))continue;
   for(at=k->n;at>0&&k->pct[at-1]>p;at--){k->pct[at]=k->pct[at-1];k->d[at]=k->d[at-1];}   /* sorted insert */
   k->pct[at]=p;k->d[at]=dc;k->n++;}}}
static int kfget(const Kf*k,int fi,S name,S*val){   /* value of a property in one keyframe block */
 S d=k->d[fi];int i=0;
 while(i<d.n){
  int a=i,b;S pk,pv;int pd=0;
  while(i<d.n&&d.p[i]!=':'&&d.p[i]!=';')i++;
  if(i>=d.n||d.p[i]==';'){i++;continue;}
  pk=trim((S){d.p+a,i-a});i++;b=i;
  while(i<d.n&&(d.p[i]!=';'||pd)){if(d.p[i]=='(')pd++;else if(d.p[i]==')')pd--;i++;}
  pv=trim((S){d.p+b,i-b});i++;
  if(seqs(pk,name)){*val=pv;return 1;}}
 return 0;}

/* ---- per node state ---- */
static Av*avget(N*c,int make){
 int i;
 for(i=0;i<nav_;i++)if(avs[i].n==c)return&avs[i];
 if(!make||nav_>=64)return 0;
 avs[nav_].n=c;avs[nav_].t0=-1;avs[nav_].live=0;avs[nav_].nm.n=0;avs[nav_].nm.p=0;
 return&avs[nav_++];}
/* implicit keyframe value (the element's own value) as text, for the properties we can read back */
static int basestr(const St*s,S name,char*o,int cap){
 int w=0;(void)cap;
 if(seq(name,"opacity")){fmtnum(o,&w,s->op/255.0f);o[w]=0;return w;}
 if(seq(name,"width")&&s->w.k==0&&!s->w.pc){fmtnum(o,&w,(float)s->w.px);o[w++]='p';o[w++]='x';o[w]=0;return w;}
 if(seq(name,"height")&&s->h.k==0&&!s->h.pc){fmtnum(o,&w,(float)s->h.px);o[w++]='p';o[w++]='x';o[w]=0;return w;}
 if(seq(name,"transform")&&s->tx.k==0&&!s->tx.pc&&s->ty.k==0&&!s->ty.pc){
  const char*h="translate(";int k;for(k=0;h[k];k++)o[w++]=h[k];
  fmtnum(o,&w,(float)s->tx.px);o[w++]='p';o[w++]='x';o[w++]=',';fmtnum(o,&w,(float)s->ty.px);o[w++]='p';o[w++]='x';o[w++]=')';o[w]=0;return w;}
 return 0;}
static char anv[2][256],anr[256];
static void animset(St*s,S name,S va,S vb,int hasa,int hasb,float t,int nearb){
 char*out=anr;
 if(seq(name,"color")||seq(name,"background-color")){
  int ca=hasa?clr(va):(seq(name,"color")?s->col:s->bg),cb=hasb?clr(vb):(seq(name,"color")?s->col:s->bg);
  int isbg=!seq(name,"color");
  if(ca<=-2&&ca!=-1)ca=AN_NA;
  if(cb<=-2&&cb!=-1)cb=AN_NA;
  if(ca!=AN_NA&&cb!=AN_NA){int c=cmix(ca,cb,t);if(isbg)s->bg=c;else s->col=c;return;}
  {int c=nearb?cb:ca;if(c!=AN_NA){if(isbg)s->bg=c;else s->col=c;}}
  return;}
 if(hasa&&hasb){
  S na,nb;int la=vnorm(va,anv[0],256),lb=vnorm(vb,anv[1],256);
  na=(S){anv[0],la};nb=(S){anv[1],lb};
  if(interp(na,nb,t,anr,256)){prop(s,name,(S){out,sl(out)});return;}}
 {S v=nearb?vb:va;if((nearb&&hasb)||(!nearb&&hasa))prop(s,name,v);else if(hasb)prop(s,name,vb);else if(hasa)prop(s,name,va);}}
static void animapply(N*c,St*s){
 Kf*k=0;Av*v;int i,fi;float p,itn;long long el,dur;int fin=0,idx;
 if(!s->anm.n){if(nav_){v=avget(c,0);if(v){v->live=0;v->nm.n=0;}}return;}
 for(i=0;i<nkf;i++)if(seqs(kfs[i].name,s->anm)){k=&kfs[i];break;}
 if(!k||!k->n||s->adur<=0)return;
 v=avget(c,1);
 if(!v)return;
 if(!v->nm.n||!seqs(v->nm,s->anm)){v->nm=s->anm;v->t0=-1;}   /* a different animation: start over */
 el=v->t0<0?0:an_now-v->t0;
 el-=s->adel;dur=s->adur;
 itn=s->aiter<0?0:s->aiter/1000.0f;
 v->live=1;
 if(el<0){if(!(s->afill&1))return;p=0;idx=0;}
 else{
  float pos=(float)el/(float)dur,frac;
  if(s->aiter>=0&&pos>=itn){fin=1;v->live=0;if(!(s->afill&2))return;idx=(int)itn;if((float)idx==itn)idx--;if(idx<0)idx=0;frac=itn-idx;}
  else{idx=(int)pos;frac=pos-(float)idx;}
  {int rev=s->adir==1||(s->adir==2&&(idx&1))||(s->adir==3&&!(idx&1));p=rev?1-frac:frac;}}
 (void)fin;
 for(fi=0;fi<k->n;fi++){   /* every property that appears in some keyframe, once */
  S d=k->d[fi];int i2=0;
  while(i2<d.n){
   int a=i2,b,pd=0,j,seen=0,pa=-1,pb=-1;S pk,pv,va,vb;float t,la,lb;
   while(i2<d.n&&d.p[i2]!=':'&&d.p[i2]!=';')i2++;
   if(i2>=d.n||d.p[i2]==';'){i2++;continue;}
   pk=trim((S){d.p+a,i2-a});i2++;b=i2;
   while(i2<d.n&&(d.p[i2]!=';'||pd)){if(d.p[i2]=='(')pd++;else if(d.p[i2]==')')pd--;i2++;}
   pv=trim((S){d.p+b,i2-b});i2++;(void)pv;
   if(!pk.n||(pk.n>2&&pk.p[0]=='-'&&pk.p[1]=='-')||seq(pk,"animation")||seq(pk,"transition"))continue;
   for(j=0;j<fi;j++)if(kfget(k,j,pk,&va)){seen=1;break;}
   if(seen)continue;
   for(j=0;j<k->n;j++)if(kfget(k,j,pk,&va)){if(k->pct[j]<=p)pa=j;if(k->pct[j]>=p&&pb<0)pb=j;}
   if(pa<0&&pb<0)continue;
   {int hasa=0,hasb=0;char*ba=anv[0],*bb=anv[1];
    static char bs0[96],bs1[96];(void)ba;(void)bb;
    if(pa>=0){kfget(k,pa,pk,&va);hasa=1;la=k->pct[pa];}
    else{hasa=basestr(s,pk,bs0,96)>0;va=(S){bs0,hasa?sl(bs0):0};la=0;}
    if(pb>=0){kfget(k,pb,pk,&vb);hasb=1;lb=k->pct[pb];}
    else{hasb=basestr(s,pk,bs1,96)>0;vb=(S){bs1,hasb?sl(bs1):0};lb=1;}
    if(pa>=0&&pb>=0&&pa==pb){t=0;vb=va;hasb=1;lb=la+1;}
    else t=lb>la?bez(s->aez,(p-la)/(lb-la)):0;
    if(!hasa&&!hasb)continue;
    animset(s,pk,va,vb,hasa,hasb,t,t>=0.5f);}}}
}

/* ---- transitions ---- */
static int propmask(S p){
 if(seq(p,"all"))return 63;
 if(seq(p,"opacity"))return 1;
 if(seq(p,"color"))return 2;
 if(seq(p,"background-color")||seq(p,"background"))return 4;
 if(seq(p,"transform"))return 8;
 if(seq(p,"width"))return 16;
 if(seq(p,"height"))return 32;
 return 0;}
static Pv*pvget(N*c){
 int i;
 for(i=0;i<npv;i++)if(pvs[i].n==c)return&pvs[i];
 if(npv>=96)return 0;
 pvs[npv].n=c;
 for(i=0;i<7;i++)pvs[npv].tv[i]=AN_NA-1;   /* AN_NA-1: not recorded yet */
 return&pvs[npv++];}
static Tr*trfind(N*c,int prop){int i;for(i=0;i<ntr;i++)if(trs[i].live&&trs[i].n==c&&trs[i].prop==prop)return&trs[i];return 0;}
static int trcur(const Tr*t,float*prog){   /* current value; 1 while it still runs */
 long long el=t->t0<0?0:an_now-t->t0;
 el-=t->del;
 if(el<=0){*prog=0;return 1;}
 if(el>=t->dur){*prog=1;return 0;}
 *prog=bez(t->z,(float)el/(float)t->dur);return 1;}
static void transapply(N*c,St*s){
 Pv*pv;int i,e;
 if(!s->trn)return;
 pv=pvget(c);
 if(!pv)return;
 for(i=0;i<7;i++){
  int now=tv_get(s,i),old=pv->tv[i];
  if(old==AN_NA-1){pv->tv[i]=now;continue;}                 /* first style: nothing to animate from */
  if(now!=old){
   int ent=-1;Tr*t=trfind(c,i);
   for(e=0;e<s->trn;e++)if((s->trm[e]&an_bit[i])&&s->trd[e]+s->trl[e]>0&&s->trd[e]>0)ent=e;
   if(ent>=0&&now!=AN_NA&&old!=AN_NA){
    int from=old,k;
    if(t){float pr;trcur(t,&pr);from=tv_mix(i,t->from,t->to,pr);}   /* start from what is on screen */
    if(!t){if(ntr<64)t=&trs[ntr++];else{for(k=0;k<ntr;k++)if(!trs[k].live){t=&trs[k];break;}}}
    if(t){t->n=c;t->prop=i;t->from=from;t->to=now;t->live=1;t->t0=-1;t->dur=s->trd[ent];t->del=s->trl[ent];for(k=0;k<4;k++)t->z[k]=s->trz[ent][k];}}
   else if(t)t->live=0;
   pv->tv[i]=now;}}
 for(i=0;i<ntr;i++){
  Tr*t=&trs[i];float pr;
  if(!t->live||t->n!=c)continue;
  if(!trcur(t,&pr)){t->live=0;continue;}
  tv_set(s,t->prop,tv_mix(t->prop,t->from,t->to,pr));}}

/* ---- declarations: animation*, transition* (called from prop()) ---- */
static int animprop(St*s,S k,S v){
 int i,n;S it[2],t[8];
 if(!starts(k,"animation")&&!starts(k,"transition")&&!starts(k,"-webkit-animation")&&!starts(k,"-webkit-transition"))return 0;
 if(k.n>8&&k.p[0]=='-'){k.p+=8;k.n-=8;}
 if(seq(k,"animation")){
  int nt=0;
  n=splitc(v,it,1);if(!n)return 1;
  s->anm.n=0;s->anm.p=0;s->adur=s->adel=0;s->aiter=1000;s->adir=0;s->afill=0;
  {int m=tk(it[0],t,8);
   for(i=0;i<m;i++){
    int ms;float x,z[4];
    if(tparse(t[i],&ms)){if(nt==0)s->adur=ms;else s->adel=ms;nt++;}
    else if(tfparse(t[i],z)){int q;for(q=0;q<4;q++)s->aez[q]=z[q];}
    else if(seq(t[i],"infinite"))s->aiter=-1;
    else if(nump(t[i].p,t[i].n,&x)==t[i].n)s->aiter=(int)(x*1000);
    else if(seq(t[i],"normal"))s->adir=0;
    else if(seq(t[i],"reverse"))s->adir=1;
    else if(seq(t[i],"alternate"))s->adir=2;
    else if(seq(t[i],"alternate-reverse"))s->adir=3;
    else if(seq(t[i],"forwards"))s->afill|=2;
    else if(seq(t[i],"backwards"))s->afill|=1;
    else if(seq(t[i],"both"))s->afill=3;
    else if(seq(t[i],"paused")||seq(t[i],"running")||seq(t[i],"none")){}
    else if(!s->anm.n)s->anm=t[i];}}
  return 1;}
 if(starts(k,"animation-")){
  S a;int ms;float x,z[4];
  n=splitc(v,it,1);if(!n)return 1;
  a=it[0];
  if(seq(k,"animation-name")){if(seq(a,"none")){s->anm.n=0;s->anm.p=0;}else s->anm=a;}
  else if(seq(k,"animation-duration")){if(tparse(a,&ms))s->adur=ms;}
  else if(seq(k,"animation-delay")){if(tparse(a,&ms))s->adel=ms;}
  else if(seq(k,"animation-iteration-count")){if(seq(a,"infinite"))s->aiter=-1;else if(nump(a.p,a.n,&x)==a.n)s->aiter=(int)(x*1000);}
  else if(seq(k,"animation-direction")){s->adir=seq(a,"reverse")?1:seq(a,"alternate")?2:seq(a,"alternate-reverse")?3:0;}
  else if(seq(k,"animation-fill-mode")){s->afill=seq(a,"forwards")?2:seq(a,"backwards")?1:seq(a,"both")?3:0;}
  else if(seq(k,"animation-timing-function")){if(tfparse(a,z)){int q;for(q=0;q<4;q++)s->aez[q]=z[q];}}
  return 1;}
 if(seq(k,"transition")){
  n=splitc(v,it,2);
  s->trn=0;
  for(i=0;i<n;i++){
   int m=tk(it[i],t,8),q,nt=0,e=s->trn;
   if(e>=2)break;
   s->trm[e]=63;s->trd[e]=0;s->trl[e]=0;for(q=0;q<4;q++)s->trz[e][q]=(q==0?.25f:q==1?.1f:q==2?.25f:1);
   for(q=0;q<m;q++){
    int ms;float z[4];
    if(tparse(t[q],&ms)){if(nt==0)s->trd[e]=ms;else s->trl[e]=ms;nt++;}
    else if(tfparse(t[q],z)){int r;for(r=0;r<4;r++)s->trz[e][r]=z[r];}
    else if(seq(t[q],"none"))s->trm[e]=0;
    else s->trm[e]=propmask(t[q]);}
   s->trn++;}
  return 1;}
 if(starts(k,"transition-")){
  n=splitc(v,it,2);
  if(!n)return 1;
  for(i=0;i<2;i++){
   S a=it[i%n];int ms;float z[4];
   if(i>=s->trn){int q;s->trm[i]=63;s->trd[i]=0;s->trl[i]=0;for(q=0;q<4;q++)s->trz[i][q]=(q==0?.25f:q==1?.1f:q==2?.25f:1);s->trn=i+1;}
   if(seq(k,"transition-property"))s->trm[i]=seq(a,"none")?0:propmask(a);
   else if(seq(k,"transition-duration")){if(tparse(a,&ms))s->trd[i]=ms;}
   else if(seq(k,"transition-delay")){if(tparse(a,&ms))s->trl[i]=ms;}
   else if(seq(k,"transition-timing-function")){if(tfparse(a,z)){int r;for(r=0;r<4;r++)s->trz[i][r]=z[r];}}
   if(i+1>=n&&n<2&&i==0){/* one list item: entry 0 only, unless more entries exist already */
    int q;for(q=1;q<s->trn;q++){S b=a;
     if(seq(k,"transition-property"))s->trm[q]=seq(b,"none")?0:propmask(b);
     else if(seq(k,"transition-duration")){if(tparse(b,&ms))s->trd[q]=ms;}
     else if(seq(k,"transition-delay")){if(tparse(b,&ms))s->trl[q]=ms;}
     else if(seq(k,"transition-timing-function")){if(tfparse(b,z)){int r;for(r=0;r<4;r++)s->trz[q][r]=z[r];}}}
    break;}}
  return 1;}
 return 1;}

/* ---- host clock ---- */
static int mwe_anim_style_tick(long long now){   /* returns 1 if the page must be laid out again */
 int i,run=0;
 an_now=now;
 for(i=0;i<nav_;i++){if(avs[i].t0<0)avs[i].t0=now;if(avs[i].live)run=1;}
 for(i=0;i<ntr;i++){if(trs[i].live){if(trs[i].t0<0)trs[i].t0=now;run=1;}}
 return run;}
