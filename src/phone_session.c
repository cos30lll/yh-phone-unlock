#include "phone_all.h"
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <time.h>
uint64_t now_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return(uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
int mem_read(Session*s,uint64_t a,void*b,size_t n){if(a<65536||pread(s->fd,b,n,(off_t)a)!=(ssize_t)n){memset(b,0,n);return 0;}return 1;}
uint64_t read_u64(Session*s,uint64_t a){uint64_t v;return mem_read(s,a,&v,8)?v:0;}
int read_i32(Session*s,uint64_t a){int v;return mem_read(s,a,&v,4)?v:0;}
int name_string(Session*s,Name name,char*b,size_t cap){
 if(cap<2)return 0;b[0]=0;if(name.id>>16>8191)return 0;uint64_t block=read_u64(s,s->base+0xfae4880+8ULL*(name.id>>16));
 uint64_t e=block+2ULL*(name.id&65535);uint16_t h;if(!block||!mem_read(s,e,&h,2))return 0;unsigned n=h>>6;if(!n||n>=cap||n>1023)return 0;
 if(h&1){uint16_t w[1024];if(!mem_read(s,e+2,w,n*2))return 0;for(unsigned i=0;i<n;i++)b[i]=w[i]>=32&&w[i]<127?(char)w[i]:'?';}else if(!mem_read(s,e+2,b,n))return 0;
 b[n]=0;for(unsigned i=0;i<n;i++)if((unsigned char)b[i]<32||b[i]=='"'||b[i]=='\\')b[i]='?';
 if(name.number){if(name.number>10000000)return 0;snprintf(b+n,cap-n,"_%u",name.number-1);}return 1;
}
int object_name(Session*s,uint64_t o,char*b,size_t cap){Name n;if(!mem_read(s,o+0x18,&n,8)){b[0]=0;return 0;}return name_string(s,n,b,cap);}
static int isclass(Session*s,uint64_t object,const char*needle){
 uint64_t c=read_u64(s,object+0x10);for(int i=0;c&&i<32;i++){char n[256];if(object_name(s,c,n,sizeof(n))&&!strcmp(n,needle))return 1;uint64_t next=read_u64(s,c+0x40);if(next==c)break;c=next;}return 0;
}
static int fstring(Session*s,uint64_t a,char*out,size_t cap){
 uint64_t p=read_u64(s,a);int n=read_i32(s,a+8);out[0]=0;if(!n)return 1;if(!p||n<0||(size_t)n>=cap||n>1024)return 0;
 uint16_t w[1024];if(!mem_read(s,p,w,n*2))return 0;for(int i=0;i<n;i++){unsigned ch=w[i];out[i]=ch>=32&&ch<127?(char)ch:(ch? '?':0);}out[n]=0;return 1;
}
static int identify(Session*s){
 char path[128],cmd[256]={0};snprintf(path,sizeof(path),"/proc/%d/cmdline",s->pid);int f=open(path,O_RDONLY);if(f<0)return 0;ssize_t n=read(f,cmd,sizeof(cmd)-1);close(f);return n>0&&!strcmp(cmd,"com.hottagames.yh.laohu");
}
int session_same(Session*s){return identify(s)&&read_u64(s,s->base+0xfc72508)==s->world&&read_u64(s,s->world+0x38)==s->driver&&read_u64(s,s->driver+0xf0)==s->connection&&read_u64(s,s->pc+0x370)==s->pawn;}
int session_refresh(Session*s,FILE*log){
 if(!identify(s))return 0;uint64_t w=read_u64(s,s->base+0xfc72508),d=read_u64(s,w+0x38),c=read_u64(s,d+0xf0),arr=read_u64(s,c+0x13f0);int n=read_i32(s,c+0x13f8);if(!w||!d||!c||!arr||n<1||n>65536)return 0;
 uint64_t pc=0;for(int i=0;i<n&&i<256;i++){uint64_t ch=read_u64(s,arr+8ULL*i);if(!ch||read_u64(s,ch+0x28)!=c||!isclass(s,ch,"ActorChannel"))continue;uint64_t a=read_u64(s,ch+0x68);if(a&&isclass(s,a,"HTPlayerController")){pc=a;break;}}
 if(!pc)return 0;uint64_t pawn=read_u64(s,pc+0x370),movement=read_u64(s,pawn+0x350);if(!pawn||!isclass(s,pawn,"Character")||!movement)return 0;
 s->world=w;s->driver=d;s->connection=c;s->pc=pc;s->pawn=pawn;s->movement=movement;
 char wn[256],pn[256];object_name(s,w,wn,sizeof(wn));object_name(s,pawn,pn,sizeof(pn));fprintf(log,"{\"event\":\"runtime\",\"world\":\"%s\",\"pawn_name\":\"%s\",\"pc\":\"0x%llx\",\"pawn\":\"0x%llx\",\"connection\":\"0x%llx\"}\n",wn,pn,(unsigned long long)pc,(unsigned long long)pawn,(unsigned long long)c);return 1;
}
static int find_table(Session*s){
 // 一次性扫描对象表，不高频遍历。仅定位精确名称DT_TeleportPoint。
 uint64_t oa=s->base+0xfb3e678,chunks=read_u64(s,oa);int n=read_i32(s,oa+0x14);if(!chunks||n<1||n>2000000)return 0;
 unsigned char *items=malloc(65536*24);if(!items)return 0;
 for(int first=0;first<n&&!phone_stop;first+=65536){int count=n-first;if(count>65536)count=65536;uint64_t chunk=read_u64(s,chunks+8ULL*(first/65536));if(!chunk||!mem_read(s,chunk,items,count*24))continue;
  for(int i=0;i<count;i++){uint64_t o;memcpy(&o,items+24*i,8);if(!o)continue;char name[128];if(!object_name(s,o,name,sizeof(name))||strcmp(name,"DT_TeleportPoint"))continue;
   if(!isclass(s,o,"DataTable"))continue;char row[128];if(!object_name(s,read_u64(s,o+0x28),row,sizeof(row))||strcmp(row,"TeleportPoint"))continue;s->table=o;free(items);return 1;}
 }
 free(items);return 0;
}
static int load_points(Session*s,FILE*log){
 uint64_t map=s->table+0x30,data=read_u64(s,map),alloc=read_u64(s,map+0x20);int count=read_i32(s,map+8),bits=read_i32(s,map+0x28);if(!data||count<1||count>10000||bits<count)return 0;
 unsigned char*flags=malloc((count+7)/8);if(!flags)return 0;if(!mem_read(s,alloc?alloc:map+0x10,flags,(count+7)/8)){free(flags);return 0;}
 for(int i=0;i<count;i++){
  if(!(flags[i/8]&(1U<<(i%8))))continue;uint64_t e=data+24ULL*i;Name name;if(!mem_read(s,e,&name,8))continue;char id[128];if(!name_string(s,name,id,sizeof(id))||strncmp(id,"MapTransfer_",12))continue;
  if(s->point_count>=MAX_POINTS){free(flags);return 0;}int duplicate=0;for(int j=0;j<s->point_count;j++)if(!strcmp(s->points[j].id,id))duplicate=1;if(duplicate)continue;
  uint64_t value=read_u64(s,e+8);Point*p=&s->points[s->point_count];memset(p,0,sizeof(*p));strcpy(p->id,id);p->name=name;p->active=-1;
  if(!mem_read(s,value+0x60,p->xyz,24)||!fstring(s,value+8,p->level,sizeof(p->level))){free(flags);return 0;}
  if(!isfinite(p->xyz[0])||!isfinite(p->xyz[1])||!isfinite(p->xyz[2])){free(flags);return 0;}
  unsigned char def=0;mem_read(s,value+0xbc,&def,1);p->default_active=!!def;
  fprintf(log,"{\"event\":\"point_config\",\"id\":\"%s\",\"fname_id\":%u,\"fname_number\":%u,\"level\":\"%s\",\"xyz\":[%.6f,%.6f,%.6f],\"default_active\":%s}\n",p->id,name.id,name.number,p->level,p->xyz[0],p->xyz[1],p->xyz[2],def?"true":"false");s->point_count++;
 }
 free(flags);return s->point_count>0;
}
int session_open(Session*s,int pid,FILE*log){
 memset(s,0,sizeof(*s));s->pid=pid;s->fd=-1;if(!identify(s))return 0;char path[128],line[1024];snprintf(path,sizeof(path),"/proc/%d/maps",pid);FILE*f=fopen(path,"r");if(!f)return 0;
 while(fgets(line,sizeof(line),f)){unsigned long long a,offset;char perm[8];if(strstr(line,"/libUnreal.so")&&sscanf(line,"%llx-%*x %7s %llx",&a,perm,&offset)==3&&!offset){s->base=a;break;}}fclose(f);if(!s->base)return 0;
 snprintf(path,sizeof(path),"/proc/%d/mem",pid);s->fd=open(path,O_RDWR|O_CLOEXEC);if(s->fd<0)return 0;
 unsigned char bid[20],expected[]={0xdb,0xe7,0x93,0xec,0x2d,0x7c,0x0d,0xb4,0x9f,0x33,0xe6,0x75,0x06,0x64,0xe1,0xf5,0xef,0x16,0xed,0xf2};
 if(!mem_read(s,s->base+0x318,bid,20)||memcmp(bid,expected,20)){fprintf(log,"{\"event\":\"unsupported_build\"}\n");return 0;}
 fprintf(log,"{\"event\":\"build_verified\",\"pid\":%d,\"base\":\"0x%llx\",\"build_id\":\"dbe793ec2d7c0db49f33e6750664e1f5ef16edf2\"}\n",pid,(unsigned long long)s->base);
 return session_refresh(s,log)&&find_table(s)&&load_points(s,log);
}
void session_close(Session*s){if(s->fd>=0)close(s->fd);s->fd=-1;}
