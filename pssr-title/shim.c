/* The console's calls on the PC, over the driver's PC model. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
int sceAgcInit(uintptr_t a,uint32_t b){(void)b;return a<=20?0:0;}
int sceKernelDebugOutText(int c,const char*t){(void)c;return fputs(t,stdout);}
int sceSystemServiceLoadExec(const char*p,char*const a[]){if(a){fflush(stdout);execl("/proc/self/exe","t",(char*)0);}exit(p[0]!='e');}
int sceSysmoduleGetModuleHandleInternal(uint32_t i,int32_t*h){(void)i;*h=210;return 0;}
char*sceKernelGetFsSandboxRandomWord(void);static void*slot_page[4]={0,(void*)sceKernelGetFsSandboxRandomWord};
int sceKernelDlsym(int32_t h,const char*n,void**o){if(h!=0x2001)return -1;*o=dlsym(RTLD_DEFAULT,n);return *o?0:-1;}
int sceKernelMprotect(const void*a,size_t b,int p){(void)a;(void)b;(void)p;return 0;}
int sceKernelGetModuleInfo(int32_t h,void*i){(void)h;*(uint32_t*)((char*)i+0x148)=1;*(void**)((char*)i+0x108)=slot_page;*(uint32_t*)((char*)i+0x110)=32;*(uint32_t*)((char*)i+0x114)=3;return 0;}
int64_t sceKernelGetDirectMemorySize(void){return 1<<30;}
int sceKernelAllocateDirectMemory(int64_t a,int64_t b,size_t c,size_t d,int e,int64_t*o){(void)a;(void)b;(void)c;(void)d;(void)e;*o=0;return 0;}
int sceKernelReleaseDirectMemory(int64_t a,size_t b){(void)a;(void)b;return 0;}
static int f_init(void){return 0;} static int f_need(uint64_t*r,const void*p){(void)p;r[0]=r[1]=0x200000;r[2]=4;return 0;}
static int f_make(void**o,const void*p){(void)p;*o=o;return 0;}
static int f_rel(void*c){(void)c;return 0;} static int f_size(void*c,uint32_t*w){(void)c;*w=0x800;return 0;}
/* Refuses until depth range is 0.1, 1000 (one change), or with HARD also motion scale 1. */
static int f_disp(void*c,void*s,const float*p){(void)c;uint32_t*w=*(uint32_t**)s;w[0]=1;if(getenv("NEVER")||!(p[23]>0)||!(p[24]>p[23]))return 0x8a81000d;return 0;}
static void*fn[8]={f_init,f_need,f_make,f_need,f_make,f_rel,f_size,f_disp};
void pw_psml_ps5_preload(const char*p,void(*l)(const char*)){l(p);}
int pw_psml_ps5_load(const char*p,void(*l)(const char*)){l(p);return 1;}
const void*const*pw_psml_ps5_functions(void){return(const void*const*)fn;}
void pw_psml_ps5_start(void(*l)(const char*)){char t[32];l("start");sprintf(t,"%lx",(unsigned long)fn);setenv("PW_PSML_LIBRARY",t,1);}
char*sceKernelGetFsSandboxRandomWord(void){static char w[64]="abcdefghij";return w;}
#include "radv_ps5_pssr.h"
struct dp{const uint32_t*i[6];float pe;uint32_t x,y,w,h;float j[2],ms[2],mo[2],dr[2];uint8_t r[4];uint32_t f;float sh;uint32_t more[15];};
/* As the driver calls the library. */
void radv_ps5_CmdSetCheckpoint(void*cb,const void*m){(void)cb;struct radv_ps5_pssr_call*c=(void*)m;static uint64_t ctx[4];static uint32_t d[8],w[0x800];
 void**t=(void**)strtoull(getenv("PW_PSML_LIBRARY"),0,16);c->result=0;if(c->op==1)c->context=(uint64_t)ctx;
 if(c->op==3){uint32_t n;((int(*)(void*,uint32_t*))t[6])(ctx,&n);struct{uint32_t*w;uint32_t n;}s={w,n};
  struct dp p={{d,d,d,d,c->exposure.image?d:0,0},1,0,0,c->render_width,c->render_height,{c->jitter[0],c->jitter[1]},{c->motion_scale[0],c->motion_scale[1]},{0,0},{c->near_plane,c->far_plane},{c->flags>>2&1},c->flags&3};
  c->result=((int(*)(void*,void*,void*))t[7])(ctx,&s,&p);}}
#include "pw_data_mount.h"
int pw_data_mount_request(PwDataMountResult*d){*d=(PwDataMountResult){.helper_completed=1,.elevated_after=1};return 0;}
int _open(void){return -1;}
int _read(void){return -1;}
int sceKernelAioInitializeImpl(void){return -1;}
int sceKernelAioSubmitReadCommands(void){return -1;}
int sceKernelBatchMap(void){return -1;}
int sceKernelBatchMap2(void){return -1;}
int sceKernelClose(void){return -1;}
int sceKernelFstat(void){return -1;}
int sceKernelGetCompiledSdkVersion(void){return -1;}
int sceKernelGetProcessType(void){return -1;}
int sceKernelGetdents(void){return -1;}
int sceKernelIsNeoMode(void){return -1;}
int sceKernelLoadStartModule(void){return -1;}
int sceKernelLseek(void){return -1;}
int sceKernelMapDirectMemory(void){return -1;}
int sceKernelMapDirectMemory2(void){return -1;}
int sceKernelMapFlexibleMemory(void){return -1;}
int sceKernelMapNamedDirectMemory(void){return -1;}
int sceKernelMapNamedFlexibleMemory(void){return -1;}
int sceKernelMmap(void){return -1;}
int sceKernelMunmap(void){return -1;}
int sceKernelOpen(void){return -1;}
int sceKernelPread(void){return -1;}
int sceKernelRead(void){return -1;}
int sceKernelReserveVirtualRange(void){return -1;}
int sceKernelStat(void){return -1;}
int sceKernelUsleep(void){return -1;}
int scePthreadCreate(void){return -1;}
int scePthreadMutexLock(void){return -1;}
