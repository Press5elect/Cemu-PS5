// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the MIDI synthesizer and sequencer library test: calls by name, values and voices. Its script is linked in by run-library-test.py.
// rc: calls functions of a Wii U library from a script (the program's arguments), to compare two versions of the library.
//  L lib.rpl          library for the next calls
//  w OFF V V ..       32-bit words into the arena (V as an argument, see below); h: 16-bit; b: bytes; f OFF F ..: floats
//  n OFF COUNT SEED A noise, COUNT 32-bit samples, -A..A;  z OFF LEN: zeros;  m OFF text: string (no spaces)
//  c FUNC args        call; prints r3 and f1. up to 12 integers, 8 floats. args: 12 -3 0x10 | @OFF arena pointer | *OFF the word stored there | f1.5 float |
//                     &FUNC address of an export | $0..$3 a callback that prints its arguments and returns 0,1,2,0 | "=" OFF: store r3 there
//  q FUNC args        like c, quiet (prints nothing)
//  d OFF LEN          print the arena's words that aren't 0; pointers into the arena as @off, other pointers as #
//  v OFF              AXAcquireVoice, pointer stored at OFF;  t N: wait N ms
//  ( N ... )          repeat (not nested)
#include <coreinit/dynload.h>
#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <sndcore2/core.h>
#include <sndcore2/voice.h>
#define P OSReport
#define ARENA 0x400000
static uint8_t A[ARENA] __attribute__((aligned(4096)));
static OSDynLoad_Module lib; static float lastf;
typedef uint32_t (*F)(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,double,double,double,double,double,double,double,double,uint32_t,uint32_t,uint32_t,uint32_t);
static uint32_t cb(int i,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
  #define Z(x) ((x)-(uint32_t)A<ARENA?(x)-(uint32_t)A:(x)>=0x01000000&&(x)<0x60000000?0xffffffff:(x))
  P("cb%d %x %x %x %x\n",i,Z(a),Z(b),Z(c),Z(d)); return i==1?1:i==2?2:0;}
static uint32_t cb0(uint32_t a,uint32_t b,uint32_t c,uint32_t d){return cb(0,a,b,c,d);}
static uint32_t cb1(uint32_t a,uint32_t b,uint32_t c,uint32_t d){return cb(1,a,b,c,d);}
static uint32_t cb2(uint32_t a,uint32_t b,uint32_t c,uint32_t d){return cb(2,a,b,c,d);}
static uint32_t cb3(uint32_t a,uint32_t b,uint32_t c,uint32_t d){return cb(3,a,b,c,d);}
static void*cbs[4]={cb0,cb1,cb2,cb3};
static void* sym(const char*n){void*a=0; if(strstr(n,"Mutex")){ if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_DATA,n,&a)) {P("no %s\n",n);a=0;} return a;} if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_FUNC,n,&a)||!a){a=0; if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_DATA,n,&a)) {P("no %s\n",n);a=0;}} return a;}
static uint32_t val(const char*t){
  if(*t=='@') return (uint32_t)A+strtoul(t+1,0,0);
  if(*t=='*') return *(uint32_t*)(A+strtoul(t+1,0,0));
  if(*t=='&') return (uint32_t)sym(t+1);
  if(*t=='$') return (uint32_t)cbs[(t[1]-'0')&3];
  return *t=='-'?(uint32_t)strtol(t,0,0):strtoul(t,0,0);}
static void word(uint32_t v){ if(v-(uint32_t)A<ARENA) P("@%x",v-(uint32_t)A); else if(v>=0x02000000&&v<0xf0000000) P("#"); else P("%x",v); }

// A OFF: the AX side of each used voice of the synthesizer's 96 at OFF (what AX itself moves on is left out)
static uint8_t* internal;
static void ax(uint32_t o){
  static uint8_t* first; if(!first){ AXVoice* v=AXAcquireVoice(31,0,0); first=(uint8_t*)v-0x58*v->index; AXFreeVoice(v);
    for(uint8_t*p=first-0x80000;p<first+0x80000&&!internal;p+=16){ int k=0; while(k<96&&*(uint16_t*)(p+0x2c0*k+0x2a0)==k) k++; if(k==96) internal=p; } P("d AX %d\n",internal!=0); }
  for(int i=0;i<96;i++){ uint32_t*v=(uint32_t*)(A+o+148*i); if(!v[2]) continue; uint32_t*x=(uint32_t*)v[1]; uint16_t*h=(uint16_t*)(x+13);
    uint32_t sm=*(uint32_t*)(h+8);
    P("d vpb %d: state %d sel %d prio %d fmt %d loop %d %x %x smp ",x[0],x[1],x[3],x[7],h[0],h[1],*(uint32_t*)(h+2),*(uint32_t*)(h+4)); word(sm); P("\n");
    if(!internal) continue; uint16_t*n=(uint16_t*)(internal+0x2c0*x[0]);
    P("d  src %x %x mode %x tap %x sel %x adpcm",n[0x1b8/2],n[0x1ba/2],n[4],n[5],n[6]); for(int k=0;k<17;k++) P(" %x",n[0x190/2+k]);
    P("\nd  tv"); for(int k=0;k<24;k++) P(" %x",n[0x28/2+k*2]); P("\nd  drc"); for(int k=0;k<32;k++) P(" %x",n[0x88/2+k*2]); P("\n"); }}
extern char script[]; static char*argv[60000];
int main(){ int argc=1; for(char*t=strtok(script," \n\t");t;t=strtok(0," \n\t")) argv[argc++]=t;
  AXInitParams p={AX_INIT_RENDERER_48KHZ,0,AX_INIT_PIPELINE_SINGLE}; int one=strstr(argv[2],"snd_user")!=0; if(!one) AXInitWithParams(&p);
  int i=1,loop=0,left=0;
  while(i<argc){
    char k=argv[i][0]; if(argv[i][1]){P("? %s\n",argv[i]);break;} i++;
    #define MORE (i<argc&&!(argv[i][1]==0&&strchr("LwhbfnzmcqdvtA()",argv[i][0])))
    #define N() (i<argc?val(argv[i++]):0)
    if(k=='L'){ int r=OSDynLoad_Acquire(argv[i],&lib); P("L %s %x\n",argv[i],r); i++; if(one){ one=0; OSDynLoad_Module m; void(*ini)(void)=0; OSDynLoad_Acquire("snd_core.rpl",&m); OSDynLoad_FindExport(m,OS_DYNLOAD_EXPORT_FUNC,"AXInit",(void**)&ini); if(ini) ini(); } }
    else if(k=='w'){uint32_t o=N(); while(MORE){*(uint32_t*)(A+o)=N();o+=4;}}
    else if(k=='h'){uint32_t o=N(); while(MORE){*(uint16_t*)(A+o)=N();o+=2;}}
    else if(k=='b'){uint32_t o=N(); while(MORE) A[o++]=N();}
    else if(k=='f'){uint32_t o=N(); while(MORE){*(float*)(A+o)=strtod(argv[i++],0);o+=4;}}
    else if(k=='n'){uint32_t o=N(),c=N(),s=N(),a=N(); while(c--){s=s*1664525+1013904223;*(int32_t*)(A+o)=a?(int32_t)((s>>8)%(2*a+1))-(int32_t)a:0;o+=4;}}
    else if(k=='z'){uint32_t o=N(),l=N(); memset(A+o,0,l);}
    else if(k=='m'){uint32_t o=N(); strcpy((char*)A+o,argv[i++]);}
    else if(k=='v'){uint32_t o=N(); *(uint32_t*)(A+o)=(uint32_t)AXAcquireVoice(31,0,0);}
    else if(k=='t'){OSSleepTicks(OSMillisecondsToTicks(N()));}
    else if(k=='('){left=N(); loop=i;}
    else if(k==')'){if(--left>0) i=loop;}
    else if(k=='c'||k=='q'){ const char*n=argv[i++]; uint32_t g[12]={0},ng=0; double f[8]={0}; int nf=0; int32_t st=-1;
      while(MORE){ if(argv[i][0]=='='){st=strtoul(argv[i][1]?argv[i]+1:argv[++i],0,0);i++;} else if(argv[i][0]=='f'){f[nf++&7]=strtod(argv[i]+1,0);i++;} else if(ng<12) g[ng++]=N(); else N(); }
      F fn=(F)sym(n); if(!fn) continue;
      uint32_t r=fn(g[0],g[1],g[2],g[3],g[4],g[5],g[6],g[7],f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7],g[8],g[9],g[10],g[11]);
      register double fr asm("fr1"); asm volatile("":"=f"(fr)); lastf=fr;
      if(st>=0) *(uint32_t*)(A+st)=r;
      if(k=='c'){ P("c %s = ",n); word(r); union{float f;uint32_t u;}u; u.f=lastf; P(" f %x\n",u.u);} }
    else if(k=='A') ax(N());
    else if(k=='d'){uint32_t o=N(),l=N(); for(uint32_t e=o+l;o<e;){ int any=0; for(int j=0;j<32&&o+j<e;j+=4) any|=*(uint32_t*)(A+o+j)!=0; if(any){P("d %x:",o); for(int j=0;j<32&&o+j<e;j+=4){P(" ");word(*(uint32_t*)(A+o+j));} P("\n");} o+=32;}}
    else {P("? %c\n",k);break;}
  }
  P("rc: end\n"); return 0;}
