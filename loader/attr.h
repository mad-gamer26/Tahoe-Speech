// getattrlist family: file attributes packed the way macOS packs them (included by kern.c)
typedef struct { u8 *o; u32 n; u8 *var; u32 vn; u32 fix[24][2]; int nf; } Pack;
static void pk(Pack *p,const void *d,u32 n){ memcpy(p->o+p->n,d,n); p->n+=n; }
static void pk4(Pack *p,u32 v){ pk(p,&v,4); }
static void pk8(Pack *p,u64 v){ pk(p,&v,8); }
static void pkref(Pack *p,const void *d,u32 n){ p->fix[p->nf][0]=p->n; p->fix[p->nf++][1]=p->vn; pk4(p,0); pk4(p,n); memcpy(p->var+p->vn,d,n); memset(p->var+p->vn+n,0,4); p->vn+=(n+3)&~3u; }
static u32 attr_pack(u8 *out,const u32 *al,u64 opt,const char *gp,struct stat *s,bool bulk){ // al: common volume directory file fork ; returns the full size
  static u8 var[16384]; Pack p={.o=out,.n=4,.var=var}; u32 cm=al[0],vo=al[1],di=al[2],fi=al[3],fk=al[4]; bool inval=opt&8,isd=S_ISDIR(s->st_mode); u32 ret[5]={0},rat=0; u64 z4[4]={0};
  bool pb=preboot(gp); u32 dev=pb?0x1000006:0x1000004; char nm[1024]; { const char *q=strrchr(gp,'/'); snprintf(nm,sizeof nm,"%s",q&&q[1]?q+1:gp); }
  struct stat ps; u64 par=2; { char b[1500],d[1500]; snprintf(d,sizeof d,"%s",gp); char *q=strrchr(d,'/'); if(q){ if(q==d) q[1]=0; else *q=0; if(!stat(real(d,b),&ps)) par=ps.st_ino; } }
  if(cm&0x80000000){ rat=p.n; p.n+=20; ret[0]|=0x80000000; }
  if(bulk&&(cm&0x20000000)){ pk4(&p,0); ret[0]|=0x20000000; }
  #define A(b) if((cm&(b))&&(ret[0]|=(b)))
  A(1) pkref(&p,nm,strlen(nm)+1);
  A(2) pk4(&p,dev); A(4) { pk4(&p,dev); pk4(&p,0x1a); }
  A(8) pk4(&p,S_ISREG(s->st_mode)?1:isd?2:S_ISBLK(s->st_mode)?3:S_ISCHR(s->st_mode)?4:S_ISLNK(s->st_mode)?5:S_ISSOCK(s->st_mode)?6:7); A(0x10) pk4(&p,0x1a);
  A(0x20) pk8(&p,(u32)s->st_ino); A(0x40) pk8(&p,(u32)s->st_ino); A(0x80) pk8(&p,(u32)par); A(0x100) pk4(&p,0);
  { time_t tt[3]={s->st_mtime,s->st_ctime,s->st_atime}; A(0x200) { pk8(&p,s->st_mtime); pk8(&p,0);} A(0x400) { pk8(&p,tt[0]); pk8(&p,0);} A(0x800) { pk8(&p,tt[1]); pk8(&p,0);} A(0x1000) { pk8(&p,tt[2]); pk8(&p,0);} A(0x2000) pk(&p,z4,16); }
  A(0x4000) pk(&p,z4,32); A(0x8000) pk4(&p,0); A(0x10000) pk4(&p,0); A(0x20000) pk4(&p,(s->st_mode&~0777)|0444|(s->st_mode&0111?0111:0)|(isd?0111:0)); A(0x40000) pk4(&p,0);
  if(cm&0x180000){} A(0x200000) pk4(&p,isd?5:4|(s->st_mode&0111?1:0));
  if(cm&0x400000){ if(inval) pkref(&p,"",0); } if(cm&0x800000){ if(inval) pk(&p,z4,16); } if(cm&0x1000000){ if(inval) pk(&p,z4,16); }
  A(0x2000000) pk8(&p,s->st_ino); A(0x4000000) pk8(&p,par); A(0x8000000) pkref(&p,gp,strlen(gp)+1);
  A(0x10000000) { pk8(&p,s->st_mtime); pk8(&p,0);} A(0x40000000) pk4(&p,0);
  if(vo){ ret[1]=vo&0x80000000; 
  #define V(b) if((vo&(b))&&(ret[1]|=(b)))
    V(1) pk4(&p,0x1a); V(2) pk4(&p,0x482b); V(4) pk8(&p,1ull<<38); V(8) pk8(&p,1ull<<37); V(0x10) pk8(&p,1ull<<37); V(0x20) pk8(&p,4096); V(0x40) pk8(&p,4096); V(0x80) pk4(&p,1048576); V(0x100) pk4(&p,100000); V(0x200) pk4(&p,90000); V(0x400) pk4(&p,10000); V(0x800) pk4(&p,0xffffffff);
    V(0x1000) pkref(&p,pb?"/System/Volumes/Preboot":"/",pb?24:2); V(0x2000) pkref(&p,pb?"Preboot":"Macintosh HD",pb?8:13); V(0x4000) pk4(&p,0x4c00d001); V(0x8000) pkref(&p,pb?"/dev/disk1s2":"/dev/disk1s1",13); V(0x10000) pk8(&p,0);
    V(0x20000) { u32 c[8]={0x2be8d7f|0x100,0x7ffff,0,0,0x3ffffff,0x7ffff,0,0}; pk(&p,c,32); } V(0x40000) { u8 id[16]={pb?2:1,2,3,4,5,6,0x47,8,0x89,10,11,12,13,14,15,16}; pk(&p,id,16); } V(0x800000) pk8(&p,1ull<<37);
    V(0x40000000) { u32 c[10]={0x5fffffff,0xffffffff,0x3f,0x3fff,0,0x5fffffff,0xffffffff,0x3f,0x3fff,0}; pk(&p,c,40); } }
  #define D(b) if((di&(b))&&(isd||inval)&&(!isd||(ret[2]|=(b))))
  D(1) pk4(&p,s->st_nlink); D(2) pk4(&p,isd&&s->st_nlink>2?s->st_nlink-2:0); D(4) pk4(&p,!strcmp(gp,"/")); D(8) pk8(&p,0); D(0x10) pk4(&p,4096); D(0x20) pk8(&p,isd?s->st_size:0);
  #define F(b) if((fi&(b))&&(!isd||inval)&&(isd||(ret[3]|=(b))))
  u64 sz=isd?0:s->st_size,al8=isd?0:s->st_blocks*512ull; F(1) pk4(&p,s->st_nlink); F(2) pk8(&p,sz); F(4) pk8(&p,al8); F(8) pk4(&p,4096); F(0x20) pk4(&p,0); F(0x200) pk8(&p,sz); F(0x400) pk8(&p,al8); F(0x1000) pk8(&p,0); F(0x2000) pk8(&p,0);
  if(opt&0x20){ // extended common attributes
  #define X(b) if((fk&(b))&&(ret[4]|=(b)))
    X(4) pkref(&p,gp,strlen(gp)+1); X(8) pk8(&p,0); X(0x10) pk8(&p,s->st_ino); X(0x20) pkref(&p,gp,strlen(gp)+1); X(0x40) pk4(&p,dev); X(0x80) { pk4(&p,dev); pk4(&p,0x1a); } X(0x100) pk8(&p,s->st_ino); X(0x200) pk8(&p,0); }
  if(rat) memcpy(out+rat,ret,20);
  for(int i=0;i<p.nf;i++) *(u32*)(out+p.fix[i][0])=p.n+p.fix[i][1]-p.fix[i][0];
  memcpy(out+p.n,var,p.vn); u32 full=p.n+p.vn; *(u32*)out=full; return full; }
static void sys_getattrlist(Call *c,const char *gp,struct stat *s,u64 al,u64 buf,u64 cap,u64 opt){
  static u8 o[32768]; u32 *l=G(u32,al); LOG(2,"getattrlist %s common %x volume %x directory %x file %x fork %x opt %llx\n",gp,l[1],l[2],l[3],l[4],l[5],(unsigned long long)opt); u32 n=attr_pack(o,l+1,opt,gp,s,false); if(cap<4) ERR(34); u32 k=n<cap?n:cap; if(!(opt&4)) *(u32*)o=k; memcpy(g2h(buf),o,k); RET(0); }
static void sys_bulk(Call *c){ u64 *a=c->a; int fd=a[0]; if(fd<0||fd>=1024) ERR(9); if(!dirs[fd].d) dirs[fd].d=fdopendir(dup(fd)); if(!dirs[fd].d) ERR(20); u32 *l=G(u32,a[1]); u8 *o=g2h(a[2]); u64 cap=a[3],n=0; int cnt=0; static u8 e[32768];
  LOG(2,"getattrlistbulk %s common %x directory %x file %x opt %llx\n",fdpath[fd],l[1],l[3],l[4],(unsigned long long)a[4]);
  for(;;){ long pos=telldir(dirs[fd].d); struct dirent *d=readdir(dirs[fd].d); if(!d) break; if(!strcmp(d->d_name,".")||!strcmp(d->d_name,"..")) continue; char g[1500],b[1500]; snprintf(g,sizeof g,"%s/%s",fdpath[fd],d->d_name); struct stat s; if(lstat(real(g,b),&s)) continue; u32 z=attr_pack(e,l+1,a[4],g,&s,true); z=(z+7)&~7u; *(u32*)e=z; if(n+z>cap){ seekdir(dirs[fd].d,pos); if(!cnt) ERR(34); break; } memcpy(o+n,e,z); n+=z; cnt++; }
  RET(cnt); }
