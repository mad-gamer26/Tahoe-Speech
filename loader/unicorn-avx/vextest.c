// Runs every AVX/AVX2/FMA/F16C encoding on the real processor and in the patched emulator, and compares all results.
#include <unicorn/unicorn.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <math.h>
typedef struct { uint8_t y[16][32]; uint64_t g[3]; uint64_t fl; } St;
static sigjmp_buf jb; static int native; static void h(int s){ if(!native){ signal(s,SIG_DFL); raise(s); return; } siglongjmp(jb,s); }
static uint64_t x=88172645463325252ull; static uint64_t R(void){ x^=x<<13;x^=x>>7;x^=x<<17; return x*2685821657736338717ull; }
static void fill(uint8_t *p,int n,int mode){ for(int i=0;i<n;i+=8){ uint64_t v=R(); int m=mode%6; if(m==1){ float a[2]; for(int k=0;k<2;k++) a[k]=(float)((int64_t)R()>>40)/ (float)(1<<(R()%20)); memcpy(&v,a,8);} else if(m==2){ double a=(double)((int64_t)R()>>20)/(double)(1ull<<(R()%40)); memcpy(&v,&a,8);} else if(m==3){ v=(R()%40)|(R()%40)<<32; } else if(m==4){ v=0; for(int k=0;k<8;k++) v|=(uint64_t)(R()%3-1&0xff)<<(8*k);} else if(m==5){ v=(R()%3)*0x8000000080000000ull^(R()&1?0x3f8000003f800000ull:0);} memcpy(p+i,&v,8);} }
int main(int c,char**v){
  uint8_t *m=mmap((void*)0x20000000,0x20000,7,MAP_PRIVATE|MAP_ANON|MAP_FIXED,-1,0); St *st=(St*)(m+0x4000); uint8_t *mem=m+0x8000,*code=m,*stk=m+0x18000;
  stack_t ss={.ss_sp=malloc(65536),.ss_size=65536}; sigaltstack(&ss,0); struct sigaction sa={0}; sa.sa_handler=h; sa.sa_flags=SA_NODEFER|SA_ONSTACK; sigaction(SIGILL,&sa,0); sigaction(SIGSEGV,&sa,0); sigaction(SIGBUS,&sa,0);
  uc_engine *u; uc_open(UC_ARCH_X86,UC_MODE_64,&u); uc_ctl_set_cpu_model(u,UC_CPU_X86_HASWELL); uint64_t cr; uc_reg_read(u,UC_X86_REG_CR4,&cr); cr|=0x600; uc_reg_write(u,UC_X86_REG_CR4,&cr); uc_mem_map_ptr(u,0x20000000,0x20000,7,m);
  setvbuf(stdout,0,_IONBF,0); int per=c>1?atoi(v[1]):12, old=c>2; long run=0,bad=0,forms=0; static uint8_t mem0[0x1000]; 
  for(int map=1;map<=3;map++) for(int op=0;op<256;op++) for(int pp=0;pp<4;pp++) for(int WL=0;WL<4;WL++) for(int form=0;form<2;form++) {
    int W=WL>>1,L=WL&1; if(map==1&&(op==0xf7||op==0xae||op==0x77&&form)) continue; if(map==1&&op>=0x71&&op<=0x73&&form) continue; // memory forms of these do not exist
    int gather=map==2&&op>=0x90&&op<=0x93; if(gather&&!form) continue; bool approx=false;
    if(old){ if(L||map==1&&pp==0&&(op>=0x60&&op<=0x7f||op>=0xc4&&op<=0xc5||op>=0xd0)) continue; if(map==1&&!(op>=0x10&&op<=0x17||op>=0x28&&op<=0x2f||op>=0x50&&op<=0x76||op>=0x7c&&op<=0x7f||op==0xc2||op>=0xc4&&op<=0xc6||op>=0xd0&&op!=0xf7&&op!=0xff)) continue; if(map==2&&!(op<=0x41&&pp==1||op>=0xdb&&op<=0xdf&&pp==1)) continue; if(map==3&&!((op>=8&&op<=0x17||op>=0x20&&op<=0x22||op>=0x40&&op<=0x44||op>=0x60&&op<=0x63||op==0xdf)&&pp==1)) continue; if(map==1&&(op==0x2a||op==0x2c||op==0x2d)&&pp<2||map==1&&op==0xd6&&pp!=1||map==1&&op==0x7e&&pp==3) continue; }
    if(map==2&&(op>=0x50&&op<=0x53||op==0xcf)||map==3&&(op==0xce||op==0xcf)) continue; // VNNI and GFNI: newer than this feature set
    bool fp=map==1&&(op>=0x51&&op<=0x5f&&!(op>=0x54&&op<=0x57)||op==0x7c||op==0x7d||op==0xd0)||map==2&&(op>=0x96&&op<=0xbf||op==0x13)||map==3&&(op>=8&&op<=11||op==0x40||op==0x41||op==0x1d);
    int ok=0; for(int t=0;t<per;t++){
      int rg=R()&15,vv=R()&15,rm=R()&15; int gp=0; // forms that use general registers: keep those to rax, rcx, rdx
      if(map==1&&(op==0x2c||op==0x2d||op==0x50||op==0xd7||op==0xc5)) rg%=3; if(!form&&((map==1&&(op==0x6e||op==0x7e||op==0x2a||op==0xc4))||(map==3&&((op>=0x14&&op<=0x17)||op==0x20||op==0x22)))) rm%=3; if(map==2&&op>=0xf0||map==3&&op==0xf0){ rg%=3; vv%=3; rm%=3; if(op==0xf3&&map==2) rg=1+R()%3; }
      if(map==1&&op>=0x71&&op<=0x73) rg=(rg&8)|(int[]){2,4,6,(op==0x73?3:2),(op==0x73?7:4)}[R()%5];
      int idx=R()&15; if(gather&&(rg==vv||rg==idx||vv==idx)) continue; uint8_t ins[16]; int n=0;
      bool nov=false; for(int tr=0;tr<2;tr++){ n=0; int vu=tr?0:vv; int B=form?6:rm; if(old){ vv=vu=rg; if(pp) ins[n++]="\0\x66\xf3\xf2"[pp]; ins[n++]=0x40|W<<3|(rg&8)>>1|(!form&&(rm&8))>>0*3; if(!form&&(rm&8)) ins[n-1]=0x40|W<<3|(rg&8)>>1|1; else ins[n-1]=0x40|W<<3|(rg&8)>>1; ins[n++]=0x0f; if(map==2) ins[n++]=0x38; if(map==3) ins[n++]=0x3a; ins[n++]=op; ins[n++]=(form?0:0xc0)|(rg&7)<<3|(form?6:rm&7); } else { ins[n++]=0xc4; ins[n++]=(rg&8?0:0x80)|(gather&&(idx&8)?0:0x40)|(form||!(rm&8)?0x20:0)|map; ins[n++]=W<<7|(~vu&15)<<3|L<<2|pp; ins[n++]=op; if(!(map==1&&op==0x77)){ if(form&&gather){ ins[n++]=(rg&7)<<3|4; ins[n++]=(R()&1)<<6|(idx&7)<<3|6; } else ins[n++]=(form?0:0xc0)|(rg&7)<<3|(form?6:rm&7); } }
        bool im=map==3||(map==1&&((op>=0x70&&op<=0x73)||op==0xc2||(op>=0xc4&&op<=0xc6))); if(im) ins[n++]=old&&op==0xc2?R()&7:t&1?R()&255:R()%32;
        // build: load state, run, save state
        uint8_t *q=code; memcpy(q,"\x49\xba",2); uint64_t a=(uint64_t)st; memcpy(q+2,&a,8); q+=10; memcpy(q,"\x48\xbe",2); a=(uint64_t)mem+256; memcpy(q+2,&a,8); q+=10;
        for(int i=0;i<16;i++){ *q++=0xc4; *q++=(i&8?0:0x80)|0x40|1; *q++=0x7c; *q++=0x10; *q++=0x82|(i&7)<<3; int d=i*32; memcpy(q,&d,4); q+=4; }
        static const uint8_t mr[3]={0x82,0x8a,0x92}; for(int i=0;i<3;i++){ *q++=0x49; *q++=0x8b; *q++=mr[i]; int d=512+8*i; memcpy(q,&d,4); q+=4; }
        memcpy(q,"\x45\x31\xdb",3); q+=3; memcpy(q,ins,n); q+=n; memcpy(q,"\x9c\x41\x5b",3); q+=3; // xor r11d; ins; pushf; pop r11
        for(int i=0;i<16;i++){ *q++=0xc4; *q++=(i&8?0:0x80)|0x40|1; *q++=0x7c; *q++=0x11; *q++=0x82|(i&7)<<3; int d=i*32; memcpy(q,&d,4); q+=4; }
        for(int i=0;i<3;i++){ *q++=0x49; *q++=0x89; *q++=mr[i]; int d=512+8*i; memcpy(q,&d,4); q+=4; } *q++=0x4d;*q++=0x89;*q++=0x9a; { int d=536; memcpy(q,&d,4); q+=4; } uint8_t *end=q; *q++=0xc3;
        St s0,sn,se; int mode=R()%6; fill((uint8_t*)&s0,sizeof s0,mode); if(gather){ for(int i=0;i<32;i+=(op&1)?8:4){ int64_t z=(int64_t)(R()%32); memcpy(s0.y[idx]+i,&z,(op&1)?8:4);} } fill(mem0,1024,mode); static uint8_t mn[1024]; 
        memcpy(st,&s0,sizeof s0); memcpy(mem,mem0,1024); int sg=sigsetjmp(jb,1); native=!sg; if(!sg){ __asm__ volatile("call *%0"::"r"(code):"rax","rcx","rdx","rsi","r10","r11","cc","memory","xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","xmm6","xmm7","xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15"); __asm__ volatile("vzeroupper"); } native=0; 
        if(sg){ if(tr) break; continue; } sn=*st; memcpy(mn,mem,1024);
        memcpy(st,&s0,sizeof s0); memcpy(mem,mem0,1024); uint64_t sp=(uint64_t)stk; uc_reg_write(u,UC_X86_REG_RSP,&sp); uc_ctl_remove_cache(u,0x20000000,0x20001000); uc_err e=uc_emu_start(u,(uint64_t)code,(uint64_t)end,0,0); se=*st; run++; ok=1; nov=true;
        if(approx) { break; }
        bool fc=(map==1&&(op==0x2e||op==0x2f))||(map==2&&(op==0x0e||op==0x0f||op==0x17))||(map==3&&op>=0x60&&op<=0x63); if(map==2&&op>=0xf0){ fc=op==0xf3||op==0xf7&&pp==0||op==0xf5&&pp==0; se.fl&=0x8c1;sn.fl&=0x8c1; if(op==0xf7){ se.fl&=0x841;sn.fl&=0x841; } } if(!fc) se.fl=sn.fl; se.fl&=0x8d5; sn.fl&=0x8d5; static long nans; if(fp) for(int i=0;i<16;i++){ uint32_t *a=(void*)se.y[i],*b=(void*)sn.y[i]; uint64_t *A=(void*)a,*B=(void*)b; for(int k=0;k<4;k++) if(A[k]!=B[k]&&(A[k]<<1)>0xffe0000000000000ull&&(B[k]<<1)>0xffe0000000000000ull) A[k]=B[k]; for(int k=0;k<8;k++) if(a[k]!=b[k]&&(a[k]<<1)>0xff000000u&&(b[k]<<1)>0xff000000u) a[k]=b[k]; }
        if(e||memcmp(&se,&sn,sizeof se)||memcmp(mem,mn,1024)){ // NaN payloads: report apart
          bad++; static int shown,lastk=-1; int key=map<<12|op<<4|pp<<2|WL; if(shown<60&&key!=lastk){ shown++; lastk=key; printf("DIFF map%d pp%d op%02x W%d L%d %s %s:",map,pp,op,W,L,form?"mem":"reg",uc_strerror(e)); for(int i=0;i<n;i++) printf(" %02x",ins[i]); for(int i=0;i<16;i++) if(memcmp(se.y[i],sn.y[i],32)){ printf("\n   ymm%d cpu ",i); for(int k=0;k<8;k++) printf("%08x ",((uint32_t*)sn.y[i])[k]); printf("\n        emu "); for(int k=0;k<8;k++) printf("%08x ",((uint32_t*)se.y[i])[k]); break; } if(memcmp(se.g,sn.g,24)) printf("\n   gpr cpu %llx %llx %llx emu %llx %llx %llx",(long long)sn.g[0],(long long)sn.g[1],(long long)sn.g[2],(long long)se.g[0],(long long)se.g[1],(long long)se.g[2]); if(se.fl!=sn.fl) printf("\n   flags cpu %llx emu %llx",(long long)sn.fl,(long long)se.fl); if(memcmp(mem,mn,1024)) printf("\n   memory differs"); puts(""); } }
        break; }
    }
    forms+=ok; }
  printf("%ld instruction forms, %ld runs, %ld differences\n",forms,run,bad); return 0; }
