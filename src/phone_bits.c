#include "phone_bits.h"
#include <string.h>
#include <math.h>
#include <limits.h>
// LSB-first读取与原样拷贝并行；只替换ClientLoc字段，其他位保持来源记录。
typedef struct {const unsigned char *src;unsigned n,p;PBPacket*out;int error;} Reader;
static uint64_t readbits(Reader*r,unsigned n){
 if(n>64||r->p+n>r->n){r->error=1;return 0;}uint64_t v=0;
 for(unsigned i=0;i<n;i++)v|=(uint64_t)((r->src[(r->p+i)/8]>>((r->p+i)%8))&1U)<<i;r->p+=n;return v;
}
static void putbits(Reader*r,uint64_t v,unsigned n){
 if(n>64||r->out->bits+n>PB_CAP*8){r->error=1;return;}
 for(unsigned i=0;i<n;i++){unsigned p=r->out->bits++;if((v>>i)&1)r->out->data[p/8]|=1U<<(p%8);}
}
static uint64_t copybits(Reader*r,unsigned n){uint64_t v=readbits(r,n);putbits(r,v,n);return v;}
static int64_t signedvalue(uint64_t v,unsigned n){if(n==64)return (int64_t)v;return (int64_t)((v^(1ULL<<(n-1)))-(1ULL<<(n-1)));}
static void rot(Reader*r){for(unsigned i=0;i<3;i++)if(copybits(r,1))copybits(r,16);}
static int vector(Reader*r,double value[3],double scale,const double*target){
 unsigned h=readbits(r,7),n=h&63;double temp[3];
 for(unsigned i=0;i<3;i++){
  if(n)temp[i]=(double)signedvalue(readbits(r,n),n)/((h&64)?scale:1.0);
  else if(h&64){uint64_t v=readbits(r,64);memcpy(&temp[i],&v,8);}
  else{uint32_t v=(uint32_t)readbits(r,32);float f;memcpy(&f,&v,4);temp[i]=f;}
  if(!isfinite(temp[i]))return 0;
 }
 if(value)memcpy(value,temp,sizeof(temp));
 if(!target){
  // 没有替换时按原头与原数据位复制，避免浮点往返改变原始值。
  unsigned end=r->p,begin=end-(n?n*3:((h&64)?192:96));putbits(r,h,7);r->p=begin;
  for(unsigned i=0;i<3;i++)copybits(r,n?n:((h&64)?64:32));return !r->error;
 }
 int64_t q[3];unsigned width=2;
 for(unsigned i=0;i<3;i++){if(!isfinite(target[i])||fabs(target[i])>100000000.0)return 0;q[i]=llround(target[i]*scale);while(width<62&&(q[i]<-(1LL<<(width-1))||q[i]>=(1LL<<(width-1))))width++;}
 putbits(r,64|width,7);for(unsigned i=0;i<3;i++)putbits(r,(uint64_t)q[i],width);return !r->error;
}
static int packed64(Reader*r){for(unsigned i=0;i<10;i++){unsigned b=copybits(r,8);if(!(b&1))return !r->error;}return 0;}
static int packed32(Reader*r){for(unsigned i=0;i<5;i++){unsigned b=copybits(r,8);if(!(b&1))return !r->error;}return 0;}
static int fname(Reader*r){
 if(copybits(r,1))return packed32(r);
 int32_t n=(int32_t)copybits(r,32);if(n==INT_MIN||n>1024||n<-1024)return 0;unsigned bits=(unsigned)(n<0?-n:n)*(n<0?16:8);
 while(bits){unsigned k=bits>32?32:bits;copybits(r,k);bits-=k;}copybits(r,32);return !r->error;
}
static int move(Reader*r,const double*target){
 if(r->out->count>=3)return 0;PBMove*m=&r->out->move[r->out->count++];rot(r);if(!vector(r,0,10,0))return 0;
 uint32_t ts=(uint32_t)copybits(r,32);memcpy(&m->timestamp,&ts,4);if(!isfinite(m->timestamp)||m->timestamp<0)return 0;
 if(!vector(r,m->accel,10,0)||!vector(r,m->location,100,target))return 0;rot(r);
 m->flags=copybits(r,1)?copybits(r,8):0;
 if(copybits(r,1)&&!packed64(r))return 0;
 if(copybits(r,1)&&!fname(r))return 0;
 m->mode=copybits(r,1)?copybits(r,8):1;return !r->error;
}
int pb_transform(const unsigned char *src,unsigned bits,const double*target,PBPacket*out){
 if(!src||!out||bits<32||bits>PB_CAP*8)return 0;memset(out,0,sizeof(*out));Reader r={src,bits,0,out,0};
 if(!move(&r,target))return 0;
 if(copybits(&r,1)){copybits(&r,1);if(!move(&r,target))return 0;}
 if(copybits(&r,1)&&!move(&r,target))return 0;copybits(&r,1);
 return !r.error&&r.p==r.n;
}