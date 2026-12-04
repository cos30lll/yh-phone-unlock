// 本轮专用只读快照：不 ptrace、不写游戏内存、不调用游戏函数、不联网。
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <math.h>
static int fd;static uint64_t base;static FILE *out;static unsigned errors;
static int rd(uint64_t a,void*b,size_t n){if(a<0x10000||pread(fd,b,n,(off_t)a)!=(ssize_t)n){memset(b,0,n);errors++;return 0;}return 1;}
static uint64_t u64(uint64_t a){uint64_t v=0;rd(a,&v,8);return v;}
static int32_t i32(uint64_t a){int32_t v=0;rd(a,&v,4);return v;}
static void nameid(uint32_t id,uint32_t num,char *b,size_t cap){
 b[0]=0;if(id>>16>8191)return;uint64_t block=u64(base+0xfae4880+8ULL*(id>>16));if(!block)return;uint64_t e=block+2ULL*(id&65535);uint16_t h=0;if(!rd(e,&h,2))return;size_t n=h>>6;if(n<1||n>=cap||n>1023)return;
 if(h&1){uint16_t w[1024];if(!rd(e+2,w,n*2))return;for(size_t j=0;j<n;j++)b[j]=w[j]>=32&&w[j]<127?(char)w[j]:'?';}else if(!rd(e+2,b,n))return;
 b[n]=0;for(size_t j=0;j<n;j++)if((unsigned char)b[j]<32||b[j]=='"'||b[j]=='\\')b[j]='?';if(num&&num<10000000)snprintf(b+n,cap-n,"_%u",num-1);
}
static void objname(uint64_t o,char*b,size_t n){if(!o){b[0]=0;return;}nameid((uint32_t)i32(o+0x18),(uint32_t)i32(o+0x1c),b,n);}
static void raw(const char*label,uint64_t a,size_t n){
 if(!a||n>4096)return;unsigned char b[4096];if(!rd(a,b,n))return;fprintf(out,"{\"event\":\"raw\",\"label\":\"%s\",\"address\":\"0x%llx\",\"hex\":\"",label,(unsigned long long)a);for(size_t i=0;i<n;i++)fprintf(out,"%02x",b[i]);fprintf(out,"\"}\n");
}
static void object(const char*label,uint64_t o){char n[1100],c[1100];objname(o,n,sizeof(n));objname(u64(o+0x10),c,sizeof(c));fprintf(out,"{\"event\":\"object\",\"label\":\"%s\",\"pointer\":\"0x%llx\",\"name\":\"%s\",\"class\":\"%s\"}\n",label,(unsigned long long)o,n,c);}
static uint64_t weakobject(uint64_t w){int32_t index=(int32_t)w;uint64_t oa=base+0xfb3e678;if(index<0||index>=i32(oa+0x14))return 0;uint64_t chunks=u64(oa),chunk=u64(chunks+8ULL*((uint32_t)index/65536));return chunk?u64(chunk+24ULL*((uint32_t)index%65536)):0;}
static void classcache(uint64_t cache){
 for(int depth=0;cache&&depth<24;depth++,cache=u64(cache+8)){
  int start=i32(cache),num=i32(cache+0x28);uint64_t fields=u64(cache+0x20),cl=weakobject(u64(cache+0x10));char cn[1100];objname(cl,cn,sizeof(cn));fprintf(out,"{\"event\":\"class_cache\",\"cache\":\"0x%llx\",\"class\":\"%s\",\"class_ptr\":\"0x%llx\",\"start\":%d,\"count\":%d}\n",(unsigned long long)cache,cn,(unsigned long long)cl,start,num);
  if(!fields||num<0||num>5000)break;
  for(int j=0;j<num;j++){uint64_t f=u64(fields+24ULL*j);char n[1100]={0};int isfunc=f&1;
   if(isfunc)objname(f&~1ULL,n,sizeof(n));else nameid((uint32_t)i32(f+0x20),(uint32_t)i32(f+0x24),n,sizeof(n));
   fprintf(out,"{\"event\":\"net_field\",\"cache\":\"0x%llx\",\"class\":\"%s\",\"index\":%d,\"function\":%s,\"name\":\"%s\",\"pointer\":\"0x%llx\"}\n",(unsigned long long)cache,cn,i32(fields+24ULL*j+8),isfunc?"true":"false",n,(unsigned long long)(f&~1ULL));
  }
 }
}
static void manager(uint64_t m){
 raw("net_cache_manager",m,0x60);uint64_t data=u64(m+8);int n=i32(m+0x10);if(!data||n<0||n>5000)return;
 for(int j=0;j<n;j++){uint64_t cl=weakobject(u64(data+24ULL*j)),cache=u64(data+24ULL*j+8);if(!cl||!cache||weakobject(u64(cache+0x10))!=cl)continue;char name[1100];objname(cl,name,sizeof(name));if(strstr(name,"PlayerController")||strstr(name,"PlayerState")||strstr(name,"Mint")||strstr(name,"male")||strstr(name,"Movement"))classcache(cache);}
}
static void table(uint64_t t){
 object("datatable",t);object("rowstruct",u64(t+0x28));raw("datatable_header",t,0x90);uint64_t data=u64(t+0x30);int n=i32(t+0x38);if(!data||n<0||n>10000)return;
 char rowtype[1100];objname(u64(t+0x28),rowtype,sizeof(rowtype));
 for(int j=0;j<n;j++){uint64_t e=data+24ULL*j;char key[1100];nameid((uint32_t)i32(e),(uint32_t)i32(e+4),key,sizeof(key));uint64_t value=u64(e+8);if(!key[0]||!value)continue;fprintf(out,"{\"event\":\"table_row\",\"table\":\"0x%llx\",\"rowtype\":\"%s\",\"slot\":%d,\"key\":\"%s\",\"fname_id\":%u,\"fname_number\":%u,\"value\":\"0x%llx\"}\n",(unsigned long long)t,rowtype,j,key,(unsigned)i32(e),(unsigned)i32(e+4),(unsigned long long)value);raw(key,value,!strcmp(rowtype,"TeleportPoint")?0x180:0xa0);}
}
int main(int argc,char**argv){
 if(argc!=4&&argc!=5)return 2;int pid=atoi(argv[1]);char path[256],b[8192];snprintf(path,sizeof(path),"/proc/%d/cmdline",pid);int f=open(path,O_RDONLY);if(f<0)return 3;int k=read(f,b,sizeof(b)-1);close(f);if(k<1||strcmp(b,"com.hottagames.yh.laohu"))return 4;
 snprintf(path,sizeof(path),"/proc/%d/maps",pid);FILE*maps=fopen(path,"r");if(!maps)return 5;while(fgets(b,sizeof(b),maps))if(strstr(b,"libUnreal.so")){unsigned long long a,off;if(sscanf(b,"%llx-%*x %*s %llx",&a,&off)==2&&off==0){base=a;break;}}fclose(maps);if(!base)return 6;
 snprintf(path,sizeof(path),"/proc/%d/mem",pid);fd=open(path,O_RDONLY);if(fd<0)return 7;unsigned char actual[20],expected[]={0xdb,0xe7,0x93,0xec,0x2d,0x7c,0x0d,0xb4,0x9f,0x33,0xe6,0x75,0x06,0x64,0xe1,0xf5,0xef,0x16,0xed,0xf2};if(!rd(base+0x318,actual,20)||memcmp(actual,expected,20))return 8;
 out=fopen(argv[2],"wx");if(!out)return 9;fprintf(out,"{\"event\":\"start\",\"pid\":%d,\"base\":\"0x%llx\",\"build_verified\":true,\"readonly\":true}\n",pid,(unsigned long long)base);
 if(argc==5){
 FILE*plan=fopen(argv[4],"r");if(!plan)return 11;char op[32],label[128];unsigned long long address;unsigned size;
 while(fscanf(plan,"%31s %127s %llx %u",op,label,&address,&size)==4){
  if(!strcmp(op,"raw"))raw(label,address,size);
  else if(!strcmp(op,"object"))object(label,address);
  else if(!strcmp(op,"table"))table(address);
  else if(!strcmp(op,"cache"))classcache(address);
 }
 fclose(plan);fprintf(out,"{\"event\":\"summary\",\"read_errors\":%u,\"rc\":0}\n",errors);fclose(out);close(fd);return 0;
 }
 uint64_t world=u64(base+0xfc72508),driver=u64(world+0x38),conn=u64(driver+0xf0);object("world",world);object("driver",driver);object("server_connection",conn);raw("connection_header",conn,0xb0);
 uint64_t arr=u64(conn+0x13f0);int nc=i32(conn+0x13f8);if(arr&&nc>0&&nc<=65536)for(int j=0;j<256&&j<nc;j++){uint64_t ch=u64(arr+8ULL*j);if(!ch||u64(ch+0x28)!=conn)continue;char cls[1100];objname(u64(ch+0x10),cls,sizeof(cls));if(!strstr(cls,"ActorChannel"))continue;uint64_t actor=u64(ch+0x68);if(!actor)continue;fprintf(out,"{\"event\":\"channel\",\"index\":%d,\"pointer\":\"0x%llx\",\"actor\":\"0x%llx\"}\n",j,(unsigned long long)ch,(unsigned long long)actor);object("channel_actor",actor);if(j==3){raw("player_controller",actor,0x100);uint64_t pc=actor;object("pc_ack_pawn",u64(pc+0x370));object("pc_playerowner",u64(pc+0x13e0));object("pc_state",u64(pc+0x13f0));}if(j==5||j==10){uint64_t root=u64(actor+0x1c8);raw("pawn_root_component",root,0x240);}}
 manager(u64(driver+0x1c8));
 // 扫描仅当前目标进程GUObjectArray；输出全部对象索引供后续精准筛选，无其他本地项目读取。
 uint64_t oa=base+0xfb3e678,chunks=u64(oa);int count=i32(oa+0x14);FILE*objects=fopen(argv[3],"wx");if(!objects)return 10;unsigned matched=0;unsigned char *chunk=malloc(65536*24);
 if(chunks&&count>0&&count<2000000)for(int first=0;first<count;first+=65536){int num=count-first;if(num>65536)num=65536;uint64_t cp=u64(chunks+8ULL*(first/65536));if(!cp||!rd(cp,chunk,num*24))continue;for(int i=0;i<num;i++){uint64_t o;memcpy(&o,chunk+i*24,8);if(!o)continue;unsigned char h[0x28];if(!rd(o,h,sizeof(h)))continue;uint64_t cls;uint32_t id,n;memcpy(&cls,h+0x10,8);memcpy(&id,h+0x18,4);memcpy(&n,h+0x1c,4);char on[1100],cn[1100];nameid(id,n,on,sizeof(on));objname(cls,cn,sizeof(cn));fprintf(objects,"%d\t0x%llx\t0x%llx\t%s\t%s\n",first+i,(unsigned long long)o,(unsigned long long)cls,cn,on);
 if(!strcmp(cn,"TeleportDataAsset")){object("teleport_asset",o);table(u64(o+0x30));table(u64(o+0x38));matched++;}
 if(strstr(cn,"HTMapTransferActor")){object("map_transfer_actor",o);raw("map_transfer_actor_tail",o+0xb80,0x38);}
 }}
 free(chunk);fclose(objects);fprintf(out,"{\"event\":\"summary\",\"objects\":%d,\"teleport_assets\":%u,\"read_errors\":%u,\"rc\":0}\n",count,matched,errors);fclose(out);close(fd);return 0;
}