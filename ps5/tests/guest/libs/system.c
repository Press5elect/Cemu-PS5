// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the nn_sl library test: streams, files, caches, conditions, XML. Its script is linked in by run-library-test.py.
// nn_sl: own accessors, streams and files. The script's words choose the parts.
#include <coreinit/dynload.h>
#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/filesystem.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/memory.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#define P OSReport
extern char script[];
typedef uint32_t u32; typedef int32_t s32; typedef uint8_t u8; typedef uint16_t u16; typedef uint64_t u64; typedef int64_t s64;
static OSDynLoad_Module lib;
static void* S(const char*n){void*a=0; if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_FUNC,n,&a)||!a){a=0; if(OSDynLoad_FindExport(lib,OS_DYNLOAD_EXPORT_DATA,n,&a)){P("c no %s\n",n);a=0;}} return a;}
#define F(r,n,...) ((r(*)(__VA_ARGS__))S(n))
static u32 crc(const void*p,u32 n){const u8*b=p;u32 c=~0u;while(n--){c^=*b++;for(int i=0;i<8;i++)c=c>>1^(0xEDB88320&-(c&1));}return ~c;}
static u32 seed=1; static u32 rnd(void){seed=seed*1664525+1013904223;return seed>>8;} static u32 R(u32 n){return rnd()%n;}
static s32 nalloc=0;
static void* al(u32 s,s32 a){nalloc++;if(a<0)a=-a;void*p;if(strstr(script,"bump")){static u8*bp,*be;static void*big;if(!be){big=MEMAllocFromDefaultHeapEx(24<<20,64);bp=big;be=bp+(24<<20);} p=(void*)(((u32)bp+a+255)&-a);bp=(u8*)p+s+256; if(bp>be)p=0;} else p=MEMAllocFromDefaultHeapEx(s,a);if(!p||strstr(script,"alog"))P("c al %x %d %p\n",s,a,p);return p;} static void fr(void*p){nalloc--;if(!strstr(script,"bump"))MEMFreeToDefaultHeap(p);}
typedef struct{u16 a,b;void*f;}VT;
#define NS "Q3_2nn2sl"
static FSClient*cl; static FSCmdBlock*bl;
static void dt(void*t,int f){}
static s64 NOW=(s64)800000000*1000000000;
// time
static u32 tN(void*t,s64*o,u8*n){*o=NOW+5;*n=1;return 0;} static u32 tL(void*t,s64*o){*o=NOW;return 0;}
static VT vtT[]={{0},{0,0,dt},{0,0,tN},{0,0,tL},{0}}; static VT*T[2]={vtT};
typedef struct{u8 en,push,ad,led;u16 iv,p;u32 slot;u8 dl,p2[7];u32 lang,area;}Set; static Set set={1,1,1,1,420,0,0x7F1FFE00,1,{0},1,2};
static u32 setR=0; static u32 sG(void*t,Set*o){*o=set;return setR;} static VT vtS[]={{0},{0,0,dt},{0,0,sG},{0}}; static VT*ST[2]={vtS};
static u32 upA(void*t){return 1;} static u32 upB(void*t){return 1;} static VT vtU[]={{0},{0,0,dt},{0,0,upA},{0,0,upB},{0}}; static VT*U[2]={vtU};
// transferrer
static u32 trD(void*t,void*p,u32 s,u32 a,u32 b){P("c trD %x %x %x\n",s,a,b);return 0;} static u32 trT(void*t,void*p,u32 s,u32 a,u32 m){P("c trT %x %x %x\n",s,a,m);return 0;}
static u32 trC(void*t){P("c trC\n");return 0xA0000001;} static u32 trI(void*t){return 0;} static u32 trN(void*t,u32 id,u32 a,u32 b){P("c trN %x %x %x\n",id,a,b);return 0;}
static VT vtR[]={{0},{0,0,dt},{0,0,trD},{0,0,trT},{0,0,trC},{0,0,trI},{0,0,trN},{0}}; static VT*TR[2]={vtR};
typedef struct{u64 id;u32 type,media,kind,pad;s64 time;}TI;
#define KNS 0xAE768
typedef struct{u8 di,sl[15];u32 n;struct{u8 uuid[16];u32 net;u8 b20,age,p[2];u32 gen,addr;u8 mail,p2;u16 y;u8 m,d,p3[2];}a[12];}AI; static AI ai;
static u32 aG(void*t,AI*o){*o=ai;return 0;} static VT vtA[]={{0},{0,0,dt},{0,0,aG},{0}}; static VT*AC[2]={vtA};
typedef struct{u32 types[50],nt,pad;u64 ids[50];u32 ni,p;}WL; static WL wl; static u32 wG(void*t,WL*o){*o=wl;return 0;} static VT vtW[]={{0},{0,0,dt},{0,0,wG},{0}}; static VT*W[2]={vtW};
// lists
static TI lT[300],lI[300],lD[4],lB[20],lP[20],lF[20],lL[13][300]; static s32 nT,nI,nD,nB,nPr,nL[13];
#define LG(f,l,n) static u32 f(void*t,TI*o,s32*c,s32 m){s32 k=n<m?n:m;memcpy(o,l,k*32);*c=k;return 0;}
LG(gT,lT,nT) LG(gI,lI,nI) LG(gD,lD,nD) LG(gB,lB,nB) LG(gP,lP,nPr)
static u32 gF(void*t,TI*o,s32 m,u32 a){memcpy(o,lF,m*32);return 0;}
static u32 gL(void*t,TI*o,s32*c,s32 m,s32 u){s32 k=nL[u]<m?nL[u]:m;memcpy(o,lL[u],k*32);*c=k;return 0;}
static u32 gM(void*t,u8*o,TI*i){*o=(i->id&3)==1;return (i->id&15)==7?0xA1822780:0;}
#define V1(n,f) static VT v##n[]={{0},{0,0,dt},{0,0,f},{0}}; static VT*O##n[2]={v##n};
V1(T,gT) V1(I,gI) V1(D,gD) V1(B,gB) V1(P,gP) V1(F,gF) V1(L,gL) V1(M,gM)
// serializers in memory
typedef struct{VT*v;u32 size,count;u8*d;}MS;
static u32 mS(MS*t,const void*p,u32 n){P("c ser %x %x %08x\n",t->size,n,crc(p,n*t->size));if(t->d){memcpy(t->d,p,n*t->size);t->count=n;}return 0;}
static u32 mD(MS*t,void*p,u32 n){P("c des %x %x\n",t->size,n);if(!t->d)return 0xA1828A00;memcpy(p,t->d,n*t->size);return 0;} static u32 mC(MS*t,u32*n){*n=t->count;return 0;}
static VT vtM[]={{0},{0,0,dt},{0,0,mS},{0,0,mD},{0,0,mC},{0}};
static u32 knG(void*t,u8*o,s32*c,s32 m); static VT vtK[]={{0},{0,0,dt},{0,0,knG},{0}}; static VT*KA[2]={vtK};
static u8*kns; static s32 nkn; static u32 knG(void*t,u8*o,s32*c,s32 m){memcpy(o,kns,nkn*KNS);*c=nkn;return 0;}
static u32 icG(void*t,u8*o,TI*i,u32 l){memset(o,(u8)i->id,0x100AC);o[0]=l;return 0;} static u32 icM(void*t,u8*o,u32 s,u32 slot);
static VT vtC[]={{0},{0,0,dt},{0,0,icG},{0,0,icM},{0}}; static VT*IC[2]={vtC};
static void tga(u8*o,int r,int g,int b,int al){memset(o,0,0x1002C);o[2]=2;o[12]=128;o[14]=128;o[16]=32;o[17]=8;for(int i=0;i<16384;i++){o[18+i*4]=b;o[19+i*4]=g;o[20+i*4]=r;o[21+i*4]=al;}}
static u32 icM(void*t,u8*o,u32 s,u32 slot){P("c mii %x %x\n",s,slot);tga(o,slot*20,255-slot*20,128,255);return 0;}

static void streams(void){ u8 fs[64]__attribute__((aligned(64))); s32 n=-1; u32 sz=99; static u8 b[256]__attribute__((aligned(64)));
  void*f=F(void*,"__ct__" NS "10FileStreamFv",void*)(fs); P("c ct %d\n",f==fs);
  #define FI F(u32,"Initialize__" NS "10FileStreamFP8FSClientP10FSCmdBlockPCcT3",void*,void*,void*,const char*,const char*)
  P("c open %x\n",FI(fs,cl,bl,"/vol/save/none.bin","r")); P("c open %x\n",FI(fs,cl,bl,"/vol/save/a.bin","w"));
  for(int i=0;i<256;i++)b[i]=i;
  #define ST(k) F(u32,k,void*,s32*,void*,u32)
  P("c wr %x",ST("Write__" NS "10FileStreamFPiPCvUi")(fs,&n,b,200)); P(" %d\n",n); F(void,"Finalize__" NS "10FileStreamFv",void*)(fs); P("c fin %x %x\n",*(u32*)(fs+4),*(u32*)(fs+12));
  P("c open %x\n",FI(fs,cl,bl,"/vol/save/a.bin","r")); P("c size %x",F(u32,"GetSize__" NS "10FileStreamFPUi",void*,u32*)(fs,&sz)); P(" %u\n",sz);
  P("c rd %x",ST("Read__" NS "10FileStreamFPiPvUi")(fs,&n,b,64)); P(" %d %08x\n",n,crc(b,64));
  for(int o=0;o<3;o++){P("c seek %x\n",F(u32,"Seek__" NS "10FileStreamFiQ4_2nn2sl7IStream10SeekOrigin",void*,s32,u32)(fs,150-o*10,o)); P("c rd %x",ST("Read__" NS "10FileStreamFPiPvUi")(fs,&n,b,64)); P(" %d %08x\n",n,crc(b,n>0?n:0));}
  P("c wr %x",ST("Write__" NS "10FileStreamFPiPCvUi")(fs,&n,b,20)); P(" %d\n",n);
  F(void,"__dt__" NS "10FileStreamFv",void*,int)(fs,2);
  f=F(void*,"__ct__" NS "12MemoryStreamFv",void*)(0); F(u32,"Initialize__" NS "12MemoryStreamFPvUi",void*,void*,u32)(f,b,100);
  P("c mw %x",ST("Write__" NS "12MemoryStreamFPiPCvUi")(f,&n,"abcdefghijklmnopqrstuvwxyz",26)); P(" %d %x\n",n,((u32*)f)[3]);
  P("c mr %x",ST("Read__" NS "12MemoryStreamFPiPvUi")(f,&n,b+128,64)); P(" %d %x\n",n,((u32*)f)[3]); P("c mr %x",ST("Read__" NS "12MemoryStreamFPiPvUi")(f,&n,b+128,64)); P(" %d %x\n",n,((u32*)f)[3]);P("c mr %x",ST("Read__" NS "12MemoryStreamFPiPvUi")(f,&n,b+128,64)); P(" %d %x\n",n,((u32*)f)[3]);
  P("c ms %x",F(u32,"Seek__" NS "12MemoryStreamFiQ4_2nn2sl7IStream10SeekOrigin",void*,s32,u32)(f,7,1)); P(" %x\n",((u32*)f)[3]);
  P("c mz %x",F(u32,"GetSize__" NS "12MemoryStreamFPUi",void*,u32*)(f,&sz)); P(" %u\n",sz); F(void,"Finalize__" NS "12MemoryStreamFv",void*)(f); P("c mf %x %x %x\n",((u32*)f)[1],((u32*)f)[2],((u32*)f)[3]); F(void,"__dt__" NS "12MemoryStreamFv",void*,int)(f,3);
}
static u32 conv(void*o,u32 n,u32 a,u32 b,u32 c,u32 d,u32 e,void*p){P("c conv %u %u %u %u %u %u %08x\n",n,a,b,c,d,e,crc(p,32));return 0xA0000077;}
#define SI F(void,"Initialize__" NS "14SerializerBaseFiUiT1PFPvUiiT3T2N23PCv_Q2_2nn6ResultP8FSClientP10FSCmdBlockPCc",void*,s32,u32,s32,void*,void*,void*,const char*)
static u32 rdfile(const char*p,u8*b,u32 m){FSFileHandle h;if(FSOpenFile(cl,bl,p,"r",&h,-1))return 0;s32 n=FSReadFile(cl,bl,b,1,m,h,0,-1);FSCloseFile(cl,bl,h,-1);return n;}
static void wrfile(const char*p,u8*b,u32 m){FSFileHandle h;if(FSOpenFile(cl,bl,p,"w",&h,-1))return;FSWriteFile(cl,bl,b,1,m,h,0,-1);FSCloseFile(cl,bl,h,-1);}
static void ser(void){ u32 sb[7]={0},n=77; static u8 d[640],e[640],f[1024]__attribute__((aligned(64))); for(int i=0;i<640;i++)d[i]=rnd();
  #define SS F(u32,"Serialize__" NS "14SerializerBaseCFPCvUi",void*,void*,u32)
  #define SD F(u32,"Deserialize__" NS "14SerializerBaseCFPvUi",void*,void*,u32)
  #define SC F(u32,"GetCount__" NS "14SerializerBaseCFPUi",void*,u32*)
  SI(sb,3,32,10,0,cl,bl,"/vol/save/s.bin"); P("c init"); for(int i=0;i<7;i++)P(" %x",i==3||i==4||i==5||i==6?sb[i]!=0:sb[i]); P("\n");
  P("c count %x",SC(sb,&n)); P(" %u\n",n); P("c des0 %x\n",SD(sb,e,0)); P("c des %x\n",SD(sb,e,3)); P("c ser %x\n",SS(sb,d,3)); u32 z=rdfile("/vol/save/s.bin",f,1024); P("c file %u %08x\n",z,crc(f,z)); for(int i=0;i<24;i+=4)P("c h %x\n",*(u32*)(f+i));
  P("c count %x",SC(sb,&n)); P(" %u\n",n); memset(e,0,640); P("c des %x",SD(sb,e,3)); P(" %08x\n",crc(e,640)); P("c des %x\n",SD(sb,e,2)); P("c des %x\n",SD(sb,e,4));
  static const int at[]={0,4,8,12,16,20,30,344,375}; for(int i=0;i<9;i++){f[at[i]]^=1;if(at[i]==4||at[i]==12)f[at[i]+3]^=1;wrfile("/vol/save/s.bin",f,z);P("c bad%d %x\n",at[i],SD(sb,e,3));f[at[i]]^=1;if(at[i]==4||at[i]==12)f[at[i]+3]^=1;}
  wrfile("/vol/save/s.bin",f,100); P("c short %x\n",SD(sb,e,3)); wrfile("/vol/save/s.bin",f,10); P("c count %x",SC(sb,&n)); P(" %u\n",n); wrfile("/vol/save/s.bin",f,z);
  SI(sb,4,32,10,conv,cl,bl,"/vol/save/s.bin"); P("c des %x\n",SD(sb,e,3)); SI(sb,3,32,5,conv,cl,bl,"/vol/save/s.bin"); P("c des %x\n",SD(sb,e,3)); SI(sb,3,64,10,conv,cl,bl,"/vol/save/s.bin"); P("c des %x\n",SD(sb,e,3)); SI(sb,3,32,10,0,cl,bl,"/vol/none/s.bin"); P("c ser %x\n",SS(sb,d,3)); P("c alloc %d\n",nalloc);
}
#define LD "18LaunchInfoDatabase"
static void db(void){ static u8 li[0x818]; u32 d[7]; static u8 mem[2072*4+44+64]__attribute__((aligned(64))); void*D=F(void*,"__ct__" NS LD "Fv",void*)(d); static u8 fs[16],out[2072*6]; F(void*,"__ct__" NS "12MemoryStreamFv",void*)(fs);
  P("c li %x\n",F(u32,"LoadInitial__" NS LD "FUiQ3_2nn2sl6Region",void*,u32,u32)(D,4,1)); P("c db"); u32*w=(u32*)d[3]; for(int i=0;i<11;i++)P(" %x",w[i]); P("\n");
  for(int i=0;i<6;i++){for(int j=0;j<0x810;j++)li[j]=rnd(); P("c reg %llx\n",F(u64,"Register__" NS LD "FRCQ3_2nn2sl10LaunchInfo",void*,void*)(D,li)); P("c cur %llx",F(u64,"GetCurrentId__" NS LD "CFv",void*)(D)); P(" %u\n",F(u32,"GetEntryCount__" NS LD "CFv",void*)(D));}
  for(int k=0;k<8;k++){u64 id=k<2?k:0x1000000000000000ull+k-2; memset(out,0,sizeof out); P("c get %x",F(u32,"GetLaunchInfoById__" NS LD "CFPQ3_2nn2sl10LaunchInfoUL",void*,void*,u64)(D,out,id)); P(" %08x\n",crc(out,0x810));}
  P("c unreg %x\n",F(u32,"Unregister__" NS LD "FUL",void*,u64)(D,0x1000000000000003ull)); P("c unreg %x\n",F(u32,"Unregister__" NS LD "FUL",void*,u64)(D,0x1000000000000003ull));
  for(int k=1;k<7;k+=2){memset(out,0,sizeof out); P("c list %u",F(u32,"__CPR86__ListLaunchInfos__" NS LD "CFPQ4_2nn2slJ26J5EntryUi",void*,void*,u32)(D,out,k)); P(" %08x\n",crc(out,sizeof out));}
  F(u32,"Initialize__" NS "12MemoryStreamFPvUi",void*,void*,u32)(fs,mem,2072*4+44); P("c store %x",F(u32,"Store__" NS LD "CFRQ3_2nn2sl7IStream",void*,void*)(D,fs)); P(" %08x\n",crc(mem,2072*4+44)); F(void,"Finalize__" NS LD "Fv",void*)(D);
  #define RW ((u32*)fs)[3]=0
  RW; P("c load %x",F(u32,"Load__" NS LD "FRQ3_2nn2sl7IStreamQ3_2nn2sl6Region",void*,void*,u32)(D,fs,2)); P(" %llx\n",F(u64,"GetCurrentId__" NS LD "CFv",void*)(D)); P("c get %x",F(u32,"GetLaunchInfoById__" NS LD "CFPQ3_2nn2sl10LaunchInfoUL",void*,void*,u64)(D,out,1)); P(" %08x\n",crc(out,0x810));
  F(void,"Clear__" NS LD "Fv",void*)(D); P("c clr %u\n",F(u32,"GetEntryCount__" NS LD "CFv",void*)(D)); F(void,"Finalize__" NS LD "Fv",void*)(D);
  for(int i=0;i<4;i++){static const int at[]={0,7,100,2072*4+43}; mem[at[i]]^=1; RW; P("c bad %x\n",F(u32,"Load__" NS LD "FRQ3_2nn2sl7IStreamQ3_2nn2sl6Region",void*,void*,u32)(D,fs,2)); mem[at[i]]^=1;}
  P("c alloc %d\n",nalloc);
}
#define RM "39KillerNotificationTransferRecordManager"
#define RI "47KillerNotificationTransferRecordManagerInternal"
static void recs(void){ static u8 mem[2600]__attribute__((aligned(64))),fs[16]; static struct{u32 id,p;s64 t;u32 a,b;}r[120],o[120]; F(void*,"__ct__" NS "12MemoryStreamFv",void*)(fs); F(u32,"Initialize__" NS "12MemoryStreamFPvUi",void*,void*,u32)(fs,mem,2452);
  void*m=F(void*,"__ct__" NS RI "Fv",void*)(0); P("c new %d %d\n",m!=0,nalloc); F(void,"Initialize__" NS RI "FRQ3_2nn2sl13ITimeAccessor",void*,void*)(m,T); P("c init %x\n",F(u32,"LoadInitial__" NS RI "Fv",void*)(m));
  for(int i=0;i<120;i++){r[i].id=rnd();r[i].p=rnd();r[i].t=rnd()*1000ll;r[i].a=rnd();r[i].b=rnd();}
  #define CNT P("c n %u\n",F(u32,"GetRecordCount__" NS RI "CFv",void*)(m)); memset(o,0,sizeof o); if(strstr(script,"rdump")){F(u32,"GetRecords__" NS RI "CFPQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(m,o,120);for(int i=0;i<100;i++){int w=-1;for(int j=0;j<120;j++)if(r[j].id==o[i].id)w=j;P("c  %d %d %llx\n",i,w,o[i].t);}}P("c get %u",F(u32,"GetRecords__" NS RI "CFPQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(m,o,120)); P(" %08x %x %llx %x\n",crc(o,sizeof o),o[0].id,o[0].t,o[0].p);
  P("c reg %d\n",0*F(u32,"RegisterRecords__" NS RI "FPCQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(m,r,30)); CNT u32 ids[3]={1,2,3}; P("c reg %d\n",0*F(u32,"RegisterRecords__" NS RI "FPCUiUi",void*,void*,u32)(m,ids,3)); CNT
  P("c reg %d\n",0*F(u32,"RegisterRecords__" NS RI "FPCQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(m,r,120)); CNT
  P("c store %x",F(u32,"Store__" NS RI "CFRQ3_2nn2sl7IStream",void*,void*)(m,fs)); P(" %08x %08x\n",crc(mem,20),crc(mem,2452)); F(void,"Finalize__" NS RI "Fv",void*)(m); RW; P("c load %x\n",F(u32,"Load__" NS RI "FRQ3_2nn2sl7IStream",void*,void*)(m,fs)); CNT
  F(void,"Finalize__" NS RI "Fv",void*)(m); for(int i=0;i<5;i++){static const int at[]={0,7,15,100,2451}; mem[at[i]]^=1; RW; P("c bad %x\n",F(u32,"Load__" NS RI "FRQ3_2nn2sl7IStream",void*,void*)(m,fs)); mem[at[i]]^=1;}
  F(void,"__dt__" NS RI "Fv",void*,int)(m,3); P("c alloc %d\n",nalloc);
  u32 q[2]; F(void*,"__ct__" NS RM "Fv",void*)(q); P("c init %x\n",F(u32,"LoadInitial__" NS RM "Fv",void*)(q)); P("c reg %d\n",0*F(u32,"RegisterRecords__" NS RM "FPCQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(q,r,3)); P("c n %u\n",F(u32,"GetRecordCount__" NS RM "CFv",void*)(q)); P("c get %u",F(u32,"GetRecords__" NS RM "CFPQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(q,o,2)); P(" %08x\n",crc(o,48)); F(void,"__dt__" NS RM "Fv",void*,int)(q,2); P("c alloc %d\n",nalloc);
}
static void cond(void){ u32 c[5]; MS pt={vtM,8,0,0}; static u8 store[8]; F(void*,"__ct__" NS "9ConditionFv",void*)(c); F(void,"Initialize__" NS "9ConditionFRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl22IUpdatePackageAccessorRQ3_2nn2sl20ISerializer__tm__2_LRQ3_2nn2sl13ITimeAccessor",void*,void*,void*,void*,void*)(c,ST,U,&pt,T);
  for(int i=0;i<2;i++){setR=i?0xA0000005:0;P("c en %x\n",F(u32,"GetEnability__" NS "9ConditionCFv",void*)(c));} setR=0; P("c up %x\n",F(u32,"NeedsUpdate__" NS "9ConditionCFv",void*)(c)); s64 t=5; P("c prev %x",F(u32,"GetPreviousSendingTime__" NS "9ConditionCFPL",void*,s64*)(c,&t)); P(" %llx\n",t); pt.d=store; P("c st %x\n",F(u32,"StoreCurrentTimeAsPreviousSendingTime__" NS "9ConditionCFv",void*)(c)); P("c prev %x",F(u32,"GetPreviousSendingTime__" NS "9ConditionCFPL",void*,s64*)(c,&t)); P(" %llx\n",t);
  u32 d[4]; F(void*,"__ct__" NS "10DrcManagerFv",void*)(d); F(void,"Initialize__" NS "10DrcManagerFRQ3_2nn2sl12ITransferrerRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl13ITimeAccessor",void*,void*,void*,void*)(d,TR,ST,T); P("c x %x\n",F(u32,"CancelTransfer__" NS "10DrcManagerFv",void*)(d)); P("c x %x\n",F(u32,"Transfer__" NS "10DrcManagerFRCQ3_2nn2sl16TransferableInfobT2",void*,void*,int,int)(d,d,1,0)); P("c x %x\n",F(u32,"Transfer__" NS "10DrcManagerFRCQ3_2nn2sl16TransferableInfobQ4_2nn2sl12ITransferrer12TransferMode",void*,void*,int,int)(d,d,0,2));
  Set s0=set; s64 n0=NOW; u32*k=MEMAllocFromDefaultHeapEx(KNS,64); for(int i=0;i<150;i++){ memset(k,0,KNS); if(R(8))k[0]=i+1; k[9]=!R(8); set.push=R(5)!=0;set.ad=R(6)!=0;set.led=R(2);set.iv=R(1000);set.slot=rnd()<<16|rnd(); NOW=n0+(s64)R(200*3600)*1000000000; u8 sent=9; int a=R(2),b=R(3)==0; s64 pv=NOW-(s64)R(100000)*1000000000; u32 r=F(u32,"PushNotification__" NS "10DrcManagerFPbPCQ3_2nn2sl18KillerNotificationbT3L",void*,u8*,void*,int,int,s64)(d,&sent,k,a,b,pv); P("c push%d %x %d\n",i,r,sent);} set=s0;NOW=n0; MEMFreeToDefaultHeap(k);P("c alloc %d\n",nalloc);}
static u64 rid(int n){return 0x0005000010100000ull+R(n);}
static void rti(TI*t,int n){static const u32 md[]={0,0,3,2,7,63,64},ty[]={0x80000000,0x80000000,0x80000000,0x90000001,0x0800000E}; memset(t,0,32); t->id=rid(n);t->type=ty[R(5)];t->media=md[R(7)];t->kind=R(6);t->time=R(6)?NOW-(s64)R(40)*3600000000000ll+(R(20)==0)*90000000000000ll:0;}
static u32 tc[14];
static void initTLC(MS*s,int a,int b,int c){F(void*,"__ct__" NS "14TitleListCacheFv",void*)(tc); P("c tlc %x\n",F(u32,"Initialize__" NS "14TitleListCacheFiN21RQ3_2nn2sl18ITitleListAccessorRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IInstalledTitleListAccessorRQ3_2nn2sl24IDiscCachedTitleAccessorRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl17IMetaInfoAccessor",void*,int,int,int,void*,void*,void*,void*,void*,void*,void*)(tc,a,b,c,OT,OL,OI,OD,s,T,OM));}
static void tlc(void){ static TI o[400]; static u8 st[400*32]; MS s={vtM,32,0,st}; s32 n; initTLC(&s,64,20,8);
  for(int it=0;it<250;it++){ int pool=8+R(40); 
    nT=0; for(int i=0;i<(int)(R(30));i++){TI t;rti(&t,pool); if(t.media==63||t.media==64)t.media=0; t.kind=0;t.time=0; int dup=0;for(int j=0;j<nT;j++)dup|=lT[j].id==t.id; if(!dup)lT[nT++]=t;}
    nI=0; for(int i=0;i<nT;i++)if(R(2)){lI[nI]=lT[i];lI[nI].kind=0;lI[nI++].time=NOW-(s64)R(1000)*1000000000;}
    for(int u=1;u<=12;u++){nL[u]=u<4?R(12):0;for(int i=0;i<nL[u];i++){rti(&lL[u][i],pool);lL[u][i].kind=0;}} nD=R(2); if(nD)rti(lD,pool);
    if(R(10)==0){s.count=R(20);for(u32 i=0;i<s.count;i++)rti((TI*)st+i,pool); P("c load %x\n",F(u32,"Load__" NS "14TitleListCacheFv",void*)(tc));}
    u32 r=R(3)?F(u32,"Update__" NS "14TitleListCacheFv",void*)(tc):F(u32,"UpdateIfNeeded__" NS "14TitleListCacheFv",void*)(tc); memset(o,0,sizeof o); F(void,"Get__" NS "14TitleListCacheFPQ3_2nn2sl9TitleInfoPiiT3",void*,void*,s32*,int,int)(tc,o,&n,0,400); u32 cc=0;for(int i=0;i<n;i++)cc=cc*31+crc(&o[i],20)+crc(&o[i].time,8); P("c up%d %x %d %08x\n",it,r,n,cc);
    if(strstr(script,"dump")) {P("c  pool %d\n",pool);for(int i=0;i<n;i++)P("c  %llx %x %d %d %llx\n",o[i].id,o[i].type,o[i].media,o[i].kind,o[i].time);}
  } P("c st %x\n",F(u32,"Store__" NS "14TitleListCacheFv",void*)(tc)); F(void,"Get__" NS "14TitleListCacheFPQ3_2nn2sl9TitleInfoPiiT3",void*,void*,s32*,int,int)(tc,o,&n,5,3); P("c g %d %08x\n",n,crc(o,96)); F(void,"Get__" NS "14TitleListCacheFPQ3_2nn2sl9TitleInfoPiiT3",void*,void*,s32*,int,int)(tc,o,&n,900,3); P("c g %d\n",n);
  for(int i=0;i<30;i++){nL[1]=R(100);nL[2]=R(100);for(int u=1;u<3;u++)for(int j=0;j<nL[u];j++)rti(&lL[u][j],30); int m=10+R(100),pu=R(80)+1; P("c mg %x",F(u32,"GetMergedLaunchedTitleList__Q2_2nn2slFPQ3_2nn2sl9TitleInfoPiiT3RCQ3_2nn2sl26ILaunchedTitleListAccessor",void*,s32*,int,int,void*)(o,&n,m,pu,OL)); u32 cc=0;for(int j=0;j<n;j++)cc=cc*31+crc(&o[j].time,8); P(" %d %08x\n",n,cc); if(strstr(script,"dump"))for(int j=0;j<n;j++)P("c  %llx %x %d %d %llx\n",o[j].id,o[j].type,o[j].media,o[j].kind,o[j].time);}
  F(void,"Finalize__" NS "14TitleListCacheFv",void*)(tc); P("c alloc %d\n",nalloc);}
static void qs(void){ static TI o[40],st[400]; MS s={vtM,32,0,(u8*)st}; s32 n; for(int it=0;it<200;it++){ int pool=5+R(40); nT=R(30);for(int i=0;i<nT;i++)rti(&lT[i],pool); nB=R(3)?0:R(6);for(int i=0;i<nB;i++)rti(&lB[i],pool); nPr=R(4);for(int i=0;i<nPr;i++)rti(&lP[i],pool); for(int i=0;i<10;i++)rti(&lF[i],pool); wl.nt=R(3);wl.types[0]=0x80000000;wl.types[1]=0x90000001;wl.ni=R(6);for(int i=0;i<6;i++)wl.ids[i]=rid(pool);
    memset(o,0,sizeof o); n=-1; u32 r=it&1?F(u32,"SelectQuickStartAppications__" NS "4coreFPQ3_2nn2sl9TitleInfoPiiPCQ3_2nn2sl9TitleInfoT3T4T3T4T3PCQ3_2nn2sl9WhiteList",void*,s32*,int,void*,int,void*,int,void*,int,void*)(o,&n,10,lT,nT,lF,10,lP,nPr,&wl):F(u32,"SelectQuickStartAppications__" NS "4coreFPQ3_2nn2sl9TitleInfoPiiPCQ3_2nn2sl9TitleInfoT3T4T3T4T3PCQ3_2nn2sl9WhiteListT4T3",void*,s32*,int,void*,int,void*,int,void*,int,void*,void*,int)(o,&n,10,lT,nT,lF,10,lP,nPr,&wl,lB,nB); P("c qs%d %x %d %08x\n",it,r,n,crc(o,sizeof o));}
  initTLC(&s,100,20,8); u32 q[7]; F(void*,"__ct__" NS "29QuickStartApplicationSelectorFv",void*)(q); F(void,"Initialize__" NS "29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl18IBlackListAccessor",void*,void*,void*,void*,void*,void*,void*)(q,OP,OF,W,tc,ST,OB);
  for(int it=0;it<40;it++){int pool=5+R(40); s.count=R(60);for(u32 i=0;i<s.count;i++)rti(&st[i],pool); F(u32,"Load__" NS "14TitleListCacheFv",void*)(tc); nPr=R(4);for(int i=0;i<nPr;i++)rti(&lP[i],pool); memset(o,0,sizeof o); P("c sel %x",F(u32,"Select__" NS "29QuickStartApplicationSelectorFPQ3_2nn2sl9TitleInfoi",void*,void*,int)(q,o,10)); P(" %08x\n",crc(o,sizeof o));} P("c alloc %d\n",nalloc);}
#define KC 0xAE568
static void rkn(u8*k,int i,int pool){ memset(k,0,KNS); *(u32*)k=1+R(40); *(s64*)(k+16)=NOW-(s64)R(100)*3600000000000ll; k[24]=!R(12); *(u32*)(k+32)=R(3)?0:R(3); *(u64*)(k+40)=rid(pool); *(u32*)(k+2096)=R(3); *(u32*)(k+100)=i; u8*c=k+KC; *(u32*)(c+248)=R(3);
  if(!R(4)){c[0]=1;*(s64*)(c+8)=NOW-(s64)R(50)*3600000000000ll+R(3)*36000000000000ll;*(s64*)(c+16)=NOW+(s64)R(50)*3600000000000ll-R(3)*36000000000000ll;} if(!R(3)){c[24]=1;*(u32*)(c+28)=R(200);} if(!R(4)){c[32]=1;*(u32*)(c+36)=R(40);*(u32*)(c+40)=20+R(40);*(u32*)(c+44)=R(4);} if(!R(5)){c[104]=1;c[105]=R(2);*(u32*)(c+108)=R(30);} if(!R(6))c[112]=1; if(!R(8)){c[120]=1;*(u32*)(c+124)=1+R(12);} if(!R(8))c[132]=1;
  if(!R(4)){c[144]=1;*(u32*)(c+148)=R(3);*(u32*)(c+152)=R(8)?R(2):2;for(int j=0;j<2;j++){*(u64*)(c+160+16*j)=rid(pool);*(u32*)(c+168+16*j)=R(9)?R(2):2;}} if(!R(4)){c[192]=1;*(u32*)(c+196)=R(3);*(u32*)(c+200)=R(8)?R(2):2;*(s64*)(c+208)=NOW-(s64)R(40)*3600000000000ll;for(int j=0;j<2;j++){*(u64*)(c+216+16*j)=R(4)?rid(pool):0x0005001010040000ull+R(3);*(u32*)(c+224+16*j)=R(9)?R(2):2;}} }
static void kn(void){ static u8 st[400*32]; MS s={vtM,32,0,st},ks={vtM,KNS,0,0}; kns=MEMAllocFromDefaultHeapEx(KNS*8,64); u8*o=MEMAllocFromDefaultHeapEx(KNS,64); ks.d=MEMAllocFromDefaultHeapEx(KNS,64); ks.count=1; memset(ks.d,0,KNS); TI t; Set s0=set;
  initTLC(&s,100,20,8); u32 q[9]; F(void*,"__ct__" NS "26KillerNotificationSelectorFv",void*)(q); void*m=F(void*,"__ct__" NS RI "Fv",void*)(0); F(void,"Initialize__" NS RI "FRQ3_2nn2sl13ITimeAccessor",void*,void*)(m,T); F(u32,"LoadInitial__" NS RI "Fv",void*)(m); static struct{u32 id,p;s64 t;u32 a,b;}r[20];
  F(void,"Initialize__" NS "26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl40IKillerNotificationTransferRecordManager",void*,void*,void*,void*,void*,void*,void*,void*,void*)(q,OL,KA,tc,&ks,ST,AC,T,m);
  for(int i=0;i<20;i++){r[i].id=i*2;r[i].t=(NOW-(s64)R(100)*3600000000000ll)/1000000;} F(u32,"RegisterRecords__" NS RI "FPCQ3_2nn2sl32KillerNotificationTransferRecordUi",void*,void*,u32)(m,r,20);
  for(int it=0;it<300;it++){ int pool=3+R(12); set.ad=R(6)!=0;set.dl=R(2); s.count=R(30);for(u32 i=0;i<s.count;i++)rti((TI*)st+i,pool); F(u32,"Load__" NS "14TitleListCacheFv",void*)(tc); for(int u=1;u<=12;u++){nL[u]=u<3?R(12):0;for(int i=0;i<nL[u];i++){rti(&lL[u][i],pool);if(!R(5))lL[u][i].id=0x0005001010040000ull+R(300);}}
    ai.n=1+R(3);for(u32 i=0;i<ai.n;i++){ai.a[i].net=R(4)!=0;ai.a[i].age=R(50);ai.a[i].gen=R(3);ai.a[i].addr=R(3)?0:0x120A0000;ai.a[i].mail=R(2);ai.a[i].m=1+R(12);ai.a[i].d=1+R(28);ai.a[i].y=2000;} nkn=R(8)+1;if(nkn>8)nkn=8;for(int i=0;i<nkn;i++)rkn(kns+i*KNS,i,pool); *(u32*)ks.d=1+R(40);
    u8 ch=9; memset(&t,0xEE,32); u32 res=F(u32,"Select__" NS "26KillerNotificationSelectorFPQ3_2nn2sl18KillerNotificationPQ3_2nn2sl9TitleInfoPb",void*,void*,void*,u8*)(q,o,&t,&ch); P("c kn%d %x %x %d %d %08x\n",it,res,*(u32*)o,*(u32*)(o+100),ch,crc(&t,32));}
  set=s0; nT=5; for(int i=0;i<5;i++){rti(&lT[i],3);} s32 b=0; for(int it=0;it<40;it++){for(int i=0;i<4;i++)rkn(kns+i*KNS,i,3); P("c cpr %x",F(u32,"__CPR196__SelectKillerNotification__" NS "4coreFPQ3_2nn2sl9TitleInfoPQ3_2nn2sl18KillerNotificationPCQ3_2nn2slJ51JiPCQ3_2nn2slJ71JT4T5RCQ3_2nn2sl7SettingRCQ3_2nn2sl11AccountInfoT3T4L",void*,void*,void*,int,void*,int,void*,void*,void*,void*,int,s64)(&t,o,lT,5,kns,4,ks.d,&set,&ai,lL[1],nL[1],NOW)); P(" %x %d\n",*(u32*)o,*(u32*)(o+100)); b++;}
  for(int it=0;it<12;it++){u8*k=kns;for(int i=0;i<200;i++)k[KC+i]=0;*(u32*)(k+KC+248)=it%4;u8*c=k+KC;*(u32*)(c+48)=R(4);for(int j=0;j<2;j++){u8*e=c+56+24*j;*(u64*)e=rid(9);e[8]=R(2);*(u32*)(e+12)=R(2);e[16]=R(2);*(u32*)(e+20)=R(2);} memset(o,0,KNS); P("c cv %x",F(u32,"__CPR107__ConvertKillerNotificationStructure__Q2_2nn2slFPQ3_2nn2sl18KillerNotificationRCQ3_2nn2slJ56J",void*,void*)(o,k)); P(" %08x\n",crc(o+KC,512)); P("c csk %x\n",F(u32,"ConvertSerializedKillerNotification__Q2_2nn2slFPvUiiT3T2N23PCv",void*,u32,int,int,u32,int,int,void*)(o,1,1,it<10?1:it-10,KNS,1,1,k)); P("c %08x\n",crc(o+KC,512)); u8 em=9; F(u32,"__CPR81__CheckEmptyValue__" NS "18KillerNotificationSFPbPCQ3_2nn2slJ26J",u8*,void*)(&em,o); P("c em %d\n",em);} 
  F(void,"__CPR76__GetEmptyValue__" NS "18KillerNotificationSFPQ3_2nn2slJ24J",void*)(o); u8 em=9; P("c em %x",F(u32,"__CPR81__CheckEmptyValue__" NS "18KillerNotificationSFPbPCQ3_2nn2slJ26J",u8*,void*)(&em,o)); P(" %d\n",em);P("c alloc %d\n",nalloc);}
static void cache(void){ static u8 a[320],c[32]; MS q={vtM,32,0,a},k={vtM,KNS,0,0},j={vtM,32,0,c}; k.d=MEMAllocFromDefaultHeapEx(KNS,64); u32 m[3]; u8*o=MEMAllocFromDefaultHeapEx(KNS,64); TI t,ts[10]; F(void*,"__ct__" NS "12CacheManagerFv",void*)(m); F(void,"Initialize__" NS "12CacheManagerFRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationT1",void*,void*,void*,void*)(m,&q,&k,&j);
  #define G memset(ts,1,320);memset(&t,1,32);memset(o,1,KNS); P("c get %x",F(u32,"Get__" NS "12CacheManagerFPQ3_2nn2sl9TitleInfoiPQ3_2nn2sl18KillerNotificationT1",void*,void*,int,void*,void*)(m,ts,10,o,&t)); P(" %08x %08x %08x\n",crc(ts,320),crc(o,KNS),crc(&t,32));
  G P("c setup %x\n",F(u32,"SetupInitialCache__" NS "12CacheManagerFv",void*)(m)); G for(int i=0;i<10;i++)rti(&ts[i],30); rkn(o,1,30); rti(&t,30); P("c store %x\n",F(u32,"Store__" NS "12CacheManagerFPCQ3_2nn2sl9TitleInfoiRCQ3_2nn2sl18KillerNotificationRCQ3_2nn2sl9TitleInfo",void*,void*,int,void*,void*)(m,ts,10,o,&t)); G P("c setup %x\n",F(u32,"SetupInitialCache__" NS "12CacheManagerFv",void*)(m)); j.count=0; G q.count=5; G q.count=12; G
  u32 ic[6]; u8*ib=MEMAllocFromDefaultHeapEx(0x100AC*3,64); MS is={vtM,0x100AC,0,MEMAllocFromDefaultHeapEx(0x100AC*3,64)}; F(void*,"__ct__" NS "14TitleIconCacheFv",void*)(ic); F(void,"Initialize__" NS "14TitleIconCacheFiRQ3_2nn2sl17IIconInfoAccessorRQ3_2nn2sl38ISerializer__tm__19_Q3_2nn2sl8IconInfoRQ3_2nn2sl16ISettingAccessor",void*,int,void*,void*,void*)(ic,3,IC,&is,ST);
  #define IG memset(ib,9,0x100AC*3); P("c icg %x",F(u32,"Get__" NS "14TitleIconCacheCFPQ3_2nn2sl8IconInfoi",void*,void*,int)(ic,ib,3)); P(" %08x\n",crc(ib,0x100AC*3));
  P("c icl %x\n",F(u32,"Load__" NS "14TitleIconCacheFv",void*)(ic)); IG P("c icu %x\n",F(u32,"Update__" NS "14TitleIconCacheFPCQ3_2nn2sl9TitleInfoi",void*,void*,int)(ic,ts,3)); IG P("c ics %x\n",F(u32,"Store__" NS "14TitleIconCacheCFv",void*)(ic)); P("c icu %x\n",F(u32,"Update__" NS "14TitleIconCacheFPCQ3_2nn2sl9TitleInfoi",void*,void*,int)(ic,ts+4,2)); IG P("c icl %x\n",F(u32,"Load__" NS "14TitleIconCacheFv",void*)(ic)); IG is.count=2; P("c icl %x\n",F(u32,"Load__" NS "14TitleIconCacheFv",void*)(ic)); IG F(void,"__dt__" NS "14TitleIconCacheFv",void*,int)(ic,2); P("c alloc %d\n",nalloc);}
static char b64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void hex(const char*n,u8*p,u32 z){for(u32 i=0;i<z;i+=48){char s[80];int k=0;for(u32 j=0;j<48;j+=3){u32 v=p[i+j]<<16|p[i+j+1]<<8|p[i+j+2];s[k++]=b64[v>>18];s[k++]=b64[v>>12&63];s[k++]=b64[v>>6&63];s[k++]=b64[v&63];}s[k]=0;P("c %s %s\n",n,s);}}
static void icon(u8*o,int i){tga(o,(i*67)&255,(i*41+60)&255,(i*23+90)&255,255);for(int y=0;y<128;y++)for(int x=0;x<128;x++){u8*p=o+18+(y*128+x)*4;p[0]=(p[0]*x)>>7;p[1]=(p[1]*y)>>7;p[2]=(p[2]*(x+y))>>8;}for(int y=0;y<128;y++)for(int x=0;x<128;x++)if(x<4||y<8){o[18+(y*128+x)*4]=x<4?255:0;o[19+(y*128+x)*4]=0;o[20+(y*128+x)*4]=y<8?255:0;}}
static void img(void){ int acc=strstr(script,"acc3")?3:strstr(script,"acc10")?10:1; u8*mi[12];const u8*tt[10]; const u16*nm[10]; static u16 names[10][64]; static u8 g[85896+64]__attribute__((aligned(64))),g1[211294+64]__attribute__((aligned(64))),g2[73614+64]__attribute__((aligned(64)));
  for(int i=0;i<12;i++){mi[i]=MEMAllocFromDefaultHeapEx(0x1002C,64);icon(mi[i],i+20);} for(int i=0;i<10;i++){tt[i]=MEMAllocFromDefaultHeapEx(0x100AC,64);icon((u8*)tt[i],i);nm[i]=names[i];} for(int k=0;k<10;k++){const char*z="Name 0 of a title";for(int i=0;z[i];i++)names[k][i]=z[i];names[k][5]+=k;}
  u8*bn=MEMAllocFromDefaultHeapEx(290000,64); memset(bn,0,290000); for(int i=0;i<768;i++)bn[i]=i/3; for(int i=1024;i<290000;i++)bn[i]=(i>>4)&255;
  P("c at %p\n",S("CreateAccountSelectSceneImage__" NS "4coreFPvPPCvi"));
  P("c acc %x\n",F(u32,"CreateAccountSelectSceneImage__" NS "4coreFPvPPCvi",void*,void*,int)(g,mi,acc)); P("c qs %x\n",F(u32,"CreateQuickStartSceneImages__" NS "4coreFPvT1PPCvPPCwiT3T5PCv",void*,void*,void*,void*,int,void*,int,void*)(g1,g2,tt,nm,10,mi,acc,strstr(script,"nobanner")?0:bn));
  hex("A",g,85896); hex("Q",g1,211294); hex("T",g2,73614); P("c alloc %d\n",nalloc);}
typedef struct{u32 base,pos,fill;u8*buf;u32 size;s32 err;VT*v;const char*d;u32 n,at;u8 b[1024];}IS;
static void isD(IS*t,int f){} static u32 isR(IS*t,u8*o,u32 n){u32 k=t->n-t->at;if(k>n)k=n;if(strstr(script,"small")&&k>7)k=7;memcpy(o,t->d+t->at,k);t->at+=k;return k;} static u32 isC(IS*t){return 1;} static u8* isB(IS*t,u32*z){*z=1024;return t->b;} static u32 isS(IS*t,u32 n){u32 k=t->n-t->at;if(k>n)k=n;t->at+=k;return k;}
static VT vtIS[]={{0},{0,0,isD},{0,0,isR},{0,0,isC},{0,0,isB},{0,0,isS},{0}};
static void xml(void){ char*x=script; u32*o=MEMAllocFromDefaultHeapEx(KNS,64); static IS t; int k=0; while((x=strstr(x,"@@"))){x+=2;char*e=strstr(x,"@@");if(!e)break; memset(&t,0,sizeof t);t.v=vtIS;t.d=x;t.n=e-x; memset(o,0xEE,KNS); u32 r=F(u32,"ReadKillerNotificationXml__Q2_2nn2slFPQ3_2nn2sl18KillerNotificationPQ3_2nn4nlib11InputStream",void*,void*)(o,&t);
  P("c == %d %x\n",k++,r); if(!(r&0x80000000)){u8*c=(u8*)o; for(u32 i=0;i<KNS;i+=4)if(o[i/4]&&(i<2100||i>=KC))P("c %s%x %08x\n",i>=KC?"C+":"",i>=KC?i-KC:i,o[i/4]); P("c img %08x %08x %08x\n",crc(c+2100,342624),crc(c+344724,78944),crc(c+423668,290416));} x=e;} P("c alloc %d\n",nalloc);}
int main(){ OSDynLoad_Acquire("nn_sl.rpl",&lib); FSInit(); cl=MEMAllocFromDefaultHeapEx(sizeof(FSClient),64); bl=MEMAllocFromDefaultHeapEx(sizeof(FSCmdBlock),64); FSAddClient(cl,-1); FSInitCmdBlock(bl); { OSDynLoad_Module sv; OSDynLoad_Acquire("nn_save.rpl",&sv); s32(*f)(void)=0; OSDynLoad_FindExport(sv,OS_DYNLOAD_EXPORT_FUNC,"SAVEInit",(void**)&f); P("c save %d\n",f()); P("c mk %d\n",FSMakeDir(cl,bl,"/vol/save/common",-1)); }
  P("c init %x\n",F(u32,"Initialize__Q2_2nn2slFPFUiT1_PvPFPv_v",void*,void*)(al,fr)); nalloc=0;
  if(strstr(script,"streams"))streams(); if(strstr(script,"serial"))ser(); if(strstr(script,"db"))db(); if(strstr(script,"recs"))recs(); if(strstr(script,"cond"))cond(); if(strstr(script,"tlc"))tlc(); if(strstr(script,"qs"))qs(); if(strstr(script,"kn"))kn(); if(strstr(script,"cache"))cache(); if(strstr(script,"img"))img(); if(strstr(script,"xmltest"))xml();
  P("rc: end\n"); return 0;}
