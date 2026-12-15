#!/usr/bin/env python3
"""Build the macOS CEF experiment. This is not the selected production engine."""
import pathlib,platform,subprocess,sys
root=pathlib.Path(__file__).resolve().parents[1]
if platform.system()!='Darwin' or platform.machine()!='arm64':
 sys.exit('This experimental native target is currently macOS arm64 only. Core and Hub tests are portable.')
if not list((root/'.cache/cef').glob('cef_binary_*')):
 sys.exit('Run python3 tools/bootstrap-cef.py first.')
for cmd in [
 ['cmake','-S','.', '-B','build/native','-G','Ninja','-DCMAKE_BUILD_TYPE=Debug','-DPROJECT_ARCH=arm64'],
 ['cmake','--build','build/native','--target','Crescent','-j','8'],
 ['codesign','--force','--deep','--sign','-','build/native/native/bootstrap/Debug/Crescent.app'],
 ['codesign','--verify','--deep','--strict','build/native/native/bootstrap/Debug/Crescent.app']]:
 subprocess.run(cmd,cwd=root,check=True)
print(root/'build/native/native/bootstrap/Debug/Crescent.app')
