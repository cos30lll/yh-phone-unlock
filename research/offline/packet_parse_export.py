#!/usr/bin/env python3
"""实际200包的严格解析、重编码边界核对及可读报告；不进行动态附加。"""
from parse_ue_packets import *
from packet_blocks import blocks
import csv,hashlib

class BitWriter:
 def __init__(self):self.value=0;self.p=0
 def put(self,v,n):
  if v<0 or v>=1<<n:raise ValueError('writer out of range')
  self.value|=v<<self.p;self.p+=n
 def packed(self,v):
  while v>=128:self.put(((v&127)<<1)|1,8);v>>=7
  self.put(v<<1,8)
 def bounded(self,v,maximum):
  acc=0;mask=1
  while acc+mask<maximum:
   bit=bool(v&mask);self.put(int(bit),1)
   if bit:acc|=mask
   mask<<=1
  if acc!=v:raise ValueError('bounded value not representable')

def write_bunch(w,b):
 w.put(int(b['control']),1)
 if b['control']:
  w.put(int(b['open']),1);w.put(int(b['close']),1)
  if b['close']:w.bounded(b['close_reason'],15)
 w.put(int(b['replication_paused']),1);w.put(int(b['reliable']),1);w.packed(b['channel'])
 for k in ['package_map_exports','must_be_mapped_guids','partial']:w.put(int(b[k]),1)
 if b['reliable']:w.bounded(b['channel_sequence_mod1024'],1024)
 if b['partial']:
  for k in ['partial_initial','partial_extra_flag','partial_final']:w.put(int(b[k]),1)
 if b['reliable'] or b['open']:
  w.put(1,1);w.packed(b['hardcoded_channel_name_index'])
 w.bounded(b['payload_bits'],8192)
 w.put(int.from_bytes(bytes.fromhex(b['payload_hex']),'little'),b['payload_bits'])

def decode(p,index,defer_unsupported=False):
 raw=get_buffer(p);r,h=base_header(p);isrecv=p['direction']=='receive'
 if isrecv:r.n-=1
 body_end=r.n;notify_end=r.p
 has=r.read(1);timestamp=r.read(10) if has else None;flag=r.read(1) if has else None
 frame_time=r.read(8) if isrecv and flag else None;bunch_begin=r.p
 bunches=parse_bunches(r,1024)
 if r.p!=r.n:raise ReadError('did not consume inner body')
 out={k:p[k] for k in ['direction','tid','elapsed_ms','connection','raw_offset','bytes','length_units','unit']}
 out.update({'index':index,'transport':h,'packet_info':{'has_info':bool(has),'timing_value_10bit':timestamp,'timing_flag':flag,'server_frame_time_byte':frame_time},'bunch_start_bit':bunch_begin,'inner_data_end_bit':body_end,'bunch_count':len(bunches),'bunches':bunches})
 # 一批真实样本的原位重编码，验证每个已解析字段和完整边界。
 w=BitWriter();w.put(h['prefix_value'],h['prefix_bits']);w.put((h['sequence']<<18)|(h['ack_sequence']<<4)|(h['history_word_count']-1),32)
 for hist in h['history_hex']:w.put(int(hist,16),32)
 w.put(has,1)
 if has:w.put(timestamp,10);w.put(flag,1)
 if isrecv and flag:w.put(frame_time,8)
 for b in bunches:write_bunch(w,b)
 assert w.p==body_end
 w.put(1,1)
 if isrecv:w.put(1,1)
 validbits=(len(raw)-1)*8+raw[-1].bit_length() if isrecv else p['length_units']
 assert w.p==validbits and w.value==int.from_bytes(raw,'little')&((1<<validbits)-1),index
 out['reencoded_valid_bits_match']=True
 for b in bunches:
  # 分片先保留原始 bunch，交给本批会话解析器按可靠通道序列重组。
  if b['package_map_exports'] or b['must_be_mapped_guids'] or b['partial'] or b['open']:
   if not defer_unsupported:raise ReadError('requires additional session context')
   b['content_blocks_complete']=False;b['deferred_reason']='requires reassembly or additional session context';continue
  b['content_blocks']=blocks(b,p['direction'])
  b['content_blocks_complete']=True
 return out

def main():
 outdir=R/'network/parse';outdir.mkdir(exist_ok=True);parsed=[decode(p,i) for i,p in enumerate(PACKETS)];channels={};dirstats={}
 for d in ['send','receive']:
  a=[x for x in parsed if x['direction']==d];b=[z for x in a for z in x['bunches']];bl=[z for x in b for z in x['content_blocks']];seq=[x['transport']['sequence'] for x in a]
  dirstats[d]={'packets':len(a),'bunches':len(b),'content_blocks':len(bl),'no_bunch_packets':sum(not x['bunches'] for x in a),'first_sequence':seq[0],'last_sequence':seq[-1],'sequence_gaps':sum(((y-x)&16383)!=1 for x,y in zip(seq,seq[1:])),'raw_bytes':sum(x['bytes'] for x in a)}
 for p in parsed:
  for b in p['bunches']:
   key=str(b['channel']);q=channels.setdefault(key,{'send_reliable':0,'send_unreliable':0,'receive_reliable':0,'receive_unreliable':0,'content_blocks':0,'blocks_with_rep_layout':0,'subobject_guids':set(),'hardcoded_channel_names':set()})
   q[p['direction']+('_reliable' if b['reliable'] else '_unreliable')]+=1;q['content_blocks']+=len(b['content_blocks'])
   if b['hardcoded_channel_name_index'] is not None:q['hardcoded_channel_names'].add(b['hardcoded_channel_name_index'])
   for block in b['content_blocks']:
    q['blocks_with_rep_layout']+=block['has_rep_layout']
    if block['subobject_netguid'] is not None:q['subobject_guids'].add(block['subobject_netguid'])
 for q in channels.values():
  q['subobject_guids']=sorted(q['subobject_guids']);q['hardcoded_channel_names']=sorted(q['hardcoded_channel_names'])
 summary={'capture':SID,'packets':len(parsed),'bunches':sum(x['bunch_count'] for x in parsed),'content_blocks':sum(len(b['content_blocks']) for x in parsed for b in x['bunches']),'exact_inner_parse':len(parsed),'reencoded_valid_bits_match':sum(x['reencoded_valid_bits_match'] for x in parsed),'by_direction':dirstats,'channels':channels,'capture_sha256':hashlib.sha256(RAW).hexdigest(),'layout_status':{'notify_header':'confirmed by target read/write instructions','recv_prefix_bits':6,'recv_prefix_value':4,'recv_prefix_format':'stateless:2-bit session +3-bit client +1-bit handshake, magic-length assumed zero for sample','payload_length_codec':'13-bit bounded uint for sample; runtime MaxPacket not read because process unavailable; 8192 used as equivalent sample bound','content_blocks':'all samples consumed; actor/subobject identities unresolved','rpc_names':'unresolved: requires live channel actor + NetGUID cache + FClassNetCache/FNetFieldExportGroup','property_values':'unresolved: requires object class FRepLayout and connection state'}}
 (outdir/f'{SID}.parsed.jsonl').write_text('\n'.join(json.dumps(x,ensure_ascii=False) for x in parsed)+'\n')
 (outdir/f'{SID}.summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2)+'\n')
 with (outdir/f'{SID}.bunches.csv').open('w',newline='') as f:
  writer=csv.writer(f);writer.writerow(['packet_index','direction','packet_sequence','ack_sequence','channel','reliable','channel_sequence_mod1024','payload_bits','content_blocks','payload_hex'])
  for p in parsed:
   for b in p['bunches']:writer.writerow([p['index'],p['direction'],p['transport']['sequence'],p['transport']['ack_sequence'],b['channel'],b['reliable'],b['channel_sequence_mod1024'],b['payload_bits'],len(b['content_blocks']),b['payload_hex']])
 lines=[f'Capture {SID}',f'Packets={summary["packets"]} Bunches={summary["bunches"]} ContentBlocks={summary["content_blocks"]} ExactReencode={summary["reencoded_valid_bits_match"]}', '业务 RPC 名称/属性值尚未命名；channel 不是协议号。', '']
 for p in parsed:
  h=p['transport'];lines.append(f'[{p["elapsed_ms"]:9.3f}ms] {p["direction"].upper():7s} seq={h["sequence"]} ack={h["ack_sequence"]} history={h["history_hex"]} bytes={p["bytes"]} bunches={p["bunch_count"]}')
  for b in p['bunches']:
   lines.append(f'  channel={b["channel"]} reliable={b["reliable"]} chseq={b["channel_sequence_mod1024"]} payload_bits={b["payload_bits"]} blocks={len(b["content_blocks"])}')
   for block in b['content_blocks']:
    obj='channel_actor' if block['object_is_channel_actor'] else 'subobject_netguid='+str(block['subobject_netguid'])
    lines.append(f'    object={obj} has_rep_layout={block["has_rep_layout"]} bits={block["payload_bits"]} hex={block["payload_hex"][:128]}'+('...' if len(block['payload_hex'])>128 else ''))
 (outdir/f'{SID}.decoded.txt').write_text('\n'.join(lines)+'\n');print(json.dumps(summary,ensure_ascii=False,indent=2));print('\n'.join(lines[:18]))
if __name__=='__main__':main()