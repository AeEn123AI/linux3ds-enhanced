#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include "libnsfb.h"
#include "libnsfb_plot.h"
static int fails;
#define CHK(c) do{ if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);fails++;} }while(0)
static uint16_t px16(uint8_t *m,int stride,int x,int y){return *(uint16_t*)(m+y*stride+x*2);}
int main(void){
  setenv("NSFB_FBDEV","/tmp/nstest/fb.bin",1);
  setenv("NSFB_FAKE_GEOM","240x800x16",1);
  setenv("NSFB_OSK_PIDFILE","/nonexistent",1);
  int fd=open("/tmp/nstest/fb.bin",O_RDWR|O_CREAT|O_TRUNC,0644); close(fd);
  nsfb_t *n=nsfb_new(nsfb_type_from_name("linux")); CHK(n!=NULL); if(!n) return 1;
  nsfb_set_geometry(n,400,240,NSFB_FMT_RGB565);
  CHK(nsfb_init(n)==0);
  int w,h; enum nsfb_format_e f; nsfb_get_geometry(n,&w,&h,&f);
  printf("logical %dx%d fmt=%d\n",w,h,f); CHK(w==400&&h==240&&f==NSFB_FMT_RGB565);
  nsfb_bbox_t r={0,0,3,2}; nsfb_plot_rectangle_fill(n,&r,0xFF0000FF); /* red, ABGR */
  nsfb_bbox_t all={0,0,400,240}; nsfb_update(n,&all);
  fd=open("/tmp/nstest/fb.bin",O_RDONLY); uint8_t *m=mmap(0,240*800*2,PROT_READ,MAP_SHARED,fd,0);
  /* CW: phys_x = 239 - y, phys_y = 2*x + s */
  CHK(px16(m,480,239,0)==0xF800); CHK(px16(m,480,239,5)==0xF800);
  CHK(px16(m,480,238,0)==0xF800); CHK(px16(m,480,237,0)==0);
  CHK(px16(m,480,239,6)==0);
  /* bottom-right logical pixel -> phys (0, 799) */
  nsfb_bbox_t r2={399,239,400,240}; nsfb_plot_rectangle_fill(n,&r2,0xFF00FF00);
  nsfb_bbox_t u2={399,239,400,240}; nsfb_update(n,&u2);
  CHK(px16(m,480,0,799)==0x07E0); CHK(px16(m,480,0,798)==0x07E0);
  nsfb_free(n);
  /* 32bpp unrotated (QEMU-like) */
  setenv("NSFB_FAKE_GEOM","640x480x32",1);
  n=nsfb_new(nsfb_type_from_name("linux")); nsfb_set_geometry(n,400,240,NSFB_FMT_XRGB8888);
  CHK(nsfb_init(n)==0); nsfb_get_geometry(n,&w,&h,&f); printf("logical %dx%d fmt=%d\n",w,h,f);
  CHK(w==400&&h==240&&f==NSFB_FMT_XRGB8888);
  nsfb_bbox_t r3={10,20,11,21}; nsfb_plot_rectangle_fill(n,&r3,0xFF0000FF); nsfb_update(n,&all);
  munmap(m,240*800*2); close(fd); fd=open("/tmp/nstest/fb.bin",O_RDONLY); m=mmap(0,640*480*4,PROT_READ,MAP_SHARED,fd,0);
  CHK((*(uint32_t*)(m+20*2560+10*4)&0xFFFFFF)==0xFF0000);
  nsfb_free(n);
  printf(fails?"FAILED\n":"nsfb-linux surface tests passed\n"); return fails!=0;
}
