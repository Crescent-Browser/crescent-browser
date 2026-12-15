#!/usr/bin/env python3
"""Read-only build preflight; never changes the global Xcode selection."""
import json,os,pathlib,platform,shutil,subprocess
root=pathlib.Path(__file__).resolve().parents[1]
def output(command,env=None):
 try:
  r=subprocess.run(command,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=15,env=env)
  return {'ok':r.returncode==0,'output':r.stdout.strip()}
 except (OSError,subprocess.TimeoutExpired) as e:return {'ok':False,'output':str(e)}
checks={'platform':platform.system(),'architecture':platform.machine(),'freeDiskGiB':round(shutil.disk_usage(root).free/1024**3,1),'git':shutil.which('git'),'python':shutil.which('python3'),'ninja':shutil.which('ninja'),'sourceCheckoutPresent':(root/'.cache/chromium/src/.git').exists()}
if platform.system()=='Darwin':
 developer=os.environ.get('DEVELOPER_DIR')
 if not developer:
  candidate=pathlib.Path('/Applications/Xcode.app/Contents/Developer')
  if (candidate/'usr/bin/xcodebuild').is_file():developer=str(candidate)
 env=os.environ.copy()
 if developer:env['DEVELOPER_DIR']=developer
 checks['systemDeveloperDirectory']=output(['xcode-select','-p'])['output']
 checks['developerDirectory']=developer or checks['systemDeveloperDirectory']
 checks['xcode']=output(['xcodebuild','-version'],env)
 checks['sdk']=output(['xcrun','--sdk','macosx','--show-sdk-version'],env) if checks['xcode']['ok'] else {'ok':False,'output':'Xcode not ready'}
 checks['firstLaunch']=output(['xcodebuild','-checkFirstLaunchStatus'],env) if checks['xcode']['ok'] else {'ok':False,'output':'Xcode not ready'}
 checks['metal']=output(['xcrun','metal','--version'],env) if checks['xcode']['ok'] else {'ok':False,'output':'Xcode not ready'}
 checks['readyToAttemptCheckout']=checks['xcode']['ok'] and checks['sdk']['ok'] and checks['firstLaunch']['ok'] and bool(checks['git'])
 checks['readyToBuild']=checks['readyToAttemptCheckout'] and checks['metal']['ok']
 checks['installationInProgress']=pathlib.Path('/Applications/Xcode.appdownload').exists()
else:checks['readyToAttemptCheckout']=False;checks['readyToBuild']=False
checks['boundary']='Xcode is selected per process. Disk is observed, not a guarantee of sufficient Chromium source/build capacity.'
print(json.dumps(checks,indent=2))
raise SystemExit(0 if checks['readyToAttemptCheckout'] else 1)
