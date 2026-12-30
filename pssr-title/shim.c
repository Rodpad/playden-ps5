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
int sceKernelDlsym(int32_t h,const char*n,void**o){(void)h;(void)n;(void)o;return -1;}
int64_t sceKernelGetDirectMemorySize(void){return 1<<30;}
int sceKernelAllocateDirectMemory(int64_t a,int64_t b,size_t c,size_t d,int e,int64_t*o){(void)a;(void)b;(void)c;(void)d;(void)e;*o=0;return 0;}
int sceKernelReleaseDirectMemory(int64_t a,size_t b){(void)a;(void)b;return 0;}
static int f_init(void){return 0;} static int f_need(uint64_t*r,const void*p){(void)p;r[0]=r[1]=0x200000;r[2]=4;return 0;}
static int f_make(void**o,const void*p){(void)p;*o=o;return 0;}
static void*fn[8]={f_init,f_need,f_make,f_need,f_make};
void pw_psml_ps5_preload(const char*p,void(*l)(const char*)){l(p);}
void pw_psml_ps5_bind(const char*p,void(*l)(const char*)){char t[32];l(p);sprintf(t,"%lx",(unsigned long)fn);setenv("PW_PSML_FUNCTIONS",t,1);}
#include "radv_ps5_pssr.h"
void radv_ps5_CmdSetCheckpoint(void*cb,const void*m){(void)cb;struct radv_ps5_pssr_call*c=(void*)m;c->result=getenv("FAIL_CREATE")&&c->op==1?0x8a6c0004:0;if(c->op==1)c->context=1;
 static int n;if(c->op==3&&n++<2)printf("  call jitter %f %f scale %f %f flags %u exposure %d\n",c->jitter[0],c->jitter[1],c->motion_scale[0],c->motion_scale[1],c->flags,c->exposure.image!=0);}
