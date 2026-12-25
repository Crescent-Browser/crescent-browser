<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2 design: syncing commands and SuperBoosts, and what stays (step 9)

Design for step 9 of `docs/plans/customization-v0.2.md`: "Sync of SuperBoosts, mods, layout, modes and `commands.jsonc` by entry". It goes on where section 8 of `entry-sync.md` stops. That document's rules hold here unless this one says otherwise, and this one replaces that section 8 where the two differ. **Rows 9.1 to 9.3 (commands) are built**; section 7 says what differs from this design. Rows 9.4 to 9.6 are not.

- **(F)** marks a claim about existing code that was read in the source. It was not run.
- **(U)** marks a guess, or something that was not checked.
- Everything else is a proposal.
- Short names: `sync/` is `native/core/sync/`, `config/` is `native/core/config/`, `browser/` is `chromium/crescent/`, `SPEC` is `packages/protocol/SPEC.md`. "Row 6" and "row 7" are those of `entry-sync.md`; the rows of this document are 9.1 to 9.6.

## 0. One page

1. **Two new kinds travel: commands, and SuperBoosts without a script.** Everything else of step 9 is in row 7 already, or stays out of v0.2.
2. **No code travels by sync in v0.2.** So sync never puts anything in quarantine, and needs no signature and no new version of the code trust interface.
3. **A command that arrives waits for a click.** It can take a word in the command bar and send what is typed there to a site. The card shows it whole, and **Add** writes it.
4. **A SuperBoost that arrives is off.** One that is on here stays on when only its style changes, and goes off when the pages it is for change.
5. **One item is one row, or it is refused.** No parts, no files, no compression. The samples in the repository fit. A long stylesheet does not, and can go in a shared file.
6. **A SuperBoost's folder is replaced whole, in one step.** That is the only new machinery, and the largest piece of work here.
7. **Two kinds need words in `SPEC` 6.15.** The owner has to allow them. No new op, collection, scope or reader version.
8. **The order:** commands first. SuperBoosts after them, and the first release does not wait for them.

| Item | In v0.2 | Why |
| --- | --- | --- |
| `commands.jsonc` | **yes**, page commands only, each after a click | A menu that arrives is held while it names a command this computer lacks (`entry-sync.md` 5.2). This fills that gap |
| Keys of a synced command | no | Keyboards and systems differ. A key that is here already works after the click |
| SuperBoost without a script | **yes**, off when new; may come in a later 0.2 release | Zaps and small styles are what people make most **(U)** |
| SuperBoost with a script | no | The shared file brings it, with the approval that exists |
| Mods, by reference | no | No config file holds the reference, and only a mod fetched with git has one |
| `layout.toml`, modes | nothing beyond row 7 | Row 7 has panels, mod widgets and modes |
| Pages, page pins, `pages.toml` | no | A phone cannot open such a pin, and another computer may not have the page |

## 1. What travels, and what never does

### 1.1 Commands

**Travels:** an entry of `commands.jsonc` whose id starts with `user.` and that is one of

- `url`, an `http` or `https` address, with its placeholders;
- `open` with such an address, with `in` and `space`;
- `steps`, where each step is a harmless command of Crescent's own, such an `open`, or a wait.

With it go `title`, `aliases`, `sites` and `notify`.

**Never travels:**

| What | Why |
| --- | --- |
| `run`, `provider`, a `run` step, `secrets`, `timeout` | Starts a program |
| `open` with a `path` | Opens a file or an app of this computer |
| a `mode` step | What a mode brings is not looked at (`config/program_check.cc:59`) **(F)** |
| a step that names one of the person's own commands | See below |
| a step that names a command the check does not clear, such as `superboost.toggle_site` | It can turn on a SuperBoost, which may hold a script (`config/program_check.cc:56`) **(F)** |
| an id that starts with `crescent.` | It changes where a name of Crescent's own leads |
| an address whose site is not in plain letters, or an alias with a dot, a slash or a colon | They can pass for something else. The same rules as for a shared file (`config/bundle_rules.cc:47`, `:69`) **(F)** |
| a secret, or the path of the home folder | Section 6 |

**A chain that names another command of the person's does not travel.** `entry-sync.md` section 8 would let it. Then two rows depend on each other: one can arrive without the other, and a harmless chain changes its meaning when the other entry is edited here. It would need a check at each use, as menus do. Without it, one row says everything that will happen. The judgement for shared files already refuses a chain that is looked at alone (`JudgeCommands`, `config/bundle_rules.cc:379`) **(F)**, so this costs nothing.

**Every command that arrives needs a click**, new or changed. It cannot start a program. But:

- an alias beats a search engine's keyword with the same text (`config/commands_map.h:63`) **(F)**, so a command can receive what was meant for a search;
- `{query}` sends what was typed, and `{url}` sends the address of the page;
- a key, a menu entry or a panel here may already name the id, and would wake up.

`entry-sync.md` 5.1 keeps every setting local that decides who gets a search. This is the same thing. Asking only for commands with an alias or a placeholder was considered. Two of the first three examples in `config/commands_map.h` have an alias and the third a placeholder, so the rule would ask nearly always and be harder to explain.

A deletion needs no click. It takes away and adds nothing, and the old file is kept.

### 1.2 Keys

**`keybindings.toml` does not travel**, also not the line of a command that does.

- Keys depend on the keyboard, the system, and what other apps take.
- Settings writes into the section of this system, so many people have nothing in `[all]` (`step-8.md` section 5).
- A key makes a command one press away. It deserves its own click, and that is one more thing to build.

If a key here names the id of a command that waits, the card says so beside **Add**: "`keybindings.toml` here has a key for it." Keys of `[all]` can go in a shared file.

### 1.3 SuperBoosts without a script

**Travels:** a folder of `superboosts/` that holds only `boost.toml`, `style.css` and `zap.css`, and loads nothing from the network. The receiver judges this itself, from the text, with the function that shared files use (`JudgeBoost`, `config/bundle_rules.cc:291`; `data_only`, `config/code_trust.cc:734`) **(F)**.

**Never travels:**

| What | Why |
| --- | --- |
| `enabled` | What arrives never switches anything on. The text always says `enabled = false`, and the hash is made of that text. So a switch flipped here makes no traffic |
| a folder with `script.js` | Code. The whole folder is held, also its style: a style without its script is another SuperBoost |
| CSS or a variable that loads from the network | It counts as code: it can report what a page shows (`config/code_trust.cc:696-705`) **(F)** |
| a folder with any other file | Not known. `.DS_Store` is passed over |
| a folder with neither `style.css` nor `zap.css` | It does nothing yet. The judgement refuses it (`config/code_item.cc:328`) **(F)** |
| the Scripts switch, stored data, grants | They belong to a Profile here |

**A folder here with a script is never written by sync**, whatever the record says. It is listed as there, with nothing that can be compared. The planner then does nothing at all (`StepFor`, `sync/entry_sync.cc:148`) **(F)**.

**When an update arrives for a SuperBoost that is on:**

| What changed | It is then |
| --- | --- |
| only the look: CSS, `[vars]`, `name` | still on, with the new style |
| `sites`, `http`, `paths`, `exclude`, `frames`, `world` or `permissions` | **off**, and the card says why |

The second line is the existing test of the Scripts switch (`BoostScriptsKey`, `config/boost_files.h:265`) **(F)**. So sync never widens where a style applies. The first line is question 3.

### 1.4 SuperBoosts with a script: not in v0.2

A shared file already does this: it goes to quarantine, and the approval shows the exact text. Sync would add these:

- A script may be 512 KiB (`config/boost_files.h:60`) **(F)**. That is more than 100 rows, so it needs parts.
- A line "from your other computer" that means something needs a signature, and so a new version of the code trust interface. Today such an origin counts as not signed (`config/code_trust.cc:326`) **(F)**.
- Each edit on one computer would be an approval on the other. Somebody who writes a script saves often. People learn to click without reading.
- A bad computer could fill the quarantine, which holds 64 MiB and five versions of an item.

### 1.5 Mods, by reference: not in v0.2

The idea was: address and commit travel, and **Get it here** adds the mod.

- No config file says "this mod, from here". Only the approval's record does, and that is a fact about this computer. Entry sync compares files, so this would be a second kind of engine.
- Only a mod that was fetched with git has an address. One made by hand, or from a shared file, has none.
- An address of a private repository may hold a token.
- The gain is one pasted address for each mod on each computer.

If it comes later: kind `mod`, value `{"url","commit"}`, written only when the person ticks the mod. It is an offer and never an instruction. It never removes a mod and never turns one on.

### 1.6 Layout, modes, pages

**`layout.toml` and modes** are row 7. Step 9 adds nothing.

One gap was found there. `entry-sync.md` 5.2 says that `open_at_start` of a panel is taken out before the hash is made and is ignored in a record. But the version of a record is the hash of its whole value (`SPEC:428`), and neither `SPEC` nor `sync/` names `open_at_start` **(F)**. A record that has it would never equal the panel here, and the two would differ for ever. Row 7 should call such a row unsupported. Sentence 8 of section 2.4 says that.

**Page pins stay on their computer.** A phone's pin holds only `http` or `https` (`browser/pin_state.h:37`) **(F)**, and a pinned page of the person's own is not sent today, as a test says (`browser/phone_sync_collect_smoke.cc:146`) **(F)**. A pin that arrives without its page would open an empty notice.

**Pages do not sync**, since their sections can run scripts. `themes-boosts-mods.md` question 3 says that step 9 syncs `[open.<id>]` of `pages.toml`, and question 10 waits for page sync in this step. **Neither is in v0.2.** A schedule without its pages is useless.

## 2. The rows

### 2.1 Keys and values

| Kind | Key | Longest id | `value` |
| --- | --- | --- | --- |
| command | `cfg.cmd.<id>`, such as `cfg.cmd.user.jira` | 56 bytes | the entry of the file without its `id` |
| SuperBoost | `cfg.boost.<id>`, such as `cfg.boost.news.example` | 54 bytes | `{"boost.toml":"…","style.css":"…","zap.css":"…"}`: texts. A file that is not there is left out, but `boost.toml` always is there |

A key has at most 64 characters. Both files allow ids of 64 bytes, so a longer one is held: "Its name is too long to sync."

**A SuperBoost travels as text, not as fields.** This is the one exception to "values travel, not text".

- `[vars]` may hold a number like `1.6`, as the sample in the shipped skill does **(F)**. Canonical JSON holds no such number, so fields would refuse the example we ship.
- CSS is text in any case, and its comments matter to the person.
- The shared file judges text. One judgement is better than two.

**The normal form.** Before the hash is made, `boost.toml` gets `enabled = false` by the edit that Settings makes. `JudgeBoost` does that already. A folder without `boost.toml` gets the small file that Settings would write. A `boost.toml` that this edit refuses is held as a mistake. A record whose text is not in this form already is unsupported.

**Why one row for a folder and not one for each file.** With no `boost.toml` a SuperBoost is on, for the site its folder is named after (`config/boost_files.h:202`) **(F)**. If `style.css` arrived first, it would be on without a click. Two rows can also be two writers' halves.

### 2.2 The sizes

Measured on 2026-12-24, as canonical JSON with the wrapper. The limit is 4096 bytes. A row also counts its key, the 3 bytes of `all`, and 32.

| Sample | Value of the row, bytes |
| --- | --- |
| The page commands in `defaults/commands.jsonc` and the manual | 97 to 164 |
| The command of the shared-file tests | 71 |
| One command with the longest title, address and aliases, and ten sites of 100 bytes | 3,466 |
| A chain of 20 steps, each with the longest address | 42,158: **refused** |
| The SuperBoost of the shared-file tests | 140 |
| The sample in the skill `crescent-make-boost`, without its script | 733 |
| A folder with one zap, like the one in the manual | 409 |
| the same with ten zaps | 1,219 |
| How many such zaps fit | 41; with the longest selectors 6 |
| A plain `style.css` of 2,569 bytes (a test page's) | 2,938 |
| The shipped example `boost.toml` with all its comments, no style | 2,811. Room for the style: about 1,270 |
| A deletion | 96 |

So commands fit, and so do zaps and small styles. **A long stylesheet does not.** How long people's stylesheets are was not measured **(U)**. This is the riskiest guess of this document. The manual should say that comments count, since people start from the example.

| In the 1 MiB for all `cfg.` rows | Bytes | Share |
| --- | --- | --- |
| 200 ordinary commands, about 170 each with key | 34,000 | 3% |
| 50 SuperBoosts of 1 KiB | about 55,000 | 5% |
| 200 of either, each as large as a row can be | 839,000 | 80% |
| Rows of the largest size that fit at all | 249 | 100% |

The limit of 1 MiB stays. Whoever reaches it sees "You have reached the limit for synced customizations", as today. The 16 MiB of the whole state are not in danger.

### 2.3 Larger than one row: refused

The card says "Too large to sync: 5,310 of 4,096 bytes". **Share my setup…** still takes it.

| Other way | Why not now |
| --- | --- |
| Parts, as themes have | One change is then several ops. Entry sync has exactly one op in a command, and its guard, its take-back and its questions rest on that (`SPEC:444-483`). All three would be written again |
| One row for each file | Not whole: 2.1 |
| Hub files | A Hub deletes a file that no node of the tree has named for 30 days (`SPEC:581`), and a row is no node. A new way to name a file needs a new reader version, which would lock out older computers |
| Compression | A decompressor that reads what another computer wrote, for a factor of perhaps three **(U)** |
| Dropping comments | The text would not come back as it was |

If many people meet the limit, parts are the next step, as a kind of their own. An older build ignores a kind it does not know.

### 2.4 What changes in `packages/protocol/`

The owner has to allow each. Until then rows 9.1 and 9.4 wait, and so does all else. All of it is in 6.15.

1. **Line 408.** Instead of "(one setting, one rule, one menu node)": "(one setting, one rule, one menu node, one command, one SuperBoost without a script)".
2. **Line 410**, after "no comment, no order and no spacing": "A SuperBoost is the exception: its entry holds the text of its files."
3. **The table of kinds**, two lines more:

   | `<kind>` | `<id>` | The entry's value |
   | --- | --- | --- |
   | `cmd` | `user.` and 1 or more parts of `[a-z0-9_]+` with a dot between them, at most 56 bytes in all | an object: the command's fields without `id` |
   | `boost` | `^[a-z0-9][a-z0-9.-]{0,53}$` | an object: `boost.toml` and at least one of `style.css` and `zap.css`, each the text of that file |

4. **Line 437.** Instead of "a widget or a mode that may not travel (below)": "a widget, a mode, a command or a SuperBoost that may not travel (below)".
5. **Lines 439 and 440.** Instead of "So far that is so for settings (`cfg.set.`).": "That is so for settings, commands and SuperBoosts (`cfg.set.`, `cfg.cmd.`, `cfg.boost.`)."
6. **A new paragraph after line 443:** "**What a command and a SuperBoost may hold.** A `cmd` entry has no member but `title`, `aliases`, `sites`, `notify` and exactly one of `url`, `open` and `steps`. No `open` in it has a `path`. No step has `run` or `mode`, and none names a command whose id begins with `user.` or `crescent.`. A `boost` entry has the members of the table and no other, so never a script. A row with any other value is unsupported, by its shape and for every reader. Three things are for the reader on each computer to say: whether a command starts a program, whether a SuperBoost loads from the network, and whether its `boost.toml` says `enabled = false` in the form that the reader's own switch gives it. A row that the reader refuses for one of these is treated as every value that a reader refuses. Whether a SuperBoost is on never travels. A desktop does not install a `cmd` entry that arrived before the person has said so for that very version."
7. **The line about the vectors:** `vectors/entry-records.json` gets both kinds: ids that are too long, each member that is not allowed, a SuperBoost with `script.js`, sizes at the limit and one past it.
8. **For row 7:** "A `panel` entry never holds `open_at_start`. A row that has it is unsupported, and a desktop leaves it out of what it compares and sends."

The reference in JavaScript changes with them.

**Who stays unharmed:**

| Reader | What it does with the new rows |
| --- | --- |
| a phone, or a desktop from before 6.15 | keeps them, counts them, ignores them (`SPEC:409`) |
| a desktop with 6.15 and without these kinds | "not known": ignored, never written over, counted (`SPEC:420`) |
| the same, with a waiting command for such a row | takes it back, and the newer build plans it again (`SPEC:459-461`) |
| the same, after a stop in the middle of writing such a file | The notes name a kind it does not know. It should then leave entry sync alone until the newer build runs **(U)**: to test in 9.2 |

If both kinds are in the first release that has 6.15, the third and fourth case hardly exist.

## 3. Conflicts and deletes

All of `entry-sync.md` section 2 holds: here, record and base; two edits are asked; what is gone here is asked; no clock.

| | Commands | SuperBoosts |
| --- | --- | --- |
| New, from another computer | **Asked**: a third question, below | Written, off |
| Changed there, not here | **Asked**: "different on this computer and on your others" | Written, by the rule of 1.3 |
| Changed on both | Asked | Asked, for the whole folder |
| Deleted there, not changed here | Removed. The file is kept in `config-backups/` | The folder is moved to `config-backups/` |
| Gone here | Asked | Asked. `superboosts/` counts as one file, so there is one question for all of them |
| Here, but of a kind that never travels (a program, a script) | Nothing is taken, sent or asked. The entry is listed without a value, as in 1.3 | the same |

**The third question** is only for commands:

> **2 commands are on your other computers:**
> `user.github_search` "Search GitHub" · opens `https://github.com/search?q={query}` · answers to `gh` [Add]
> `user.standup` "Standup" · opens `https://linear.app/acme/standup`, then runs `split.create` [Add]
> [Add all]

- It never has a time limit, and no answer is a fine answer. There is no "never": a person who does not want a command anywhere removes it where it is.
- An answer is bound to the version and to the journal number, as every answer (`EntryAnswer`, `sync/entry_sync.h`) **(F)**. A command that changed meanwhile is asked again.
- In the planner this is small. The adapter marks a record as one that asks, and a step that would take it, and has no answer yet, becomes a question (`sync/entry_sync.cc:220-223`).
- Two computers that already have the same command are in step at once, without a click.

**What differs for a folder:**

- **Its version** is the hash of the value of 2.1: all files at once. A style changed on one computer and a zap on the other is a conflict. Crescent does not merge them. The question shows both, and the one that was not chosen stays in `config-backups/`.
- **"Changed since it was read"** goes by the bytes of all files as they are, not by the normal form. Else a switch that is flipped during the write would be lost.
- **Quiet for 10 seconds** counts from the newest change of any file of the folder.
- **A folder that turns into code**, because a script is added, is held from then on. Its record stays, and the other computers keep the version without the script.
- **A folder that is a link**, or lies under a link, is held.

**Order between files.** Commands are planned before menus in one pass. A menu entry that names a command which waits for its click stays held, and is taken in the pass after the click.

## 4. Writing on the receiving computer

### 4.1 `commands.jsonc`

It is one file, so `WriteEntryFile` and `SettleEntryFile` do all of it (`sync/entry_files.h:87`, `:99`) **(F)**: the copy, the intent, the exchange, the flushes. New is an adapter:

- List: every entry of the list with an id. An id that is there twice is held.
- Edit: `SetCommandEntry` and `RemoveCommandEntry` (`config/commands_edit.h:22`, `:30`) **(F)**. A new entry goes to the end. No other entry changes a byte.
- Takes: `JudgeCommands` for this one entry.
- The whole new text is then read again by the real reader. More than 200 entries, or a new warning anywhere, and nothing is written.

**What is lost:** comments inside an entry that is replaced. Comments above it stay. The old file is in `config-backups/`.

**At the click** the words are checked against this computer, as for a shared file (`AliasTaken`, `config/bundle_plan.cc:548`) **(F)**. If a search engine here, or something else, has the word already, the command is not added, and the card names the word. This is asked only at the click. A search engine that gets the word later is as with the person's own commands.

### 4.2 A SuperBoost's folder

What exists writes one file. Three writes into a folder are not one step: a stop between them leaves a new `boost.toml` with an old style. So the folder is exchanged as a whole.

1. Read the folder through one open handle: only the three names, no link, within the limits. Remember the bytes and which folder it is.
2. Make the new folder in memory. `enabled` is what 1.3 says. Read it with the real reader, bring it into the normal form, and compare that with the record's version.
3. Copy the old one to `config-backups/superboosts/<id>/` (`KeepConfigCopy`, `browser/config_sync_files.h:76`). It takes folders **(F)**. No copy, no write.
4. Write the new folder beside `superboosts/`, in the config folder itself, as `.crescent-tmp-<16 hex>`. Flush its files, then it, then the config folder.
5. Save the intent: the raw bytes' hash of the old folder and of the new one, which folders they are, the hidden name, the config folder, the entry's version.
6. Exchange the two folders in one step (`ExchangeWith`, `native/core/fs/fs.h:224`). A new one is renamed only if nothing has the name (`MoveEntryTo`, `:226`), and `superboosts/` is made first if it is not there. One that is deleted is moved to the hidden name.
7. Look at what came out. If it is not what was read in step 1, exchange back and plan again.
8. Move the old folder to `config-backups/replaced/superboosts/<id>/<time>/` (`MoveToConfigBackups`, `browser/config_sync_files.cc:335`). It moves by one rename, so it can take a folder. Only its clean-up of old copies looks for files alone (`:360`) **(F)**, and needs the other form.
9. Flush, then save the base and drop the intent, in one write.

**Not more than 200 folders.** Crescent reads the first 200 of `superboosts/` by name (`config/boost_files.h:55`) **(F)**. A new one that would be number 201 is not written, or it could push one of the person's own out. The card says so.

After a stop, the table of `entry-sync.md` 3.1 holds line by line, with "folder" for "file". As there, a folder that cannot be explained is moved to `config-backups/saves/`, and nothing is removed.

**Why the hidden folder is not in `superboosts/`:** the call of step 8 takes a name in the config folder itself. If `superboosts/` is on another volume the exchange fails, nothing is written, and Settings says so.

**What is left:**

- An editor that has `style.css` open and writes into the open file, not by a new file of that name, writes into the copy in `replaced/`. Nothing is lost, but the edit is not in place. The same limit as for files.
- A file that the person puts into the folder between the look of step 7 and the move of step 8 goes to `replaced/` too.
- `.DS_Store` goes with the old folder.

### 4.3 History and quarantine

- **History:** each file that was written is noted with the source `sync` (`NoteWrite`, `browser/config_history.h:148`) **(F)**. A folder is one change with up to three files. A person can undo it, and an undo is an edit: it goes to the other computers.
- **Quarantine:** nothing goes there from sync. What the receiver judges to be code is not taken: the row is not usable, and the card says "Your other computer's version holds code, so it is not taken."

## 5. What Settings shows and asks

**The same card and the same switch**, "Sync my customizations". It gets two lines: "Commands: 6 synced, 2 waiting for you" and "SuperBoosts: 3 synced, 1 stays here".

| Held because | Words |
| --- | --- |
| `run`, `provider`, a path | "Names a program on this computer." (exists) |
| a chain with a command of the person's own | "Runs another of your commands, so it stays on this computer." |
| the alias or the address could mislead | the sentence of the shared file |
| the folder has a script, or loads from the network | "Holds code, so it stays on this computer. You can share it as a file." |
| a file that is not known | "Holds a file that a SuperBoost does not have: `notes.txt`." |
| over one row | "Too large to sync: 5,310 of 4,096 bytes." |
| `superboosts/` has 200 folders already | "You have 200 SuperBoosts here, and Crescent reads no more." |
| the id is too long | "Its name is too long to sync." |
| secret or home path | "Line 4 looks like it holds an API key." The line and the kind, never the text |

- **The text is shown whole and exact**, as the shared file's dialog does: `ViewOfCommand` and `ViewOfBoost` give the facts, `ExactCodeText` marks what cannot be seen (`config/bundle_rules.cc:320`, `:450`; `config/code_item.h:215`) **(F)**. The question for a SuperBoost that differs shows both texts.
- **A new SuperBoost** is one line: "`news.example` arrived, and is off." Its switch is where it always is.
- **One that was switched off by an update** says so: "`news.example` is off: your other computer changed the pages it is for."
- `config-status.json` lists ids and reasons, no values, as today. A SuperBoost's id is often a site's name, and the file is local.
- **If a kind comes in a later release,** the switch may be on already, and more would leave the computer after an update. The card then says "SuperBoosts can sync too now" with a button, and sends none before it is pressed (question 5).

## 6. A bad computer of the same account, and secrets

It has the vault's keys. Section 5.3 of `entry-sync.md` says what it can do already. With this step it can also:

| It can | What limits it |
| --- | --- |
| offer a command with a false name, such as "Search GitHub" that opens another site | The whole address and the words are shown before **Add**. An address in other letters is refused |
| wait until a command was added, then change it | The change is asked, with both versions |
| offer a command that closes or clears things, with a harmless title | Each step is shown by its name before **Add**. It runs only when it is used |
| put SuperBoosts in the folder | They are off. Not more than 200 folders in all, so none of the person's own is pushed out |
| **change the style of a SuperBoost that is on**, or is switched on later | It cannot add a page, run a script or load from the network. But CSS can hide a warning or show a false text on that page |
| delete all of them | An unchanged one goes. The copies in `config-backups/` stay, the newest ten and those of 30 days |
| fill the 1 MiB | Then nothing new is sent. Pins and tabs go on |

It cannot run a program or a script, switch a SuperBoost or a mod on, write into a folder that has a script, or fill the quarantine.

The line in bold is the weakest point. The other way is to ask for each changed style. Then every zap on one computer is a question on the next, and people stop reading them. Question 3 asks the owner.

**Secrets.** Before anything is sent, every text goes through the check of the shared file: `FindSecret` and the path of the home folder (`PrivateText`, `config/bundle_make.cc:195`) **(F)**. A hit holds the item. There is no "send anyway". It is asked again right before the command goes out. The scanner misses some secrets. The vault is encrypted for the person's own devices, so a miss goes to their other computers, and whoever runs the Hub cannot read it. A secret that was sent once stays in the journal until the Hub compacts it.

## 7. The rows

Lines include tests and are guesses **(U)**. All need rows 1 to 5 of `entry-sync.md`. "First release" is v0.2.0.

| Row | What | Lines | Needs | First release? |
| --- | --- | --- | --- | --- |
| **9.1** | `SPEC` 6.15 for `cmd`, its vectors, the JavaScript reference, the kind in the core (`ParseEntryKey`, `EntryMayTravel`). Sentence 8 for panels, if row 7 has not brought it | 450 | the owner's word | **yes** |
| **9.2** | Core: the commands adapter, the judgement for one entry, the mark "ask" and the third question in the planner, the secret check, the long name | 900 | 9.1; row 6 (several files, the scanner in entry sync) | **yes** |
| **9.3** | Browser: the adapter in the host, the card's question with **Add**, the words that are taken, the line about a key, history. Manual page | 800 | 9.2 | **yes: the first useful step** |
| **9.4** | `SPEC` 6.15 for `boost`, vectors, reference, kind. Core: a folder to a value and back, the normal form, `enabled` on an update, every reason to hold | 800 | 9.1; row 7 (a file for each entry) | if there is time |
| **9.5** | Core: writing and settling a folder (4.2), with a stop after every step | 1,100 | 9.4 | if there is time |
| **9.6** | Browser: reading `superboosts/`, the quiet time of a folder, the clean-up of copies of folders, the card, history. Manual page | 900 | 9.5 | if there is time |

**What was built differently in 9.1 to 9.3:**

- There is no **Add all**, and no list on one line: each command has its own lines and its own two buttons, and at most five are shown at once.
- **Leave it out** was added beside **Add**, and **Leave it as it is** beside **Change**. It is kept in the notes for exactly these two versions, and writes nothing for the other computers. Without it a command that is wanted on one computer only would wait on the others for ever.
- A changed command is not the question "different here and there". That one is left for a command that was changed on both.
- A step that names one of the person's own commands has a reason of its own, and so have a foreign site, a word that can pass for an address, and the home folder. A long name does not block anything: the entry stays.
- An entry that never travels is listed with its value and its reason. The planner's rule for what is this computer's own (`OwnFor`) holds it.
- A press counts for one plan and is saved nowhere. When the switch, the account or the folder goes in between, it is dropped.
- The words are looked at when the card is drawn and again at the click, and not a third time at the write. They are compared as the command bar compares them, and a word that the command already answers to here, by its entry or by `menus.toml`, is its own whatever a search engine has.
- A press is used up by the plan it was given for, however that ends. If the file cannot be written, the question comes back with the reason, and only a new click installs. To add or change is said of one write of the row. To leave it is said of the two versions.
- **Use this computer's** offers a command to the others, where it waits for a click. For a command that may not leave, or is too large, there is **Leave it as it is** in its place, also when the others removed the command.
- **Show the next ones** leads past the first five.
- `"commands": null` counts as a file without a list: the first command that is added puts the list there.
- The live check is part of `tools/chromium-entry-sync-live-smoke.mjs`, not a file of its own.

**Known limits of 9.1 to 9.3, decided so:**

- A row can change in the moment between the plan and the write. The version that the person agreed to is then still written, and the next pass asks about the new one, or removes the command if it was removed elsewhere.
- An id that was misspelled in the file, such as `user.Docs` for `user.docs`, is asked about as gone. Nothing is removed on the other computers without that answer.

9.1 to 9.3 are about 2,150 lines, 9.4 to 9.6 about 2,800.

**Recommendation:** ship 9.1 to 9.3 in v0.2.0 if row 6 is in it. Without them a menu that names a command of the person's own stays held on the other computers. Ship 9.4 to 9.6 in a later 0.2 release, whole or not at all: 9.4 and 9.5 alone do nothing for a person. If row 6 is late, all of step 9 waits. The shared file moves a whole setup by hand today.

**Left out of v0.2:** SuperBoosts with a script, mods, keys, pages, page pins, the page schedule, chains of the person's own commands, items larger than a row, merging inside a SuperBoost, a list of what to sync item by item.

**Tests**, beside those of `entry-sync.md` 4.6 for each new adapter:

- 9.2: every "never" of 1.1, sent and arriving. A record is never written without an answer for that very version. A command that was good and becomes a program on the other computer. The 57th byte of an id. An older build with 6.15 keeps the rows, and its state hash is equal.
- 9.3: `tools/chromium-entry-sync-commands-live-smoke.mjs`: two data folders, one Hub. A command arrives, is not in the bar, is added, is in the bar. A word that a search engine has. A menu that names it is taken after the click.
- 9.4: the switch makes no traffic. An update keeps "on" only while the pages are the same. The shipped example with a style, and the skill's sample, go there and back byte for byte but for `enabled`. A record with `enabled = true`, with `script.js`, or with `url(https://…)` in the CSS is not taken.
- 9.5: a stop after each of the nine steps, and a save by an editor in each gap: no file of the person's is gone, and no SuperBoost is ever on that was off. A volume that cannot exchange.
- 9.6: a page with the SuperBoost on changes its style without a reload. Whether the page shows without any style for a moment in between.

## 8. Questions for the owner

Work can go on with the recommendation, except for question 1.

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | May `SPEC` 6.15 get the sentences of 2.4, for commands now, for SuperBoosts with 9.4, and sentence 8 for panels? | **Yes.** All rows wait for it. No new op, collection or reader version, and older builds and phones ignore the rows |
| 2 | Must every command that arrives be clicked once, also when it changed? | **Yes.** It decides who gets what is typed. Without the click 9.2 and 9.3 are perhaps 400 lines smaller **(U)** |
| 3 | May a changed style apply without a click to a SuperBoost that is on, while its pages stay the same? | **Yes.** Otherwise every zap is a question. If no: the update arrives and switches it off |
| 4 | Is it right to refuse a SuperBoost over 4096 bytes in v0.2, and not build parts? | **Yes.** Look at how often the reason shows up, then decide |
| 5 | If SuperBoosts come in a later release, may they sync at once for those who have the switch on? | **No.** One button in the card first. No second switch |
| 6 | May v0.2.0 ship without 9.4 to 9.6? | **Yes.** Commands complete the menus. SuperBoosts stand alone, and a shared file moves them |
| 7 | May scripts, mods, keys and pages stay out of v0.2? | **Yes.** Each has a way that works today, or needs something that is not built |

## 9. Not verified

- Nothing was built or run for this document, except the sizes in 2.2. They were computed with a small script that writes sorted, compact JSON, and not with the core's own writer.
- How long real stylesheets are. If most are over 3 KB, SuperBoost sync is a feature for zaps only, and parts should come first.
- That exchanging two folders works on every volume that exchanges two files, and that the watchers of `superboosts/` see it as one change. The look at `superboosts/` compares a stamp of its files (`browser/config_service.cc:3034`) **(F)**, so a swap should show.
- That nothing reads a hidden folder in the config folder itself while it is being written.
- What an editor, a git checkout or a sync tool does when a folder under it is exchanged.
- What an older build does with notes that name a new kind (2.4).
- How row 6 and row 7 shape "several files" and "a file for each entry". 9.2 and 9.4 build on that.
- The sizes in section 7.
