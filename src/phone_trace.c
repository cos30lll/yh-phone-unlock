#include "phone_all.h"
#include <sys/ptrace.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#define WALL 0x40000000
static int step_start(Tracer*t,int sig);
int trace_error(Tracer*t,const char*operation,int error,uint64_t expected,uint64_t actual){
 fprintf(t->log,"{\"event\":\"trace_error\",\"phase\":\"%s\",\"id\":\"%s\",\"operation\":\"%s\",\"errno\":%d,\"tid\":%d,\"stopped\":%s,\"stop_signal\":%d,\"stop_event\":%u,\"stop_code\":%d,\"expected\":\"0x%llx\",\"actual\":\"0x%llx\",\"borrowed\":%s,\"injecting\":%s}\n",t->phase?t->phase:"select",t->point_id?t->point_id:"",operation,error,t->thread.tid,t->thread.stopped?"true":"false",t->thread.stop_signal,t->thread.stop_event,t->thread.stop_code,(unsigned long long)expected,(unsigned long long)actual,t->borrowed?"true":"false",t->injecting?"true":"false");return 0;
}
static int regset(Tracer*t,int request,unsigned kind,void*p,size_t n){
 struct iovec v={p,n};if(ptrace(request,t->thread.tid,(void*)(uintptr_t)kind,&v))return trace_error(t,request==PTRACE_GETREGSET?"getregset":"setregset",errno,kind,0);return 1;
}
int trace_regs(Tracer*t,Regs*r){return regset(t,PTRACE_GETREGSET,1,r,sizeof(*r));}
int trace_setregs(Tracer*t,const Regs*r){return regset(t,PTRACE_SETREGSET,1,(void*)r,sizeof(*r));}
int trace_run(Tracer*t){
 if(!t->thread.attached||!t->thread.stopped)return trace_error(t,"continue_state",EINVAL,1,t->thread.stopped);int sig=t->thread.pending_signal;
 if(ptrace(PTRACE_CONT,t->thread.tid,0,(void*)(intptr_t)sig))return trace_error(t,"continue",errno,0,0);
 t->thread.pending_signal=0;t->thread.stopped=0;t->thread.stepping=0;return 1;
}
int trace_wait(Tracer*t,unsigned timeout_ms,int honor_stop){
 uint64_t end=now_ms()+timeout_ms;
 while(now_ms()<end){
  int st=0,p=waitpid(t->thread.tid,&st,WALL|WNOHANG);
  if(p==t->thread.tid){
   if(!WIFSTOPPED(st)){t->thread.attached=0;t->thread.stopped=0;fprintf(t->log,"{\"event\":\"target_thread_exit\",\"status\":%d}\n",st);return 0;}
   t->thread.stopped=1;int sig=WSTOPSIG(st);unsigned event=(unsigned)st>>16;
   t->thread.stop_signal=sig;t->thread.stop_event=event;t->thread.stop_code=0;
   if(event==PTRACE_EVENT_STOP){
    t->thread.interrupt_pending=0;
    if(sig==SIGTRAP)return 1;
    t->thread.pending_signal=sig;return trace_error(t,"external_group_stop",EINTR,0,sig);
   }
   if(sig==SIGTRAP){
    siginfo_t info;if(ptrace(PTRACE_GETSIGINFO,t->thread.tid,0,&info))return trace_error(t,"get_siginfo",errno,0,0);
    t->thread.stop_code=info.si_code;
    if(info.si_code==TRAP_HWBKPT||info.si_code==TRAP_TRACE)return 1;
   }
   t->thread.pending_signal=sig;
   fprintf(t->log,"{\"event\":\"target_signal\",\"signal\":%d,\"code\":%d,\"injected_call\":%s}\n",sig,t->thread.stop_code,t->injecting?"true":"false");
   // 借用调用出现真实信号时回滚；不把用户SIGTRAP误当作硬件断点。
   if(t->injecting||sig==SIGSEGV||sig==SIGBUS||sig==SIGILL||sig==SIGABRT)return -1;
   // 单步途中交付普通信号后仍以SINGLESTEP恢复，不能意外切回CONT后丢失单步完成事件。
   if(t->thread.stepping){if(!step_start(t,sig))return 0;}else if(!trace_run(t))return 0;continue;
  }
  if(p<0&&errno!=EINTR)return trace_error(t,"waitpid",errno,0,0);
  if(honor_stop&&phone_stop)return trace_error(t,"wait_cancelled",ECANCELED,0,0);usleep(500);
 }
 // 观察窗口超时由调用方判断，避免将正常窗口结束记录成底层错误。
 return 0;
}
int trace_pause(Tracer*t,unsigned timeout_ms){
 if(!t->thread.attached)return trace_error(t,"pause_detached",ESRCH,0,0);if(t->thread.stopped)return 1;
 // 硬件断点可能抢先停止，INTERRUPT事件随后到达；未收齐时不重复提交。
 if(!t->thread.interrupt_pending){if(ptrace(PTRACE_INTERRUPT,t->thread.tid,0,0))return trace_error(t,"interrupt",errno,0,0);t->thread.interrupt_pending=1;}
 int waited=trace_wait(t,timeout_ms,0);if(waited==1)return 1;
 return trace_error(t,"pause_wait",waited<0?EINTR:ETIMEDOUT,0,0);
}
int trace_arm(Tracer*t,const uint64_t*addresses,unsigned count){
 if(!t->thread.stopped)return trace_error(t,"arm_running",EBUSY,0,0);Hardware h=t->thread.original;unsigned got=0,slots=h.info&255;
 for(unsigned i=0;i<slots&&got<count;i++)if(!(h.bp[i].control&1)){h.bp[i].address=addresses[got++];h.bp[i].control=0x1e5;}
 if(got!=count)return trace_error(t,"breakpoint_slots",ENOSPC,count,got);
 return regset(t,PTRACE_SETREGSET,0x402,&h,t->thread.hwlen);
}
static int attach(Tracer*t,int tid){
 memset(&t->thread,0,sizeof(t->thread));t->thread.tid=tid;
 if(ptrace(PTRACE_SEIZE,tid,0,0))return trace_error(t,"seize",errno,0,0);t->thread.attached=1;
 if(!trace_pause(t,2000))return 0;
 struct iovec v={&t->thread.original,sizeof(Hardware)};if(ptrace(PTRACE_GETREGSET,tid,(void*)0x402,&v))return trace_error(t,"get_breakpoints",errno,0,0);
 unsigned slots=t->thread.original.info&255;if(slots>16||slots<3)return trace_error(t,"breakpoint_count",ENOSPC,3,slots);t->thread.hwlen=8+slots*16;return v.iov_len>=t->thread.hwlen;
}
static int step_start(Tracer*t,int sig){
 if(ptrace(PTRACE_SINGLESTEP,t->thread.tid,0,(void*)(intptr_t)sig))return trace_error(t,"single_step",errno,0,0);t->thread.pending_signal=0;t->thread.stopped=0;t->thread.stepping=1;return 1;
}
int trace_step(Tracer*t,const uint64_t*addresses,unsigned count){
 Regs before;if(!trace_regs(t,&before)||!trace_arm(t,0,0)||!step_start(t,0))return 0;uint64_t end=now_ms()+1200;
 while(now_ms()<end){
  uint64_t now=now_ms();if(now>=end)break;int waited=trace_wait(t,(unsigned)(end-now),0);
  if(waited!=1)return trace_error(t,"step_wait",waited<0?EINTR:ETIMEDOUT,TRAP_TRACE,t->thread.stop_code);
  if(t->thread.stop_event==PTRACE_EVENT_STOP){
   // 中断可能发生在单步前或单步后。PC已前进则不再额外执行一条；未前进才继续单步。
   Regs current;if(!trace_regs(t,&current))return 0;
   fprintf(t->log,"{\"event\":\"deferred_interrupt\",\"phase\":\"%s\",\"during_step\":true,\"pc_advanced\":%s}\n",t->phase?t->phase:"select",current.pc!=before.pc?"true":"false");
   if(current.pc!=before.pc){t->thread.stepping=0;return trace_arm(t,addresses,count)&&trace_run(t);}
   if(!step_start(t,0))return 0;continue;
  }
  if(t->thread.stop_signal!=SIGTRAP||t->thread.stop_code!=TRAP_TRACE)return trace_error(t,"step_stop_kind",EPROTO,TRAP_TRACE,t->thread.stop_code);
  t->thread.stepping=0;return trace_arm(t,addresses,count)&&trace_run(t);
 }
 return trace_error(t,"step_timeout",ETIMEDOUT,0,0);
}
int trace_to(Tracer*t,uint64_t address,uint64_t expected_x0,unsigned timeout_ms){
 if(!trace_pause(t,2000))return 0;Regs r;if(!trace_regs(t,&r))return 0;
 if(r.pc==address&&(!expected_x0||r.x[0]==expected_x0))return 1;
 if(!trace_arm(t,&address,1))return 0;
 // 同地址但不同对象要先执行原指令，否则可能在同一PC重复命中。
 if(r.pc==address){if(!trace_step(t,&address,1))return 0;}else if(!trace_run(t))return 0;
 uint64_t end=now_ms()+timeout_ms;
 while(!phone_stop){
  uint64_t now=now_ms();if(now>=end)break;int waited=trace_wait(t,(unsigned)(end-now),1);
  if(waited!=1)return trace_error(t,"to_wait",phone_stop?ECANCELED:(waited<0?EINTR:ETIMEDOUT),address,0);
  if(!trace_regs(t,&r))return 0;
  if(t->thread.stop_event==PTRACE_EVENT_STOP){
   // 关键修复：合成停止仅建立可控状态，不代表到达入口；继续等待精确目标断点。
   fprintf(t->log,"{\"event\":\"deferred_interrupt\",\"phase\":\"%s\",\"during_step\":false,\"pc\":\"0x%llx\"}\n",t->phase?t->phase:"select",(unsigned long long)r.pc);
   if(!trace_run(t))return 0;continue;
  }
  if(r.pc!=address)return trace_error(t,"to_pc_mismatch",EPROTO,address,r.pc);
  if(!expected_x0||r.x[0]==expected_x0)return 1;
  if(!trace_step(t,&address,1))return 0;
 }
 return trace_error(t,"to_deadline",phone_stop?ECANCELED:ETIMEDOUT,address,0);
}
int trace_borrow(Tracer*t,const Regs*regs){
 if(t->borrowed||!t->thread.stopped)return trace_error(t,"borrow_state",EBUSY,0,0);t->saved=*regs;t->scratch=(regs->sp-0x9000)&~15ULL;
 if(!mem_read(t->session,t->scratch,t->stack,sizeof(t->stack)))return trace_error(t,"borrow_stack_read",errno,t->scratch,0);
 if(!regset(t,PTRACE_GETREGSET,2,t->fp,sizeof(t->fp)))return 0;t->borrowed=1;return 1;
}
int trace_unborrow(Tracer*t){
 if(!t->borrowed)return 1;
 // 查询超时可能仍在运行；必须先确认停止，再恢复借用区域，不能盲写运行中寄存器。
 if(!trace_pause(t,2000))return 0;int ok=1;
 if(pwrite(t->session->fd,t->stack,sizeof(t->stack),t->scratch)!=(ssize_t)sizeof(t->stack)){trace_error(t,"restore_stack",errno,t->scratch,0);ok=0;}
 if(!regset(t,PTRACE_SETREGSET,2,t->fp,sizeof(t->fp)))ok=0;
 if(!trace_setregs(t,&t->saved))ok=0;
 if(ok){t->borrowed=0;t->injecting=0;t->thread.pending_signal=0;}return ok;
}
int trace_call_arg(Tracer*t,uint64_t function,uint64_t object,uint64_t argument,uint64_t*result){
 if(!t->borrowed||!t->thread.stopped||!session_same(t->session))return trace_error(t,"call_state",EINVAL,function,0);
 uint64_t gate=t->saved.pc;if(!trace_arm(t,&gate,1))return 0;Regs regs=t->saved;
 regs.pc=function;regs.x[0]=object;regs.x[1]=argument;regs.x[30]=gate;regs.sp=t->scratch+0x7800;
 t->injecting=1;if(!regset(t,PTRACE_SETREGSET,2,t->fp,sizeof(t->fp))||!trace_setregs(t,&regs)||!trace_run(t))return 0;
 // 已进入原生调用后不因用户停止而丢弃调用栈。仅接受精确返回断点，合成停止继续等待。
 uint64_t end=now_ms()+4000;
 while(now_ms()<end){
  uint64_t now=now_ms();if(now>=end)break;int waited=trace_wait(t,(unsigned)(end-now),0);
  if(waited!=1)return trace_error(t,"call_wait",waited<0?EINTR:ETIMEDOUT,gate,0);
  if(!trace_regs(t,&regs))return 0;
  if(t->thread.stop_event==PTRACE_EVENT_STOP){if(!trace_run(t))return 0;continue;}
  if(regs.pc!=gate)return trace_error(t,"call_return_pc",EPROTO,gate,regs.pc);
  *result=regs.x[0];t->injecting=0;return 1;
 }
 return trace_error(t,"call_timeout",ETIMEDOUT,gate,0);
}
int trace_call(Tracer*t,uint64_t fn,Name name,uint64_t*result){
 uint64_t arg=t->scratch+0x7f00;if(!t->borrowed)return trace_error(t,"name_without_borrow",EINVAL,0,0);
 if(pwrite(t->session->fd,&name,8,arg)!=8)return trace_error(t,"name_write",errno,arg,0);
 return trace_call_arg(t,fn,t->session->pc,arg,result);
}
int trace_sendlog(Tracer*t,const Regs*r,const char*id){
 if(r->x[0]!=t->session->connection)return 1;unsigned bits=(unsigned)r->x[2];size_t n=(bits+7)/8;if(!bits||n>65536)return 0;
 unsigned char*data=malloc(n);if(!data)return 0;if(!mem_read(t->session,r->x[1],data,n)){free(data);return 0;}
 long off=ftell(t->raw);int ok=fwrite(data,1,n,t->raw)==n;
 fprintf(t->log,"{\"event\":\"send_capture\",\"id\":\"%s\",\"elapsed_ms\":%llu,\"length_bits\":%u,\"bytes\":%zu,\"raw_offset\":%ld}\n",id,(unsigned long long)(now_ms()-t->started_ms),bits,n,off);free(data);return ok;
}
int trace_finish(Tracer*t){
 if(!t->thread.attached)return !t->borrowed;
 int ok=trace_pause(t,2000);
 if(t->thread.stopped){
  if(t->borrowed&&!trace_unborrow(t))ok=0;if(t->thread.hwlen&&!trace_arm(t,0,0))ok=0;
  if(ptrace(PTRACE_DETACH,t->thread.tid,0,(void*)(intptr_t)t->thread.pending_signal)){trace_error(t,"detach",errno,0,0);ok=0;}else t->thread.attached=0;
 }
 fprintf(t->log,"{\"event\":\"detach\",\"tid\":%d,\"ok\":%s,\"context_restored\":%s}\n",t->thread.tid,ok?"true":"false",t->borrowed?"false":"true");return ok;
}
int trace_select(Tracer*t,Session*s,FILE*log,FILE*raw){
 // GameThread同名线程不一定是主网络线程；用真实TickDispatch命中选择，之后仅跟踪一个。
 Tracer candidates[MAX_THREADS];memset(candidates,0,sizeof(candidates));int count=0,selected=-1;char path[128];snprintf(path,sizeof(path),"/proc/%d/task",s->pid);DIR*d=opendir(path);if(!d)return 0;struct dirent*de;
 while((de=readdir(d))&&count<MAX_THREADS){int id=atoi(de->d_name);if(id<1)continue;snprintf(path,sizeof(path),"/proc/%d/task/%d/comm",s->pid,id);FILE*f=fopen(path,"r");if(!f)continue;char name[64]={0};fgets(name,sizeof(name),f);fclose(f);if(strcmp(name,"GameThread\n"))continue;
  Tracer*c=&candidates[count++];c->session=s;c->log=log;c->raw=raw;c->started_ms=now_ms();
  uint64_t gate=s->base+RVA_TICK;
  if(!attach(c,id)||!trace_arm(c,&gate,1)||!trace_run(c)){trace_finish(c);continue;}
 }
 closedir(d);uint64_t end=now_ms()+4000;
 while(selected<0&&now_ms()<end&&!phone_stop){
  for(int i=0;i<count;i++){
   Tracer*c=&candidates[i];if(!c->thread.attached)continue;int st,p=waitpid(c->thread.tid,&st,WALL|WNOHANG);if(p!=c->thread.tid)continue;
   if(!WIFSTOPPED(st)){c->thread.attached=0;continue;}c->thread.stopped=1;Regs regs;
   if(WSTOPSIG(st)==SIGTRAP&&trace_regs(c,&regs)&&regs.pc==s->base+RVA_TICK&&regs.x[0]==s->driver){selected=i;break;}
   c->thread.pending_signal=WSTOPSIG(st)==SIGTRAP?0:WSTOPSIG(st);if(!trace_run(c))break;
  }
  if(selected<0)usleep(500);
 }
 int clean=1;for(int i=0;i<count;i++)if(i!=selected&&!trace_finish(&candidates[i]))clean=0;
 if(selected<0||!clean){if(selected>=0)trace_finish(&candidates[selected]);return 0;}
 *t=candidates[selected];fprintf(log,"{\"event\":\"network_thread_selected\",\"tid\":%d}\n",t->thread.tid);return 1;
}