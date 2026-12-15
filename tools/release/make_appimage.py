#!/usr/bin/env python3
"""Make the Linux AppImage of Crescent Browser from the files the build stage collected.

  make_appimage.py --files-tar crescent-linux-x64-files.tar --output Crescent-Browser-v0.1.0-linux-x64.AppImage
                   [--tools-dir DIR] [--work-dir DIR] [--execute]

It lays out an AppDir (the browser's files under usr/lib/crescent-browser, an AppRun that starts them, a desktop entry
and the icon), then runs appimagetool with the AppImage runtime. Both tools are downloaded from their GitHub releases and
must match the size and SHA-256 pinned below; nothing else is fetched (appimagetool is given the runtime file, so it does
not download one itself). Without --execute it only lays out the AppDir and prints the command. Runs on x86-64 Linux.

The browser keeps Chromium's namespace sandbox: an AppImage cannot carry the setuid sandbox helper. Where unprivileged
user namespaces are restricted (Ubuntu 24.04 does so through AppArmor), the AppImage needs a profile from the user; this
is a known limit of Chromium-based AppImages, to settle before Linux ships.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

TOOLS = {
    'appimagetool': {'url': 'https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage',
                     'size': 15092216, 'sha256': 'ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0'},
    'runtime-x86_64': {'url': 'https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64',
                       'size': 944632, 'sha256': '2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d'},
}
NAME = 'crescent-browser'
APP_RUN = """#!/bin/sh
# Crescent Browser, run from inside its AppImage.
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/lib/crescent-browser/chrome" "$@"
"""
DESKTOP = """[Desktop Entry]
Version=1.0
Type=Application
Name=Crescent Browser
GenericName=Web Browser
Comment=Browse the web
Exec=crescent-browser %U
Icon=crescent-browser
Terminal=false
StartupNotify=true
Categories=Network;WebBrowser;
MimeType=text/html;application/xhtml+xml;x-scheme-handler/http;x-scheme-handler/https;
"""


class AppImageError(Exception):
    pass


def sha256(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def check_tool(path, pin):
    path = Path(path)
    if not path.is_file() or path.stat().st_size != pin['size'] or sha256(path) != pin['sha256']:
        raise AppImageError(f'{path.name} does not match its pin (size {pin["size"]}, sha256 {pin["sha256"]}).')


def fetch_tools(directory, opener=urllib.request.urlopen):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    paths = {}
    for name, pin in TOOLS.items():
        path = directory / name
        if not path.exists():
            partial = path.with_suffix('.part')
            try:
                with opener(pin['url']) as response, open(partial, 'wb') as stream:
                    shutil.copyfileobj(response, stream)
                check_tool(partial, pin)
            except BaseException:
                partial.unlink(missing_ok=True)
                raise
            partial.rename(path)
        check_tool(path, pin)
        path.chmod(0o755)
        paths[name] = path
    return paths


def make_appdir(files_tar, appdir):
    """The AppDir from the build stage's tar (files/... and crescent-browser.png)."""
    if not hasattr(tarfile, 'data_filter'):
        raise AppImageError('This Python cannot filter what an archive extracts (no tarfile.data_filter), so nothing is '
                            'unpacked: use Python 3.12 or later.')
    appdir = Path(appdir)
    if appdir.exists():
        shutil.rmtree(appdir)
    lib = appdir / 'usr/lib' / NAME
    lib.mkdir(parents=True)
    with tarfile.open(files_tar) as tar:
        members = tar.getmembers()
        names = {m.name for m in members}
        if 'files/chrome' not in names or f'{NAME}.png' not in names:
            raise AppImageError('The files archive needs files/chrome and the icon crescent-browser.png.')
        for member in members:
            if not (member.name.startswith('files/') or member.name == f'{NAME}.png'):
                raise AppImageError(f'Unexpected entry in the files archive: {member.name}')
        tar.extractall(appdir / '.unpack', members=members, filter='data')  # nothing, no link either, leaves the AppDir
    unpack = appdir / '.unpack'
    for item in (unpack / 'files').iterdir():
        item.rename(lib / item.name)
    (unpack / f'{NAME}.png').rename(appdir / f'{NAME}.png')
    shutil.rmtree(unpack)
    (appdir / 'AppRun').write_text(APP_RUN)
    (appdir / 'AppRun').chmod(0o755)
    (appdir / f'{NAME}.desktop').write_text(DESKTOP)
    return appdir


def appimagetool_command(tools, appdir, output):
    return [str(tools['appimagetool']), '--no-appstream', '--runtime-file', str(tools['runtime-x86_64']), str(appdir), str(output)]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--files-tar', required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--tools-dir', default='appimage-tools')
    parser.add_argument('--work-dir', default='appimage-work')
    parser.add_argument('--execute', action='store_true')
    args = parser.parse_args(argv)
    try:
        appdir = make_appdir(args.files_tar, Path(args.work_dir) / 'Crescent_Browser.AppDir')
        if not args.execute:
            names = {name: Path(args.tools_dir) / name for name in TOOLS}
            print('Would run: ' + ' '.join(appimagetool_command(names, appdir, args.output)))
            return 0
        tools = fetch_tools(args.tools_dir)
        # The tool is an AppImage itself: extracting it avoids needing FUSE on the runner.
        env = dict(os.environ, APPIMAGE_EXTRACT_AND_RUN='1', ARCH='x86_64')
        subprocess.run(appimagetool_command(tools, appdir, args.output), env=env, check=True)
        output = Path(args.output)
        if not output.is_file() or output.stat().st_size == 0:
            raise AppImageError('appimagetool wrote no AppImage.')
        output.chmod(0o755)
        print(f'{output} ({output.stat().st_size} bytes, sha256 {sha256(output)})')
    except (AppImageError, OSError, subprocess.CalledProcessError, tarfile.TarError) as error:
        print(f'::error::{error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
