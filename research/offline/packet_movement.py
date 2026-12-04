#!/usr/bin/env python3
"""按本 ELF 原生读写器解析角色移动；只处理实际出现的分支，未知分支保留异常。"""
from packet_field_candidates import *
import struct,math

def f32(r):return struct.unpack('<f',r.read(32).to_bytes(4,'little'))[0]
def svalue(v,n):return v-(1<<n) if v&(1<<(n-1)) else v
def vector(r,scale):
 # RVA 0x3b437fc：7bit header，低6位宽度，bit6决定是否除以缩放。
 h=r.bounded(128);n=h&63
 if n:return [svalue(r.read(n),n)/(scale if h&64 else 1) for _ in range(3)]
 return [struct.unpack('<d' if h&64 else '<f',r.read(64 if h&64 else 32).to_bytes(8 if h&64 else 4,'little'))[0] for _ in range(3)]
def rotator(r):return [r.read(16)*360/65536 if r.read(1) else 0 for _ in range(3)]
def network_name(r):
 if r.read(1):return {'hardcoded':r.packed()}
 n=r.read(32);n=n-(1<<32) if n&0x80000000 else n
 data=bytes.fromhex(r.payload(abs(n)*(16 if n<0 else 8)))
 return {'name':data.decode('utf-16-le' if n<0 else 'utf-8',errors='replace').rstrip('\0'),'number':r.read(32)}
def packed_bits(f):
 r=Bits(bytes.fromhex(f['hex']),f['bits']);present=r.read(1)
 if not present:raise ReadError('absent packed struct')
 n=r.packed();h=r.payload(n)
 if r.p!=r.n:raise ReadError(f'packed struct tail {r.n-r.p}')
 return Bits(bytes.fromhex(h),n),h

def move_data(r,kind):
 start=r.p
 # HT 扩展 RVA 0x9afa628 先于标准 FCharacterNetworkMoveData。
 a={'kind':kind,'start_bit':start,'extension_rotation':rotator(r),'extension_vector':vector(r,10),'timestamp':f32(r),'acceleration':vector(r,10),'client_location':vector(r,100),'control_rotation':rotator(r)}
 a['compressed_flags']=r.read(8) if r.read(1) else 0
 a['movement_base_netguid']=packed64(r) if r.read(1) else 0
 a['base_bone']=network_name(r) if r.read(1) else None
 a['movement_mode']=r.read(8) if r.read(1) else 1
 a['end_bit']=r.p
 return a

def movement(f,d):
 r,h=packed_bits(f);out={'inner_bits':r.n,'inner_hex':h}
 if d=='receive':
  good=r.read(1);ts=f32(r);out.update({'ack_good_move':bool(good),'timestamp':ts,'contains_position':not bool(good)})
  if not good:raise ReadError('correction response not yet implemented')
 else:
  out['moves']=[move_data(r,'new')];out['has_pending']=bool(r.read(1))
  if out['has_pending']:
   out['disable_combined_scoped_move']=bool(r.read(1));out['moves'].append(move_data(r,'pending'))
  out['has_old']=bool(r.read(1))
  if out['has_old']:out['moves'].append(move_data(r,'old'))
  out['hybrid_root_motion']=bool(r.read(1))
 if r.p!=r.n:raise ReadError(f'movement trailing bits {r.n-r.p} at {r.p}/{r.n}')
 out['consumed_all_bits']=True;return out

def main():
 good=[];bad=[]
 for i,d,x in SAMPLES[10]:
  for f in fields(x,256):
   try:good.append({'packet_index':i,'direction':d,'field_index':f['index'],'data':movement(f,d)})
   except Exception as e:bad.append((i,d,str(e)))
 p=R/'network/parse';(p/(SID+'.movement.jsonl')).write_text(''.join(json.dumps(x,ensure_ascii=False)+'\n' for x in good));(p/(SID+'.movement-failures.json')).write_text(json.dumps(bad,ensure_ascii=False,indent=2))
 print('PASS',len(good),'FAIL',len(bad),'ERRORS',bad[:10])
 print('FIRST',good[:2]);print('KINDS',collections.Counter((x['direction'],x['data'].get('ack_good_move')) for x in good))
if __name__=='__main__':main()