---
name: crescent-make-theme
description: "Make a theme for the person's installed Crescent Browser: a folder with a crescent.toml, or an Omarchy-style colors.toml palette, in the themes folder of the config folder. Use it to turn a description, a mood, a brand colour or an existing Omarchy theme into a readable Crescent theme, then check it. Triggers: make a Crescent theme, new Crescent theme, recolor Crescent, dark blue Crescent theme, Crescent colour scheme, use my Omarchy theme in Crescent, change the sidebar colours."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Make a Crescent theme

A theme is a folder in `themes/` inside the person's config folder. You write plain-text files in it, Crescent shows it within about a second, and the person chooses it in Settings. The rules of the `crescent` skill apply: change only files in the config folder, never touch anything in the app (the five themes that come with Crescent are in the app, read-only), back up a file before you change it, and ask before deleting anything.

## 1. Pick the kind

* **A palette theme** (`colors.toml`): a list of named colours, as Omarchy themes have. Crescent draws the whole window from them and offers the palette's hues as the theme's shades. This is the simplest way to a readable theme, so prefer it for "make me a theme in these colours", and for an Omarchy theme the person already has.
* **A `crescent.toml` theme with a base**: start from one of the five (`prism`, `afterglow`, `lumen`, `eclipse`, `meridian`) with `base = "afterglow"` and add your own shades or a few `[tokens]`. Use it to adjust a look that already exists, or when the person wants the sidebar to blend two or three colours (Afterglow).

If a folder with that name already exists, it is the person's: do not overwrite it. Read it, and change it only if they asked you to change that theme (after a backup of the file: `cp crescent.toml crescent.toml.$(date +%s).bak`, a name that ends in `.bak`); otherwise pick another name.

## 2. Make the folder

The folder's name is the theme's id: up to 32 of `a-z`, `0-9` and `-`, starting with a letter or digit, such as `harbor` or `tokyo-night`. `prism`, `afterglow`, `lumen`, `eclipse`, `meridian` and `omarchy` are taken. Find the config folder with `crescent config check --json` (the `status.folder` field), and make `themes/<id>/` in it.

### A palette: colors.toml

Colours are written `"#rrggbb"`. **`background` and `foreground` are required**; Crescent fills in the others from them the way Omarchy does, so write the rest only where you want a particular colour.

```toml
# colors.toml
mode = "dark"                 # or "light"
background = "#14161f"
foreground = "#d5d9e8"
accent = "#6aa5f0"
selection = "#2a3350"
muted = "#4a5270"
red = "#e06c75"
green = "#98c379"
blue = "#6aa5f0"
```

The colours Crescent reads are `accent`, `selection`, `muted`, `background`, `dark_background`, `darker_background`, `lighter_background`, `foreground`, `dark_foreground`, `light_foreground`, `bright_foreground`, the hues `red`, `yellow`, `orange`, `green`, `cyan`, `blue`, `magenta`, `brown`, their `bright_` forms (`bright_red`, `bright_yellow`, `bright_green`, `bright_cyan`, `bright_blue`, `bright_magenta`), and Omarchy's older names. Other keys in the file are ignored. The hues become the theme's shades, and the one equal to `accent` is chosen first. Crescent takes the theme's name from the folder (`tokyo-night` is "Tokyo Night"); to name it yourself, add a `crescent.toml` with `name = "..."` beside the palette. A `crescent.toml` that names no `rules` and no `base` leaves the palette in charge.

### A theme with a base: crescent.toml

```toml
# crescent.toml
name = "Harbor"
summary = "Cool greys and a blue accent"
base = "afterglow"

[shades.storm]
name = "Storm"
primary = "#5F7894"
secondary = "#2B3A4C"
accent = "#5B8FD6"
```

Afterglow shades need `primary`, `secondary` and `accent` (and may have a `tertiary`, the middle of the sidebar); Meridian shades need `primary` and `accent`; Lumen and Eclipse need `primary`. A shade that lacks one is left out with a warning. `name` is required. `default_shade` names the shade chosen first, and `scheme` is `auto`, `light` or `dark`. To set a colour or a size directly there is `[tokens]` (`[tokens.dark]` and `[tokens.light]` for one colour mode); read `docs/manual/themes.md` in Crescent's source for the token names before you use one, and prefer shades.

The edge of the command bar has tokens of its own, all optional: `bar_outline` (colour), `bar_outline_width` (0 to 3), `bar_line` (`spectrum`, `accent`, `colors` or `none`), `bar_line_colors` (one to three colours, left to right, with `bar_line = "colors"`), `bar_line_width` (0.5 to 4), `bar_line_edge` (`top` or `all`), `bar_radius` (0 to 32) and `bar_selection` (`fill` or `edge`). Write them when the person asks for a coloured line or border on the command bar:

```toml
[tokens]
bar_line = "colors"
bar_line_colors = ["#ff7a59", "#7f6bff"]
bar_line_edge = "all"
```

A Space can have its own choice of border and line, made in its theme editor. That one wins over your theme's, and you cannot set it from a file.

## 3. Keep it readable

Choose colours that read, and measure them rather than guess:

* The **foreground on the background: at least 7:1**.
* The **accent, and every other colour that has to be seen against a surface: at least 3:1**. A `bar_outline` below 3:1 against the sidebar is not used: the ordinary border is drawn, and `crescent theme look` prints a warning. `crescent config check` does not measure it.

Crescent already nudges a text colour that is hard to read, so a theme that fails does not become unreadable. It becomes a theme that does not look the way you wrote it, which is worse. To measure two colours:

```sh
python3 - "#d5d9e8" "#14161f" <<'PY'
import sys
def luminance(hex):
    c = [int(hex[i:i+2], 16) / 255 for i in (1, 3, 5)]
    c = [v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4 for v in c]
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]
a, b = luminance(sys.argv[1]), luminance(sys.argv[2])
print(round((max(a, b) + 0.05) / (min(a, b) + 0.05), 2))
PY
```

## 4. Check it

Run `crescent config check`. Your theme is listed under "Your themes" with its errors and warnings, in the same words Settings uses. Exit 0 and no warning for the theme means it loaded as written. Exit 1 naming your theme means it did not load: a theme with no `name`, no colours it can use, or an unknown `base` does not. A warning means one line was left out: fix it.

Then look at it:

```sh
crescent theme look harbor
```

It draws the theme, without using it, and prints the paths of the pictures: a light and a dark one, or one when the theme has one mode only. Open both. They are drawings of a window with sample words. The page in them is plain paper, and nothing of the person's is in them. Under the paths stands each contrast check: what was measured, the ratio and what it needs. A line that begins with `failed` (exit 1) names something that is hard to read or to tell apart: change that colour, save, and look again. The list measures the colours as they are drawn, so it is worth more than the script above.

`--json` gives the same as `data.pictures` and `data.checks`. `--out <folder>` writes `harbor-light.png` and `harbor-dark.png` to a folder that is there, and never over a file.

The theme is drawn with its default shade. To look at another shade, name it in `default_shade`, look, and put the line back.

The command needs a running Crescent that lets programs talk to it. With exit 3, ask the person to open Crescent and to turn on **Let programs talk to this browser** in **Settings › Advanced › Scripts**. If they would rather not, the measurements of section 3 are what you have: say so, and ask them to look.

## 5. Apply it

You do not apply it: the theme appears as a card in **Settings > Profiles**, on the Profile's page under **Theme**, within a second of saving, and the person chooses it there. Tell them its name and where to click. A failed check does not stop them from choosing it, so tell them what is hard to read, if something is. Editing the files again repaints the windows that use it.

The full manual page is `docs/manual/themes.md` in Crescent's source.
