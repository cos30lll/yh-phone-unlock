#!/usr/bin/env python3
"""按目标反汇编重建 LSB-first bit reader，输出明确的结构候选，不映射业务语义。"""
from pathlib import Path
import os
import json,collections
R=Path(os.environ['YH_RESEARCH_ROOT']).expanduser().resolve();CAP=R/'network/captures';SID=(CAP/'latest-id.txt').read_text().strip()
RAW=(CAP/(SID+'.bin')).read_bytes();ROWS=[json.loads(x) for x in (CAP/(SID+'.jsonl')).read_text().splitlines()];PACKETS=[x for x in ROWS if x['event']=='packet']
class ReadError(Exception):pass
class Bits:
 def __init__(self,b,n=None,pos=0):self.b=b;self.v=int.from_bytes(b,'little');self.n=len(b)*8 if n is None else n;self.p=pos
 def read(self,n):
  if n<0 or self.p+n>self.n:raise ReadError(f'EOF bit={self.p} need={n} total={self.n}')
  v=(self.v>>self.p)&((1<<n)-1);self.p+=n;return v
 def bounded(self,maxvalue):
  value=0;mask=1
  while value+mask<maxvalue:
   if self.read(1):value|=mask
   mask<<=1
  return value
 def packed(self):
  value=0
  for i in range(5):
   byte=self.read(8);value|=(byte>>1)<<(7*i)
   if not byte&1:return value
  raise ReadError('packed uint32 exceeds 5 bytes')
 def payload(self,n):
  v=self.read(n);return v.to_bytes((n+7)//8,'little').hex()
def get_buffer(p):return RAW[p['raw_offset']:p['raw_offset']+p['captured']]
def base_header(p):
 b=get_buffer(p);start=0 if p['direction']=='send' else 6
 # send 断点计数精确包含 UE termination bit；receive 最后 set bit 是 handler termination。
 if p['direction']=='send':end=p['length_units']-1
 else:end=(len(b)-1)*8+b[-1].bit_length()-1
 r=Bits(b,end,start);h=r.read(32);words=(h&15)+1
 if words>8:raise ReadError('too many history words')
 hist=[r.read(32) for _ in range(words)]
 return r,{'prefix_bits':start,'prefix_value':int.from_bytes(b,'little')&((1<<start)-1),'sequence':h>>18,'ack_sequence':(h>>4)&16383,'history_word_count':words,'history_hex':[f'{x:08x}' for x in hist]}
def parse_bunches(r,maxpacket,version=99):
 out=[]
 while r.p<r.n:
  start=r.p;control=r.read(1);opened=r.read(1) if control else 0;closed=r.read(1) if control else 0;reason=r.bounded(15) if closed else None
  paused=r.read(1);reliable=r.read(1);channel=r.packed();exports=r.read(1);mustmap=r.read(1);partial=r.read(1)
  sequence=r.bounded(1024) if reliable else None
  initial=final=custom=0
  if partial:initial=r.read(1);custom=r.read(1);final=r.read(1)
  channel_name=None
  if reliable or opened:
   hardcoded=r.read(1)
   if not hardcoded:raise ReadError(f'non-hardcoded channel name at bit {r.p-1}')
   channel_name=r.packed()
  payload_bits=r.bounded(maxpacket*8);ps=r.p;payload=r.payload(payload_bits)
  out.append({'header_bit':start,'control':bool(control),'open':bool(opened),'close':bool(closed),'close_reason':reason,'replication_paused':bool(paused),'reliable':bool(reliable),'channel':channel,'package_map_exports':bool(exports),'must_be_mapped_guids':bool(mustmap),'partial':bool(partial),'partial_initial':bool(initial),'partial_final':bool(final),'partial_extra_flag':bool(custom),'channel_sequence_mod1024':sequence,'hardcoded_channel_name_index':channel_name,'payload_bit':ps,'payload_bits':payload_bits,'payload_hex':payload})
  if len(out)>64:raise ReadError('bunch limit')
 return out

def main():
 # 先记录准确 notify 头；packet-info 和 receive 外层在实际读取器复核后再冻结。
 heads=[]
 for i,p in enumerate(PACKETS):
  r,h=base_header(p);h.update({'index':i,'direction':p['direction'],'bits_after_notify':r.n-r.p,'remaining_first32':hex((r.v>>r.p)&0xffffffff),'captured_length_units':p['length_units'],'raw_bytes':p['bytes']});heads.append(h)
 print('first headers',heads[:4]);print('SEND INFO candidates')
 for maxpacket in [512,1024,1200,1400,1500,2048]:
  for info_extra in [0,1]:
   good=[];bad=[];bins=collections.Counter()
   for i,p in enumerate(PACKETS):
    if p['direction']!='send':continue
    r,h=base_header(p)
    try:
     has=r.read(1)
     if has:r.read(10);flag=r.read(1);r.read(info_extra)
     result=parse_bunches(r,maxpacket)
     good.append((i,result));bins.update((x['channel'],x['reliable']) for x in result)
    except ReadError as e:bad.append((i,str(e)))
   print('maxpacket',maxpacket,'extra',info_extra,'pass',len(good),'bad',bad[:2],'channels',bins.most_common(8),'sample',good[:1])
 (R/'network/parse'/f'{SID}.headers.json').write_text(json.dumps(heads,ensure_ascii=False,indent=2))
if __name__=='__main__':main()