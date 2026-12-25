<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Themes

Crescent comes with five themes: **Prism**, **Afterglow**, **Lumen**, **Eclipse** and **Meridian**. Each Profile has its own, which you [choose on the Profile's page in Settings](#choose-a-theme); a Space can also have its own look in its theme editor. You can also have themes of your own: a theme is a folder with a plain-text file in it. You can write one, drop in an [Omarchy theme](#use-an-omarchy-theme), or [save one from the theme editor](#save-a-look-as-a-theme). Your themes [change while Crescent runs](#change-a-theme-while-crescent-runs), and on a computer with Omarchy a theme can [follow it](#follow-omarchy).

**Prism**, the theme Crescent starts with, is dark. Its sidebar is a quiet colour wash: deep violet at the top to teal at the bottom in Spectrum, graphite in Mono, the same in every Space. The **Facets** texture draws the faceted crystal instead, and **Smooth**, **Dots** and **Ripples** go over the wash. Prism has no glow.

The five themes start with grain 20 and glow 35. Crescent saves grain, glow, light or dark and texture with your choice only where you changed them, so the rest [follow the theme](#change-a-theme-while-crescent-runs). Earlier builds saved all of them, and started with grain 55 and glow 60: the first start of each Profile changes a saved 55 or 60 to the new number and then forgets every saved value that is the theme's own, once, for the Profile's themes and its Spaces' own looks. Nothing changes on screen but those two numbers. Any other value stays. A theme of your own that isn't on this computer at that first start keeps everything it had, and keeps it if you add it later. Importing Crescent data exported by an earlier build does the same. This happens once: if you go back to an earlier build, it saves all four again with each theme you change there, and the newer build then keeps those as your own choices. Set a value back to the theme's own to follow the theme again.

## Choose a theme

A theme belongs to a Profile. Open **Settings > Profiles** and your Profile: **Theme** is at the top of its page. (**Settings > Appearance** names the current theme; **Change…** takes you there.)

* **Cards.** The five themes, then [**Follow Omarchy**](#follow-omarchy) where Omarchy is installed, then your own by name (marked "yours"), then **Custom…**. Choose one and every window of the Profile follows it.
* **Shades.** Under the cards, one round dot for each of the theme's shades, and **+** for colours of your own. Colours you have picked show as a dot just before the **+**. The dot stays when you choose a shade, for as long as the Settings window is open: choose it to get the colours back. Prism has no shades: choose Spectrum or Mono there.
* **Appearance, Texture, Grain, Glow.** Light, dark or following your computer; the sidebar's texture; and how much grain and glow, where the theme has them. Until you change one, it is whatever the theme says; set it back to that and it [follows the theme](#change-a-theme-while-crescent-runs) again. For the texture that is **Theme's own** (**Theme** in a Space's theme editor). Where the theme's file names a texture, as in **Theme's own (Dots)**, **None** beside it draws no texture at all.
* **Edit colours.** Choose the selected dot again (or its **Edit colours…** menu item) to open the colour field: one to three colours, **Shuffle**, **Undo**, grain and glow, an exact colour, and [**Save as Theme…**](#save-a-look-as-a-theme). Changes apply as you make them; **Undo** (⌘Z, or Ctrl+Z) takes them back one at a time while it is open; **Escape** closes it. **+** and **Custom…** open the same, starting from the current colours. Prism takes no colours of its own, so **Custom…** moves the Profile to Afterglow first.
* **More than one colour.** Only Afterglow blends colours, so choosing 2 or 3 on another theme moves the Profile to Afterglow, keeping the colour, light or dark, grain, glow and texture you had. Colours you picked on Afterglow before are replaced; **Undo** gives them back.

With the keyboard, Tab reaches the cards, and the dots, as one stop each; the arrow keys move among them, and Space or Return chooses.

## Make a theme

1. Open [the config folder](config-folder.md) (**Settings > Advanced > Open config folder**) and make a folder `themes/harbor/` in it. The folder's name is the theme's id: up to 32 of `a-z`, `0-9` and `-`, starting with a letter or digit. The five names above and `omarchy` are taken.
2. In it, write a file called `crescent.toml`:

```toml
name = "Harbor"
base = "afterglow"     # everything Afterglow has, plus what follows

[shades.storm]
name = "Storm"
primary = "#5F7894"
secondary = "#2B3A4C"
accent = "#5B8FD6"
```

3. Save the file. There is no need to restart: the theme shows up within about a second.

Harbor now has a card on your Profile's page in Settings, after the five themes, with Afterglow's shades and your Storm. In a Space's theme editor each of its shades is a tile, after the built-in ones.

You can also copy one of the themes that come with Crescent and change the copy. They are in the app (on macOS in `Contents/Resources/defaults/themes/`). Copy a folder into your `themes/` folder **under a new name**. Do not edit the originals: an update replaces them.

## Look at a theme before you use it

```sh
crescent theme look harbor
```

This draws the theme in the folder `themes/harbor/`, or one of the five by its name, such as `afterglow`. `omarchy` draws the theme that [Follow Omarchy](#follow-omarchy) takes. It works in a terminal, when Crescent runs and you have turned on **Let programs talk to this browser** in **Settings › Advanced › Scripts** (see [The command line](cli.md)). No theme changes: not the one you use, not a Space's, and not what Settings lists. Crescent itself writes only the usual line in its script log, as for every command that talks to it.

* **The pictures** are drawings of a window, 960 by 600, with sample words: the sidebar with a row under the pointer and a selected one, a page with its bar, the command bar, and a small pop-up window, the only kind that has a toolbar. Nothing of yours is in them: no tab, no address, no Space. The page is plain paper, since a page's colours are its site's. You get a light and a dark picture, or one if the theme has one mode only. The command prints where they are.
* **Where they go.** To a new folder in your temporary folder, or with `--out <folder>` to a folder that is there, as `harbor-light.png` and `harbor-dark.png`. The command never writes over a file: if one of the two names is taken, it ends with exit code 2 and draws nothing. Both pictures are written under private names first, so nearly all that can go wrong leaves neither. If something takes the second name at the very last moment, the first picture stays, and the message says which one is there and which is not. The paths it prints are those of the folder itself, also when you named a link to it.
* **The contrast checks** are the ones that the themes that come with Crescent are held to: how well the words of the sidebar, the toolbar, the page bar and the command bar can be read on what is behind them, and whether the selected tab and the page bar stand out. In the sidebar the worst place counts, between the colours of its gradient and in the glow too, since a tab can be anywhere. A command bar that you can see through is measured over the plain page of the picture; over a dark or colourful page it can be harder to read. Texture, facets and grain are not in the numbers. Each line gives the ratio and what it needs. The command ends with exit code 1 when one fails. You can choose the theme all the same.
* **What is drawn.** The files as they are now, with the theme's default shade and with the texture, grain and glow that the file asks for. Changes you made in Settings are left out, and so are **Reduce transparency** and **Increase contrast** of your system. The command bar has the border, line and corners that a window gives it.
* **A theme with a mistake** that does not load is not drawn: the command says what is wrong. The last good version, which a window may still show, is not drawn in its place. Warnings are printed after the checks.
* **Only what it needs is read:** the theme's own folder, and those of the themes it is based on. Another theme that is on a drive that does not answer does not hold it up.
* One look is drawn at a time. A second one meanwhile gets `busy`. A look that takes more than ten seconds ends with `timeout`, for example when the theme is on a network drive that does not answer. The next one can start at once, unless two are stuck like that: then you get `busy` until one of them ends.

`--json` gives the paths, the sizes and the checks for a program to read. The ratios are strings, such as `"4.52"`, rounded down.

## Change a theme while Crescent runs

Crescent watches your `themes/` folder, a linked `themes/` folder or theme folder included. Save a file and every window, Space and Profile that uses the theme repaints within about a second, as do the cards in Settings and the tiles of an open theme editor. A new folder is a new theme. This suits a script or an agent: write the file, look at the window, change it again.

* **A mistake keeps the last good version.** If a theme that was loaded can no longer be read (a typo, a half-written file, a file that is gone while its folder stays), it stays on screen as it last worked. Under the cards on the Profile's page, and in a Space's theme editor, Crescent says "*name* couldn't be loaded: *reason*. Showing the last version that worked." Fix the file and the line goes. Crescent does not keep that version past a restart: a theme that is still broken then is not loaded. A theme that has never loaded has no card.
* **A removed or renamed folder** makes the theme missing: Crescent says "*name* isn't on this computer" and draws as [below](#on-another-computer). Your choice is kept, so putting the folder back brings it back.
* **The file wins unless you changed it.** Colours, shades and `[tokens]` follow the file. So do `texture`, `grain`, `glow` and `scheme`: an edit shows for every Profile and Space on the theme that has not changed that value. Where you have changed one (in Settings or the theme editor), yours stays; set it back to the theme's own value and it follows the file again. A Space's own look made from a theme that paints no grain (Prism, Lumen, Eclipse, Meridian) is kept without grain until you give it some.
* Editing a theme does not run the [`theme-changed` hook](config-folder.md): the choice is the same.

The themes that come with Crescent are read once, when it starts.

## The keys

| Key | What it is |
| --- | --- |
| `name` | The theme's name, up to 40 bytes. **Required**, except for a palette theme, which is named after its folder. |
| `summary` | One line about it, shown in Settings, up to 120 bytes. Optional. |
| `rules` | Which rules turn your colours into a window: one of the five themes' (`prism`, `afterglow`, `lumen`, `eclipse`, `meridian`) or `palette` ([colours from a `colors.toml`](#use-an-omarchy-theme)). Required, unless a base or a `colors.toml` gives them. |
| `base` | Another theme to start from, by folder name: one of the five, or one of yours. |
| `shade_label` | What the list of shades is called, for example `"Accent"`. |
| `scheme` | `auto`, `light` or `dark`. Only Afterglow, Meridian and palette themes have both. |
| `texture` | `theme`, `smooth`, `facets`, `dots` or `ripples`. |
| `grain`, `glow` | Whole numbers, 0 to 100. Without them (and without a base), 20 and 35; palette themes start at 0. |
| `default_shade` | The id of the shade that is chosen when nothing else is. Without it (and without one from a base), the first shade. |
| `[shades.<id>]` | A colour choice: `name`, `primary`, `secondary`, `tertiary`, `accent`. |
| `[tokens]`, `[tokens.dark]`, `[tokens.light]` | Colours and sizes set directly (below). |

Colours are written `"#rrggbb"`. A shade needs `primary`; with Afterglow rules also `secondary` and `accent`, with Meridian rules also `accent`. Only Afterglow reads `tertiary`. Prism has no shades: it has a colour mode (Spectrum or Mono) instead; with its rules, the `sidebar_top` and `sidebar_bottom` tokens are the two ends of the wash. A theme holds at most 32 shades.

### Three colours (Afterglow)

Afterglow's sidebar blends from one colour at the top to another at the bottom. A `tertiary` colour adds a stop in the middle, so it runs `primary`, `tertiary`, `secondary`:

```toml
name = "Late Summer"
base = "afterglow"
default_shade = "field"

[shades.field]
name = "Field"
primary = "#D6E5C6"     # the top
tertiary = "#F2C9A0"    # the middle (leave it out for two colours)
secondary = "#D9C8EC"   # the bottom
accent = "#6F8F4E"
```

In a Space's theme editor, **Add a second colour** becomes **Add a third colour** once you have two, and **Use one colour** goes back to one; on a Profile's page, choose **Colours** 1, 2 or 3. The other themes keep drawing as before.

### Starting from another theme

With `base`, your theme has the base's rules, shade label, default shade, scheme, texture, grain, glow, shades and tokens, and what you write wins. The base's shades come first; a shade with the same id as one of the base's takes its place, and new ones follow. If the base's default shade is not among your theme's shades (say you changed the rules), the first shade is the default. `name` and `summary` are always your own. Prism rules have no shades, so a theme that changes to them leaves the base's out. A base may itself have a base, up to four bases in a row.

## Set colours and sizes directly

`[tokens]` sets what the window is painted with, after the theme's rules have worked it out. `[tokens.dark]` and `[tokens.light]` apply only when the window is dark or light.

```toml
[tokens]
content_radius = 6

[tokens.dark]
sidebar_top = "#101822"
sidebar_bottom = "#0A0F16"
```

A colour may also be written `"#rrggbbaa"` to be see-through.

<!-- tokens -->
| Token | Value |
|---|---|
| `sidebar_top` | colour |
| `sidebar_bottom` | colour |
| `sidebar_middle` | colour |
| `frame` | colour |
| `toolbar_style` | `standard`, `title` or `hidden` |
| `toolbar` | colour |
| `omnibox` | colour |
| `omnibox_hover` | colour |
| `text` | colour |
| `text_dim` | colour |
| `icon` | colour |
| `separator` | colour |
| `page_bar` | colour |
| `page_bar_text` | colour |
| `page_bar_dim` | colour |
| `page_bar_hover` | colour |
| `page_bar_danger` | colour |
| `page_bar_line` | colour |
| `tab_selected` | colour |
| `tab_selected_text` | colour |
| `tab_hover` | colour |
| `tab_text` | colour |
| `accent` | colour |
| `accent_ink` | colour |
| `panel` | colour |
| `panel_line` | colour |
| `panel_text` | colour |
| `panel_dim` | colour |
| `panel_selected` | colour |
| `panel_selected_text` | colour |
| `panel_button` | colour |
| `panel_chamfer` | `true` or `false` |
| `panel_radius` | number, 0 to 32 |
| `panel_hairline` | `true` or `false` |
| `bar_outline` | colour |
| `bar_outline_width` | number, 0 to 3 |
| `bar_line` | `spectrum`, `accent`, `colors` or `none` |
| `bar_line_colors` | list of 1 to 3 colours |
| `bar_line_width` | number, 0.5 to 4 |
| `bar_line_edge` | `top` or `all` |
| `bar_radius` | number, 0 to 32 |
| `bar_selection` | `fill` or `edge` |
| `content_inset` | number, 0 to 32 |
| `content_radius` | number, 0 to 32 |
| `seed` | colour |
| `seed_variant` | `tonal_spot` or `neutral` |
<!-- /tokens -->

`sidebar_middle` is the stop half way down the sidebar; a see-through value with no opacity (`"#00000000"`) means none.

**Not allowed in `[tokens]`**, because each Space has its own texture, grain and glow controls: <!-- refused tokens -->`sidebar_fill`, `texture`, `glow`, `grain_alpha`<!-- /refused tokens -->. Use the `texture`, `grain` and `glow` keys, which are what a Space starts from.

A colour you pick wins over the theme's colour tokens. Where a Space (or the Profile) has colours of its own, from the theme editor, Shuffle or an Arc import, none of the theme's colour tokens apply to it; its numbers, `true`/`false` values and words still do. Choosing one of the theme's shades again brings the colour tokens back.

### The command bar

The command bar has the look of the Space that the window shows, not of the Profile. In a private window, a Guest window and Little Crescent it has the Profile's own theme, whichever Space your other windows show. The edge of its panel is a thin border (the outline), and a coloured line along the top. These tokens set both, for every Space on the theme. Write only the ones you want: with none, the bar looks as the theme's rules draw it.

| Token | What it sets | Without it |
| --- | --- | --- |
| `bar_outline` | the border's colour | `panel_line`; with Prism, white at 16% |
| `bar_outline_width` | how wide the border is, in points. `0` draws none | `1` |
| `bar_line` | the line: `spectrum` (Prism's colours), `accent`, `colors` (your own) or `none` | with Prism `spectrum`, with Eclipse `accent`, otherwise `none` |
| `bar_line_colors` | one to three colours for `bar_line = "colors"`. The first is at the left end, the last at the right, also where text runs from right to left | none: the line then has the accent |
| `bar_line_width` | how wide the line is, in points | `1.5` |
| `bar_line_edge` | `top`, or `all`: the line runs all round, and the border is not drawn | `top` |
| `bar_radius` | how round the bar's corners are | `panel_radius` |
| `bar_selection` | the selected row: `fill`, or `edge`, which adds a bar in the accent at its start | with Eclipse `edge`, otherwise `fill` |

```toml
[tokens]
bar_line = "colors"
bar_line_colors = ["#ff7a59", "#7f6bff"]
bar_line_edge = "all"
bar_line_width = 2
bar_radius = 20
```

* From this version on, `panel_hairline = false` also takes the line away from the command bar of a theme on Prism's or Eclipse's rules that does not say `bar_line`. Until now the bar did not look at it. A `bar_line` that is written wins, in the theme or in the one it is based on.
* A number outside its range is set to the nearest one that is allowed, with a warning.
* **A Space's own.** Choose **Command bar** at the top of a Space's theme editor. **Border** is the theme's, the accent or a colour. One that you pick is drawn also where the theme has `bar_outline_width = 0`, one point wide. **Line** is the theme's, the spectrum, the accent, up to three colours, or none. **Where** puts it along the top or all round. A small bar over them shows what you get (the command bar itself closes when you open the editor). If the Space is removed or moved while its editor is open, the editor closes. The choices are part of the Space's look: they stay when you choose another theme for the Space, they go with it when your Spaces sync, and **Save as Theme…** writes them as the tokens above. A computer with an older Crescent draws the theme's own edge. When the Space's look is changed or imported there, these choices are lost, on your other computers too. **Use Profile theme** removes them.
* Where a Space has colours of its own, `bar_outline` and `bar_line_colors` of the theme do not apply, as for every other colour token. The widths and words do, and so does what the Space itself chose here.

### Readability comes first

Some pairs of colours must stay readable. If your tokens would break one of these, Crescent adjusts the colour (or, if that is not enough, uses its own):

| Rules | Pair | Contrast at least |
| --- | --- | --- |
| every theme | `page_bar` against white (dark) or black (light) | 7.5 : 1 |
| every theme | `page_bar_text` on `page_bar` | 7 : 1 |
| every theme | `page_bar_dim` and `page_bar_danger` on `page_bar` | 4.5 : 1 |
| every theme | `bar_outline` against the sidebar behind the command bar | 3 : 1 |
| Afterglow | `text` and `tab_text` on `sidebar_top` and `sidebar_bottom` | 7 : 1 light, 9 : 1 dark |
| Afterglow | `panel_selected_text` on `panel_selected` | 4.6 : 1 |
| Lumen | `tab_selected_text` on `tab_selected`, `panel_selected_text` on `panel_selected` | 4.6 : 1 |
| Meridian | `text` and `tab_text` on `sidebar_top` and `sidebar_bottom` | 8 : 1 |
| Meridian, dark | `tab_selected` against the sidebar | 1.15 : 1 |
| palette | `text` and `tab_text` on `sidebar_top` and `sidebar_bottom`, `panel_text` on `panel` | 7 : 1 |
| palette | `tab_selected_text` on `tab_selected`, `panel_selected_text` on `panel_selected` | 4.6 : 1 |
| palette | `tab_selected` against the sidebar | 1.15 : 1 |

A `bar_outline` that falls short is not adjusted: the border that the rules draw takes its place. The same holds for a border that a Space chose. The reason is in `config-status.json` and in the warnings of `crescent theme look` for a theme, and in the theme editor for a Space. `crescent config check` does not measure it. It is measured as it is drawn, against the middle of the sidebar, and again with Reduce transparency. On Prism's rules the warning says whether it is about Spectrum or Mono. The border of the rules themselves, and the line, are not measured.

With Afterglow, Meridian and palette rules a `sidebar_middle` is held to the same contrast as the top and bottom.

These colours are always opaque. `text` comes first: where the sidebar cannot be adjusted for `tab_text` without making `text` hard to read, `tab_text` takes the colour of `text`. Nothing else is checked, so choose the rest with care: the sidebar's text and tab titles, for one, are checked only with Afterglow, Meridian and palette rules. Your computer's **Increase contrast** and **Reduce transparency** settings apply after your tokens. Increase contrast makes the command bar's border twice as wide, and Reduce transparency makes a see-through border or line opaque.

### Eclipse's Pixel surfaces

The Pixel shade that comes with Eclipse paints its own surfaces. A theme with `base = "eclipse"` that inherits that shade as it is gets them too, exactly as Eclipse does. A shade called `pixel` that you write yourself, including one that takes the place of the inherited one, does not; write the surfaces you want as tokens:

```toml
name = "My Pixel"
rules = "eclipse"

[shades.pixel]
name = "Pixel"
primary = "#44F28A"

[tokens]
sidebar_top = "#141621"
sidebar_bottom = "#141621"
frame = "#10121B"
toolbar = "#10121B"
tab_selected = "#323744"
tab_hover = "#282535"
separator = "#3E3448"
```

## Use an Omarchy theme

An [Omarchy](https://omarchy.org) theme folder works as it is: copy it into your `themes/` folder, on any computer, and it shows up. A theme with a `colors.toml` and no `crescent.toml` (or a `crescent.toml` that names neither `rules` nor a `base`) is a **palette theme**. Only `colors.toml` (and Omarchy's older `light.mode` file) is read; the folder's other files are left alone. The folder name must be an id as above, and gives the theme its name: `tokyo-night` is "Tokyo Night".

What colours what:

| Window | `colors.toml` |
| --- | --- |
| top of the sidebar, address field | `background` |
| bottom of the sidebar, frame, toolbar | `dark_background` |
| panels, the bar above each page, the hovered address field | `lighter_background` (the background, moved a little towards the foreground, where the two are the same) |
| panel buttons | the same, moved towards the foreground |
| text, tab titles, panel text | `foreground` |
| dim text | `dark_foreground` |
| icons | the background, moved most of the way to the text |
| separators and panel lines | `muted` |
| selected tab and panel row | `selection`, moved a fifth of the way to the accent |
| a hovered tab | half way between the background and the selected tab |
| text on the selection | `bright_foreground`, or the background where that reads better |
| accent, focus ring, Chromium's own menus | the chosen accent |
| light or dark | `mode` |

A file that leaves a colour out has it filled in the way Omarchy does; one with no background or no foreground is not loaded.

**Shades.** The theme's shades, under **Accent**, are the palette's hues in this order: red, yellow, orange, green, cyan, blue, magenta, then the bright ones. Equal colours get one tile. Choosing one changes the accent. The default is the hue that is the palette's `accent`; where the `accent` is none of the hues, a shade called **Accent** in that colour comes first and is the default.

**Light and dark.** `auto` is the palette's own mode, whatever your computer is set to. **Light** or **Dark** in the theme editor or on a Profile's page turns it round: the background and foreground change places.

**Readability.** As for the other themes (above), the text is nudged towards white or black first, and a surface only where that is not enough. Dim text is held to 4.5 : 1. The accent is never changed.

**Add a `crescent.toml`** beside the `colors.toml` to set `name`, `summary`, `scheme`, `texture`, `grain`, `glow` or `[tokens]`. `[shades]`, `default_shade` and `shade_label` are not used here (you get a warning).

## Follow Omarchy

On a computer with Omarchy, **Follow Omarchy** is a theme that takes its colours from whichever Omarchy theme is current, and changes when you switch it there. Crescent offers it only where Omarchy has a current theme in its state folder: `~/.local/state/omarchy`, or `$XDG_STATE_HOME/omarchy` where that is set to a full path. On Linux it is offered as soon as Omarchy sets a theme, with Crescent running or not; on another system, a folder made while Crescent runs is noticed after a restart or the next change in the config folder. (For testing, `--omarchy-state-dir=<full path>` names another folder in its place.)

It reads `current/theme/colors.toml` there (and `light.mode`), drawn exactly as a [palette theme](#use-an-omarchy-theme): the palette's hues are its shades. Choose the dot (or tile) of Omarchy's accent, marked "(accent)" on a Profile's page, and it follows the accent; choose another and it follows that hue. Crescent never writes in Omarchy's folder, never runs anything from it, and does not change browser policies.

If the file cannot be used, the last good colours stay, with the same line as for [a theme of yours](#change-a-theme-while-crescent-runs). If Omarchy's folder goes, or on a computer without it, a Profile or Space that chose Follow Omarchy is drawn as Prism, says "Follow Omarchy isn't on this computer", and keeps the choice.

**Save as Theme…** while following keeps a copy of the colours as they are then; the copy does not follow.

## Save a look as a theme

In a Space's theme editor, or in the colours on a Profile's page, **Save as Theme…** keeps the look you have made as a theme of your own. Type a name and choose **Save**. Crescent writes `themes/<id>/crescent.toml`, where the id is made from the name ("My Evening" is `my-evening`); a palette theme also gets a copy of its colours as `colors.toml`. It then lists the new theme at once and switches the Space (or, from Settings, the Profile) to it. The window looks the same; in the theme editor, **Undo** goes back to what the Space had.

A saved theme is usually "the theme you were on, plus one shade":

```toml
name = "My Evening"
base = "afterglow"
default_shade = "my-evening"
scheme = "dark"
texture = "ripples"
grain = 30
glow = 20

[shades.my-evening]
name = "Custom"
primary = "#c23a6b"
secondary = "#2b6cb0"
tertiary = "#e8b23a"
accent = "#6b203b"
```

The new shade keeps the name of the shade you saved when you had not changed its colours, and is called "Custom" when you had picked your own.

Where that would not draw the same window (colours picked over a theme that sets colour tokens, Eclipse's Pixel surfaces under another colour, or a theme already four bases deep or holding 32 shades), the file names its `rules` and writes out what it needs.

A theme's name must be new: saving is refused for the name of one of the five themes or of one of yours, ignoring capitals and spaces around it. The name offered is one that is free. Crescent never saves over a folder: an id that is taken gets `-2`, `-3` and so on. It saves nothing when `themes/` already has 64 themes, the most it reads. It does not write when your config folder (or `themes/` in it) is a link, for example one a dotfile manager made, or when this copy of Crescent runs with a data folder of its own and the usual config folder. The dialog then says why.

## Theme variables

Crescent's own pages draw with the colours of your theme. They get them as CSS variables named `--crescent-*`. The empty page that a new tab shows is the first to use them. Pages of Crescent that come later use them too. A web page does not get them, with one exception: a page that one of your [SuperBoosts](superboost.md#the-theme-variables) applies to has them, so that the boost can use your theme's colours. The site's own scripts can read them there.

A page gets the look of the Space its tab is in. A page in a private or Guest window gets the look of the window. The variables change at once when you change the theme, edit its file, change a Space's look or switch Space. The page is not reloaded.

A colour is `#rrggbb`. A colour that you can see through is `rgba(r, g, b, a)`. The values are the ones the window paints with, after Increase contrast and Reduce transparency.

| Variable | Holds |
| --- | --- |
| `--crescent-frame` | the window's frame, and the margin around a page |
| `--crescent-sidebar-top` | the top of the sidebar |
| `--crescent-sidebar-bottom` | the bottom of the sidebar |
| `--crescent-sidebar-middle` | the middle of the sidebar. When the sidebar has two colours, it is half way between them |
| `--crescent-toolbar` | the toolbar |
| `--crescent-omnibox` | the address field |
| `--crescent-omnibox-hover` | the address field under the pointer |
| `--crescent-text` | text on the sidebar and toolbar |
| `--crescent-text-dim` | quieter text |
| `--crescent-icon` | icons on the toolbar |
| `--crescent-separator` | thin lines |
| `--crescent-page-bar` | the bar above each page |
| `--crescent-page-bar-text` | the address in that bar |
| `--crescent-page-bar-dim` | its quieter text |
| `--crescent-page-bar-hover` | a button in it under the pointer |
| `--crescent-page-bar-danger` | its warning colour |
| `--crescent-page-bar-line` | the line under it, with Increase contrast |
| `--crescent-tab-selected` | the selected tab |
| `--crescent-tab-selected-text` | its text |
| `--crescent-tab-hover` | a tab under the pointer |
| `--crescent-tab-text` | text of a tab |
| `--crescent-accent` | the accent colour |
| `--crescent-accent-ink` | text on the accent |
| `--crescent-panel` | the command bar and toasts |
| `--crescent-panel-line` | their edge |
| `--crescent-panel-text` | their text |
| `--crescent-panel-dim` | their quieter text |
| `--crescent-panel-selected` | their selected row |
| `--crescent-panel-selected-text` | its text |
| `--crescent-panel-button` | their buttons |
| `--crescent-page-top` | the top of a full page. It is never see-through. If neither your text nor white or black reads at 4.5 to 1 on both ends of the page (a page from white to black), this end is moved a little at a time away from the text until it does; your theme is not changed |
| `--crescent-page-bottom` | the bottom of a full page. It is never see-through. It is moved in the same way as the top when the text cannot read on it |
| `--crescent-page-text` | text on a full page. It is never see-through, and it reads well on both ends (at least 4.5 to 1) |
| `--crescent-page-dim` | quieter text on a full page. It is never see-through, and it reads well on both ends. If your theme's quieter text is see-through, Crescent lays it over the middle of the page first. If it still falls short, the text is white or black, whichever reads better |
| `--crescent-panel-radius` | how round the panels are, in pixels, such as `12px` |
| `--crescent-content-radius` | how round the page card is |
| `--crescent-content-inset` | the margin around the page card |
| `--crescent-scheme` | `dark` or `light` |
| `--crescent-bar-outline` | the command bar's [border](#the-command-bar), also when its width is 0 |
| `--crescent-bar-line-1` | the left end of its line. The three are see-through with no colour (`rgba(0, 0, 0, 0.000)`) when it has no line |
| `--crescent-bar-line-2` | the middle of the line |
| `--crescent-bar-line-3` | the right end of the line |
| `--crescent-theme` | the name of the theme's rules, as a CSS string: `"prism"`, `"afterglow"`, `"lumen"`, `"eclipse"`, `"meridian"` or `"palette"`. A theme of your own says the rules it is built on, not its own name: a theme with `base = "afterglow"` says `"afterglow"` |

A full page should paint with the page colours, not with the sidebar colours, which can be see-through. The empty page does: its two gradient colours are `--crescent-page-top` and `--crescent-page-bottom`.

Crescent's own pages link a file called `theme.css`. It has all of these names with the **default** look's values (Prism, and Lumen for a computer set to light), the same for every Profile and Space, so a page can draw its first frame. It never holds your colours: a file a page asks for does not say who is asking. Your colours reach a page only through the page itself, a moment later, and again each time they change.

```css
body {
  background: linear-gradient(var(--crescent-page-top), var(--crescent-page-bottom));
  color: var(--crescent-page-text);
  border-radius: var(--crescent-content-radius);
  color-scheme: var(--crescent-scheme);
}
a { color: var(--crescent-accent); }
```

A variable's name never changes and never means something else. New ones can be added. The theme's own name and the other tokens (`glow`, `seed`, grain and the switches for the panels) are not given to a page, because they only say how Crescent paints its own window.

## Theme templates

A template turns your theme into a file that another app reads: a stylesheet for a note app, a colour file for a terminal. You write the template once. Crescent fills it in with the colours on screen, and writes the file again each time the theme changes.

A template is a text file in `themed/` in your config folder, named `<name>.tpl`. Its output is `<name>`: `themed/obsidian.css.tpl` makes `obsidian.css`. Crescent comes with two, `colors.css.tpl` and `colors.json.tpl`, which hold every colour of the window. To change one, make a file of the same name in `themed/`. Yours is used instead.

```
:root { --accent: {{ crescent_accent }}; --bg: {{ background }}; }
```

The names you can use, the `mix` form and what an error looks like are in [the core's notes](../../native/core/config/README.md#theme-templates-theme_templateh). A template with a mistake in it says the line and column, and writes nothing new from it until it is mended. Its last good output stays.

**Where the output goes.** Every template is always written to `themed/out/<name>`. Nothing else in your config folder is written.

**Writing it somewhere else.** To have a file written where another app looks for it, say so in `local/themed.toml`. This file is never synced, because a path is only true on one computer. This is for macOS and Linux. On Windows Crescent does not write files outside its own folder yet: every target is refused, with the reason `NOT_ON_THIS_SYSTEM`, and `themed/out/` is still written.

```toml
[themed]
follow = "profile"        # or "space"

[target.obsidian]
template = "obsidian.css"
path = "~/Notes/.obsidian/snippets/crescent.css"
```

* `path` is a full path, or starts with `~/`, or starts with `{path:name}` from [`local/paths.toml`](config-folder.md).
* The folder it goes in must be there. Crescent never makes one.
* A target is never written inside the Crescent app, inside Crescent's data folder, or inside your config folder (except `themed/out/`). Crescent judges this by what a folder is, not by how its name is spelled: a link, a different spelling of the same name (capital letters, accents) and a Windows junction lead to the same place and are judged there. On Windows the folders of `themed/` and `themed/out/` are opened first and judged as opened; a link or junction anywhere below your config folder is refused.
* A file that is itself a link, has another name (a hard link), is a folder, a pipe or a device is left alone. So is a file that belongs to another user, or has a set-user-id, set-group-id or sticky bit.
* Two targets that lead to one file are not both written: the second is refused. So is a target that is one of the files Crescent writes in `themed/out/`.
* A file is written whole or not at all. Crescent writes a temporary file next to it, looks at the target once more, and then swaps the two with one call of the system, so that the old file is not lost. It then looks at the old file, now under the temporary name. If it is not the file Crescent judged (it was edited, its permissions or owner changed, or it was swapped for another file or a link in that moment), Crescent swaps back and leaves it: your file is as you made it, and Crescent asks. If anything fails, the old file is as it was. In the swap the new bytes are in place for a moment before the old file is looked at; a program that reads the file in that moment reads the new bytes. A file that was not there is never written over a file that appears in that moment: it is kept, and Crescent asks.
* If the file system cannot swap two files (it says so, and Crescent does not try another way), the target is refused with the reason `NO_EXCHANGE`. Crescent never replaces a file of yours in any other way. The files in `themed/out/` are Crescent's own and are written with a plain rename.
* A file keeps the permissions it had. A new file is 0644 (readable by you and by others). Files in `themed/out/` are 0600. On macOS the access list and extended attributes of an old file are copied to the new one. On Linux and Windows they are not.
* Crescent does not wait for the folder to be saved to disk after the rename. If the computer stops at that moment, the file is the old one or the new one, never a mixture.
* Nothing is written when the output has not changed.

**A file you changed yourself.** Crescent keeps a note of what it last wrote to each target (`Themed Targets.json` in Crescent's data folder). If the file is not what Crescent wrote, or there is no note (the first time over a file that was already there, or the note is lost), Crescent does not write it. It asks, in **Settings > Appearance**: "*path* was changed by something else", with **Replace** and **Leave**. This is so even if the file is exactly what the template gives now.

* **Replace** writes the file. The old file is kept once, next to it, as `<file>.crescent-bak`: it is the old file itself, renamed, with its permissions, and not a copy or a second name. A program that still has the old file open can still change it; it is your own file. An old file of that name is never overwritten: then Crescent writes nothing at all, before it writes a byte, and says so. If the old file cannot be tidied up afterwards the status says so, and the next run still accepts the target. Replace is done only for the file you were shown: the target's name, the path it leads to, the file itself and its bytes. If any of them is different when Crescent looks (the config now leads the name to another file with the same bytes, the file was replaced by another, or it was edited), nothing is written and Crescent asks again.
* **Leave** keeps the file as it is. Crescent does not ask again until the file, or the target in `local/themed.toml`, changes.
* Put the file back as Crescent wrote it, or delete it, and Crescent writes it again by itself.
* `crescent theme render` and the control channel never replace a file you changed. Only a click in Settings does.

If the note cannot be saved after a write, the status says so. The next run may then ask about a file Crescent wrote itself.

**Which theme is followed.** With `follow = "profile"` (the default), the templates follow the theme of your default Profile, as saved. With `follow = "space"` they follow the look of the Space in front, and are written again when you switch Space. A look you are still trying in the theme editor does not count until you save it.

**When it runs.** At startup, when the theme followed changes, when you edit a theme file that changes it, when you change a template or `local/themed.toml`, and when you ask. Changes that come together are collected for two seconds and make one run.

**Ask for a run.** In a terminal:

```
crescent theme render              # render every template, write the targets
crescent theme render --check      # say what would be written; write nothing
crescent theme render obsidian.css # one template, and the targets that use it
```

It exits with 1 when a template does not render, when `local/themed.toml` does not read, when a target was refused or could not be written, when the note of what was written could not be saved, or when the `themed-written` hook is paused. A target left alone because you changed it is not a failure.

`--check` makes and changes nothing: no output, target, note, backup or folder. It does not even create your Documents folder to look for it. (The control channel keeps its usual log line for the request. That stays.)

A `local/themed.toml` that does not read, or that has a wrong shape (`target = 1`, a target with no `template` or no `path`, a value of the wrong type), is an error, in `crescent theme render` and in Settings. The templates are still written to `themed/out/`. No target is written until the file is right, and Crescent forgets nothing it noted meanwhile: mended, your targets go on as before. A key Crescent does not know is only a warning.

**Run a program afterwards.** The `themed-written` [hook](config-folder.md#hooks) runs after a run that wrote at least one file, once every file is in place. It gets the full path of each file written: first the files in `themed/out/`, then the targets. Use it to tell an app to reload.

If the hook edits a template or `local/themed.toml` (or a target's file), that starts another run, which may run the hook again. A run counts as the hook's own when what started it was seen while the hook was running, or within ten seconds after it ended. After three of those in a row, the hook is paused. A hook that edits its template after eleven seconds is not counted. The status says so. It runs again at the next change that did not come from it.

**Where to see it.** `config-status.json` has a `themed` section: each template (`state` is `written`, `unchanged`, `would-write`, `left`, `refused` or `failed`, with a `reason` and, for a mistake, `line` and `column`) and each target. Settings > Advanced shows a line only when something is wrong. Settings > Appearance shows the Replace and Leave questions.

A run that has its own data folder but your config folder (a test copy) only checks, and says so.

## On another computer

A theme stays on the computer it is written on, unless you [sync your themes](#sync-your-themes) or copy its folder yourself. A Profile or Space remembers which rules and name its theme had. Where the theme is missing, it is drawn as the theme of those rules with its default shade (Prism for a palette theme), Crescent says "*name* isn't on this computer", and your choice is kept: put the folder there and it comes back.

## Sync your themes

This is for your own themes. Your rules, menus, modes, the layout of your mods and some settings have [a switch of their own](sync-customizations.md).

Crescent can keep your own themes the same on your computers, through your personal Hub. It is off until you turn it on, and you turn it on on each computer: **Settings > Account > Sync my themes** (in [`settings.toml`](config-folder.md#settingstoml): `themes = true` under `[sync]`). The computer must run your Hub or be connected to it. Turning it on deletes nothing.

Cards of synced themes say **synced** on a Profile's page. A change is sent once the theme's folder has been left alone for 10 seconds, and the other computer gets it when it next reaches the Hub. Crescent looks when your config folder changes, and every 30 seconds in any case. Which theme a Profile or Space uses is not synced.

**What travels** is a theme's `colors.toml`, `crescent.toml` and `light.mode`, and nothing else in its folder. These stay where they are:

* a theme folder or theme file that is a link or has a hard link (and every theme, if `themes/` or the config folder itself is a link);
* the themes that come with Crescent, and Follow Omarchy;
* a theme that does not load, or whose files are together larger than 24 KB.

Your synced data holds up to 64 themes.

**Changes on two computers.** The version that reaches the Hub last wins, and the computer that had the other keeps a copy. A change beats a deletion: a theme you deleted on one computer and edited on another comes back. If two computers already have different themes in folders of the same name when you turn sync on, neither is changed; rename one folder to have both.

**Deleting.** Remove a theme's folder and it is deleted on every computer that syncs, each keeping a copy. Renaming a folder is deleting one theme and adding another. If **every** synced theme (two or more) goes from a computer at once, nothing is deleted until you answer in **Settings > Account**: **Delete everywhere**, or **Bring them back**.

Sync is careful about what it did not see happen. A theme you removed while sync was off comes back when you turn it on, and one deleted elsewhere meanwhile stays. The same goes for a `themes/` folder that was replaced, for example restored from a backup. Crescent tells by a small file it keeps there, `themes/.sync-marker`; leave it alone (without it nothing is deleted).

**One account's computers.** Your themes sync with the first account whose Hub they were synced with on this computer. If you then sign in to another account, or this computer connects to another Hub, theme sync pauses: nothing is sent, nothing here is changed, and Settings > Account says whose computers your themes sync with. Sign back in to the first account and sync goes on, and a theme you removed in between comes back rather than being deleted. To start syncing with the other account instead, press **Sync with this account…** (or **Sync with this Hub…**) and confirm **Sync**. Your themes are added to that account's computers and theirs are added here; where both have a theme with the same name, each computer keeps its own, and nothing is deleted anywhere. The computers this one synced with before keep their themes and stop receiving changes from this one. If Crescent can't confirm that the change was saved, it says so and theme sync stays paused until you open Crescent again; nothing has moved. **Cancel** changes nothing. A Profile signed in to another account than the one your themes sync with says so. `config-status.json` lists `configSync` with `link` set to `same`, `other`, `unknown` (the saved link can't be read, or was written by a newer Crescent) or `none`, and never names an account.

**Copies.** Before sync replaces or removes a theme, it keeps what was there in `theme-backups/<theme>/<date and time>/` in your [config folder](config-folder.md). Times are in UTC. The newest 10 copies of each theme are kept, and a theme the newest copy already holds is not copied again. To bring one back, copy its files into `themes/<theme>/`. A deleted theme brought back this way stays on that computer until you change something in it.

**Messages.** Settings > Account says why a theme is not synced:

| Message | What to do |
| --- | --- |
| Another computer has a different theme in “*name*”. | Rename one of the folders. |
| “*name*” was deleted on another computer. It stays here. | Change it to sync it again, or remove it. |
| The synced copy of “*name*” can't be read. | Change the theme here to replace it. |
| “*name*” can't be sent: your synced data has no room left for it. | Remove a synced theme or something large, then it is tried again. |
| “*name*” isn't on this computer: its themes folder is full. | Remove a theme folder here (64 is the most). |
| “*name*” is too large to sync. | Make its files smaller than 24 KB together. |
| Crescent can't change “*name*” on this computer. Check that your themes folder can be written to. | Make the folder and its files writable. Crescent tries again after a few seconds, then less often, up to every 5 minutes. If it stays and the folder holds files ending in `.sync-new`, remove them. |

`config-status.json` lists the same under `themeSync`: each theme with `synced`, a `reason` code and, where there is a sentence for it, a `message`; `deletionWaiting` while the question is open, and `problem` when nothing can be synced.

## When something is wrong

**Settings > Advanced > Config folder** shows the first problem, naming your folder (for example "Your theme folder themes/harbor could not be loaded: …"), and `config-status.json` lists every theme under `themes`, with `source` `shipped`, `user` or `omarchy`, its `base` chain, errors and warnings, and `showingLastGood` where the version on screen is [the last one that worked](#change-a-theme-while-crescent-runs).

* A theme of yours with a mistake still loads: the wrong shade, key or token is left out, with a warning.
* A theme is **not** loaded when its file cannot be read or is not valid TOML, it has no `name`, it has no rules, it is a palette theme without a usable `colors.toml`, or its base is missing, is past the 64-theme limit, fails itself, goes round in a circle or leads through more than four bases. If it was loaded before while Crescent has been running, its last good version stays; otherwise it is not listed, and a Space that uses it is drawn as above.
* A folder with another kind of name, the name of one of the five themes, or the name `omarchy`, is skipped. The first 16 are listed one by one, then one entry stands for the rest.
* At most 64 theme folders are read (the first by name), and a file may be at most 64 KiB. Only 1,024 entries of `themes/` are looked at, with a note if there are more. A linked file or folder is read. Crescent writes in `themes/` only when you choose **Save as Theme…** (a new folder) and, if you turn it on, to [sync your themes](#sync-your-themes).

If one of the themes that come with Crescent is missing or damaged (an incomplete or altered install), it is still listed under its own name, without its description and shades, and the others are not affected. Meanwhile it uses plain colours: greys for Afterglow, Lumen and Meridian, and black with a white accent for Eclipse. Prism looks as usual, because its colours are not in the file. A colour of your own still applies, and the shade you had chosen is kept and comes back with the file. Installing Crescent again fixes it.
