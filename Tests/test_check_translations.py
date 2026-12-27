"""Exercise the source checker without building Moonwake or modifying a catalogue."""

from pathlib import Path
from runpy import run_path
import unittest

CHECKER = Path(__file__).resolve().parents[1] / "scripts" / "check-translations.py"
check_calls = run_path(str(CHECKER))["check_calls"]


class FormatCalls(unittest.TestCase):
    def problems(self, source):
        return list(check_calls(source, {
            "player.activeEffects": "{active} active / {total} total",
            "player.track": "{count} track",
            "player.tracks": "{count} tracks",
            "player.title": "Player",
        }))

    def test_empty_literal_list(self):
        for arguments in ("{}", "{ \n }", "{ /* intentionally empty */ }"):
            with self.subTest(arguments=arguments):
                self.assertEqual(self.problems('I18n::format ("player.activeEffects", ' + arguments + ')'),
                                 ["player.activeEffects expects ['active', 'total'], received []"])
        self.assertEqual(self.problems('I18n::format ("player.title", {})'), [])

    def test_literal_names_must_match_exactly(self):
        for arguments in ('{{"active", a}}', '{{"active", a}, {"active", b}}',
                          '{{"active", a}, {"total", b}, {"other", c}}'):
            with self.subTest(arguments=arguments):
                self.assertEqual(len(self.problems('I18n::format ("player.activeEffects", ' + arguments + ')')), 1)

    def test_nested_values_do_not_supply_outer_names(self):
        source = '''I18n::format ("player.activeEffects", {
            {"total", I18n::format ("player.track", {{"count", n}})},
            {"active", render ({"text", "}"}, '}')}, // ignored }
        })'''
        self.assertEqual(self.problems(source), [])
        self.assertEqual(self.problems(source.replace('{{"count", n}}', '{}')),
                         ["player.track expects ['count'], received []"])

    def test_literal_alternatives(self):
        source = 'I18n::format (n == 1 ? "player.track" : "player.tracks", {})'
        self.assertEqual(self.problems(source), ["player.track expects ['count'], received []",
                                                 "player.tracks expects ['count'], received []"])

    def test_missing_keys_are_reported_once(self):
        self.assertEqual(self.problems('I18n::format ("player.missing", {})'),
                         ["uses missing translation player.missing"])
        self.assertEqual(self.problems('I18n::format (flag ? "player.title" : "player.missing", {})'),
                         ["uses missing format player.missing"])

    def test_dynamic_keys_or_names_are_not_partial_literal_lists(self):
        for source in ('I18n::format ("player.activeEffects", arguments)',
                       'I18n::format ("player.activeEffects", {pair})',
                       'I18n::format ("player.activeEffects", {{"active", a}, {key, b}})',
                       'I18n::format ("player.activeEffects", {{"active", a}, pair})',
                       'I18n::format ("player." + suffix, {})',
                       'I18n::format (makeKey ("player.track"), {})'):
            with self.subTest(source=source):
                self.assertEqual(self.problems(source), [])


if __name__ == "__main__":
    unittest.main()
