#!/usr/bin/env python3
"""对真实捕获求解 network field bounded 上界；结果先视为结构候选。"""
from packet_blocks import *
import re
CLASSES={}
text=(R/'output/SDK-verified/SDK_Classes.hpp').read_text()
for hit in re.finditer(r'^struct (\w+)(?: : (\w+))?\n\{\n(.*?)^\};',text,re.M|re.S):
 name,parent,body=hit.groups();func=[]
 for m in re.finditer(r'// Object: Function ([^\n]+)\n\s*// Flags: \[([^\n]+)\]\n\s*// Offset: (0x[0-9a-f]+)\n\s*// Params: [^\n]+\n\s*([^\n]+)',body):
  path,flags,rva,decl=m.groups()
  if 'Net' in flags.split('|'):func.append({'name':path.split('.')[-1],'path':path,'flags':flags,'rva':rva,'declaration':decl})
 CLASSES[name]={'parent':parent,'functions':sorted(func,key=lambda x:x['name'].lower())}
def fields(block,maximum):
 r=Bits(bytes.fromhex(block['payload_hex']),block['payload_bits']);out=[]
 while r.p<r.n:
  pos=r.p;idx=r.bounded(maximum);n=r.packed();ps=r.p;data=r.payload(n)
  out.append({'header_bit':pos,'index':idx,'payload_bit':ps,'bits':n,'hex':data})
  if len(out)>40:raise ReadError('field limit')
 return out
SAMPLES=collections.defaultdict(list)
for i,p in enumerate(PACKETS):
 h,bs=packet_bunches(p)
 for bi,b in enumerate(bs):
  if b['partial']:continue
  for xi,x in enumerate(blocks(b,p['direction'])):
   if not x['has_rep_layout'] and x['object_is_channel_actor']:
    SAMPLES[b['channel']].append((i,p['direction'],x))
if __name__=='__main__':
 for ch,samples in SAMPLES.items():
  candidates=[]
  for mx in range(2,4097):
   try:
    fs=[fields(x,mx) for _,_,x in samples]
    if any(not f for f in fs):continue
    candidates.append(mx)
   except ReadError:continue
  groups=[]
  for mx in candidates:
   if groups and mx==groups[-1][-1]+1:groups[-1].append(mx)
   else:groups.append([mx])
  print('CHANNEL',ch,'samples',len(samples),'bounds',[(g[0],g[-1]) for g in groups])
  if candidates:
   mx=candidates[0];c=collections.Counter();example={}
   for i,d,x in samples:
    for f in fields(x,mx):
     c[(d,f['index'],f['bits'])]+=1;example.setdefault((d,f['index'],f['bits']),(i,f['hex']))
   for k,count in c.most_common():print(k,'count',count,'example',example[k])
 print('CLASS RPCS')
 for name in ['ACharacter','AHTCharacter','AHTPlayerController','AHottaPlayerController','ACommonPlayerController','APlayerController','AActor']:
  a=CLASSES[name];print(name,'parent',a['parent'],'count',len(a['functions']))
  for j,f in enumerate(a['functions']):
   if name=='ACharacter' or any(k in f['name'] for k in ['Teleport','Interact']):print(j,f['name'])
 (R/'network/parse/sdk-net-functions.json').write_text(json.dumps(CLASSES,ensure_ascii=False,indent=2))