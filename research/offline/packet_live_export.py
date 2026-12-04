#!/usr/bin/env python3
"""冻结本批电话亭/移动分析。离线处理，不附加、不改包、不发包。
字段 bound 使用本批全部样本共同相容的代表值；不冒称已读到运行时 ClassNetCache。
"""
from packet_movement import *
from packet_parse_export import decode
import csv,hashlib
OUT=R/'network/parse';PREFIX=SID

def write_json(name,obj):
 (OUT/f'{PREFIX}.{name}.json').write_text(json.dumps(obj,ensure_ascii=False,indent=2)+'\n')
def write_jsonl(name,items):
 (OUT/f'{PREFIX}.{name}.jsonl').write_text(''.join(json.dumps(x,ensure_ascii=False)+'\n' for x in items))
def write_csv(name,columns,rows):
 with (OUT/f'{PREFIX}.{name}.csv').open('w',newline='') as f:
  w=csv.writer(f);w.writerow(columns);w.writerows(rows)

def main():
 parsed=[decode(p,i,True) for i,p in enumerate(PACKETS)]
 contexts={x['channel_index']:x for x in ROWS if x['event']=='channel_context'}
 partial={};merged=[];failures=[]
 for p in parsed:
  for bi,b in enumerate(p['bunches']):
   b['actor_class_at_capture_start']=contexts.get(b['channel'],{}).get('actor_class')
   if not b['partial']:continue
   key=(p['direction'],b['channel'])
   if b['partial_initial']:
    if key in partial:raise ReadError('overlapping partial')
    partial[key]=[]
   if key not in partial:raise ReadError('missing initial fragment')
   a=partial[key]
   if a and (b['channel_sequence_mod1024']-a[-1][1]['channel_sequence_mod1024'])%1024!=1:raise ReadError('fragment reliable sequence gap')
   a.append((p['index'],b))
   if b['partial_final']:
    value=0;n=0
    for _,x in a:value|=int.from_bytes(bytes.fromhex(x['payload_hex']),'little')<<n;n+=x['payload_bits']
    group={'direction':p['direction'],'channel':b['channel'],'source_packet_indices':[i for i,_ in a],'payload_bits':n,'payload_hex':value.to_bytes((n+7)//8,'little').hex()}
    group['content_blocks']=blocks(group,p['direction']);group['complete']=True;merged.append(group)
    b['content_blocks']=group['content_blocks'];b['content_blocks_complete']=True;b['reassembled_from_packet_indices']=group['source_packet_indices'];del partial[key]
 if partial:raise ReadError('incomplete fragment group')
 fields_out=[];movement_out=[];phone=[];explore=[];csvmoves=[];csvacks=[];candidates=[];blockstats=collections.Counter();fieldstats=collections.Counter();bunchrows=[]
 representatives={3:225,4:883,10:256}
 anchors={3:{155:'HTGame.HTPlayerController.RecordAntiPlugDataRPC',156:'HTGame.HTPlayerController.Server_ActivateTeleport'},4:{166:'HTGame.HTPlayerState.Client_HeartbeatResponse',497:'HTGame.HTPlayerState.Server_Heartbeat',365:'HTGame.HTPlayerState.ClientPopUpMapExploreTip'},10:{42:'Engine.Character.ServerMovePacked',33:'Engine.Character.ClientMoveResponsePacked'}}
 for p in parsed:
  for bi,b in enumerate(p['bunches']):
   bunchrows.append([p['index'],p['elapsed_ms'],p['direction'],p['transport']['sequence'],b['channel'],b['reliable'],b['partial'],b['payload_bits'],len(b.get('content_blocks',[])),b['payload_hex']])
   for xi,x in enumerate(b.get('content_blocks',[])):
    blockstats[(p['direction'],b['channel'],x['has_rep_layout'],x['object_is_channel_actor'])]+=1
    if x['has_rep_layout'] or not x['object_is_channel_actor'] or b['channel'] not in representatives:continue
    try:fs=fields(x,representatives[b['channel']])
    except Exception as e:
     failures.append({'packet_index':p['index'],'channel':b['channel'],'error':str(e),'layer':'network_field'});continue
    x['network_fields']=fs
    for fi,f in enumerate(fs):
     item={'packet_index':p['index'],'elapsed_ms':p['elapsed_ms'],'direction':p['direction'],'packet_sequence':p['transport']['sequence'],'raw_offset':p['raw_offset'],'packet_bytes':p['bytes'],'bunch_index':bi,'block_index':xi,'channel':b['channel'],'reliable':b['reliable'],'field':f,'rpc_name':anchors.get(b['channel'],{}).get(f['index']),'mapping_evidence':'target FName lexical sorting + SDK class hierarchy + decoded actual parameter layout; live FClassNetCache not captured','field_bound_representative':representatives[b['channel']]}
     fieldstats[(p['direction'],b['channel'],f['index'])]+=1
     if b['channel']==10:
      if (p['direction'],f['index']) not in [('send',42),('receive',33)]:raise ReadError('unexpected movement RPC index')
      item['decoded_parameters']=movement(f,p['direction']);movement_out.append(item)
      if p['direction']=='send':
       for m in item['decoded_parameters']['moves']:
        csvmoves.append([p['index'],p['elapsed_ms'],p['transport']['sequence'],m['kind'],m['timestamp'],*m['client_location'],*m['acceleration'],*m['control_rotation'],m['movement_mode'],m['compressed_flags']])
      else:csvacks.append([p['index'],p['elapsed_ms'],p['transport']['sequence'],item['decoded_parameters']['timestamp'],True,False])
     if b['channel']==3 and f['index']==156 and p['direction']=='send':
      q=Bits(bytes.fromhex(f['hex']),f['bits']);present=q.read(1)
      if not present:raise ReadError('missing TeleportID')
      item['decoded_parameters']={'TeleportID':network_name(q)}
      if q.p!=q.n:raise ReadError('ActivateTeleport tail')
      phone.append(item)
     if b['channel']==4 and f['index']==365 and p['direction']=='receive':
      q=Bits(bytes.fromhex(f['hex']),f['bits']);names=[]
      for _ in range(2):names.append(network_name(q) if q.read(1) else None)
      if q.p!=q.n:raise ReadError('ExploreTip tail')
      item['decoded_parameters']=dict(zip(['AreaId','ExploreID'],names));explore.append(item)
     fields_out.append(item)
 for entry in phone:
  i=entry['packet_index'];p=parsed[i]
  entry['raw_packet_hex']=get_buffer(PACKETS[i]).hex();entry['capture_length_units']=PACKETS[i]['length_units'];entry['capture_unit']=PACKETS[i]['unit'];entry['packet_transport']=p['transport'];entry['bunch_payload_hex']=p['bunches'][entry['bunch_index']]['payload_hex'];entry['bunch_payload_bits']=p['bunches'][entry['bunch_index']]['payload_bits'];entry['coordinate_in_same_packet']=[m['decoded_parameters']['moves'] for m in movement_out if m['packet_index']==i and m['direction']=='send']
 # 用真实 float 时间戳关联响应；首次响应可能对应抓取开始之前的移动。
 times=collections.defaultdict(list)
 for item in movement_out:
  if item['direction']=='send':
   for m in item['decoded_parameters']['moves']:times[m['timestamp']].append({'packet_index':item['packet_index'],'kind':m['kind'],'elapsed_ms':item['elapsed_ms']})
 for item in movement_out:
  if item['direction']=='receive':item['matched_sent_move_records']=[x for x in times[item['decoded_parameters']['timestamp']] if x['elapsed_ms']<=item['elapsed_ms']]
 write_jsonl('parsed',parsed);write_jsonl('fields',fields_out);write_jsonl('movement-rpc',movement_out);write_json('phone-unlock',phone);write_json('explore-tip',explore);write_json('reassembled',merged);write_json('analysis-failures',failures)
 write_csv('positions',['packet_index_0based','elapsed_ms','packet_sequence','move_kind','timestamp','x','y','z','accel_x','accel_y','accel_z','pitch_deg','yaw_deg','roll_deg','movement_mode','compressed_flags'],csvmoves)
 write_csv('movement-acks',['packet_index_0based','elapsed_ms','packet_sequence','timestamp','ack_good_move','contains_position'],csvacks)
 write_csv('bunches',['packet_index_0based','elapsed_ms','direction','packet_sequence','channel','reliable','partial','payload_bits','content_blocks','payload_hex'],bunchrows)
 subset=sorted({466,468,469,473})
 write_json('key-packets',[{'packet_index':i,'capture_metadata':PACKETS[i],'raw_packet_hex':get_buffer(PACKETS[i]).hex(),'parsed':parsed[i]} for i in subset])
 summary={'capture':SID,'packet_indices':'zero based','packets':len(parsed),'by_direction':dict(collections.Counter(p['direction'] for p in parsed)),'bunches':sum(p['bunch_count'] for p in parsed),'reencoded_valid_bits_match':sum(p['reencoded_valid_bits_match'] for p in parsed),'fragment_bunches':sum(b['partial'] for p in parsed for b in p['bunches']),'reassembled_groups':len(merged),'content_blocks_after_reassembly':sum(len(b.get('content_blocks',[])) for p in parsed for b in p['bunches']),'structural_field_count':len(fields_out),'analysis_failures':len(failures),'client_movement_rpcs':sum(x['direction']=='send' for x in movement_out),'client_movement_records':len(csvmoves),'server_movement_responses':len(csvacks),'server_good_move_acks':len(csvacks),'server_movement_coordinate_corrections':0,'phone_unlock_requests':len(phone),'phone_teleport_id':[x['decoded_parameters']['TeleportID'] for x in phone],'explore_tip_notifications':[x['decoded_parameters'] for x in explore],'position_range_xyz':[[min(x[5+i] for x in csvmoves),max(x[5+i] for x in csvmoves)] for i in range(3)],'unparsed_rep_layout_blocks':sum(x['has_rep_layout'] for p in parsed for b in p['bunches'] for x in b.get('content_blocks',[])),'unresolved_subobject_blocks':sum(not x['object_is_channel_actor'] for p in parsed for b in p['bunches'] for x in b.get('content_blocks',[])),'field_bound_candidates':{'channel3':[217,274],'channel4':[883,884],'channel10':[171,289]},'limit':'ClassNetCache bounds are sample-compatible equivalence ranges, not live captured values; RepLayout properties and NetGUID object mapping remain unresolved. No server position correction in 379 decoded movement responses; this does not prove absence of coordinates in unresolved receive property blocks.','receive_prefix_values':sorted({p['transport']['prefix_value'] for p in parsed if p['direction']=='receive'}),'capture_sha256':hashlib.sha256(RAW).hexdigest(),'static_build_id':'dbe793ec2d7c0db49f33e6750664e1f5ef16edf2'}
 write_json('summary',summary)
 lines=[f'Capture {SID}',f"Packets={len(parsed)} Bunches={summary['bunches']} Blocks={summary['content_blocks_after_reassembly']} ExactReencode={summary['reencoded_valid_bits_match']}",'packet_index 为从0计数；channel和field index不是全局业务协议号。','属性同步与子对象未全部解析；379条移动回包均为无坐标的移动确认。','']
 for x in fields_out:
  s=f"[{x['elapsed_ms']:10.3f}ms] packet_index={x['packet_index']} {x['direction']} seq={x['packet_sequence']} channel={x['channel']} field={x['field']['index']} bits={x['field']['bits']} {x['rpc_name'] or 'UNNAMED'}"
  d=x.get('decoded_parameters')
  if d:
   if 'moves' in d:s+=' '+repr([(m['kind'],m['timestamp'],m['client_location']) for m in d['moves']])
   elif 'timestamp' in d:s+=f" AckGoodMove={d['ack_good_move']} Timestamp={d['timestamp']} contains_position=False"
   else:s+=' '+repr(d)
  lines.append(s)
 (OUT/f'{PREFIX}.decoded.txt').write_text('\n'.join(lines)+'\n')
 print(json.dumps(summary,ensure_ascii=False,indent=2))
if __name__=='__main__':main()