#include "phone_all.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/ptrace.h>
#include <sys/uio.h>
volatile sig_atomic_t phone_stop;
static void stop_request(int sig){(void)sig;phone_stop=1;}
static int read_move(Session*s,uint64_t arg,PBPacket*out){
 unsigned bits=(unsigned)read_i32(s,arg+0x88);uint64_t data=read_u64(s,arg+0x80);if(bits<32||bits>PB_CAP*8)return 0;
 unsigned char bytes[PB_CAP];if(!mem_read(s,data?data:arg,bytes,(bits+7)/8))return 0;return pb_transform(bytes,bits,0,out);
}
static int stationary(const PBPacket*p){
 for(unsigned j=0;j<p->count;j++){
  const PBMove*m=&p->move[j];double a=fabs(m->accel[0])+fabs(m->accel[1])+fabs(m->accel[2]);
  if(a>0.1||m->flags||m->mode!=1)return 0;
 }
 return 1;
}
static int same_xyz(const double a[3],const double b[3]){return fabs(a[0]-b[0])<1.0&&fabs(a[1]-b[1])<1.0&&fabs(a[2]-b[2])<1.0;}
static void log_move(Tracer*t,const char*event,const char*id,const PBPacket*p){
 fprintf(t->log,"{\"event\":\"%s\",\"id\":\"%s\",\"bits\":%u,\"moves\":[",event,id,p->bits);
 for(unsigned j=0;j<p->count;j++){const PBMove*m=&p->move[j];fprintf(t->log,"%s{\"timestamp\":%.9f,\"xyz\":[%.2f,%.2f,%.2f]}",j?",":"",m->timestamp,m->location[0],m->location[1],m->location[2]);}fprintf(t->log,"]}\n");
}
static int query_at_stop(Tracer*t,Point*p,int*active){
 Regs regs;t->phase="query_read_registers";if(!trace_regs(t,&regs))return 0;
 t->phase="query_borrow";if(!trace_borrow(t,&regs))return 0;uint64_t result;
 t->phase="query_native_call";int ok=trace_call(t,t->session->base+RVA_QUERY,p->name,&result);if(ok)*active=(result&1)!=0;
 const char*call_phase=t->phase;t->phase="query_restore_context";if(!trace_unborrow(t))ok=0;else if(!ok)t->phase=call_phase;
 if(ok)fprintf(t->log,"{\"event\":\"activation_status\",\"id\":\"%s\",\"active\":%s}\n",p->id,*active?"true":"false");return ok;
}
static int query(Tracer*t,Point*p,int*active,const char*stage){
 t->point_id=p->id;t->phase="query_seek_tick";
 fprintf(t->log,"{\"event\":\"query_begin\",\"id\":\"%s\",\"stage\":\"%s\"}\n",p->id,stage);
 int ok=trace_to(t,t->session->base+RVA_TICK,t->session->driver,4000)&&query_at_stop(t,p,active);
 if(!ok)fprintf(t->log,"{\"event\":\"query_failed\",\"id\":\"%s\",\"stage\":\"%s\",\"last_phase\":\"%s\",\"cancelled\":%s}\n",p->id,stage,t->phase,phone_stop?"true":"false");return ok;
}
static int natural_return(Tracer*t){
 // 不可把自然RPC返回状态恢复成进入状态，否则会重复发送；只保存原生完成后的寄存器。
 Regs regs;uint64_t gate=t->natural_return;t->phase="natural_rpc_return";
 if(!trace_arm(t,&gate,1)||!trace_run(t))return 0;uint64_t end=now_ms()+4000;
 for(;;){
  uint64_t now=now_ms();if(now>=end)return trace_error(t,"natural_return_timeout",ETIMEDOUT,gate,0);
  int waited=trace_wait(t,(unsigned)(end-now),0);if(waited!=1)return trace_error(t,"natural_return_wait",waited<0?EINTR:ETIMEDOUT,gate,0);
  if(!trace_regs(t,&regs))return 0;
  if(t->thread.stop_event==PTRACE_EVENT_STOP){if(!trace_run(t))return 0;continue;}
  if(regs.pc!=gate)return trace_error(t,"natural_return_pc",EPROTO,gate,regs.pc);break;
 }
 t->natural_inflight=0;t->saved=regs;
 struct iovec fp={t->fp,sizeof(t->fp)};if(ptrace(PTRACE_GETREGSET,t->thread.tid,(void*)2,&fp))return trace_error(t,"natural_return_fp",errno,0,0);return 1;
}
static int send_target(Tracer*t,Point*p,PBPacket*original,double height_offset){
 Session*s=t->session;uint64_t move=s->base+RVA_MOVE;uint64_t deadline=now_ms()+8000;Regs regs;t->phase="seek_stationary_move";
 // 只选择原生静止样本。用户移动、游泳、载具或未支持结构不强改。
 while(now_ms()<deadline&&!phone_stop){
  if(!trace_to(t,move,s->pawn,4000)||!trace_regs(t,&regs))return 0;
  if(read_move(s,regs.x[1],original)&&stationary(original))break;
  if(!trace_step(t,&move,1)||trace_wait(t,4000,1)!=1)return 0;
 }
 if(phone_stop||now_ms()>=deadline||!session_same(s)||!trace_borrow(t,&regs))return 0;
 double xyz[3]={p->xyz[0],p->xyz[1],p->xyz[2]+height_offset};PBPacket modified,check;
 if(!pb_transform(original->data,original->bits,xyz,&modified)||!pb_transform(modified.data,modified.bits,0,&check))return 0;
 for(unsigned i=0;i<check.count;i++)if(!same_xyz(check.move[i].location,xyz))return 0;
 // 不覆盖原消息内存，也不依赖原位空间大小：克隆0x118结构并将重编码数据置于借用栈。
 // +0x80/+0x88/+0x8c是PackedBits数据指针/有效位/容量位；其他数组和PackageMap保持来源。
 uint64_t clone=t->scratch+0x100,data=t->scratch+0x400;unsigned char header[0x118];
 if(!mem_read(s,regs.x[1],header,sizeof(header)))return 0;
 memcpy(header+0x80,&data,8);memcpy(header+0x88,&modified.bits,4);unsigned capacity=PB_CAP*8;memcpy(header+0x8c,&capacity,4);
 if(pwrite(s->fd,header,sizeof(header),clone)!=(ssize_t)sizeof(header)||pwrite(s->fd,modified.data,(modified.bits+7)/8,data)!=(ssize_t)((modified.bits+7)/8))return 0;
 log_move(t,"real_position_before",p->id,original);log_move(t,"temporary_position",p->id,&check);
 Regs changed=regs;changed.x[1]=clone;t->natural_return=regs.x[30];t->natural_inflight=1;
 if(!trace_setregs(t,&changed)){t->natural_inflight=0;return 0;}
 t->position_pending=1;
 if(!natural_return(t))return 0;
 fprintf(t->log,"{\"event\":\"native_position_rpc_returned\",\"id\":\"%s\",\"original_message_written\":false,\"transform_written\":false}\n",p->id);
 uint64_t result;
 // 位置原生RPC排入连接后，马上把同目标解锁排入，保持单点实验已证实的顺序。
 t->phase="activate_native_call";if(!phone_stop&&!trace_call(t,s->base+RVA_ACTIVATE,p->name,&result))return 0;
 fprintf(t->log,"{\"event\":\"unlock_requested\",\"id\":\"%s\",\"not_success_evidence\":true,\"cancelled_before_unlock\":%s}\n",p->id,phone_stop?"true":"false");
 return trace_unborrow(t);
}
static int wait_restore(Tracer*t,const char*id,const PBPacket*baseline,unsigned wait_ms){
 // 保持原生移动，不改回包、不丢弃校正。通过真实MoveData时间戳确认原位置继续上报并获ACK。
 Session*s=t->session;t->phase="observe_position_restore";uint64_t a[3]={s->base+RVA_MOVE,s->base+RVA_RESPONSE,s->base+RVA_SEND};
 float timestamps[256];unsigned count=0;int real_seen=0,ack=0,correction=0;uint64_t begin=now_ms(),end=begin+wait_ms;
 if(!trace_arm(t,a,3)||!trace_run(t))return 0;
 while(now_ms()<end||(phone_stop&&!ack&&now_ms()<begin+4500)){
  uint64_t until=now_ms()<end?end:begin+4500,now=now_ms();if(now>=until)break;
  int waited=trace_wait(t,(unsigned)(until-now),0);
  if(waited!=1){if(waited==0&&now_ms()>=until)break;return 0;}
  Regs regs;if(!trace_regs(t,&regs))return 0;
  if(t->thread.stop_event==PTRACE_EVENT_STOP){if(!trace_run(t))return 0;continue;}
  if(regs.pc==a[0]&&regs.x[0]==s->pawn){
   PBPacket p;if(!read_move(s,regs.x[1],&p))return 0;
   if(!real_seen){log_move(t,"first_position_after",id,&p);real_seen=1;}
   for(unsigned j=0;j<p.count;j++)if(same_xyz(p.move[j].location,baseline->move[0].location)&&count<256)timestamps[count++]=p.move[j].timestamp;
  }else if(regs.pc==a[1]&&regs.x[0]==s->movement){
   unsigned char good=0;float ts=0;if(!mem_read(s,regs.x[1]+0x88,&good,1)||!mem_read(s,regs.x[1]+0x10,&ts,4))return 0;
   if(!good)correction++;
   for(unsigned j=0;good&&j<count;j++)if(timestamps[j]==ts){if(!ack)fprintf(t->log,"{\"event\":\"original_position_ack\",\"id\":\"%s\",\"timestamp\":%.9f,\"contains_server_xyz\":false}\n",id,ts);ack=1;break;}
  }else if(regs.pc==a[2]&&!trace_sendlog(t,&regs,id))return 0;
  if(phone_stop&&ack)break;
  // 解除本工具断点后只单步原指令，不修改程序代码。
  if(!trace_step(t,a,3))return 0;
 }
 // 没有事件直到超时也要正常停在可控位置，不能误认为线程仍已停止。
 if(!session_same(s))return 0;
 if(!trace_pause(t,2000))return 0;
 fprintf(t->log,"{\"event\":\"point_restore\",\"id\":\"%s\",\"natural_position_seen\":%s,\"matching_ack\":%s,\"correction_responses\":%d}\n",id,real_seen?"true":"false",ack?"true":"false",correction);
 return real_seen&&ack;
}
static int compare_points(const void*a,const void*b){return strcmp(((const Point*)a)->id,((const Point*)b)->id);}
static int level_matches(Session*s,Point*p){char world[256];if(!p->level[0])return 1;if(!object_name(s,s->world,world,sizeof(world)))return 0;return strcasestr(p->level,world)!=0;}
int main(int argc,char**argv){
 if(argc==2&&!strcmp(argv[1],"--help")){puts("yh_phone_all --pid PID --output NEW_DIR [--query] [--only ID] [--limit N] [--wait-ms 2500] [--height-offset 91]");return 0;}
 int pid=0,query_only=0,limit=MAX_POINTS;unsigned wait_ms=2500;double height=91;const char*output=0,*only=0;
 for(int i=1;i<argc;i++){
  if(!strcmp(argv[i],"--query")){query_only=1;continue;}if(i+1>=argc)return 2;const char*k=argv[i++],*v=argv[i];
  if(!strcmp(k,"--pid"))pid=atoi(v);else if(!strcmp(k,"--output"))output=v;else if(!strcmp(k,"--only"))only=v;else if(!strcmp(k,"--limit"))limit=atoi(v);else if(!strcmp(k,"--wait-ms"))wait_ms=(unsigned)atoi(v);else if(!strcmp(k,"--height-offset"))height=strtod(v,0);else return 2;
 }
 if(pid<1||!output||limit<1||limit>MAX_POINTS||wait_ms<1500||wait_ms>10000||!isfinite(height)||fabs(height)>500)return 2;
 if(mkdir(output,0755)){perror("new output directory");return 3;}char path[1024];snprintf(path,sizeof(path),"%s/events.jsonl",output);FILE*log=fopen(path,"wx");snprintf(path,sizeof(path),"%s/send.bin",output);FILE*raw=fopen(path,"wbx");snprintf(path,sizeof(path),"%s/results.csv",output);FILE*results=fopen(path,"wx");if(!log||!raw||!results)return 3;
 setvbuf(stdout,0,_IONBF,0);setvbuf(log,0,_IOLBF,0);setvbuf(results,0,_IOLBF,0);fprintf(results,"id,before,after,result\n");signal(SIGINT,stop_request);signal(SIGTERM,stop_request);signal(SIGHUP,stop_request);
 Session session={0};Tracer tracer;PBPacket baseline;char current_id[128]={0};memset(&baseline,0,sizeof(baseline));memset(&tracer,0,sizeof(tracer));int rc=0,already=0,attempted=0,success=0,failed=0,skipped=0,unknown=0;uint64_t started=now_ms();
 fprintf(log,"{\"event\":\"start\",\"version\":\"1.1-interrupt-fix-candidate\",\"mode\":\"%s\",\"pid\":%d}\n",query_only?"query":"all-loaded-phone-points",pid);
 if(!session_open(&session,pid,log)){fprintf(stderr,"无法识别固定版本、连接或电话亭表。\n");rc=4;goto end;}
 qsort(session.points,session.point_count,sizeof(Point),compare_points);
 printf("已读取 %d 个MapTransfer电话亭配置，正在识别真实网络线程。\n",session.point_count);
 if(!trace_select(&tracer,&session,log,raw)){fprintf(stderr,"未能识别网络线程或硬件断点不可用。\n");rc=5;goto end;}
 for(int i=0;i<session.point_count&&!phone_stop;i++){
  Point*p=&session.points[i];if(only&&strcmp(p->id,only)){skipped++;continue;}if(!session_same(&session)){rc=6;break;}
  int before=-1;if(!query(&tracer,p,&before,"before")){fprintf(results,"%s,-1,-1,status_query_before_error\n",p->id);rc=phone_stop?130:7;break;}p->active=before;
  if(before){already++;fprintf(results,"%s,1,1,already_active\n",p->id);printf("[%d/%d] %s 已解锁，跳过\n",i+1,session.point_count,p->id);continue;}
  if(query_only){fprintf(results,"%s,0,0,locked\n",p->id);printf("[%d/%d] %s 未解锁\n",i+1,session.point_count,p->id);continue;}
  if(!level_matches(&session,p)){skipped++;fprintf(results,"%s,0,0,other_level_skipped\n",p->id);continue;}
  if(attempted>=limit){skipped++;fprintf(results,"%s,0,0,limit_skipped\n",p->id);continue;}
  attempted++;snprintf(current_id,sizeof(current_id),"%s",p->id);memset(&baseline,0,sizeof(baseline));printf("[%d/%d] 处理 %s ...\n",i+1,session.point_count,p->id);
  if(!send_target(&tracer,p,&baseline,height)){fprintf(results,"%s,0,-1,position_or_request_error\n",p->id);rc=8;break;}
  if(!wait_restore(&tracer,p->id,&baseline,wait_ms)){fprintf(results,"%s,0,-1,restore_not_confirmed\n",p->id);rc=9;break;}
  tracer.position_pending=0;
  if(phone_stop){unknown++;fprintf(results,"%s,0,-1,cancelled_after_restore\n",p->id);break;}int after=-1;if(!query(&tracer,p,&after,"after")){unknown++;fprintf(results,"%s,0,-1,status_query_after_error\n",p->id);rc=phone_stop?130:7;break;}
  if(after){success++;fprintf(results,"%s,0,1,activated_and_position_acknowledged\n",p->id);printf("  激活状态已变为1，原位置上报获确认。\n");}
  else{failed++;fprintf(results,"%s,0,0,not_activated\n",p->id);printf("  原位置已恢复上报，但目标未激活。\n");}
 }
end:
 // 若自然移动RPC尚在执行，先让原生完成再回收借用区域，避免悬空参数指针。
 if(tracer.natural_inflight&&tracer.thread.attached){
  if(!trace_pause(&tracer,2000))rc=10;
  Regs regs;if(trace_regs(&tracer,&regs)&&regs.pc==tracer.natural_return){tracer.saved=regs;tracer.natural_inflight=0;}
  else if(tracer.thread.stopped&&!natural_return(&tracer)){
   // 自然函数无法完成时不得伪造“已恢复”；保留明确异常并让常规收尾处理原线程。
   fprintf(log,"{\"event\":\"natural_rpc_completion_unconfirmed\"}\n");rc=10;
  }
 }
 if(tracer.position_pending&&tracer.thread.attached&&!tracer.natural_inflight){
  // 出错或用户终止后，仍给游戏正常移动一次有界恢复观察机会；不再请求任何新目标。
  if(!trace_pause(&tracer,2000))rc=10;
  if(tracer.thread.stopped&&trace_unborrow(&tracer)){
   int restored=wait_restore(&tracer,current_id,&baseline,2500);
   fprintf(log,"{\"event\":\"error_position_recovery\",\"confirmed\":%s}\n",restored?"true":"false");
   if(restored)tracer.position_pending=0;else rc=10;
  }else rc=10;
 }
 tracer.phase="finish";if(tracer.thread.attached&&!trace_finish(&tracer))rc=10;
 if(phone_stop&&!rc)rc=130;
 fprintf(log,"{\"event\":\"summary\",\"configured\":%d,\"already_active\":%d,\"attempted\":%d,\"newly_active\":%d,\"not_activated\":%d,\"status_unknown\":%d,\"skipped\":%d,\"cancelled\":%s,\"elapsed_ms\":%llu,\"rc\":%d}\n",session.point_count,already,attempted,success,failed,unknown,skipped,phone_stop?"true":"false",(unsigned long long)(now_ms()-started),rc);
 printf("完成：原已解锁%d，新激活%d，未激活%d，状态未知%d，跳过%d，rc=%d\n日志：%s\n",already,success,failed,unknown,skipped,rc,output);session_close(&session);fclose(results);fclose(raw);fclose(log);return rc;
}