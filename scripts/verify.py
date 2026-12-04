#!/usr/bin/env python3
"""仅校验静态清单与Python语法，不导入研究脚本，不执行二进制或访问游戏。"""
from pathlib import Path,PurePosixPath
import ast,hashlib,json,sys
R=Path(__file__).resolve().parents[1]
def main():
 m=json.loads((R/'manifest.json').read_text(encoding='utf-8'));bad=[]
 for name,v in m['files'].items():
  n=PurePosixPath(name)
  if n.is_absolute() or '..' in n.parts:raise ValueError('unsafe manifest path')
  p=R/Path(*n.parts)
  if not p.is_file() or p.stat().st_size!=v['bytes'] or hashlib.sha256(p.read_bytes()).hexdigest()!=v['sha256']:bad.append(name)
 for p in list((R/'scripts').glob('*.py'))+list((R/'research/offline').glob('*.py')):ast.parse(p.read_text(encoding='utf-8'),filename=str(p))
 f=R/'bin/yh_phone_all'
 if f.exists() and hashlib.sha256(f.read_bytes()).hexdigest()!='747d75dfb8405f3c580e17e6ea665be142df17a6c00ce012e3333445e529708c':bad.append('validated original binary changed')
 if bad:print('FAIL',*bad,sep='\n');return 1
 print('PASS',len(m['files']),'manifest files; Python syntax; original binary if present; GAME_ACCESS=false');return 0
if __name__=='__main__':sys.exit(main())