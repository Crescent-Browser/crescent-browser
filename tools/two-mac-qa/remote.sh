#!/bin/zsh
# Copyright 2026 Crescent Authors. MIT License.
# Drive the other Mac's test browser over ssh: its debugging port is loopback-only there, so the commands run on that Mac.
#
#   MINI_HOST=<ssh name of the other Mac> tools/two-mac-qa/remote.sh <port> state
#   MINI_HOST=...                         tools/two-mac-qa/remote.sh <port> targets
#   MINI_HOST=...                         tools/two-mac-qa/remote.sh <port> eval '<expression>'
#   MINI_HOST=...                         tools/two-mac-qa/remote.sh <port> shot <name> <local-out-dir>     # saves <local-out-dir>/<name>.png here
#
# This repository's tools/two-mac-qa folder must exist at the same path on that Mac (or set REMOTE_REPO to where it is there).
# ssh runs with BatchMode: it uses your keys and never asks for a password.
set -eu
[[ -n ${MINI_HOST:-} ]] || { print -u2 'set MINI_HOST to the ssh name of the other Mac'; exit 64; }
[[ $# -ge 2 ]] || { print -u2 'usage: remote.sh <port> state | targets | eval <expr> | shot <name> <out-dir>'; exit 64; }
port=$1; command=$2
repo=${REMOTE_REPO:-$(cd "${0:h}/../.." && pwd)}
node='PATH=/opt/homebrew/bin:/usr/local/bin:$PATH node'
case $command in
  state) ssh -o BatchMode=yes "$MINI_HOST" "$node ${(q)repo}/tools/two-mac-qa/cdp.mjs $port state" ;;
  targets) ssh -o BatchMode=yes "$MINI_HOST" "$node ${(q)repo}/tools/two-mac-qa/cdp.mjs $port targets" ;;
  eval)  ssh -o BatchMode=yes "$MINI_HOST" "$node ${(q)repo}/tools/two-mac-qa/cdp.mjs $port eval ${(q)3}" ;;
  shot)
    [[ $# == 4 ]] || { print -u2 'usage: remote.sh <port> shot <name> <out-dir>'; exit 64; }
    mkdir -p "$4"
    remote_file=$(ssh -o BatchMode=yes "$MINI_HOST" 'mktemp -t two-mac-shot')
    ssh -o BatchMode=yes "$MINI_HOST" "$node ${(q)repo}/tools/two-mac-qa/cdp.mjs $port shot $remote_file" >/dev/null
    scp -q "$MINI_HOST:$remote_file" "$4/$3.png"
    ssh -o BatchMode=yes "$MINI_HOST" "rm -f $remote_file"
    print "$4/$3.png" ;;
  *) print -u2 'unknown command'; exit 64 ;;
esac
