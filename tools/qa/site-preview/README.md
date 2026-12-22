# Favorites dot and hover preview: QA on a real build

Run on the computer that has the QA app (`CrescentQA.app`), with cua-driver installed. Nothing here uses a real account: the echo server stands in for
`mail.google.com` and the other hosts of `site_preview_policy.h` (the browser maps them to it with `--host-resolver-rules`).

1. `openssl req -x509 -newkey rsa:2048 -nodes -keyout key.pem -out cert.pem -days 7 -subj "/CN=favdot-qa" -addext "subjectAltName=DNS:mail.google.com,DNS:calendar.google.com,DNS:github.com,DNS:outlook.office.com,DNS:www.notion.so,DNS:linear.app,DNS:www.figma.com"`
2. `python3 echo_server.py 8443 "$PWD/req.jsonl" cert.pem key.pem &` (the log must be `req.jsonl` in this folder; the scripts empty it).
3. The bench seed gives the pins addresses with `--crescent-qa-pin-urls=a,b,c` (the first pins of the first Space; the first `favorites=N` of them are Favorites). `launch.sh` passes it with `--crescent-sidebar-bench=...`.
4. `python3 scenario.py <app dir> <name> tab-first 9486; cp req.jsonl tab-first.jsonl`, the same with `preview-first`, then `python3 compare.py tab-first.jsonl preview-first.jsonl`.
   It fails when the preview's `User-Agent`, `Sec-CH-UA`, `Sec-CH-UA-Mobile`, `Sec-CH-UA-Platform` (cold) or any `Sec-CH-UA*` (after the site's `Accept-CH`) differ from a tab's, or its address.
   `headers.py req.jsonl` prints every request's identity headers.
5. `python3 zoomtest.py <app dir> <name> <port>`: the real tab's saved zoom for the host is 150%; the preview's first layout must still be about 717 CSS px.
6. `python3 tiles.py <app dir> <port> [dim]`: Favorites grids of 1, 2 and 4 tiles with the dot (and, with `dim`, dimmed unloaded tiles).

Screenshots go to `$QA_SHOTS` (default `~/crescent-qa/favdot-shots`), profiles to `$QA_PROFILES`. Quit every app and the server afterwards, and delete the profiles.
