"""Tests of the converter (run: python3 -I -m unittest discover -s ios/Tools/blocklists/tests)."""
import json
import pathlib
import sys
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import convert  # noqa: E402


def rules_of(*lines):
    rules, stats = convert.convert(list(lines))
    return rules, stats


def body(rules):
    """The rules after the notice rule and the top-frame un-block rule (those two are in every list)."""
    return [r for r in rules if r is not convert.NOTICE_RULE and r is not convert.TOP_FRAME_UNBLOCK]


class NetworkRules(unittest.TestCase):
    def test_a_host_filter_matches_the_host_and_its_subdomains(self):
        rules, _ = rules_of("||ads.example.com^")
        self.assertEqual(body(rules), [{"trigger": {"url-filter": r"^[^:]+://+([^:/]+\.)?ads\.example\.com[:/]"}, "action": {"type": "block"}}])

    def test_third_party_and_types_and_domains(self):
        rules, _ = rules_of("||t.example^$third-party,script,domain=a.com|~b.com")
        trigger = body(rules)[0]["trigger"]
        self.assertEqual(trigger["load-type"], ["third-party"])
        self.assertEqual(trigger["resource-type"], ["script"])
        self.assertEqual(trigger["if-domain"], ["*a.com"], "WebKit takes one of if-domain and unless-domain: a filter that has both keeps where it applies")
        self.assertNotIn("unless-domain", trigger)
        rules, _ = rules_of("||t.example^$domain=a.com|~b.com")
        self.assertEqual(body(rules)[0]["trigger"]["if-domain"], ["*a.com"])
        rules, _ = rules_of("||t.example^$domain=~b.com")
        self.assertEqual(body(rules)[0]["trigger"]["unless-domain"], ["*b.com"])

    def test_xhr_websocket_and_other_are_raw(self):
        for option in ("xmlhttprequest", "websocket", "other"):
            rules, _ = rules_of(f"||t.example^${option}")
            self.assertEqual(body(rules)[0]["trigger"]["resource-type"], ["raw"], option)

    def test_a_filter_for_pings_alone_is_dropped_because_raw_would_block_ordinary_requests(self):
        # `/_blazor/*$ping` (EasyPrivacy) written as `raw` blocked a Blazor application's own connection, first-party fetch and XHR included
        rules, stats = rules_of("/_blazor/*$ping", "||t.example^$ping,third-party")
        self.assertEqual(body(rules), [])
        self.assertEqual(stats["drop:ping-only"], 2)

    def test_a_filter_for_pings_and_other_types_keeps_the_other_types(self):
        rules, stats = rules_of("||t.example^$ping,image")
        self.assertEqual(body(rules)[0]["trigger"]["resource-type"], ["image"])
        self.assertEqual(stats["note:ping-dropped"], 1)
        rules, _ = rules_of("||t.example^$~ping,image")
        self.assertEqual(body(rules)[0]["trigger"]["resource-type"], ["image"], "not-a-ping names nothing")

    def test_a_filter_for_a_child_frame_and_other_types_is_two_rules(self):
        rules, _ = rules_of("||events.example^$subdocument,xmlhttprequest")
        triggers = [r["trigger"] for r in body(rules)]
        self.assertEqual([t["resource-type"] for t in triggers], [["raw"], ["document"]])
        self.assertEqual(triggers[1]["load-context"], ["child-frame"])
        self.assertEqual(triggers[0]["url-filter"], triggers[1]["url-filter"])
        rules, _ = rules_of("@@||chart.example^$subdocument,xmlhttprequest")
        self.assertEqual([r["action"]["type"] for r in body(rules)], ["ignore-previous-rules"] * 2, "and so is an exception")

    def test_badfilter_disables_the_filter_it_names_whatever_the_order_of_the_options(self):
        # the first of several options: the comma after it used to stay, and the filter was not found (EasyPrivacy, Ekitan's analytics script)
        rules, stats = rules_of("||ek.example/*-analytics.js$badfilter,~third-party", "||ek.example/*-analytics.js$~third-party", "@@||ek.example/ticket-analytics.js$~third-party")
        self.assertEqual(stats["drop:badfiltered"], 1)
        self.assertEqual([r["action"]["type"] for r in body(rules)], ["ignore-previous-rules"])
        rules, stats = rules_of("||a.example^$image,script,badfilter", "||a.example^$script,image")
        self.assertEqual(body(rules), [])
        rules, _ = rules_of("||a.example^$image,badfilter", "||a.example^$script")
        self.assertEqual(len(body(rules)), 1, "another filter is not disabled")

    def test_a_filter_with_no_type_names_none_and_the_top_frame_is_taken_back(self):
        rules, _ = rules_of("/ads/banner.")
        self.assertNotIn("resource-type", body(rules)[0]["trigger"])
        self.assertIn(convert.TOP_FRAME_UNBLOCK, rules)
        self.assertLess(rules.index(body(rules)[0]), rules.index(convert.TOP_FRAME_UNBLOCK), "the un-block comes after the blocks it takes back")

    def test_a_negated_type_names_the_rest(self):
        rules, _ = rules_of("-cookie-consent-$~script")
        types = body(rules)[0]["trigger"]["resource-type"]
        self.assertNotIn("script", types)
        self.assertIn("image", types)
        self.assertNotIn("popup", types)

    def test_subdocument_is_a_document_in_a_child_frame(self):
        rules, _ = rules_of("||frames.example^$subdocument")
        trigger = body(rules)[0]["trigger"]
        self.assertEqual(trigger["resource-type"], ["document"])
        self.assertEqual(trigger["load-context"], ["child-frame"])

    def test_document_blocks_come_after_the_exceptions_and_the_top_frame_unblock(self):
        rules, _ = rules_of("||site.example^$document", "@@||cdn.example^", "||ad.example^")
        kinds = [(r["action"]["type"], r["trigger"].get("resource-type")) for r in rules]
        unblock = rules.index(convert.TOP_FRAME_UNBLOCK)
        document = next(i for i, r in enumerate(rules) if r["trigger"].get("load-context") == ["top-frame"] and r is not convert.TOP_FRAME_UNBLOCK)
        exception = next(i for i, r in enumerate(rules) if r["action"]["type"] == "ignore-previous-rules" and "cdn" in r["trigger"]["url-filter"])
        self.assertLess(unblock, exception)
        self.assertLess(exception, document)

    def test_exceptions_lift_blocks_that_come_before_them(self):
        rules, stats = rules_of("@@||cdn.example^", "||cdn.example^")
        types = [r["action"]["type"] for r in body(rules)]
        self.assertEqual(types, ["block", "ignore-previous-rules"], "blocks first, whatever the order in the source")
        self.assertEqual(stats["exception:network"], 1)

    def test_important_blocks_come_after_exceptions(self):
        rules, _ = rules_of("||ad.example^$important", "@@||ad.example^")
        types = [r["action"]["type"] for r in body(rules)]
        self.assertEqual(types, ["ignore-previous-rules", "block"])

    def test_what_webkit_cannot_do_is_dropped_and_counted(self):
        rules, stats = rules_of("||a.example^$popup", "||b.example^$redirect=noop.js", "||c.example^$removeparam=x", "||d.example^$csp=script-src 'none'",
                                r"/ad\d+/", "||e.example^$badfilter", "||ünicode.example^")
        self.assertEqual(body(rules), [], "none of them is left")
        self.assertEqual(stats["drop:option-popup"], 1)
        self.assertEqual(stats["drop:option-redirect"], 1)
        self.assertEqual(stats["drop:option-removeparam"], 1)
        self.assertEqual(stats["drop:option-csp"], 1)
        self.assertEqual(stats["drop:regex-unsupported"], 1)
        self.assertEqual(stats["drop:non-ascii"], 1)

    def test_a_filter_with_only_types_is_never_written_because_raw_would_block_every_fetch(self):
        rules, stats = rules_of("$third-party,ping", "$websocket,domain=site.example", "$third-party,xmlhttprequest", "$third-party", "$script,third-party,domain=site.example")
        self.assertEqual(stats["drop:too-broad"] + stats["drop:ping-only"], 4, "(a filter for pings alone is dropped before that: raw cannot say a ping)")
        broad = [r for r in body(rules) if r["trigger"]["url-filter"] == ".*" and r["action"]["type"] == "block"]
        self.assertEqual(len(broad), 1, "a `.*` rule that names a script type and a site is exact, so it stays")
        self.assertEqual(broad[0]["trigger"]["resource-type"], ["script"])

    def test_no_bundled_block_rule_blocks_every_request_of_a_kind(self):
        """Every real list: no block rule matches any address and every request of a type everywhere (the live check found `$third-party,ping` doing exactly that)."""
        resources = HERE.parent.parent.parent / "CrescentMobile" / "Resources" / "ContentBlocking"
        for name in ("ads", "trackers", "cookie-banners"):
            for rule in json.loads((resources / f"{name}.json").read_text()):
                trigger = rule["trigger"]
                if rule["action"]["type"] == "block" and trigger["url-filter"] == ".*":
                    self.assertNotIn("raw", trigger.get("resource-type", ["raw"]), f"{name}: {trigger}")
                    self.assertTrue("if-domain" in trigger or "resource-type" in trigger, f"{name}: {trigger}")

    def test_a_document_exception_becomes_an_ignore_for_that_top_url(self):
        rules, stats = rules_of("@@||site.example^$document", "||ad.example^")
        page = [r for r in rules if "if-top-url" in r["trigger"]]
        self.assertEqual(len(page), 1)
        self.assertEqual(page[0]["action"]["type"], "ignore-previous-rules")
        self.assertEqual(stats["exception:page"], 1)
        self.assertIs(rules[-1], page[0], "after the hides, so it also lifts them")

    def test_a_generichide_exception_never_lifts_the_blocks(self):
        """A review found `@@...$generichide` written as a page-wide ignore-previous-rules, which switched the whole ad list off on YouTube and a hundred more sites."""
        rules, stats = rules_of("@@||video.example^$generichide", "@@||shop.example^$ghide", "||ad.example^", "##.banner", "other.example##.x")
        self.assertEqual(stats["exception:generichide"], 2)
        self.assertEqual([r for r in rules if r["action"]["type"] == "ignore-previous-rules" and "if-top-url" in r["trigger"]], [], "no page-wide ignore")
        generic = next(r for r in rules if r["action"]["type"] == "css-display-none" and r["action"]["selector"] == ".banner")
        self.assertEqual(len(generic["trigger"]["unless-top-url"]), 2, "the generic hides are off on those pages")
        specific = next(r for r in rules if r["action"]["type"] == "css-display-none" and r["action"]["selector"] == ".x")
        self.assertNotIn("unless-top-url", specific["trigger"], "a site's own hides still apply")

    def test_a_generichide_exception_for_named_sites_turns_the_generic_hiding_off_on_them(self):
        """`@@$generichide,domain=a.com|b.org` (EasyList names Android Police, How-To Geek, XDA and more this way) used to be dropped whole."""
        rules, stats = rules_of("@@$generichide,domain=androidpolice.com|howtogeek.com", "##.banner")
        self.assertEqual(stats["exception:generichide"], 1)
        generic = next(r for r in rules if r["action"]["type"] == "css-display-none" and r["action"]["selector"] == ".banner")
        patterns = generic["trigger"]["unless-top-url"]
        self.assertEqual(len(patterns), 2)
        self.assertTrue(all(p.startswith(convert.HOST_START) and p.endswith("[:/]") for p in patterns))
        self.assertIn(r"androidpolice\.com", patterns[0])
        self.assertEqual([r for r in rules if r["action"]["type"] == "ignore-previous-rules" and "if-top-url" in r["trigger"]], [], "and it lifts no block")
        _, stats = rules_of("@@||x.example^$generichide,domain=a.com", "@@$generichide,domain=~a.com")
        self.assertEqual(stats["drop:page-exception-with-other-options"], 2, "a pattern as well as a domain, or a domain left out, is still not said")

    def test_elemhide_and_specifichide_exceptions_are_dropped_not_widened(self):
        rules, stats = rules_of("@@||a.example^$elemhide", "@@||b.example^$specifichide", "||ad.example^")
        self.assertEqual(stats["drop:elemhide-exception"], 2)
        self.assertEqual([r for r in rules if "if-top-url" in r["trigger"]], [])

    def test_a_selector_with_a_hide_exception_keeps_unless_domain_and_never_both_conditions(self):
        rules, _ = rules_of("##.banner", "##.other", "site.example#@#.banner", "@@||video.example^$generichide")
        for rule in rules:
            keys = set(rule["trigger"]) & {"if-domain", "unless-domain", "if-top-url", "unless-top-url"}
            self.assertLessEqual(len(keys), 1, f"WebKit takes one of the four conditions: {rule['trigger']}")
        excepted = next(r for r in rules if r["action"]["type"] == "css-display-none" and r["action"]["selector"] == ".banner")
        self.assertEqual(excepted["trigger"]["unless-domain"], ["*site.example"])
        plain = next(r for r in rules if r["action"]["type"] == "css-display-none" and r["action"]["selector"] == ".other")
        self.assertEqual(len(plain["trigger"]["unless-top-url"]), 1)

    def test_own_exceptions_never_repeat_the_top_frame_unblock_over_the_document_blocks(self):
        """A review found the empty exceptions file adding TOP_FRAME_UNBLOCK again at the end of every list, after the `$document` blocks, which cancelled them."""
        for own in ([], ["! none"], ["@@||ours.example^"]):
            rules, _ = convert.convert(["||scam.example^$document", "||ad.example^"], own)
            unblock = [i for i, r in enumerate(rules) if r == convert.TOP_FRAME_UNBLOCK]
            self.assertEqual(len(unblock), 1, f"{own}: once")
            document = next(i for i, r in enumerate(rules) if r["action"]["type"] == "block" and r["trigger"].get("load-context") == ["top-frame"])
            self.assertGreater(document, unblock[0], f"{own}: the `$document` block is after the un-block, so nothing cancels it")

class ElementHiding(unittest.TestCase):
    def test_generic_selectors_are_grouped_and_specific_ones_name_their_domains(self):
        rules, stats = rules_of("##.banner", "##.cookie", "site.example##.popup", "other.example,third.example##.x")
        hides = [r for r in body(rules) if r["action"]["type"] == "css-display-none"]
        generic = next(r for r in hides if r["trigger"] == {"url-filter": ".*"})
        self.assertEqual(generic["action"]["selector"], ".banner, .cookie")
        specific = {tuple(r["trigger"].get("if-domain", [])): r["action"]["selector"] for r in hides if "if-domain" in r["trigger"]}
        self.assertEqual(specific[("*site.example",)], ".popup")
        self.assertEqual(specific[("*other.example", "*third.example")], ".x")
        self.assertEqual(stats["hide-generic"], 2)

    def test_a_hide_exception_keeps_the_selector_off_those_domains(self):
        rules, _ = rules_of("##.banner", "##.other", "site.example#@#.banner")
        hides = [r for r in body(rules) if r["action"]["type"] == "css-display-none"]
        excepted = next(r for r in hides if "unless-domain" in r["trigger"])
        self.assertEqual(excepted["trigger"]["unless-domain"], ["*site.example"])
        self.assertEqual(excepted["action"]["selector"], ".banner")
        plain = next(r for r in hides if r["trigger"] == {"url-filter": ".*"})
        self.assertEqual(plain["action"]["selector"], ".other")

    def test_procedural_and_unsafe_selectors_are_dropped(self):
        _, stats = rules_of("##div:has-text(Ads)", "##.a:-abp-contains(x)", "##:is(.a, .b)", "#?#div:has(.x)", "##+js(abort-on-property-read, x)", "###é")
        self.assertEqual(stats["drop:procedural-or-unsafe-selector"], 5)
        self.assertEqual(stats["drop:scriptlet"], 1)

    def test_selectors_are_grouped_250_to_a_rule(self):
        lines = [f"##.s{i}" for i in range(600)]
        rules, _ = rules_of(*lines)
        hides = [r for r in body(rules) if r["action"]["type"] == "css-display-none"]
        self.assertEqual([len(r["action"]["selector"].split(", ")) for r in hides], [250, 250, 100])


class Output(unittest.TestCase):
    def test_the_first_rule_is_the_inert_notice_and_the_output_is_deterministic(self):
        lines = ["||a.example^", "||b.example^$third-party", "##.x", "site.example##.y"]
        first, _ = convert.convert(lines)
        second, _ = convert.convert(list(lines))
        self.assertEqual(first[0], convert.NOTICE_RULE)
        self.assertEqual(convert.dump(first), convert.dump(second))
        json.loads(convert.dump(first))

    def test_our_own_exceptions_are_last(self):
        rules, _ = convert.convert(["||a.example^", "##.x"], ["@@||ours.example^"])
        self.assertIn("ours", rules[-1]["trigger"]["url-filter"])
        self.assertEqual(rules[-1]["action"]["type"], "ignore-previous-rules")
        self.assertEqual(sum(1 for r in rules if r == convert.TOP_FRAME_UNBLOCK), 1)

    def test_the_bundled_lists_are_what_the_sources_convert_to(self):
        """The committed JSON is the converter's output for the committed sources (a refresh that was not committed, or a hand edit, fails here)."""
        resources = HERE.parent.parent.parent / "CrescentMobile" / "Resources" / "ContentBlocking"
        own = (HERE.parent / "crescent-exceptions.txt").read_text().splitlines()
        for name in ("ads", "trackers", "cookie-banners"):
            source = (HERE.parent / "sources" / f"{name}.txt").read_text(encoding="utf-8").splitlines()
            rules, _ = convert.convert(source, own)
            self.assertEqual(convert.dump(rules), (resources / f"{name}.json").read_bytes(), name)
            self.assertLessEqual(len(rules), convert.MAX_RULES, name)


if __name__ == "__main__":
    unittest.main()
