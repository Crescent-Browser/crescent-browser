#!/usr/bin/env python3
"""Prepare a pinned full Chromium checkout inside Crescent's ignored cache.
Default is a read-only preflight; --fetch performs the source/dependency download.
"""
import argparse,ast,json,os,pathlib,shutil,subprocess,sys,signal,time,re
root=pathlib.Path(__file__).resolve().parents[1]
windows=os.name=='nt'
if windows:import windows_job
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--fetch',action='store_true')
parser.add_argument('--no-hooks',action='store_true',help='skip gclient runhooks after the sync (clang, PGO profiles, ...): the build needs them')
args=parser.parse_args()
pin=json.loads((root/'tools/chromium-target.json').read_text(encoding='utf-8'))
for name in ('revision','depotToolsRevision'):
 if not re.fullmatch(r'[0-9a-f]{40}',pin[name]):sys.exit(f'Malformed {name}: expected an exact 40-character Git commit.')
cache=root/'.cache'
if windows:cache=cache.resolve()  # a junction to a short path keeps the tree under Windows' path limit only if the tools use that spelling
depot=cache/'depot_tools';checkout=cache/'chromium';source=checkout/'src'
gclient=depot/('gclient.bat' if windows else 'gclient')
preflight=subprocess.run([sys.executable,str(root/'tools/chromium-preflight.py')],capture_output=True,text=True)
state=json.loads(preflight.stdout)
os.environ.update(state.get('toolchainEnvironment',{}))  # Windows: toolchain and git settings for this process and its children
blockers=[]
if not state['readyToAttemptCheckout']:blockers.append('git is not on PATH.' if windows else 'Xcode license, SDK or first-launch setup is not ready.')
if not gclient.is_file():blockers.append('Pinned depot_tools checkout is missing.')
else:
 actual=subprocess.check_output(['git','-C',str(depot),'rev-parse','HEAD'],text=True).strip()
 if actual!=pin['depotToolsRevision']:blockers.append('depot_tools revision differs from the recorded pin.')
# This staged development checkout uses the upstream small configuration.
# The 15 GiB runtime floor below stops sync before it exhausts the system volume.
resuming=(checkout/'.gclient').is_file() and (source/'.git').is_dir()
minimum_free=30 if resuming else 75
if state['freeDiskGiB']<minimum_free:blockers.append(f'Need at least {minimum_free} GiB free for this staged sync. Full compilation capacity is assessed separately.')
if source.exists():
 if not (source/'.git').is_dir():blockers.append('Existing src is not a recognized checkout; refusing overwrite.')
 else:
  actual_root=subprocess.check_output(['git','-C',str(source),'rev-parse','--show-toplevel'],text=True).strip()
  # Edited tracked files, or the staged crescent/ overlay, block a sync. Other untracked entries do not: an interrupted sync leaves
  # half-cloned dependencies, and old hooks leave generated files, which the resumed sync or hooks replace.
  # Nor does a dependency at another commit than src names, which is what an interrupted move to another Chromium leaves; gclient itself refuses one with edits.
  status=subprocess.check_output(['git','-C',str(source),'status','--porcelain','--ignore-submodules=all'],text=True).splitlines()
  dirty='\n'.join(line for line in status if not line.startswith('?? ') or line.startswith('?? crescent/'))
  if pathlib.Path(actual_root).resolve()!=source.resolve() or dirty:blockers.append('Existing source checkout is modified or has a different root; refusing reset.')
print(json.dumps({'target':pin['version'],'revision':pin['revision'],'freeDiskGiB':state['freeDiskGiB'],'resuming':resuming,'fetchRequested':args.fetch,'blockers':blockers},indent=2),flush=True)
if blockers:sys.exit(1)
if not args.fetch:sys.exit(0)
checkout.mkdir(parents=True,exist_ok=True)
# The configurations this tool has written or that were made by hand for it. `checkout_pgo_profiles` makes the hooks fetch the
# profile-guided-optimization profiles an official build needs (the browser's and V8's builtins); the Swift toolchain is not
# needed because the build uses the system Xcode.
def gclient_spec(deps,pgo,cache):
 vars={'checkout_configuration':'small'}
 if pgo:vars['checkout_pgo_profiles']=True
 vars['skip_wpr_archives_download']=True
 return "solutions = "+repr([{'name':'src','url':pin['repository'],'managed':False,'custom_deps':deps,'custom_vars':vars}])+"\ntarget_os = []\n"+("cache_dir = None\n" if cache else "")
swift={'src/third_party/swift-toolchain':None}
legacy_spec=gclient_spec({},False,False)
spec=gclient_spec(swift,True,True)
known=(legacy_spec,gclient_spec({},False,True),gclient_spec(swift,False,True),spec)
config=checkout/'.gclient'
if config.exists() and config.read_text(encoding='utf-8') not in known:sys.exit('Existing .gclient differs from every configuration this tool knows; refusing overwrite.')
config.write_bytes(spec.encode())
env=os.environ.copy();env.update({'PATH':str(depot)+os.pathsep+env.get('PATH',''),'DEPOT_TOOLS_UPDATE':'0','DEPOT_TOOLS_METRICS':'0','DEPOT_TOOLS_COLLECT_METRICS':'0','PYTHONUNBUFFERED':'1','CIPD_CACHE_DIR':str(cache/'cipd'),'VPYTHON_VIRTUALENV_ROOT':str(cache/'vpython')})
if not windows:env['DEVELOPER_DIR']=state['developerDirectory']
env.pop('GIT_CACHE_PATH',None)
# Old cache-seeded clones already own their shallow objects. Point their fetch
# remotes at the same upstream before gclient runs: gclient treats a URL switch
# as a request to fetch every branch, even when --no-history was requested.
cache_root=(root/'.cache/chromium-git-cache').resolve()
git_dirs=[]
junction=getattr(os.path,'isjunction',lambda path:False)
for folder,names,_ in os.walk(source):  # `find -type d -name .git -prune`, which Windows does not have
 names[:]=[name for name in names if not junction(os.path.join(folder,name))]  # os.walk follows Windows junctions into other checkouts
 if '.git' in names:
  names.remove('.git')
  if not os.path.islink(os.path.join(folder,'.git')):git_dirs.append(os.path.join(folder,'.git'))
for git_dir in git_dirs:
 if source.resolve() not in pathlib.Path(git_dir).resolve().parents:continue  # another checkout's settings are not ours to change
 repo=pathlib.Path(git_dir).parent
 remote=subprocess.run(['git','-C',str(repo),'remote','get-url','origin'],capture_output=True,text=True)
 cached=pathlib.Path(remote.stdout.strip())
 if remote.returncode or not cached.is_absolute() or cached.parent.resolve()!=cache_root:continue
 upstream=subprocess.check_output(['git','--git-dir='+str(cached),'config','--get','remote.origin.url'],text=True).strip()
 if not upstream.startswith('https://'):sys.exit('Unexpected cache upstream; refusing remote migration.')
 subprocess.run(['git','-C',str(repo),'remote','set-url','origin',upstream],check=True)
command=[str(gclient),'sync','--no-history','--nohooks','--revision','src@'+pin['revision']]
log_path=root/'build/chromium-sync.log';log_path.parent.mkdir(exist_ok=True)
log=log_path.open('a',encoding='utf-8')
if windows:
 # With DEPOT_TOOLS_UPDATE=0 nothing else installs depot_tools' own Python and its python3.bat and git.bat.
 bootstrap=subprocess.run(['cmd','/c',str(depot/'bootstrap/win_tools.bat')],cwd=depot,env=env,stdin=subprocess.DEVNULL,stdout=log,stderr=subprocess.STDOUT)
 if bootstrap.returncode:sys.exit(f'depot_tools bootstrap failed ({bootstrap.returncode}); inspect {log_path}.')
log.write('\nStarting pinned sync at '+time.strftime('%Y-%m-%d %H:%M:%S')+'\n');log.flush()
# Its own process group, so it can be stopped as one. On Windows an empty stdin answers cmd's "Terminate batch job?".
group={'creationflags':subprocess.CREATE_NEW_PROCESS_GROUP,'stdin':subprocess.DEVNULL} if windows else {'start_new_session':True}
child=subprocess.Popen(command,cwd=checkout,env=env,stdout=log,stderr=subprocess.STDOUT,**group)
job=None
def stop_child(*_):
 if windows:windows_job.stop(child,job,20)
 elif child.poll() is None:
  os.killpg(child.pid,signal.SIGTERM)
  try:child.wait(timeout=20)
  except subprocess.TimeoutExpired:os.killpg(child.pid,signal.SIGKILL);child.wait()
disk=cache if windows else root  # the junction's target may be on another drive
try:
 if windows:job=windows_job.Job(child)
 for name in ('SIGTERM','SIGBREAK') if windows else ('SIGTERM',):signal.signal(getattr(signal,name),lambda *_:(stop_child(),sys.exit(143)))
 print(f'Sync output: {log_path}',flush=True)
 last_report=time.monotonic()
 while child.poll() is None:
  if shutil.disk_usage(disk).free<15*1024**3:
   stop_child();sys.exit('Stopped source sync at the 15 GiB free-space floor; partial checkout retained for resume.')
  if time.monotonic()-last_report>=30:
   print(f'Sync running; {shutil.disk_usage(disk).free/1024**3:.1f} GiB free.',flush=True);last_report=time.monotonic()
  time.sleep(2)
 if child.returncode:
  print(f'Sync failed ({child.returncode}); inspect {log_path}.',flush=True);sys.exit(child.returncode)
finally:
 stop_child();log.close()
actual=subprocess.check_output(['git','-C',str(source),'rev-parse','HEAD'],text=True).strip()
if actual!=pin['revision']:sys.exit('Checkout revision mismatch.')
# A successful gclient exit can still leave an interrupted submodule checkout
# unresolved. Verify actual dependency HEADs rather than trusting its index.
entries=ast.literal_eval(ast.parse((checkout/'.gclient_entries').read_text(encoding='utf-8')).body[0].value)
checked=0;mismatches=[]
for name,url in entries.items():
 if not isinstance(url,str) or not url.startswith('https://') or '@' not in url or ':' in name:continue
 revision=url.rsplit('@',1)[1]
 if not re.fullmatch(r'[0-9a-f]{40}',revision):continue
 dependency=(checkout/name).resolve()
 if source.resolve() not in dependency.parents:sys.exit('Unexpected dependency path outside source checkout.')
 result=subprocess.run(['git','-C',str(dependency),'rev-parse','--verify','HEAD'],capture_output=True,text=True)
 checked+=1
 if result.returncode or result.stdout.strip()!=revision:mismatches.append({'path':name,'expected':revision,'actual':result.stdout.strip()})
report={'sourceRevision':actual,'checked':checked,'mismatches':mismatches}
(root/'build/chromium-dependency-check.json').write_bytes((json.dumps(report,indent=2)+'\n').encode())
if mismatches:sys.exit('Dependency check failed; inspect build/chromium-dependency-check.json. No source files reset.')
print(f'Pinned checkout and {checked} Git dependencies verified.',flush=True)
if args.no_hooks:sys.exit(print('Hooks skipped (--no-hooks): run gclient runhooks before building.') or 0)
# The sync ran with --nohooks. The hooks download the clang that matches this Chromium, the PGO profiles and other tools.
log=log_path.open('a',encoding='utf-8');log.write('\nStarting runhooks at '+time.strftime('%Y-%m-%d %H:%M:%S')+'\n');log.flush()
hooks=subprocess.run([str(gclient),'runhooks'],cwd=checkout,env=env,stdout=log,stderr=subprocess.STDOUT)
log.close()
if hooks.returncode:sys.exit(f'gclient runhooks failed ({hooks.returncode}); inspect {log_path}.')
print('Hooks done. Next: stage and apply the patches, then build.')
