// Copyright 2026 Crescent Authors. MIT License.
// Every verb of the control channel (docs/plans/v0.2/cli-and-agents.md, sections 3 and 4.1). THIS IS THE ONE LIST: the tool and the browser read the same rows. It is
// included more than once, so it has no include guard. Most verbs have no handler yet; the table holds them all.
//
//   CRESCENT_VERB(name, words, kind, capability, command_id, ops, summary, arguments)
//
//   name        the dotted name on the wire. PERMANENT once released: verbs.lock keeps it, with the words. Never rename or reuse one.
//   words       what is typed after `crescent`
//   kind        kRead or kWrite
//   capability  what the caller must hold (capabilities.h). For page.read and page.act the site of the tab completes it; `commands run` needs commands.all
//               instead of commands.safe for an id of class "ask" (command_classes.h). `close --tabs` closes only tabs the session opened, so `close` needs
//               open. `tab close` and `pin` can reach a tab the person had open, so their rows hold the strict value (see there). In a throwaway session every page verb
//               needs only page.isolated.
//   command_id  the command of command_ids.lock the verb matches, or ""
//   ops         the command layer's ops the verb stands for (native/core/command/policy.h), separated by spaces, or "": what the executors will apply
//   summary     one sentence, no full stop
//   arguments   Args(...) of Need(key, type) and May(key, type); any other key in a request is bad_args

// ---- The browser and the channel ----
CRESCENT_VERB("status", "status", kRead, "status", "", "", "Say what browser is running", Args())
CRESCENT_VERB("instances", "instances", kRead, "status", "", "", "List the running browsers", Args())
CRESCENT_VERB("log", "log", kRead, "status", "", "", "Show what scripts have done", Args())
CRESCENT_VERB("config.reload", "config reload", kWrite, "config.reload", "", "", "Read the config folder again now", Args())
// A mode is the person's own file. `mode.off` is a command of class safe, so turning one on or off needs what such a command needs.
CRESCENT_VERB("mode.list", "mode list", kRead, "status", "", "", "List the modes, and say which one is on", Args())
CRESCENT_VERB("mode.set", "mode set", kWrite, "commands.safe", "", "", "Turn a mode on in place of the one that is on, or none with the word off", Args(Need("mode", kString)))
CRESCENT_VERB("theme.check", "theme check", kRead, "status", "", "", "Say what the theme templates would write, and write nothing", Args(May("template", kString)))
CRESCENT_VERB("theme.render", "theme render", kWrite, "config.reload", "", "", "Render the theme templates now, to themed/out/ and to the files local/themed.toml names",
              Args(May("template", kString)))
// A read, like `theme check`: it changes nothing and writes only the usual line in the script log, and the pictures hold only the theme's colours and fixed words. The caller writes the files.
CRESCENT_VERB("theme.look", "theme look", kRead, "status", "", "", "Draw a theme that need not be in use, and check its contrast", Args(Need("theme", kString)))
CRESCENT_VERB("mods.list", "mods list", kRead, "status", "", "", "Say which mods are on in the Profile", Args())
// Code from elsewhere goes to quarantine and nowhere else: a person reviews it in Crescent's own window, and no verb approves it or turns it on.
CRESCENT_VERB("mods.add", "mods add", kWrite, "mods.add", "", "", "Put a mod from a folder or a git address where a person reviews it", Args(Need("source", kString)))
CRESCENT_VERB("mods.update", "mods update", kWrite, "mods.add", "", "", "Fetch a mod again from where it came from, for a person to review", Args(Need("id", kString)))
CRESCENT_VERB("commands.list", "commands list", kRead, "status", "", "", "List every command of Crescent's own with its run class", Args())
CRESCENT_VERB("commands.run", "commands run", kWrite, "commands.safe", "", "", "Run a command by its id", Args(Need("id", kString), May("window", kString)))

// ---- Crescent's own things ----
CRESCENT_VERB("tabs.list", "tabs list", kRead, "structure.read", "", "", "List the tabs of a Profile",
              Args(May("space", kString), May("today", kBool), May("pinned", kBool), May("older-than", kString), May("urls", kBool)))
CRESCENT_VERB("tabs.open", "tabs open", kWrite, "open", "tab.new", "node.create", "Open an address in a new Today tab",
              Args(Need("url", kString), May("space", kString), May("background", kBool), May("window", kString)))
CRESCENT_VERB("tabs.close", "tabs close", kWrite, "tabs.close", "tab.archive", "node.move", "Close tabs as Cmd+W does", Args(Need("ids", kStringList)))
CRESCENT_VERB("tabs.archive", "tabs archive", kWrite, "tabs.close", "tab.archive", "node.move", "Archive Today tabs", Args(Need("ids", kStringList)))
CRESCENT_VERB("tabs.move", "tabs move", kWrite, "organize", "", "node.move", "Move tabs to a Space or folder",
              Args(Need("ids", kStringList), Need("space", kString), May("folder", kString), May("pin", kBool)))
CRESCENT_VERB("tabs.mute", "tabs mute", kWrite, "organize", "", "", "Mute or unmute tabs", Args(Need("ids", kStringList), May("off", kBool)))
CRESCENT_VERB("spaces.list", "spaces list", kRead, "structure.read", "", "", "List the Spaces", Args())
CRESCENT_VERB("spaces.new", "spaces new", kWrite, "spaces.write", "space.create", "node.create", "Create a Space", Args(Need("name", kString), May("switch", kBool)))
CRESCENT_VERB("spaces.switch", "spaces switch", kWrite, "spaces.write", "", "", "Show a Space in a window", Args(Need("space", kString), May("window", kString)))
CRESCENT_VERB("pins.list", "pins list", kRead, "structure.read", "", "", "List pins and Favorites", Args(May("space", kString), May("folder", kString), May("urls", kBool)))
CRESCENT_VERB("pins.add", "pins add", kWrite, "pins.add", "", "node.create", "Add a pin that is not loaded",
              Args(Need("url", kString), May("space", kString), May("folder", kString), May("name", kString), May("favorite", kBool)))
// The strict value: pinning a tab the person had open moves it into the pins (and a folder), which nothing can undo yet, so it asks like `tabs move`. The
// session code lowers it to pins.add only for a tab the session itself opened (CapabilityToPinTab, verbs.h).
CRESCENT_VERB("pin", "pin", kWrite, "organize", "tab.toggle_pin", "node.move", "Pin an open tab", Args(May("tab", kString), May("folder", kString)))
CRESCENT_VERB("pins.move", "pins move", kWrite, "organize", "", "node.move", "Move a pin", Args(Need("id", kString), May("space", kString), May("folder", kString)))
CRESCENT_VERB("folders.list", "folders list", kRead, "structure.read", "", "", "List the folders", Args(May("space", kString)))
CRESCENT_VERB("folders.new", "folders new", kWrite, "pins.add", "", "node.create", "Create a folder", Args(Need("name", kString), May("space", kString), May("parent", kString)))
CRESCENT_VERB("folders.move", "folders move", kWrite, "organize", "", "node.move", "Move a folder into another", Args(Need("folder", kString), Need("parent", kString)))

// ---- Recording (record.h) ----
// Starting one is asked for; in a throwaway session it needs only page.isolated. The rest is for a recording that a script was allowed to start, and no other.
CRESCENT_VERB("record.start", "record start", kWrite, "page.record", "", "", "Film the pages a script works in, or the window", Args(May("window", kBool), May("sound", kBool), May("longest", kInt)))
CRESCENT_VERB("record.pause", "record pause", kWrite, "record.control", "", "", "Leave out what comes until it resumes", Args())
CRESCENT_VERB("record.resume", "record resume", kWrite, "record.control", "", "", "Go on filming", Args())
CRESCENT_VERB("record.mark", "record mark", kWrite, "record.control", "", "", "Name this moment, as a caption of the video", Args(Need("name", kString)))
CRESCENT_VERB("record.stop", "record stop", kWrite, "record.control", "", "", "End the recording and make its video",
              Args(May("raw", kBool), May("background", kString), May("margin", kString), May("title", kString), May("no-bar", kBool), May("no-zoom", kBool), May("no-captions", kBool)))
CRESCENT_VERB("record.cancel", "record cancel", kWrite, "record.control", "", "", "End the recording and delete it", Args())
CRESCENT_VERB("record.restart", "record restart", kWrite, "record.control", "", "", "End the recording that runs and start another like it", Args())
CRESCENT_VERB("record.status", "record status", kRead, "record.control", "", "", "Say what is being recorded", Args())
CRESCENT_VERB("record.list", "record list", kRead, "record.control", "", "", "List the recordings scripts made in the last seven days", Args())
CRESCENT_VERB("record.finish", "record finish", kWrite, "record.control", "", "", "Make the video of a recording again, in another look",
              Args(May("id", kString), May("background", kString), May("margin", kString), May("title", kString), May("no-bar", kBool), May("no-zoom", kBool), May("no-captions", kBool)))

// ---- Pages, in agent-browser's words ----
CRESCENT_VERB("open", "open", kWrite, "open", "", "node.create", "Show an address in the session's tab", Args(Need("url", kString), May("focus", kBool), May("isolated", kBool)))
CRESCENT_VERB("back", "back", kWrite, "page.act", "page.back", "", "Go back", Args())
CRESCENT_VERB("forward", "forward", kWrite, "page.act", "page.forward", "", "Go forward", Args())
CRESCENT_VERB("reload", "reload", kWrite, "page.act", "page.reload", "", "Reload the page", Args())
CRESCENT_VERB("close", "close", kWrite, "open", "", "node.move", "End the session, closing the tabs it opened when asked", Args(May("tabs", kBool)))
CRESCENT_VERB("snapshot", "snapshot", kRead, "page.read", "", "", "Show the page as a tree with references", Args(May("interactive", kBool)))
CRESCENT_VERB("click", "click", kWrite, "page.act", "", "", "Click an element", Args(Need("selector", kString)))
CRESCENT_VERB("dblclick", "dblclick", kWrite, "page.act", "", "", "Double-click an element", Args(Need("selector", kString)))
CRESCENT_VERB("fill", "fill", kWrite, "page.act", "", "", "Clear a field and write in it", Args(Need("selector", kString), Need("text", kString)))
CRESCENT_VERB("type", "type", kWrite, "page.act", "", "", "Type into a field", Args(Need("selector", kString), Need("text", kString)))
CRESCENT_VERB("press", "press", kWrite, "page.act", "", "", "Press a key", Args(Need("key", kString)))
CRESCENT_VERB("hover", "hover", kWrite, "page.act", "", "", "Move the pointer over an element", Args(Need("selector", kString)))
CRESCENT_VERB("focus", "focus", kWrite, "page.act", "", "", "Focus an element", Args(Need("selector", kString)))
CRESCENT_VERB("select", "select", kWrite, "page.act", "", "", "Choose a value of a list", Args(Need("selector", kString), Need("value", kString)))
CRESCENT_VERB("check", "check", kWrite, "page.act", "", "", "Tick a box", Args(Need("selector", kString)))
CRESCENT_VERB("uncheck", "uncheck", kWrite, "page.act", "", "", "Untick a box", Args(Need("selector", kString)))
CRESCENT_VERB("scroll", "scroll", kWrite, "page.act", "", "", "Scroll the page", Args(Need("direction", kString), May("px", kInt)))
CRESCENT_VERB("scrollintoview", "scrollintoview", kWrite, "page.act", "", "", "Scroll an element into view", Args(Need("selector", kString)))
CRESCENT_VERB("wait", "wait", kRead, "page.read", "", "", "Wait for an element, a time or a load",
              Args(May("selector", kString), May("ms", kInt), May("text", kString), May("url", kString), May("load", kString), May("timeout", kInt)))
CRESCENT_VERB("get.text", "get text", kRead, "page.read", "", "", "Read an element's text", Args(Need("selector", kString)))
CRESCENT_VERB("get.html", "get html", kRead, "page.read", "", "", "Not in this version: answers unsupported", Args(May("selector", kString)))
CRESCENT_VERB("get.value", "get value", kRead, "page.read", "", "", "Read a field's value", Args(Need("selector", kString)))
CRESCENT_VERB("get.attr", "get attr", kRead, "page.read", "", "", "Read an element's attribute", Args(Need("selector", kString), Need("name", kString)))
CRESCENT_VERB("get.title", "get title", kRead, "page.read", "", "", "Read the page's title", Args())
CRESCENT_VERB("get.url", "get url", kRead, "page.read", "", "", "Read the page's address", Args())
CRESCENT_VERB("get.count", "get count", kRead, "page.read", "", "", "Count the elements that match", Args(Need("selector", kString)))
CRESCENT_VERB("get.box", "get box", kRead, "page.read", "", "", "Read where an element is", Args(Need("selector", kString)))
CRESCENT_VERB("is.visible", "is visible", kRead, "page.read", "", "", "Say whether an element is visible", Args(Need("selector", kString)))
CRESCENT_VERB("is.enabled", "is enabled", kRead, "page.read", "", "", "Say whether an element is enabled", Args(Need("selector", kString)))
CRESCENT_VERB("is.checked", "is checked", kRead, "page.read", "", "", "Say whether a box is ticked", Args(Need("selector", kString)))
CRESCENT_VERB("find.role", "find role", kWrite, "page.act", "", "", "Find by role and act",
              Args(Need("query", kString), Need("action", kString), May("value", kString), May("name", kString), May("exact", kBool)))
CRESCENT_VERB("find.text", "find text", kWrite, "page.act", "", "", "Find by text and act", Args(Need("query", kString), Need("action", kString), May("value", kString), May("exact", kBool)))
CRESCENT_VERB("find.label", "find label", kWrite, "page.act", "", "", "Find by label and act", Args(Need("query", kString), Need("action", kString), May("value", kString), May("exact", kBool)))
CRESCENT_VERB("find.placeholder", "find placeholder", kWrite, "page.act", "", "", "Find by placeholder and act",
              Args(Need("query", kString), Need("action", kString), May("value", kString), May("exact", kBool)))
CRESCENT_VERB("find.testid", "find testid", kWrite, "page.act", "", "", "Find by test id and act", Args(Need("query", kString), Need("action", kString), May("value", kString)))
CRESCENT_VERB("screenshot", "screenshot", kRead, "page.read", "", "", "Take a picture of the page", Args(May("full", kBool)))
CRESCENT_VERB("tab.list", "tab", kRead, "open", "", "", "List the session's tabs", Args())
CRESCENT_VERB("tab.new", "tab new", kWrite, "open", "", "node.create", "Open a tab of the session", Args(May("url", kString), May("label", kString), May("focus", kBool), May("isolated", kBool)))
CRESCENT_VERB("tab.select", "tab", kWrite, "open", "", "", "Make a session tab the active one", Args(Need("tab", kString)))
// The strict value, so that a dispatcher that checks the row's capability asks before closing anything the person had open. The session code lowers it to open
// only for a tab the session itself opened (CapabilityToCloseSessionTab, verbs.h).
CRESCENT_VERB("tab.close", "tab close", kWrite, "tabs.close", "", "node.move", "Close a tab of the session; one the person had open needs tabs.close", Args(May("tab", kString)))
// Asked for each tab, whatever else is granted: the person hands a tab over.
CRESCENT_VERB("tab.adopt", "tab adopt", kWrite, "tabs.adopt", "", "", "Ask to use a tab the person has open", Args(Need("tab", kString)))
CRESCENT_VERB("eval", "eval", kWrite, "page.isolated", "", "", "Run a script in a throwaway session", Args(Need("script", kString)))
