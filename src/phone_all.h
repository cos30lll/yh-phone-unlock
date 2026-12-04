#ifndef PHONE_ALL_H
#define PHONE_ALL_H
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <signal.h>
#include "phone_bits.h"
#define MAX_POINTS 256
#define MAX_THREADS 24
#define STACK_SIZE 32768
#define RVA_QUERY 0x9cb92f8ULL
#define RVA_ACTIVATE 0xb7cdb00ULL
#define RVA_MOVE 0x5446440ULL
#define RVA_RESPONSE 0x54c14acULL
#define RVA_SEND 0x77dd70cULL
#define RVA_TICK 0x77e02e4ULL
// 固定构建RVA与对象布局是版本约束；PID/基址/对象/FName/线程均在运行时发现。
typedef struct {uint32_t id,number;} Name;
typedef struct {char id[128],level[256];Name name;double xyz[3];int active,default_active;} Point;
typedef struct {int pid,fd,point_count;uint64_t base,world,driver,connection,pc,pawn,movement,table;Point points[MAX_POINTS];} Session;
typedef struct {uint64_t x[31],sp,pc,pstate;} Regs;
typedef struct {uint32_t info,pad;struct{uint64_t address;uint32_t control,pad;} bp[16];} Hardware;
typedef struct {int tid,attached,stopped,pending_signal,stop_signal,stop_code,stepping,interrupt_pending;unsigned stop_event;size_t hwlen;Hardware original;} Thread;
typedef struct {
 Session *session;Thread thread;FILE *log,*raw;uint64_t started_ms;int injecting,borrowed,natural_inflight,position_pending;
 const char *phase,*point_id;
 Regs saved;unsigned char fp[528],stack[STACK_SIZE];uint64_t scratch,natural_return;
} Tracer;
extern volatile sig_atomic_t phone_stop;
uint64_t now_ms(void);
int mem_read(Session*s,uint64_t address,void*buffer,size_t size);
uint64_t read_u64(Session*s,uint64_t address);
int read_i32(Session*s,uint64_t address);
int object_name(Session*s,uint64_t object,char*buffer,size_t cap);
int name_string(Session*s,Name name,char*buffer,size_t cap);
int session_open(Session*s,int pid,FILE*log);
int session_refresh(Session*s,FILE*log);
int session_same(Session*s);
void session_close(Session*s);
int trace_select(Tracer*t,Session*s,FILE*log,FILE*raw);
int trace_arm(Tracer*t,const uint64_t*addresses,unsigned count);
int trace_run(Tracer*t);
int trace_wait(Tracer*t,unsigned timeout_ms,int honor_stop);
int trace_pause(Tracer*t,unsigned timeout_ms);
int trace_error(Tracer*t,const char*operation,int error,uint64_t expected,uint64_t actual);
int trace_regs(Tracer*t,Regs*r);
int trace_setregs(Tracer*t,const Regs*r);
int trace_step(Tracer*t,const uint64_t*addresses,unsigned count);
int trace_to(Tracer*t,uint64_t address,uint64_t expected_x0,unsigned timeout_ms);
int trace_call(Tracer*t,uint64_t function,Name name,uint64_t *result);
int trace_call_arg(Tracer*t,uint64_t function,uint64_t object,uint64_t argument,uint64_t *result);
int trace_borrow(Tracer*t,const Regs*regs);
int trace_unborrow(Tracer*t);
int trace_sendlog(Tracer*t,const Regs*regs,const char*id);
int trace_finish(Tracer*t);
#endif