<!-- Copyright 2026 Crescent Authors. MIT License. -->
# superboosts/

A SuperBoost is a folder `superboosts/<id>/` in the config folder with `style.css`, and optionally `boost.toml`, `zap.css` and `script.js`, for one or more sites. **To make or change one, use the `crescent-make-boost` skill**; this page is the short version.

* The id is 1 to 64 of `a-z`, `0-9`, `.` and `-`. With no `boost.toml`, or no `sites`, the folder's name is the site.
* CSS is applied within about a second of saving (on Windows, at the next start). **A script runs only after the person turns the boost's Scripts switch on** (the bolt button, or Settings > SuperBoosts). Never turn it on. A change to the script or to where it runs turns it off again.
* For a new boost save `boost.toml` first. In one that exists keep `enabled` as it is: turning it on can start its approved script.
* A mistake never widens a boost. A file that stops reading keeps its last good version.
* `crescent config check` lists each boost with its warnings.

```toml
# superboosts/notes.example/boost.toml
v = 1
sites = ["notes.example"]
```

```css
/* superboosts/notes.example/style.css */
main { max-width: 60rem; margin: 0 auto; }
```

The full manual page is `docs/manual/superboost.md` in Crescent's source.
