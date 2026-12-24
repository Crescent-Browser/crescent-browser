"""The command bar and Settings really use the plain functions the smokes test (v0.2 PR 3.7, menus.toml).

command_bar.cc and settings_view.cc cannot run without a browser, so what the bar does for the person's own menus is decided in crescent/menu_bar.h and
crescent/command_file_entries.h, which menus_file_smoke, command_bar_smoke and settings_actions_smoke run. That only helps if the real handlers call those functions.
This reads the two sources (comments removed, so a comment that names a call does not count) and checks, handler by handler, that the call is there: delete the call
from Return, Tab, Escape or Backspace, from the list a row of a group is filtered by, from a key bound to an entry, or from the row of Settings > Shortcuts, and this
fails. It does not run the handlers; the live pass in a browser does.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
CRESCENT = ROOT / "chromium" / "crescent"


def strip_comments(text):
    """The code with // and /* */ comments blanked out, string and character literals (and raw strings) kept."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "//":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if two == "/*":
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
            out.append(" ")
            continue
        raw = re.match(r'(?:u8|u|U|L)?R"([^()\\ ]{0,16})\(', text[i:i + 24]) if c in "uULR" else None
        if raw:
            close = ")" + raw.group(1) + '"'
            end = text.find(close, i + raw.end())
            end = n if end < 0 else end + len(close)
            out.append(text[i:end])
            i = end
            continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def match_close(text, start, open_char, close_char):
    """The index of the bracket that closes the one at `start`, skipping literals."""
    depth = 0
    i = start
    while i < len(text):
        c = text[i]
        if c in "\"'":
            j = i + 1
            while j < len(text) and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        if c == open_char:
            depth += 1
        elif c == close_char:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    raise ValueError("unbalanced " + open_char)


def body_of(code, name):
    """The text between the braces of the definition of `name` (its parameter list is followed by `{`), not a call of it."""
    for found in re.finditer(r"^[ \t]*[A-Za-z_][^\n;{}]*?\b" + re.escape(name) + r"\s*\(", code, re.M):
        paren = found.end() - 1
        try:
            end_paren = match_close(code, paren, "(", ")")
        except ValueError:
            continue
        after = code[end_paren + 1:end_paren + 200]
        brace = re.match(r"[\s\w]*?\{", after)  # const / override / noexcept, then the body
        if not brace:
            continue  # a declaration
        start = end_paren + 1 + brace.end() - 1
        return code[start + 1:match_close(code, start, "{", "}")]
    raise AssertionError("no definition of " + name)


def case_of(body, label):
    """The statements of one `case <label>:` of a switch body, up to the next case label that starts a new group of statements."""
    start = body.index("case " + label + ":")
    rest = body[start + len("case " + label + ":"):]
    end = re.search(r"\n\s*case [\w:]+:\n(?!\s*case )", rest)
    return rest[:end.start()] if end else rest


class WiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bar = strip_comments((CRESCENT / "command_bar.cc").read_text())
        cls.settings = strip_comments((CRESCENT / "settings_view.cc").read_text())
        cls.file_smoke = strip_comments((CRESCENT / "menus_file_smoke.cc").read_text())
        cls.bar_smoke = strip_comments((CRESCENT / "command_bar_smoke.cc").read_text())
        cls.actions_smoke = strip_comments((CRESCENT / "settings_actions_smoke.cc").read_text())

    def calls(self, name, *needles):
        body = body_of(self.bar, name)
        for needle in needles:
            self.assertIn(needle, body, f"CommandBar::{name} no longer calls {needle}")
        return body

    # ---- the helpers read the source the way the tests below need ----
    def test_the_reader_skips_comments_and_declarations(self):
        sample = strip_comments('// void A::Go() { Hidden(); }\nvoid A::Go();\nvoid A::Go() {\n  // Hidden();\n  Real(\"}\");\n  R"x(})x";\n}\n')
        body = body_of(sample, "A::Go")
        self.assertIn("Real(", body)
        self.assertNotIn("Hidden", body)
        self.assertEqual(body.count("{"), 0)

    def test_the_switch_reader_takes_a_case_with_fallthrough_labels(self):
        body = "switch (k) {\n    case A:\n    case B:\n      one();\n      return;\n    case C:\n      two();\n  }"
        self.assertIn("one()", case_of(body, "B"))
        self.assertNotIn("two()", case_of(body, "B"))

    # ---- Return, Tab, Escape, Backspace ----
    def test_return_runs_the_selected_row(self):
        keys = body_of(self.bar, "CommandBar::HandleKeyEvent")
        self.assertIn("RunRow(selected_)", case_of(keys, "ui::VKEY_RETURN"))

    def test_tab_on_a_group_runs_the_row_that_enters_it(self):
        keys = body_of(self.bar, "CommandBar::HandleKeyEvent")
        tab = case_of(keys, "ui::VKEY_TAB")
        self.assertRegex(tab, r"rows_\[selected_\]\.kind == RowKind::kScope\)\s*\{\s*RunRow\(selected_\);")

    def test_a_group_row_enters_its_group_and_the_empty_note_runs_nothing(self):
        run = body_of(self.bar, "CommandBar::RunRow")
        self.assertIn("EnterMenuGroup(row.menu_group", case_of(run, "RowKind::kScope"))
        self.assertRegex(run, r"row\.command == kMenuNoteAction\)\s*return;")

    def test_escape_leaves_and_backspace_goes_up_one_level(self):
        keys = body_of(self.bar, "CommandBar::HandleKeyEvent")
        self.assertRegex(case_of(keys, "ui::VKEY_ESCAPE"), r"scope_ != BarScope::kNone\)\s*\{\s*LeaveKeyword\(\s*false\);")
        self.assertRegex(case_of(keys, "ui::VKEY_BACK"), r"LeaveKeyword\(\s*true\);")
        leave_keyword = body_of(self.bar, "CommandBar::LeaveKeyword")
        self.assertRegex(leave_keyword, r"scope_ == BarScope::kMenu\)\s*\{\s*LeaveMenuGroup\(\s*!restore_keyword\);")
        leave_group = body_of(self.bar, "CommandBar::LeaveMenuGroup")
        self.assertRegex(leave_group, r"!all && menu_path_\.Up\(\)\)\s*\{\s*ShowMenuScope\(")
        self.assertIn("menu_path_.Leave()", leave_group)
        self.assertIn("ResetSelection()", leave_group)
        self.assertIn("EnterKeyword(*choice", leave_group, "leaving a group entered from @actions goes back to @actions")

    def test_every_change_of_scope_forgets_the_row_that_was_selected(self):
        reset = body_of(self.bar, "CommandBar::ResetSelection")
        self.assertIn("user_moved_ = false", reset)
        self.assertIn("selected_ = -1", reset)
        for name in ("CommandBar::EnterKeyword", "CommandBar::LeaveKeyword", "CommandBar::ShowMenuScope", "CommandBar::LeaveMenuGroup"):
            self.assertIn("ResetSelection()", body_of(self.bar, name), name + " keeps the previous list's selected row")

    def test_entering_a_group_keeps_where_the_bar_was(self):
        enter = body_of(self.bar, "CommandBar::EnterMenuGroup")
        self.assertIn("menu_path_.Enter(group, scope_ == BarScope::kMenu ? BarScope::kNone : scope_, keyword_)", enter)
        self.assertIn("ShowMenuScope(", enter)

    def test_a_renamed_open_group_is_drawn_again(self):
        changed = body_of(self.bar, "CommandBar::RefreshNow")
        self.assertIn("ShowMenuLabels()", changed)
        labels = body_of(self.bar, "CommandBar::ShowMenuLabels")
        for needle in ("menu_path_.Label(", "BarScopeLabel(BarScope::kMenu", "BarScopePlaceholder(BarScope::kMenu", "SetDescription("):
            self.assertIn(needle, labels)
        self.assertIn("ShowMenuLabels()", body_of(self.bar, "CommandBar::ShowMenuScope"))

    # A provider's alias may come from menus.toml: the query that waits for one that has gone is dropped before the list is made again (command_providers_smoke tests Ask).
    def test_a_change_of_the_menus_updates_the_providers_query(self):
        changed = body_of(self.bar, "CommandBar::RefreshNow")
        self.assertRegex(changed, r"UpdateKeywordHint\(\);\s*UpdateProviderQuery\(\);\s*BuildRows\(BarRefresh::kElsewhere\);")
        self.assertIn("provider_session_.Ask(", body_of(self.bar, "CommandBar::UpdateProviderQuery"))

    # ---- what a row of a group is filtered by ----
    def test_a_row_is_offered_by_the_rule_of_the_ordinary_lists(self):
        for name in ("CommandBar::ActionRows", "CommandBar::CommandOfferedHere"):
            self.assertIn("CatalogCommandOffered(", body_of(self.bar, name), name + " does not ask CatalogCommandOffered")
        self.assertIn("CommandOfferedHere(*target)", body_of(self.bar, "CommandBar::MenuFactsFor"))
        self.assertIn("ActionAvailable(command)", body_of(self.bar, "CommandBar::CommandOfferedHere"))

    def test_the_rows_of_a_group_come_from_the_plain_function(self):
        append = body_of(self.bar, "CommandBar::AppendMenuRows")
        self.assertIn("MenuGroupRows(menus, group, query, facts, groups_first)", append)
        self.assertRegex(append, r"groups_first = group\.empty\(\) && query\.empty\(\)")
        self.assertIn("AppendMenuRows(menu_path_.current(), query", body_of(self.bar, "CommandBar::MenuRows"))
        self.assertIn("kMenuEmptyNote", body_of(self.bar, "CommandBar::MenuRows"))
        self.assertGreaterEqual(body_of(self.bar, "CommandBar::ActionRows").count("AppendMenuRows("), 2)

    def test_typing_a_name_the_command_had_still_finds_it(self):
        action_rows = body_of(self.bar, "CommandBar::ActionRows")
        self.assertIn("MenuNodeScore(query, over, spec.name", action_rows)
        self.assertIn("registered->label", action_rows)
        self.assertIn("MenuNodeScore(query, over, item.label", action_rows)
        facts = body_of(self.bar, "CommandBar::MenuFactsFor")
        self.assertIn("other_names", facts)
        self.assertIn("needs_text", facts)

    # ---- entries ----
    def test_a_key_bound_to_an_entry_types_the_word_a_hidden_entry_is_found_by(self):
        run = body_of(self.bar, "RunCommandFileEntry")
        self.assertIn("PlanCommandKeyPress(*entry, MenuFileEntries::Get().OverrideOf(entry->id), ", run)
        self.assertRegex(run, r"case CommandKeyPress::Kind::kWaitInBar:\s*host->Open\(Mode::kNewTab, \{\}, press\.bar\.prefill")
        press = body_of(strip_comments((CRESCENT / "command_file_entries.h").read_text()), "PlanCommandKeyPress")
        self.assertIn("press.bar = PlanCommandEntryKey(entry, over, tab_page);", press)

    def test_an_alias_of_a_hidden_entry_still_wins_over_an_engines_keyword(self):
        self.assertIn("CommandEntriesHaveAlias(CommandFileEntries::Get().entries(), word, &MenuFileEntries::Get().resolved())", body_of(self.bar, "CommandBar::KeywordFor"))
        self.assertIn("&MenuFileEntries::Get().resolved(), bound,", body_of(self.bar, "CommandBar::AppendUserCommandRows"))

    # ---- Settings > Shortcuts ----
    def test_a_row_of_shortcuts_is_the_plain_functions_text(self):
        rows = body_of(self.settings, "RenderShortcutRows")
        self.assertIn("MenuShortcutRow(over, entry.label, text)", rows)
        self.assertRegex(rows, r"SetTrailingText\(\w+\.trailing\)")
        self.assertRegex(rows, r"(\w+)\.label, u\"Edit shortcut: \" \+ \1\.label")
        self.assertNotIn("kMenuHiddenMark", rows, "the hidden mark is added by MenuShortcutRow, which the smokes test, and not here")

    # ---- the smokes keep testing the plain functions, with commands of the real catalog ----
    def test_the_smokes_still_test_what_the_bar_calls(self):
        for needle in ("CatalogCommandOffered(", "MenuShortcutRow(", "PlanCommandEntryKey(", "MenuGroupRows(", "kSettingsShortcutCommands"):
            self.assertIn(needle, self.file_smoke, "menus_file_smoke no longer tests " + needle)
        self.assertRegex(self.file_smoke, r"MenuGroupRows\(menus, \"\", u\"\", world,\s*true\)", "menus_file_smoke no longer tests groups first")
        self.assertIn("MenuShortcutRow(", self.actions_smoke)
        self.assertIn("kSettingsShortcutCommands", self.actions_smoke)
        self.assertIn("path.Leave()", self.bar_smoke)

    def test_no_smoke_builds_a_menu_on_an_action_the_shortcuts_page_does_not_list(self):
        for name, source in (("menus_file_smoke", self.file_smoke), ("command_bar_smoke", self.bar_smoke), ("settings_actions_smoke", self.actions_smoke)):
            self.assertNotRegex(source, r"\[menu\.split\.add_left\]|command = \\\"split\.add_left\\\"", name + " uses split.add_left, which is not in the shortcut catalog")


class ChromiumStyleTest(unittest.TestCase):
    """What Chromium's style check refused in menu_bar.h (a raw pointer field, a class that holds a vector and has no out-of-line members), kept refused here, so a
    change is caught before a Chromium build is needed to see it."""

    HEADERS = ("menu_bar.h", "menu_file_entries.h", "command_file_entries.h")
    OUT_OF_LINE = ("MenuRowFacts", "MenuListedRow", "MenuGroupPath")

    def test_no_header_has_a_raw_pointer_field(self):
        for name in self.HEADERS:
            code = strip_comments((CRESCENT / name).read_text())
            # A member: indented, a pointer type, a name that ends in ; or = and no parenthesis on the line (a parameter or a call has one).
            fields = re.findall(r"^[ \t]+(?:const[ \t]+)?[\w:<>]+[ \t]*\*+[ \t]*\w+[ \t]*(?:=[^;(\n]*)?;", code, re.M)
            self.assertEqual(fields, [], name + " has a raw pointer field; use raw_ptr<T>")

    def test_the_classes_that_hold_a_vector_or_a_raw_ptr_have_out_of_line_members(self):
        header = strip_comments((CRESCENT / "menu_bar.h").read_text())
        source = strip_comments((CRESCENT / "menu_bar.cc").read_text())
        for name in self.OUT_OF_LINE:
            for declared in (rf"(?<![~\w]){name}\(\);", rf"\b{name}\(const {name}&\);", rf"\b{name}\({name}&&\) noexcept;", rf"\b{name}& operator=\(const {name}&\);",
                             rf"\b{name}& operator=\({name}&&\) noexcept;", rf"~{name}\(\);"):
                self.assertRegex(header, declared, name + " does not declare " + declared)
            for defined in (rf"{name}::{name}\(\) = default;", rf"{name}::{name}\(const {name}&\) = default;", rf"{name}::{name}\({name}&&\) noexcept = default;",
                            rf"{name}& {name}::operator=\(const {name}&\) = default;", rf"{name}& {name}::operator=\({name}&&\) noexcept = default;", rf"{name}::~{name}\(\) = default;"):
                self.assertRegex(source, defined, "menu_bar.cc does not define " + defined)

    def test_the_list_row_keeps_its_node_in_a_raw_ptr(self):
        header = strip_comments((CRESCENT / "menu_bar.h").read_text())
        self.assertIn('#include "base/memory/raw_ptr.h"', header)
        self.assertIn("raw_ptr<const config::MenuNode> node;", header)

    def test_the_build_and_the_provenance_list_menu_bar_cc(self):
        build = (CRESCENT / "BUILD.gn").read_text()
        target = build[build.index('source_set("menu_bar")'):]
        target = target[:target.index("\n}\n")]
        self.assertIn('sources = [ "menu_bar.cc" ]', target)
        self.assertIn('"menu_bar.cc"', (CRESCENT / "PROVENANCE.json").read_text())

    def test_nothing_in_the_headers_is_virtual_inline(self):
        for name in self.HEADERS:
            code = strip_comments((CRESCENT / name).read_text())
            self.assertNotRegex(code, r"\bvirtual\b[^;{]*\{", name + " has an inline virtual body")


if __name__ == "__main__":
    unittest.main()
