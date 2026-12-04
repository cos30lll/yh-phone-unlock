// 当前游戏只读网络探针：ptrace 硬件执行断点，不修改指令、包或游戏寄存器值。
// 命中后临时撤掉本线程断点、单步一条原始指令再恢复；退出恢复原调试寄存器。
#define _GNU_SOURCE
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <stddef.h>

#ifndef __WALL
#define __WALL 0x40000000
#endif
#define NT_PRSTATUS_ 1
#define NT_ARM_HW_BREAK_ 0x402
#define MAX_THREADS 256
#define MAX_PAYLOAD 65536
#define PREVIEW 128
struct ArmRegs { uint64_t r[31],sp,pc,pstate; };
struct HwState { uint32_t info,pad; struct { uint64_t addr; uint32_t ctrl,pad; } bp[16]; };
struct Thread { pid_t tid; int attached,stopped,stepping; int pending; size_t hwlen; struct HwState original,armed; char name[64]; };
static struct Thread th[MAX_THREADS]; static int nth,memfd=-1; static FILE *log_stream,*rawf;
static volatile sig_atomic_t stop_requested; static uint64_t base,sendpc,recvpc,start_us; static unsigned sent,received,read_errors,forwarded,step_count;
static uint64_t now_us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return(uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
static void stop_signal(int s){(void)s;stop_requested=1;}
static int readmem(uint64_t addr,void *buf,size_t n){return pread(memfd,buf,n,(off_t)addr)==(ssize_t)n;}
static int sethw(struct Thread *t,const struct HwState *h){struct iovec v={(void*)h,t->hwlen};return ptrace(PTRACE_SETREGSET,t->tid,(void*)NT_ARM_HW_BREAK_,&v);}
static struct Thread *lookup(pid_t tid){for(int i=0;i<nth;i++)if(th[i].tid==tid&&th[i].attached)return&th[i];return NULL;}
static void log_error(const char *phase,pid_t tid,int err){fprintf(log_stream,"{\"event\":\"error\",\"phase\":\"%s\",\"tid\":%d,\"errno\":%d}\n",phase,tid,err);}
static int wait_stopped(struct Thread*t,uint64_t timeout){int st;uint64_t end=now_us()+timeout;while(now_us()<end){pid_t p=waitpid(t->tid,&st,__WALL|WNOHANG);if(p==t->tid){if(WIFSTOPPED(st)){t->stopped=1;int sig=WSTOPSIG(st);if((st>>16)==0&&sig!=SIGTRAP)t->pending=sig;return 1;}t->attached=0;return 0;}if(p<0&&errno==ECHILD){t->attached=0;return 0;}usleep(1000);}return 0;}
static int detach_all(void){
 int failures=0;
 // 先请求所有线程停止，避免依次等待使仍在运行的线程持续命中。
 for(int i=0;i<nth;i++){struct Thread*t=&th[i];if(t->attached&&!t->stopped&&ptrace(PTRACE_INTERRUPT,t->tid,0,0)<0&&errno!=ESRCH)log_error("interrupt_cleanup",t->tid,errno);}
 for(int i=0;i<nth;i++){
  struct Thread*t=&th[i];if(!t->attached)continue;
  if(!t->stopped&&!wait_stopped(t,2000000)){if(t->attached){log_error("wait_cleanup",t->tid,errno);failures++;}continue;}
  if(!t->attached)continue;
  if(t->hwlen&&sethw(t,&t->original)<0&&errno!=ESRCH){log_error("restore_hw",t->tid,errno);failures++;}
  if(ptrace(PTRACE_DETACH,t->tid,0,(void*)(intptr_t)t->pending)<0&&errno!=ESRCH){log_error("detach",t->tid,errno);failures++;}
  else{t->attached=0;t->stopped=0;fprintf(log_stream,"{\"event\":\"detached\",\"tid\":%d}\n",t->tid);}
 }
 return failures;
}
static int attach_one(struct Thread*t){
 if(ptrace(PTRACE_SEIZE,t->tid,0,0)<0){log_error("seize",t->tid,errno);return 0;}
 t->attached=1;
 if(ptrace(PTRACE_INTERRUPT,t->tid,0,0)<0||!wait_stopped(t,2000000)){log_error("initial_stop",t->tid,errno);return 0;}
 struct iovec v={&t->original,sizeof(t->original)};
 if(ptrace(PTRACE_GETREGSET,t->tid,(void*)NT_ARM_HW_BREAK_,&v)<0){log_error("get_hw",t->tid,errno);return 0;}
 t->hwlen=v.iov_len;unsigned slots=t->original.info&0xff;
 if(slots<2||slots>16||t->hwlen<40){fprintf(log_stream,"{\"event\":\"unsupported_hw_slots\",\"tid\":%d,\"slots\":%u,\"len\":%zu}\n",t->tid,slots,t->hwlen);return 0;}
 t->hwlen=8+slots*16;
 t->armed=t->original;int found=0;
 for(unsigned i=0;i<slots&&found<2;i++)if(!(t->original.bp[i].ctrl&1)){
  t->armed.bp[i].addr=found==0?sendpc:recvpc;
  t->armed.bp[i].ctrl=0x1e5; // enable | EL0 privilege | execute | BAS=0xf
  found++;
 }
 if(found!=2){log_error("no_free_breakpoint_slots",t->tid,EBUSY);return 0;}
 if(sethw(t,&t->armed)<0){log_error("arm_hw",t->tid,errno);return 0;}
 fprintf(log_stream,"{\"event\":\"armed\",\"tid\":%d,\"name\":\"%s\",\"available_slots\":%u}\n",t->tid,t->name,slots);
 return 1;
}

// 只在首次遇到连接时读取上下文，避免每包遍历对象产生额外卡顿。
static uint64_t seen_connections[8];
static int seen_count;
static uint64_t read64(uint64_t address){uint64_t v=0;readmem(address,&v,sizeof(v));return v;}
static int32_t read32(uint64_t address){int32_t v=0;readmem(address,&v,sizeof(v));return v;}
static void object_name(uint64_t object,char *out,size_t cap){
 out[0]=0;if(object<0x10000||cap<2)return;
 uint32_t id=(uint32_t)read32(object+0x18);if(id>>16>8191)return;
 uint64_t block=read64(base+0xfae4840+0x40+(uint64_t)(id>>16)*8);
 uint64_t entry=block+(uint64_t)(id&0xffff)*2;uint16_t header=0;
 if(!block||!readmem(entry,&header,2))return;
 size_t len=header>>6;if(!len||len>1023)return;if(len>cap-1)len=cap-1;
 if(header&1){uint16_t text[96];if(len>95)len=95;if(!readmem(entry+2,text,len*2))return;for(size_t i=0;i<len;i++)out[i]=text[i]>=32&&text[i]<127?(char)text[i]:'?';}
 else if(!readmem(entry+2,out,len))return;
 out[len]=0;
 // 保证日志仍为有效 JSON；路径/名称中的特殊字符按占位符显示。
 for(size_t i=0;i<len;i++)if((unsigned char)out[i]<32||out[i]=='"'||out[i]=='\\')out[i]='?';
 int32_t number=read32(object+0x1c);if(number>0&&number<10000000&&len+2<cap)snprintf(out+len,cap-len,"_%d",number-1);
}
static void snapshot_connection(uint64_t connection){
 if(connection<0x10000)return;
 for(int i=0;i<seen_count;i++)if(seen_connections[i]==connection)return;
 if(seen_count==8)return;seen_connections[seen_count++]=connection;
 uint64_t array=read64(connection+0x13f0),driver=read64(connection+0x58);
 int32_t count=read32(connection+0x13f8);char cname[128],cclass[128];
 object_name(connection,cname,sizeof(cname));object_name(read64(connection+0x10),cclass,sizeof(cclass));
 fprintf(log_stream,"{\"event\":\"connection_context\",\"elapsed_ms\":%.3f,\"connection\":\"0x%llx\",\"name\":\"%s\",\"class\":\"%s\",\"max_packet\":%d,\"driver\":\"0x%llx\",\"package_map\":\"0x%llx\",\"handler\":\"0x%llx\",\"channels_array\":\"0x%llx\",\"channels_count\":%d,\"driver_net_cache_ptr_candidate\":\"0x%llx\"}\n",(now_us()-start_us)/1000.0,(unsigned long long)connection,cname,cclass,read32(connection+0xa0),(unsigned long long)driver,(unsigned long long)read64(connection+0x68),(unsigned long long)read64(connection+0x140),(unsigned long long)array,count,(unsigned long long)read64(driver+0x1c8));
 if(!array||count<1||count>65536)return;
 // 本次只快照前256个槽位，明确记录范围；不宣称覆盖所有可能channel。
 int cap=count<256?count:256,nonempty=0;
 for(int i=0;i<cap;i++){
  uint64_t channel=read64(array+(uint64_t)i*8);if(!channel||read64(channel+0x28)!=connection)continue;
  char chname[128],chclass[128],aname[128],aclass[128];
  object_name(channel,chname,sizeof(chname));object_name(read64(channel+0x10),chclass,sizeof(chclass));
  uint64_t actor=0;
  if(strstr(chclass,"ActorChannel"))actor=read64(channel+0x68);
  object_name(actor,aname,sizeof(aname));uint64_t klass=read64(actor+0x10);object_name(klass,aclass,sizeof(aclass));
  fprintf(log_stream,"{\"event\":\"channel_context\",\"connection\":\"0x%llx\",\"channel_index\":%d,\"channel\":\"0x%llx\",\"channel_name\":\"%s\",\"channel_class\":\"%s\",\"actor\":\"0x%llx\",\"actor_name\":\"%s\",\"actor_class_ptr\":\"0x%llx\",\"actor_class\":\"%s\",\"actor_class_chain\":[",(unsigned long long)connection,i,(unsigned long long)channel,chname,chclass,(unsigned long long)actor,aname,(unsigned long long)klass,aclass);
  for(int depth=0;depth<8&&klass;depth++){
   char name[128];object_name(klass,name,sizeof(name));fprintf(log_stream,"%s\"%s\"",depth?",":"",name);uint64_t parent=read64(klass+0x40);if(parent==klass)break;klass=parent;
  }
  fprintf(log_stream,"]}\n");nonempty++;
  if(actor){
   uint64_t created=read64(channel+0x160);int32_t num=read32(channel+0x168);
   if(created&&num>0&&num<=256)for(int j=0;j<num&&j<64;j++){
    uint64_t obj=read64(created+(uint64_t)j*8);if(!obj)continue;
    char name[128],cls[128];object_name(obj,name,sizeof(name));object_name(read64(obj+0x10),cls,sizeof(cls));
    fprintf(log_stream,"{\"event\":\"channel_created_subobject\",\"channel_index\":%d,\"object\":\"0x%llx\",\"name\":\"%s\",\"class\":\"%s\",\"netguid_resolved\":false}\n",i,(unsigned long long)obj,name,cls);
   }
  }
 }
 fprintf(log_stream,"{\"event\":\"context_snapshot_done\",\"connection\":\"0x%llx\",\"slots_checked\":%d,\"channels_found\":%d,\"scope\":\"first-256-slots;create-subobjects-up-to-64\"}\n",(unsigned long long)connection,cap,nonempty);
}

static void capture(struct Thread*t,const struct ArmRegs*r){
 int sending=r->pc==sendpc;uint32_t units=(uint32_t)r->r[2];uint64_t bytes=sending?((uint64_t)units+7)/8:units;size_t n=bytes>MAX_PAYLOAD?MAX_PAYLOAD:(size_t)bytes;unsigned char buf[MAX_PAYLOAD];
 int valid=units<=MAX_PAYLOAD*8&&r->r[1]>=0x10000&&bytes<=MAX_PAYLOAD;
 if(!valid||!readmem(r->r[1],buf,n)){read_errors++;fprintf(log_stream,"{\"event\":\"packet_read_failed\",\"tid\":%d,\"direction\":\"%s\",\"length_units\":%u,\"buffer\":\"0x%llx\"}\n",t->tid,sending?"send":"receive",units,(unsigned long long)r->r[1]);return;}
 snapshot_connection(r->r[0]);
 if(sending)sent++;else received++;
 off_t offset=ftello(rawf);size_t saved=fwrite(buf,1,n,rawf);size_t preview=n<PREVIEW?n:PREVIEW;
 fprintf(log_stream,"{\"event\":\"packet\",\"elapsed_ms\":%.3f,\"direction\":\"%s\",\"tid\":%d,\"pc_rva\":\"0x%llx\",\"connection\":\"0x%llx\",\"buffer\":\"0x%llx\",\"length_units\":%u,\"unit\":\"%s\",\"bytes\":%llu,\"captured\":%zu,\"raw_offset\":%lld,\"lr_rva\":\"0x%llx\",\"hex_preview\":\"",(now_us()-start_us)/1000.0,sending?"send":"receive",t->tid,(unsigned long long)(r->pc-base),(unsigned long long)r->r[0],(unsigned long long)r->r[1],units,sending?"bits":"bytes",(unsigned long long)bytes,saved,(long long)offset,(unsigned long long)(r->r[30]>=base?r->r[30]-base:r->r[30]));
 for(size_t i=0;i<preview;i++)fprintf(log_stream,"%02x",buf[i]);fprintf(log_stream,"\",\"preview_truncated\":%s}\n",n>preview?"true":"false");
}
int main(int argc,char**argv){
 if(argc!=6){fprintf(stderr,"usage: %s pid seconds packet_limit log.jsonl payloads.bin\n",argv[0]);return 2;}
 pid_t pid=atoi(argv[1]);int seconds=atoi(argv[2]),limit=atoi(argv[3]);if(pid<=0||seconds<0||seconds>86400||limit<0)return 2;
 log_stream=fopen(argv[4],"wx");rawf=fopen(argv[5],"wbx");if(!log_stream||!rawf){perror("new output files");return 3;}setvbuf(log_stream,NULL,_IOLBF,0);
 char path[256],line[1024],cmd[256]={};snprintf(path,sizeof(path),"/proc/%d/cmdline",pid);FILE*f=fopen(path,"r");if(!f)return 4;fread(cmd,1,sizeof(cmd)-1,f);fclose(f);if(strcmp(cmd,"com.hottagames.yh.laohu")){fprintf(log_stream,"{\"event\":\"target_mismatch\"}\n");return 4;}
 snprintf(path,sizeof(path),"/proc/%d/maps",pid);f=fopen(path,"r");if(!f)return 4;while(fgets(line,sizeof(line),f)){unsigned long long a,b,offset;char perms[8];if(strstr(line,"/libUnreal.so")&&sscanf(line,"%llx-%llx %7s %llx",&a,&b,perms,&offset)==4&&offset==0){base=a;break;}}fclose(f);if(!base)return 4;
 snprintf(path,sizeof(path),"/proc/%d/mem",pid);memfd=open(path,O_RDONLY|O_CLOEXEC);if(memfd<0)return 4;
 const unsigned char expected[20]={0xdb,0xe7,0x93,0xec,0x2d,0x7c,0x0d,0xb4,0x9f,0x33,0xe6,0x75,0x06,0x64,0xe1,0xf5,0xef,0x16,0xed,0xf2};unsigned char actual[20];if(!readmem(base+0x318,actual,20)||memcmp(actual,expected,20)){fprintf(log_stream,"{\"event\":\"build_id_mismatch\"}\n");return 5;}
 sendpc=base+0x77dd70c;recvpc=base+0x77ddbbc;
 const unsigned char ss[16]={0xfd,0x7b,0xbd,0xa9,0xf6,0x57,0x01,0xa9,0xfd,0x03,0x00,0x91,0xf4,0x4f,0x02,0xa9};const unsigned char rs[16]={0xff,0x43,0x01,0xd1,0xfd,0x7b,0x02,0xa9,0xfd,0x83,0x00,0x91,0xf6,0x57,0x03,0xa9};
 if(!readmem(sendpc,actual,16)||memcmp(actual,ss,16)||!readmem(recvpc,actual,16)||memcmp(actual,rs,16)){fprintf(log_stream,"{\"event\":\"entry_signature_mismatch\"}\n");return 5;}
 start_us=now_us();fprintf(log_stream,"{\"event\":\"start\",\"pid\":%d,\"base\":\"0x%llx\",\"send_pc\":\"0x%llx\",\"receive_pc\":\"0x%llx\",\"seconds\":%d,\"packet_limit\":%d,\"scope\":\"main+GameThread+FNetClient\",\"preview_bytes\":128,\"payload_cap\":65536,\"build_id_verified\":true}\n",pid,(unsigned long long)base,(unsigned long long)sendpc,(unsigned long long)recvpc,seconds,limit);
 signal(SIGINT,stop_signal);signal(SIGTERM,stop_signal);signal(SIGHUP,stop_signal);
 snprintf(path,sizeof(path),"/proc/%d/task",pid);DIR*d=opendir(path);if(!d)return 4;struct dirent*de;
 while((de=readdir(d))&&nth<MAX_THREADS){pid_t tid=atoi(de->d_name);if(tid<=0)continue;snprintf(path,sizeof(path),"/proc/%d/task/%d/comm",pid,tid);f=fopen(path,"r");if(!f)continue;char name[64]={};fgets(name,sizeof(name),f);fclose(f);name[strcspn(name,"\r\n")]=0;if(tid!=pid&&strcmp(name,"GameThread")&&strcmp(name,"FNetClient"))continue;th[nth].tid=tid;snprintf(th[nth].name,sizeof(th[nth].name),"%s",name);nth++;}
 closedir(d);int rc=0,armed=0;
 for(int i=0;i<nth&&!stop_requested;i++){if(!attach_one(&th[i])){rc=6;break;}armed++;}
 if(rc||stop_requested)goto cleanup;
 for(int i=0;i<nth;i++){struct Thread*t=&th[i];if(ptrace(PTRACE_CONT,t->tid,0,(void*)(intptr_t)t->pending)<0){log_error("initial_continue",t->tid,errno);rc=6;break;}t->pending=0;t->stopped=0;}
 if(rc)goto cleanup;
 fprintf(log_stream,"{\"event\":\"capture_active\",\"threads\":%d}\n",armed);
 uint64_t deadline=now_us()+(uint64_t)seconds*1000000;
 while(!stop_requested&&(!seconds||now_us()<deadline)&&(!limit||sent+received<(unsigned)limit)){
  int st;pid_t tid=waitpid(-1,&st,__WALL|WNOHANG);if(tid==0){usleep(500);continue;}if(tid<0){if(errno==EINTR)continue;if(errno!=ECHILD)log_error("wait_event",0,errno);break;}
  struct Thread*t=lookup(tid);if(!t)continue;if(WIFEXITED(st)||WIFSIGNALED(st)){t->attached=0;fprintf(log_stream,"{\"event\":\"thread_exit\",\"tid\":%d,\"status\":%d}\n",tid,st);continue;}if(!WIFSTOPPED(st))continue;t->stopped=1;
  int sig=WSTOPSIG(st);unsigned event=(unsigned)st>>16;siginfo_t si;memset(&si,0,sizeof(si));ptrace(PTRACE_GETSIGINFO,tid,0,&si);
  if(t->stepping&&sig==SIGTRAP&&!event){t->stepping=0;step_count++;if(sethw(t,&t->armed)<0){log_error("rearm_hw",tid,errno);rc=7;break;}if(ptrace(PTRACE_CONT,tid,0,0)<0){rc=7;break;}t->stopped=0;continue;}
  if(sig==SIGTRAP&&!event&&si.si_code==4){
   struct ArmRegs regs;struct iovec v={&regs,sizeof(regs)};
   if(ptrace(PTRACE_GETREGSET,tid,(void*)NT_PRSTATUS_,&v)<0){log_error("get_regs",tid,errno);rc=7;break;}
   if(regs.pc==sendpc||regs.pc==recvpc){capture(t,&regs);if(sethw(t,&t->original)<0){log_error("disarm_for_step",tid,errno);rc=7;break;}t->stepping=1;if(ptrace(PTRACE_SINGLESTEP,tid,0,0)<0){log_error("single_step",tid,errno);rc=7;break;}t->stopped=0;continue;}
  }
  int deliver=event?0:sig;if(deliver){forwarded++;fprintf(log_stream,"{\"event\":\"signal_forwarded\",\"tid\":%d,\"signal\":%d,\"si_code\":%d}\n",tid,sig,si.si_code);}
  t->pending=deliver;
  if(ptrace(t->stepping?PTRACE_SINGLESTEP:PTRACE_CONT,tid,0,(void*)(intptr_t)deliver)<0){log_error("continue",tid,errno);rc=7;break;}t->pending=0;t->stopped=0;
 }
cleanup:
 {int failures=detach_all();if(failures)rc=8;fflush(rawf);fprintf(log_stream,"{\"event\":\"summary\",\"send\":%u,\"receive\":%u,\"read_errors\":%u,\"steps\":%u,\"signals_forwarded\":%u,\"detach_failures\":%d,\"elapsed_ms\":%.3f,\"rc\":%d}\n",sent,received,read_errors,step_count,forwarded,failures,(now_us()-start_us)/1000.0,rc);printf("send=%u receive=%u read_errors=%u detach_failures=%d rc=%d\n",sent,received,read_errors,failures,rc);}
 close(memfd);fclose(rawf);fclose(log_stream);return rc;
}
