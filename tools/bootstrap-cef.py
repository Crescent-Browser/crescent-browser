#!/usr/bin/env python3
"""Fetch a pinned official CEF archive into the task-owned ignored cache."""
import hashlib,json,pathlib,platform,tarfile,urllib.parse,urllib.request,sys
root=pathlib.Path(__file__).resolve().parents[1]
pin=json.loads((root/'tools/cef-runtime.json').read_text())
if platform.system()!='Darwin' or platform.machine()!='arm64':sys.exit('Only the macOS arm64 experiment is pinned.')
cache=root/'.cache/cef';cache.mkdir(parents=True,exist_ok=True);archive=cache/'runtime.tar.bz2'
if not archive.exists():
 url='https://cef-builds.spotifycdn.com/'+urllib.parse.quote(pin['filename'])
 part=cache/'runtime.tar.bz2.partial'
 urllib.request.urlretrieve(url,part);part.replace(archive)
with archive.open('rb') as f:
 digest=hashlib.sha256()
 for block in iter(lambda:f.read(1024*1024),b''):digest.update(block)
if digest.hexdigest()!=pin['sha256']:sys.exit('CEF archive digest mismatch; refusing extraction.')
with tarfile.open(archive) as tar:
 # Python 3.12+ data filter; explicit rejection for older macOS Python versions.
 for item in tar.getmembers():
  target=(cache/item.name).resolve()
  if not target.is_relative_to(cache.resolve()):sys.exit('Unsafe archive path')
  if item.issym() or item.islnk():
   if pathlib.PurePosixPath(item.linkname).is_absolute() or '..' in pathlib.PurePosixPath(item.linkname).parts:sys.exit('Unsafe archive link')
 tar.extractall(cache)
print('Pinned development runtime ready.')
