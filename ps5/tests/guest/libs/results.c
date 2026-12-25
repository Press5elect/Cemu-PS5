// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the nn_sl library test: result codes. Its script is linked in by run-library-test.py.
#include <coreinit/dynload.h>
#include <coreinit/debug.h>
#include <coreinit/time.h>
#include <stdint.h>
extern char script[]; 
#define P OSReport
typedef uint32_t (*F)(uint32_t);
static OSDynLoad_Module lib;
static F get(const char*n){void*a=0; if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_FUNC,n,&a)) P("no %s\n",n); return (F)a;}
static int byref; static uint32_t call(F f,uint32_t a){ if(byref){ volatile uint32_t t=a; return ((uint32_t(*)(volatile uint32_t*))f)(&t);} return f(a);}
static void sweep(F f,uint32_t a,uint32_t n,uint32_t st){
  uint32_t c=0,d=0; int have=0; uint32_t s=a;
  for(uint32_t i=0;i<n;i++,a+=st){ uint32_t r=call(f,a);
    int okc=have&1&&r==c, okd=have&2&&r-a==d;
    if(have==0){c=r;d=r-a;have=3;s=a;continue;}
    int nh=(okc?1:0)|(okd?2:0);
    if(!nh){ if(have==3||have&1) P("c %08x..%08x = %08x\n",s,a-st,c); else P("c %08x..%08x + %08x\n",s,a-st,d); c=r;d=r-a;have=3;s=a; } else have=nh; }
  if(have&1) P("c %08x..%08x = %08x\n",s,a-st,c); else P("c %08x..%08x + %08x\n",s,a-st,d);
}
int main(){ char*p=script; int l=OSDynLoad_Acquire("nn_sl.rpl",&lib); P("c lib %d\n",l);
  while(*p){ char nm[200];int i=0; while(*p==' '||*p=='\n')p++; if(!*p)break; while(*p&&*p!=' ')nm[i++]=*p++; nm[i]=0; uint32_t v[3]; for(int k=0;k<3;k++){while(*p==' ')p++; uint32_t x=0; p+=2; while((*p>='0'&&*p<='9')||(*p>='a'&&*p<='f')){x=x*16+(*p<='9'?*p-'0':*p-'a'+10);p++;} v[k]=x;}
    F f=get(nm); if(!f)continue; P("c == %s\n",nm); OSTime t=OSGetTime(); byref=0; for(char*q=nm;*q;q++) if(q[0]=='F'&&q[1]=='Q'&&q[2]=='2'&&q[3]=='_') byref=1; if(v[1]==0xffff){ for(uint32_t h=0x800;h<0x1000;h++) if(((h>>7)&3)==3) sweep(f,h<<20,0x400,1);} else sweep(f,v[0],v[1],v[2]); P("L ms %d\n",(int)OSTicksToMilliseconds(OSGetTime()-t)); }
  P("rc: done\n"); return 0;}
