<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Example scripts

Four scripts that use the running browser. Each needs only `crescent` on the `PATH` and what macOS has. To use one, save it as a file and run it with `sh`, such as `sh read-table.sh http://localhost:3000/prices`.

What they have in common, and yours should too:

* Each takes `--profile <name>` as its first argument and gives it to every command. Without it, each command is for the Profile of the window that was used last. If the person changes to a window of another Profile while the script runs, the next command does not find the session. So name the Profile when there is more than one; `crescent status` lists them.
* `set --` keeps the options that every command of the script gets, and `"$@"` stands for them.
* What comes from outside stands in double quotes, and after `--`, so that a value which starts with a dash is not read as an option.
* The exit code of `crescent` is kept, and becomes the exit code of the script. `set -e` stops at the first command that fails.
* The session has a name of its own (`$$` is the number of the running script) and is closed on every way out, also after Control-C.
* What another program reads goes to the normal output, and everything else to the error output.

## The tabs of a Space, as JSON

Prints a list with the title, the address and the Space of each tab. Favorites are in it, since they are in every Space. Addresses and titles need the person's permission. If they have not given it, Crescent asks. If they say no, the script prints no list and ends with 4.

```sh
#!/bin/sh
# space-tabs.sh [--profile <name>] <space>: prints the tabs of a Space as JSON.
set -eu
unset profile
if [ "${1:-}" = --profile ] && [ $# -ge 2 ]; then
  profile=$2
  shift 2
fi
if [ $# -ne 1 ]; then
  echo "usage: space-tabs.sh [--profile <name>] <space>" >&2
  exit 2
fi
space=$1
set -- ${profile+"--profile=$profile"}

code=0
reply=$(crescent tabs list --space="$space" --urls --json "$@") || code=$?
if [ "$code" -ne 0 ]; then
  printf '%s\n' "$reply" >&2
  exit "$code"
fi
printf '%s' "$reply" | plutil -extract data.tabs json -o - -
```

## A table of a page, as JSON

Prints the rows of the first table, each as a list of its cells. The page is opened in a throwaway session, so nobody is asked, and the site sees no sign-in.

```sh
#!/bin/sh
# read-table.sh [--profile <name>] <address>: prints the first table of a page as JSON.
set -eu
unset profile
if [ "${1:-}" = --profile ] && [ $# -ge 2 ]; then
  profile=$2
  shift 2
fi
if [ $# -ne 1 ]; then
  echo "usage: read-table.sh [--profile <name>] <address>" >&2
  exit 2
fi
address=$1

session="read-table-$$"
set -- --session "$session" ${profile+"--profile=$profile"}
finish() {
  crescent close "$@" >/dev/null 2>&1 || true
}
trap 'finish "$@"' EXIT
trap 'exit 130' HUP INT TERM

crescent open --isolated "$@" -- "$address" >/dev/null
crescent wait table "$@" >/dev/null
crescent eval "$@" '
  Array.from(document.querySelector("table").rows, row =>
    Array.from(row.cells, cell => cell.textContent.trim()))
'
```

## Fill in a form and send it once

Fills in two fields by their labels, presses **Send**, and prints the heading of the receipt, the page that comes after. Change the labels, the button and `receipt=/thanks` to those of your page. Use it for a page of your own: it sends a real form.

| Exit | What it means |
| --- | --- |
| 0 | The form was sent, and the receipt came. |
| 6 | The form may have been sent. Look before you run the script again. |
| Any other | The form was not sent. |

The script presses the button once and never again. After that, only the receipt shows that the form was sent: a page of the same site, at exactly that path. The form must not be at that path itself, or the script ends with 2 and does nothing.

```sh
#!/bin/sh
# send-form.sh [--profile <name>] <address> <name> <email>: fills in a form and sends it once.
set -eu
unset profile
if [ "${1:-}" = --profile ] && [ $# -ge 2 ]; then
  profile=$2
  shift 2
fi
if [ $# -ne 3 ]; then
  echo "usage: send-form.sh [--profile <name>] <address> <name> <email>" >&2
  exit 2
fi
address=$1 name=$2 email=$3

session="send-form-$$"
set -- --session "$session" ${profile+"--profile=$profile"}
receipt=/thanks
sent=no
finish() {
  code=$?
  crescent close "$@" >/dev/null 2>&1 || true
  if [ "$code" -ne 0 ] && [ "$sent" = maybe ]; then
    echo "The form may have been sent. Look before you run this again." >&2
    exit 6
  fi
}
trap 'finish "$@"' EXIT
trap 'exit 130' HUP INT TERM

crescent open --isolated "$@" -- "$address" >/dev/null
form=$(crescent get url "$@")
form=${form%%[?#]*}
host=${form#*://}
origin=${form%%://*}://${host%%/*}
if [ "$form" = "$origin$receipt" ]; then
  echo "The form is at the address of the receipt, so its receipt could not be told from it." >&2
  exit 2
fi
crescent find label Name fill --exact "$@" -- "$name" >/dev/null
crescent find label Email fill --exact "$@" -- "$email" >/dev/null

sent=maybe
code=0
reply=$(crescent find role button click --name Send --exact --json "$@") || code=$?
if [ "$code" -ne 0 ] && [ "$code" -ne 6 ]; then
  printf '%s\n' "$reply" >&2
  case "$code $reply" in
    # With these, nothing was pressed.
    [234]\ * | *'"code":"not_found"'* | *'"code":"ambiguous"'* | *'"code":"disabled"'* | *'"code":"element_covered"'* | *'"code":"element_hidden"'*) sent=no ;;
  esac
  exit "$code"
fi

crescent wait --url "$origin$receipt**" "$@" >/dev/null
page=$(crescent get url "$@")
[ "${page%%[?#]*}" = "$origin$receipt" ] || exit 1
crescent wait h1 "$@" >/dev/null
crescent get text h1 "$@"
```

## A picture of a whole page

Writes a PNG file and prints its path. The file must not be there yet: `crescent` never writes over one, and ends with 2. A very long page is cut at the bottom. `crescent` then says so on the error output, and the exit code is still 0.

```sh
#!/bin/sh
# page-picture.sh [--profile <name>] <address> <file>: takes a picture of a whole page.
set -eu
unset profile
if [ "${1:-}" = --profile ] && [ $# -ge 2 ]; then
  profile=$2
  shift 2
fi
if [ $# -ne 2 ]; then
  echo "usage: page-picture.sh [--profile <name>] <address> <file.png>" >&2
  exit 2
fi
address=$1 file=$2

session="page-picture-$$"
set -- --session "$session" ${profile+"--profile=$profile"}
finish() {
  crescent close "$@" >/dev/null 2>&1 || true
}
trap 'finish "$@"' EXIT
trap 'exit 130' HUP INT TERM

crescent open --isolated "$@" -- "$address" >/dev/null
crescent wait --load load "$@" >/dev/null
crescent screenshot --full "$@" -- "$file"
```
