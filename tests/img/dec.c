#include <stdio.h>
#include <stdlib.h>
#include "../../src/mwe_img.h"
/* usage: dec in out.raw [anim]. Without "anim": the (first) frame as w*h RGBA-ish 32-bit pixels. With "anim": every frame of an animated
 * GIF/WebP, plus a line "FRAMES n plays d0 d1 ..." (delays in ms). */
int main(int ac,char**av){
 FILE*f=fopen(av[1],"rb");if(!f)return 3;static mu8 buf[1<<24];int n=(int)fread(buf,1,sizeof buf,f);fclose(f);
 int w=0,h=0,fmt=mi_probe(buf,n,&w,&h);
 if(!fmt){printf("UNSUPPORTED\n");return 2;}
 if(ac>3){
  int nf=fmt==3?mi_gif_nframes(buf,n):fmt==5?mi_webp_nframes(buf,n):0,k,got,plays=-1;
  if(nf<1){printf("NOANIM\n");return 2;}
  unsigned*px=malloc((size_t)w*h*4*nf);int*dl=calloc(nf,sizeof(int));
  got=fmt==3?mi_gif_ex(buf,n,px,w,h,nf,dl,&plays):mi_webp_anim(buf,n,px,w,h,nf,dl,&plays);
  if(got<1){printf("FAIL fmt=%d\n",fmt);return 1;}
  printf("OK %d %d %d %d\nFRAMES %d plays %d",fmt,w,h,got,got,plays);for(k=0;k<got;k++)printf(" %d",dl[k]);printf("\n");
  FILE*o=fopen(av[2],"wb");fwrite(px,4,(size_t)w*h*got,o);fclose(o);return 0;}
 unsigned*px=malloc((size_t)w*h*4);
 if(!mi_decode(fmt,buf,n,px,w,h)){printf("FAIL fmt=%d\n",fmt);return 1;}
 printf("OK %d %d %d\n",fmt,w,h);
 FILE*o=fopen(av[2],"wb");fwrite(px,4,(size_t)w*h,o);fclose(o);return 0;}
