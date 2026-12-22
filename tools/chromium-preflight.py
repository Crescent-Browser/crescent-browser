#!/usr/bin/env python3
"""Read-only build preflight; never changes the global Xcode selection."""
import glob,json,os,pathlib,platform,shutil,subprocess,sys
root=pathlib.Path(__file__).resolve().parents[1]
def output(command,env=None):
 try:
  r=subprocess.run(command,text=True,encoding='utf-8',errors='replace',stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=15,env=env)
  return {'ok':r.returncode==0,'output':r.stdout.strip()}
 except (OSError,subprocess.TimeoutExpired) as e:return {'ok':False,'output':str(e)}
# build/vs_toolchain.py of the pinned Chromium wants Visual Studio 2026 (18.x) and this SDK.
WINDOWS_SDK='10.0.28000.0'
def pick(candidates,lacks):
 # The first complete installation; else the first that exists, so the report says what it lacks.
 found=[pathlib.Path(c) for c in candidates if c and os.path.isdir(c)]
 for path in found:
  if not lacks(path):return path
 return found[0] if found else None
def vs_lacks(path):
 tools=[t for t in path.glob('VC/Tools/MSVC/*') if (t/'bin/Hostx64/x64').is_dir()]
 if not tools:return ['VC/Tools/MSVC/*/bin/Hostx64/x64']
 return [] if any((t/'atlmfc').is_dir() for t in tools) else ['VC/Tools/MSVC/*/atlmfc (the ATL/MFC components)']
def sdk_lacks(path):
 return [name for name,present in ((f'Include/{WINDOWS_SDK}/um',(path/'Include'/WINDOWS_SDK/'um').is_dir()),('Debuggers/x64/dbghelp.dll',(path/'Debuggers/x64/dbghelp.dll').is_file())) if not present]
def visual_studio_candidates():
 chosen=os.environ.get('vs2026_install')
 if chosen and os.path.isdir(chosen):return [chosen]
 found=sorted(glob.glob(os.path.join(glob.escape(os.environ.get('ProgramFiles',r'C:\Program Files')),'Microsoft Visual Studio','18','*')))
 vswhere=pathlib.Path(os.environ.get('ProgramFiles(x86)',r'C:\Program Files (x86)'))/'Microsoft Visual Studio/Installer/vswhere.exe'
 if vswhere.is_file():
  listed=output([str(vswhere),'-products','*','-version','[18.0,19.0)','-property','installationPath','-utf8'])
  if listed['ok']:found+=listed['output'].splitlines()
 return found+[r'D:\VisualStudio\2026']
def sdk_candidates():
 chosen=os.environ.get('WINDOWSSDKDIR')
 if chosen and os.path.isdir(chosen):return [chosen]
 import winreg
 found=[]
 for view in (winreg.KEY_WOW64_32KEY,winreg.KEY_WOW64_64KEY):
  try:
   with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,r'SOFTWARE\Microsoft\Windows Kits\Installed Roots',0,winreg.KEY_READ|view) as key:found.append(winreg.QueryValueEx(key,'KitsRoot10')[0])
  except OSError:pass
 return found+[os.path.join(os.environ.get('ProgramFiles(x86)',r'C:\Program Files (x86)'),'Windows Kits','10')]
def windows_checks(checks):
 studio=pick(visual_studio_candidates(),vs_lacks);sdk=pick(sdk_candidates(),sdk_lacks)
 studio_missing=vs_lacks(studio) if studio else ['Visual Studio 2026']
 sdk_missing=sdk_lacks(sdk) if sdk else [f'Include/{WINDOWS_SDK}/um','Debuggers/x64/dbghelp.dll']
 def result(missing):return {'ok':not missing,'output':'missing '+', '.join(missing) if missing else 'found'}
 checks['python']=sys.executable  # `python3` on PATH is often the Microsoft Store's stub
 checks['visualStudioPath']=str(studio) if studio else None
 checks['visualStudio']=result(studio_missing)
 checks['windowsSdkPath']=str(sdk) if sdk else None
 checks['sdk']=result([m for m in sdk_missing if m.startswith('Include')])
 checks['debuggingTools']=result([m for m in sdk_missing if m.startswith('Debuggers')])
 checks['readyToAttemptCheckout']=bool(checks['git'])
 checks['readyToBuild']=checks['readyToAttemptCheckout'] and not studio_missing and not sdk_missing
 # What checkout and build put in their own environment (and so their children's), never in the user's or git's global settings.
 settings={'DEPOT_TOOLS_WIN_TOOLCHAIN':'0'}
 if studio:settings['vs2026_install']=settings['GYP_MSVS_OVERRIDE_PATH']=str(studio)  # GN takes an inherited override before vs2026_install
 if sdk:settings['WINDOWSSDKDIR']=str(sdk)
 git=(('core.longpaths','true'),('core.autocrlf','false'),('core.filemode','false'))
 count=int(os.environ.get('GIT_CONFIG_COUNT') or 0)
 for index,(key,value) in enumerate(git,count):settings[f'GIT_CONFIG_KEY_{index}']=key;settings[f'GIT_CONFIG_VALUE_{index}']=value
 settings['GIT_CONFIG_COUNT']=str(count+len(git))
 checks['toolchainEnvironment']=settings
checks={'platform':platform.system(),'architecture':platform.machine(),'freeDiskGiB':round(shutil.disk_usage(root/'.cache' if os.name=='nt' and (root/'.cache').is_dir() else root).free/1024**3,1),'git':shutil.which('git'),'python':shutil.which('python3'),'ninja':shutil.which('ninja'),'sourceCheckoutPresent':(root/'.cache/chromium/src/.git').exists()}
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
elif platform.system()=='Windows':windows_checks(checks)
else:checks['readyToAttemptCheckout']=False;checks['readyToBuild']=False
checks['boundary']=('Visual Studio and the SDK are selected per process.' if os.name=='nt' else 'Xcode is selected per process.')+' Disk is observed, not a guarantee of sufficient Chromium source/build capacity.'
print(json.dumps(checks,indent=2))
raise SystemExit(0 if checks['readyToAttemptCheckout'] else 1)
