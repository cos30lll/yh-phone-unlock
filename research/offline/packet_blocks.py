#!/usr/bin/env python3
from parse_ue_packets import *

def packet_bunches(p):
 r,h=base_header(p)
 if p['direction']=='receive':r.n-=1
 info=r.read(1)
 if info:
  r.read(10);flag=r.read(1)
  if p['direction']=='receive' and flag:r.read(8)
 return h,parse_bunches(r,1024)

def packed64(r):
 value=0
 for i in range(10):
  b=r.read(8);value|=(b>>1)<<(7*i)
  if not b&1:return value
 raise ReadError('packed64 overflow')

def blocks(bunch,direction):
 r=Bits(bytes.fromhex(bunch['payload_hex']),bunch['payload_bits']);out=[]
 while r.p<r.n:
  start=r.p;rep=r.read(1);actor=r.read(1);guid=None;stable=None
  if not actor:
   guid=packed64(r)
   if guid==1:raise ReadError('Default NetGUID inline path requires full object reader')
   if direction=='receive':
    stable=r.read(1)
    if not stable:raise ReadError('dynamic subobject class/outer header not yet implemented')
  n=r.packed();pos=r.p;data=r.payload(n)
  out.append({'block_header_bit':start,'has_rep_layout':bool(rep),'object_is_channel_actor':bool(actor),'subobject_netguid':guid,'stably_named':None if stable is None else bool(stable),'payload_bit':pos,'payload_bits':n,'payload_hex':data})
 return out

def main():
 c=collections.Counter();failed=[];total=0;bsum=0;guidc=collections.Counter();out=[]
 for p in PACKETS:
  h,bunches=packet_bunches(p)
  for b in bunches:
   total+=1
   try:
    a=blocks(b,p['direction']);k=(p['direction'],b['channel'],b['reliable']);c[k]+=1;bsum+=len(a)
    for x in a:
     if x['subobject_netguid'] is not None:guidc[x['subobject_netguid']]+=1
    if c[k]<=2:print(h['sequence'],k,'blocks',a)
   except ReadError as e:failed.append((h['sequence'],p['direction'],b['channel'],str(e)))
 print('SUMMARY',total,'BUNCHES',sum(c.values()),'COMPLETE',bsum,'BLOCKS','FAIL',len(failed));print('GROUPS',dict(c));print('GUIDS',guidc);print('FAILURES',failed[:20])
if __name__=='__main__':main()