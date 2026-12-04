#!/usr/bin/env python3
"""电脑端NDK构建入口：只编译，绝不部署、附加或运行游戏。"""
from pathlib import Path
import argparse, concurrent.futures, hashlib, os, shutil, subprocess, sys
R=Path(__file__).resolve().parents[1]

def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('target',choices=['phone','capture','snapshot','dumpsdk','all'],nargs='?',default='phone')
 p.add_argument('--ndk',default=os.environ.get('ANDROID_NDK_HOME') or os.environ.get('ANDROID_NDK_ROOT'))
 p.add_argument('--system-clang',action='store_true',help='仅供ARM64 Linux：使用系统clang-18+NDK sysroot；电脑默认不用')
 p.add_argument('-j',type=int,default=4)
 a=p.parse_args()
 if not a.ndk:p.error('设置ANDROID_NDK_HOME或传 --ndk PATH')
 ndk=Path(a.ndk).expanduser().resolve();pre=ndk/'toolchains/llvm/prebuilt'
 hosts=[x for x in pre.iterdir() if x.is_dir() and (x/'sysroot').is_dir()]
 if len(hosts)!=1:p.error('NDK prebuilt目录应含唯一主机工具链，请使用完整官方NDK')
 host=hosts[0];ext='.exe' if os.name=='nt' else ''
 if a.system_clang:
  cc=shutil.which('clang-18');cxx=shutil.which('clang++-18')
  if not cc or not cxx:p.error('找不到系统clang-18/clang++-18')
 else:cc=str(host/'bin'/('clang'+ext));cxx=str(host/'bin'/('clang++'+ext))
 out=R/'build/android';out.mkdir(parents=True,exist_ok=True)
 temp=R/'build/tmp';temp.mkdir(parents=True,exist_ok=True)
 os.environ['TMPDIR']=str(temp);os.environ['TMP']=str(temp);os.environ['TEMP']=str(temp)
 base=['--target=aarch64-linux-android30','--sysroot='+str(host/'sysroot'),'-O2','-fPIE','-g']
 link=['-pie']
 if a.system_clang:
  resources=sorted((host/'lib/clang').iterdir());resource=resources[-1]
  base+=['-resource-dir='+str(resource)]
  link+=['-fuse-ld=lld','-B/usr/lib/llvm-18/bin','--rtlib=compiler-rt','--unwindlib=libunwind']
 log=[]
 def run(cmd):
  result=subprocess.run([str(x) for x in cmd],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
  return result.returncode,result.stdout
 def finish(name):
  f=out/name
  print(name,hashlib.sha256(f.read_bytes()).hexdigest())
 def cbuild(name,files,strict=True):
  flags=['-std=c11','-Wall','-Wextra']+(['-Werror','-Wno-misleading-indentation'] if strict else [])
  rc,text=run([cc]+base+flags+link+[R/x for x in files]+['-lm','-o',out/name]);log.append(text)
  if rc:raise RuntimeError(text)
  finish(name)
 try:
  if a.target in ['phone','all']:
   cbuild('yh_phone_all',['src/phone_main.c','src/phone_session.c','src/phone_trace.c','src/phone_bits.c'])
  if a.target in ['capture','all']:cbuild('yh_packet_capture',['research/yh_packet_capture.c'],False)
  if a.target in ['snapshot','all']:cbuild('yh_live_snapshot',['research/yh_live_snapshot.c'],False)
  if a.target in ['dumpsdk','all']:
   s=R/'tools/dumpsdk/vendor';objdir=out/'sdk-objects';objdir.mkdir(exist_ok=True)
   files=sorted((s/'KittyMemoryEx').glob('*.cpp'))+sorted((s/'src/UE').glob('*.cpp'))+sorted((s/'src/AutoFix').glob('*.cpp'))+[s/x for x in ['src/UE/UEGameProfiles/AutoFix.cpp','src/yh_cli.cpp','src/Dumper.cpp','src/UPackageGenerator.cpp','src/Utils/BufferFmt.cpp','src/Utils/KittyCmdln.cpp','src/Utils/ProgressUtils.cpp','deps/fmt/format.cc']]
   flags=base+['-std=c++20','-DNDEBUG','-DkNO_KEYSTONE','-DkEXECUTABLE','-fexceptions','-nostdinc++','-isystem',str(host/'sysroot/usr/include/c++/v1')]+['-I'+str(s/x) for x in ['deps','KittyMemoryEx','src']]
   def compile_one(f):
    o=objdir/('_'.join(f.relative_to(s).parts)+'.o');rc,text=run([cxx]+flags+['-c',f,'-o',o]);return o,rc,text
   with concurrent.futures.ThreadPoolExecutor(max_workers=max(1,a.j)) as ex:results=list(ex.map(compile_one,files))
   log.extend(x[2] for x in results)
   if any(x[1] for x in results):raise RuntimeError('SDK源文件编译失败，见build/android/build.log')
   lib=host/'sysroot/usr/lib/aarch64-linux-android'
   rc,text=run([cxx]+flags+link+['-nostdlib++']+[x[0] for x in results]+[lib/'libc++_static.a',lib/'libc++abi.a','-llog','-lz','-ldl','-o',out/'yh_dumpsdk']);log.append(text)
   if rc:raise RuntimeError(text)
   finish('yh_dumpsdk')
 finally:(out/'build.log').write_text('\n'.join(log),encoding='utf-8')
 print('BUILD_ONLY; binaries in',out,'; bin/ validated originals unchanged')

if __name__=='__main__':
 try:main()
 except (RuntimeError,OSError) as e:print(e,file=sys.stderr);sys.exit(1)
