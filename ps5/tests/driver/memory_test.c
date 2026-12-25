/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Press5elect
 * Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 *
 * The driver's memory code (PS5_Mesa, radv_ps5_platform.c) against a model of the console's memory calls:
 * what an address without a buffer gives (ps5/patches/PS5_Mesa/0033 and 0034). run-memory-test.sh builds it. */
#define _GNU_SOURCE
#define __PROSPERO__ 1
#include "part.c"
bool debug_get_bool_option(const char*n,bool d){const char*v=getenv(n);return v?*v==49:d;}
int64_t os_time_get_nano(void){return 0;}
#undef __PROSPERO__
#include <sys/mman.h>
#include <sys/syscall.h>
#include <setjmp.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
/* the console's calls, on a sparse file as the pool */
#define POOL ((int64_t)12 << 30)
static int fd; static uint8_t *owned; static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static int maps, wrong;
int64_t sceKernelGetDirectMemorySize(void){return POOL;}
int32_t sceKernelAllocateDirectMemory(int64_t a,int64_t b,size_t n,size_t al,int t,int64_t*p){(void)t;(void)b; if(al<65536)al=65536; pthread_mutex_lock(&m);
  for(int64_t s=(a+al-1)/al*al;s+(int64_t)n<=POOL;s+=al){int64_t k=0;for(;k<(int64_t)n;k+=65536)if(owned[(s+k)>>16])break; if(k>=(int64_t)n){for(k=0;k<(int64_t)n;k+=65536)owned[(s+k)>>16]=1;*p=s;pthread_mutex_unlock(&m);return 0;}}
  pthread_mutex_unlock(&m); return -1;}
int32_t sceKernelReleaseDirectMemory(int64_t s,size_t n){pthread_mutex_lock(&m);for(size_t k=0;k<n;k+=65536){if(!owned[(s+k)>>16])wrong++;owned[(s+k)>>16]=0;}pthread_mutex_unlock(&m);return 0;}
int32_t sceKernelMapDirectMemory(void**a,size_t n,int pr,int fl,int64_t p,size_t al){(void)pr;(void)al; if(((uintptr_t)*a|n|p)&0x3fff){wrong++;return -1;}
  __atomic_add_fetch(&maps,1,5); void*r=mmap(*a,n,PROT_READ|PROT_WRITE,MAP_SHARED|(fl?MAP_FIXED:*a?MAP_FIXED_NOREPLACE:0),fd,p); if(r==MAP_FAILED&&*a&&!fl) r=mmap(0,n,3,MAP_SHARED,fd,p); if(r==MAP_FAILED)return -1; *a=r; return 0;}
int32_t sceKernelMunmap(void*a,size_t n){return munmap(a,n);}
int32_t sceKernelReserveVirtualRange(void**a,size_t n,int fl,size_t al){(void)fl;(void)al;(void)n;(void)a;return -1;}
int32_t sceKernelAvailableDirectMemorySize(int64_t a,int64_t b,size_t al,int64_t*s,size_t*n){(void)a;(void)b;(void)al;*s=0;*n=8<<20;return 0;}
int32_t sceKernelDirectMemoryQuery(int64_t o,int32_t f,void*i,size_t n){(void)o;(void)f;(void)i;(void)n;return -1;}
static __thread sigjmp_buf jb; static void h(int s){(void)s;siglongjmp(jb,1);}
static int rd(uint64_t a){ if(sigsetjmp(jb,1)) return -1; return *(volatile uint8_t*)a; }
static int bad; static void ck(const char*w,int ok){ if(!ok)bad++; printf("%s: %s\n",w,ok?"ok":"FAILED"); }
static void *worker(void*arg){ unsigned s=(unsigned)(uintptr_t)arg; struct radv_ps5_memory v[24]={0}; long*err=calloc(1,sizeof(long));
  for(int i=0;i<4000;i++){ s=s*1103515245+12345; int k=(s>>8)%24; if(v[k].cpu){ for(uint64_t o=0;o<v[k].bytes;o+=v[k].bytes/2+4096) if(((uint8_t*)v[k].cpu)[o]!=(uint8_t)((uintptr_t)arg*30+k+1)) ++*err; radv_ps5_memory_free(&v[k]); }
    else { uint64_t n=(s>>16)%3==0?((s>>4)%9+1)<<20:((s>>4)%40+1)<<14; if(!radv_ps5_memory_alloc(n,4096,false,&v[k])) ++*err; else for(uint64_t o=0;o<v[k].bytes;o+=v[k].bytes/2+4096) ((uint8_t*)v[k].cpu)[o]=(uint8_t)((uintptr_t)arg*30+k+1); } }
  for(int k=0;k<24;k++) if(v[k].cpu) radv_ps5_memory_free(&v[k]); return err; }
/* The GPU's part: reads all of the first 2 GB without a pause while buffers come and go. An address that has
 * nothing for a moment is a fault that ends the title on the console. */
static int stop_reading; static void *reader(void*arg){ (void)arg; long*faults=calloc(2,sizeof(long)); while(!__atomic_load_n(&stop_reading,5)) for(uint64_t o=0;o<(UINT64_C(2)<<30);o+=RADV_PS5_LARGE_BYTES){ faults[1]++; if(rd(RADV_PS5_REGION_BASE+o+4096)<0) ++*faults; } return faults; }
int main(int c,char**v){ (void)v; bool on=c<2; setenv("RADV_PS5_STRAY_READS",on?"1":"0",1); fd=memfd_create("p",0); if(ftruncate(fd,POOL))return 1; owned=calloc(POOL>>16,1);
  signal(SIGSEGV,h); signal(SIGBUS,h); radv_ps5_platform_once(); const uint64_t B=RADV_PS5_REGION_BASE, G=RADV_PS5_LARGE_BYTES;
  struct radv_ps5_memory a,b,d,e; radv_ps5_memory_alloc(16<<20,4096,false,&a); radv_ps5_memory_alloc(300000,4096,false,&b); radv_ps5_memory_alloc(128<<20,4096,false,&d);
  memset(a.cpu,7,a.bytes); memset(b.cpu,8,b.bytes); memset(d.cpu,9,d.bytes); int z=on?0:-1; uint64_t end=(uintptr_t)d.cpu+d.bytes;
  ck("placed as before",(uintptr_t)a.cpu==B&&(uintptr_t)b.cpu==B+8*G&&(uintptr_t)d.cpu==B+9*G);
  ck("4 KB past the highest buffer",rd(end+4096)==z); ck("31 MB past it",rd(end+(31<<20))==z); ck("3.5 GB in, far past every buffer",rd(B+(UINT64_C(3562)<<20)+4096)==z); ck("the last page of the first 6 GB",rd(B+(UINT64_C(6)<<30)-1)==z); ck("past 6 GB still faults",rd(B+(UINT64_C(6)<<30))==-1);
  ck("the rest of a small buffer's 2 MB",rd((uintptr_t)b.cpu+b.bytes)==z&&rd((uintptr_t)b.cpu+G-1)==z&&rd((uintptr_t)b.cpu+b.bytes-1)==8);
  uint64_t was=(uintptr_t)a.cpu; radv_ps5_memory_free(&a); ck("a buffer given back",rd(was)==z&&rd(was+(15<<20))==z);
  radv_ps5_memory_alloc(4<<20,4096,false,&e); memset(e.cpu,5,e.bytes); ck("its place taken again",(uintptr_t)e.cpu==was&&rd(was+4*G/2-1)==5&&rd(was+(4<<20))==z);
  ck("the others are untouched",rd((uintptr_t)b.cpu)==8&&rd((uintptr_t)d.cpu)==9&&rd(end-1)==9);
  if(on){ pthread_t t[2]; for(int i=0;i<2;i++) pthread_create(&t[i],0,reader,0);
    for(int i=0;i<3000;i++){ struct radv_ps5_memory m[3]; for(int k=0;k<3;k++) radv_ps5_memory_alloc(k==0?64<<20:k==1?300000:5<<20,4096,false,&m[k]); for(int k=0;k<3;k++) radv_ps5_memory_free(&m[(k+i)%3]); }
    __atomic_store_n(&stop_reading,1,5); long faults=0,reads=0; for(int i=0;i<2;i++){ long*n; pthread_join(t[i],(void**)&n); faults+=n[0]; reads+=n[1]; }
    printf("read while buffers come and go: %ld of %ld faulted\n",faults,reads); ck("no address without memory at any moment",faults==0&&reads>100000); }
  /* something else at the next address the region would use */
  uint64_t f=(uintptr_t)d.cpu+d.bytes; void*x=mmap((void*)f,G,3,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0); memset(x,3,G); if(on) radv_ps5_stray_mapped[(f-B)/G/64]&=~(1ull<<((f-B)/G%64));
  struct radv_ps5_memory g; bool ok=radv_ps5_memory_alloc(20<<20,4096,false,&g); ck("another's mapping stays",ok&&rd(f)==3&&rd(f+G-1)==3); radv_ps5_memory_free(&g); ck("and after the free",rd(f)==3); munmap(x,G);
  struct radv_ps5_memory r; ok=radv_ps5_vrange_reserve(6<<20,false,false,0,&r); ck("sparse range",ok&&rd((uintptr_t)r.cpu)>=0); radv_ps5_vrange_release(&r); ck("sparse range released",ok&&rd(was+(5<<20))==z);
  struct radv_ps5_memory q; simple_mtx_lock(&radv_ps5_region.lock); simple_mtx_unlock(&radv_ps5_region.lock); ok=radv_ps5_memory_alloc_chunked(24<<20,G,&q); if(ok){memset(q.cpu,6,q.bytes);} ck("in pieces",ok&&rd((uintptr_t)q.cpu+(24<<20)-1)==6); radv_ps5_memory_free(&q);
  int before=maps; struct timespec t0,t1; clock_gettime(1,&t0); for(int i=0;i<500;i++){radv_ps5_memory_alloc(128<<20,4096,false,&q);radv_ps5_memory_free(&q);} clock_gettime(1,&t1);
  printf("128 MB made and given back: %.0f us, %d map calls each\n",((t1.tv_sec-t0.tv_sec)*1e9+t1.tv_nsec-t0.tv_nsec)/5e5,(maps-before)/500);
  pthread_t th[4]; long errs=0; for(long i=0;i<4;i++)pthread_create(&th[i],0,worker,(void*)(i+1)); for(int i=0;i<4;i++){long*p;pthread_join(th[i],(void**)&p);errs+=*p;}
  ck("four threads",errs==0); ck("nothing released twice",wrong==0); int holes=0; if(on)for(uint32_t i=0;i<radv_ps5_stray_end;i++) if(rd(B+i*G)<0)holes++; ck("no hole up to the end",holes==0||!on);
  printf("%s\n",bad?"FAILED":"all passed"); return bad!=0; }
