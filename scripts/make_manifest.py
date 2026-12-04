#!/usr/bin/env python3
"""更新本仓库静态文件清单；不执行任何二进制。"""
from pathlib import Path
import hashlib,json
R=Path(__file__).resolve().parents[1]
EXCLUDE={'build','.git','__pycache__','日志','logs','output','临时'}
def records():
 for p in sorted(R.rglob('*')):
  if not p.is_file():continue
  n=p.relative_to(R)
  if any(x in EXCLUDE for x in n.parts) or p.suffix=='.pyc' or n.as_posix() in {'manifest.json','SHA256SUMS'}:continue
  yield n.as_posix(),{'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()}
if __name__=='__main__':
 files=dict(records());data={'version':'v1.1','validation':'user-confirmed real-device success','includes_binaries':any(n.startswith('bin/') for n in files),'files':files}
 (R/'manifest.json').write_text(json.dumps(data,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
 (R/'SHA256SUMS').write_text(''.join(v['sha256']+'  '+n+'\n' for n,v in files.items()),encoding='utf-8')
 print('MANIFEST',len(files),'files')