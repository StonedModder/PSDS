"""Compatibility reporting (wiki/41-Compatibility.md U01-U05).

Checks the exact wiki wording, per-setup separation with never a combined
score, per-key result separation, the feature matrix and untested statement,
and the play-report/moderation flow (consent, preview, redaction, moderation).
"""
import unittest

from tools.compat_report import (COLUMNS, FEATURES, LABELS, REQUIREMENTS, SETUPS,
                                 CompatError, build_play_report, has_private_data,
                                 link_regression, moderate_report, preview_play_report,
                                 redact_play_report, render_report, send_play_report,
                                 validate_record, validate_records)

WIKI_LABEL_TABLE = {
    'Untested': 'No matching observation.',
    'Build failed': 'Valid inputs did not produce a checked artifact.',
    'Failed to start': 'A checked title failed to reach its first interactive screen.',
    'Boots': 'Reached an interactive screen. Gameplay not established.',
    'Limited': 'Name the exercised scene and the specific limitation.',
    'Playable': ('Repeatable gameplay, working controls, acceptable audio and '
                 'graphics, and save/reload when applicable. State the tested extent.'),
    'Completed': 'The specified build was played through to the end.',
}


def record(**overrides):
    base = {
        'program': '0004000000055D00', 'region': 'USA', 'revision': 'Rev 2',
        'update': 'none', 'addons': 'none', 'mods': 'none', 'runtime': 'v0.1',
        'renderer': 'default', 'gamepad_mode': 'none', 'setup': 'PS5',
        'results': {'Build': 'Boots', 'Boot': 'Boots', 'Play': 'Untested',
                    'Save / reload': 'Untested', 'GamePad': 'Untested'},
        'evidence': 'None needed here',
    }
    base.update(overrides)
    return base


class WordingTests(unittest.TestCase):
    def test_labels_and_requirements_match_the_wiki_exactly(self):
        self.assertEqual(REQUIREMENTS, WIKI_LABEL_TABLE)
        self.assertEqual(LABELS, tuple(WIKI_LABEL_TABLE))
        self.assertEqual(COLUMNS, ('Build', 'Boot', 'Play', 'Save / reload', 'GamePad'))
        self.assertEqual(SETUPS, ('phone', 'desktop', 'emulator', 'PS5', 'PS5 with GamePad'))
        self.assertEqual(FEATURES, ('ordinary play', 'touch', 'motion', 'mic', 'camera',
                                    'NFC', 'multiplayer'))

    def test_table_uses_exact_column_wording(self):
        table = render_report([record()])
        self.assertIn('| Case | Build | Boot | Play | Save / reload | GamePad | Evidence |',
                      table)
        self.assertIn('| Untested | No matching observation. |', table)
        self.assertIn('| Playable | ' + WIKI_LABEL_TABLE['Playable'] + ' |', table)

    def test_unknown_labels_rejected(self):
        for label in ('Almost playable', 'Playable-ish', 'Boots ', 'boots', ''):
            with self.subTest(label=label):
                bad = record(results={'Build': label, 'Boot': 'Boots', 'Play': 'Untested',
                                      'Save / reload': 'Untested', 'GamePad': 'Untested'})
                with self.assertRaises(CompatError):
                    validate_record(bad)


class SeparationTests(unittest.TestCase):
    def test_hardware_results_never_combined(self):
        records = [record(setup='PS5'),
                   record(setup='PS5 with GamePad', gamepad_mode='native',
                          results={'Build': 'Playable', 'Boot': 'Playable',
                                   'Play': 'Playable', 'Save / reload': 'Playable',
                                   'GamePad': 'Playable'},
                          evidence='full run', repeatable_gameplay=True,
                          save_checked=True),
                   record(setup='desktop', region='EUR', revision='Rev 1')]
        table = render_report(records)
        # One section per setup; no cross-setup row, no aggregate row/column.
        self.assertIn('## PS5\n', table)
        self.assertIn('## PS5 with GamePad\n', table)
        self.assertIn('## desktop\n', table)
        self.assertNotIn('## phone\n', table)
        rows = [line for line in table.splitlines() if line.startswith('| 0004000000055D00')]
        self.assertEqual(len(rows), 3 + 3)  # 3 result rows + 3 feature rows
        for forbidden in ('overall', 'average', 'combined score', 'total score', '/5', '%'):
            self.assertNotIn(forbidden, table.lower())
        # Each record appears once per table, under its own setup only.
        ps5_section = table.split('## PS5\n', 1)[1].split('## ', 1)[0]
        self.assertEqual(ps5_section.count('0004000000055D00'), 1)

    def test_u01_changed_inputs_require_another_result(self):
        first = record()
        for change in ({'update': 'v1.1'}, {'mods': 'translation mod'},
                       {'renderer': 'hardware'}, {'gamepad_mode': 'native'}):
            with self.subTest(change=change):
                second = record(**change)
                validate_records([first, second])  # fine: separate results
        with self.assertRaises(CompatError):
            validate_records([first, record()])  # identical key twice

    def test_case_cell_records_every_identity_field(self):
        from tools.compat_report import case_cell
        cell = case_cell(record())
        for token in ('0004000000055D00', 'USA', 'Rev 2', 'update none',
                      'add-ons none', 'mods none', 'runtime v0.1',
                      'renderer default', 'GamePad mode none'):
            self.assertIn(token, cell)


class PromotionTests(unittest.TestCase):
    def test_boots_never_promoted_without_repeatable_gameplay_and_save_check(self):
        playable = {'Build': 'Boots', 'Boot': 'Boots', 'Play': 'Playable',
                    'Save / reload': 'Playable', 'GamePad': 'Untested'}
        with self.assertRaises(CompatError):  # no repeatable gameplay test
            validate_record(record(results=playable, repeatable_gameplay=False))
        with self.assertRaises(CompatError):  # no save check where supported
            validate_record(record(results=playable, repeatable_gameplay=True,
                                   save_applicable=True, save_checked=False))
        # Save check not applicable -> allowed with repeatable gameplay.
        validate_record(record(results=playable, repeatable_gameplay=True,
                               save_applicable=False))
        # And with everything checked -> allowed.
        validate_record(record(results=playable, repeatable_gameplay=True,
                               save_checked=True))
        with self.assertRaises(CompatError):  # Limited must name scene + limitation
            validate_record(record(results=dict(playable, Play='Limited'),
                                   evidence=''))


class FeatureMatrixTests(unittest.TestCase):
    def test_feature_combinations_recorded_separately(self):
        item = validate_record(record(features={'touch': 'Boots', 'mic': 'Untested'}))
        table = render_report([item])
        header = '| Case | Setup | ' + ' | '.join(FEATURES) + ' |'
        self.assertIn(header, table)
        lines = table.splitlines()
        feature_rows = [line for line in lines[lines.index(header) + 1:]
                        if line.startswith('| 0004000000055D00')]
        self.assertEqual(len(feature_rows), 1)
        cells = [cell.strip() for cell in feature_rows[0].strip('|').split('|')]
        self.assertEqual(cells[2:], ['Untested', 'Boots', 'Untested', 'Untested',
                                     'Untested', 'Untested', 'Untested'])

    def test_still_untested_is_stated(self):
        table = render_report([record(features={'ordinary play': 'Boots'})])
        section = table.split('## Still untested\n', 1)[1].split('## ', 1)[0]
        self.assertIn('PS5)', section)
        self.assertIn('Play', section)
        self.assertIn('touch', section)
        self.assertNotIn('ordinary play', section.split('): ', 1)[1])
        full = record(results={'Build': 'Playable', 'Boot': 'Playable', 'Play': 'Playable',
                               'Save / reload': 'Playable', 'GamePad': 'Playable'},
                      evidence='full session', repeatable_gameplay=True, save_checked=True,
                      features={name: 'Playable' for name in FEATURES})
        table = render_report([full])
        self.assertIn('Nothing is still untested in these records.', table)


class PlayReportTests(unittest.TestCase):
    def test_preview_lists_every_field(self):
        report = build_play_report(record(), scene='first battle', problem='flicker',
                                   build='v0.1.0-rc1')
        preview = preview_play_report(report)
        for field in ('record', 'scene', 'problem', 'build', 'consent'):
            self.assertIn(f'  {field}', preview)
        self.assertIn('first battle', preview)

    def test_consent_required_before_sending(self):
        report = build_play_report(record(), scene='intro', problem='black screen',
                                   build='v0.1.0-rc1')
        with self.assertRaises(CompatError):
            send_play_report(report)
        report = build_play_report(record(), scene='intro', problem='black screen',
                                   build='v0.1.0-rc1', consent=True)
        sent = send_play_report(report, consent=True)
        self.assertTrue(sent['consent'])

    def test_redaction_removes_private_data(self):
        dirty = build_play_report(
            record(), scene='/home/me/dumps/Game (USA).3ds intro',
            problem='fails at ' + 'a' * 64 + ' after prod.keys read', build='v1',
            consent=True)
        dirty['log'] = 'stacktrace with /var/home/me/secret'
        dirty['keys'] = 'should never travel'
        sent = send_play_report(dirty, consent=True)
        self.assertNotIn('log', sent)
        self.assertNotIn('keys', sent)
        self.assertFalse(has_private_data(sent), sent)
        self.assertIn('[redacted]', sent['scene'])
        self.assertIn('[redacted]', sent['problem'])
        redacted = redact_play_report(dirty)
        self.assertFalse(has_private_data(redacted))

    def test_unredactable_private_data_is_detectable(self):
        self.assertTrue(has_private_data({'scene': '/home/me/x/game.3ds'}))
        self.assertTrue(has_private_data({'nested': {'problem': 'a' * 64}}))
        self.assertTrue(has_private_data({'key': 'value'}))
        self.assertFalse(has_private_data({'scene': 'first battle', 'problem': 'flicker'}))


class ModerationTests(unittest.TestCase):
    def test_regression_links_to_exact_build(self):
        report = build_play_report(record(), scene='intro', problem='freeze',
                                    build='v0.1.0-rc1')
        with self.assertRaises(CompatError):
            link_regression(report, build='v9', steps='boot, wait')
        with self.assertRaises(CompatError):
            link_regression(report, build='v0.1.0-rc1', steps='  ')
        link_regression(report, build='v0.1.0-rc1', steps='boot the title, load slot 1')
        self.assertEqual(report['regression']['build'], 'v0.1.0-rc1')

    def test_marking_conflicting_and_outdated(self):
        report = build_play_report(record(), scene='intro', problem='freeze', build='v1')
        self.assertEqual(moderate_report(report, 'conflicting')['moderation'], 'conflicting')
        self.assertEqual(moderate_report(report, 'outdated')['moderation'], 'outdated')
        with self.assertRaises(CompatError):
            moderate_report(report, 'promote')

    def test_publish_is_privacy_gated_and_needs_exact_build(self):
        report = build_play_report(record(), scene='intro', problem='freeze', build='')
        with self.assertRaises(CompatError):
            moderate_report(report, 'publish')
        report = build_play_report(record(), scene='intro', problem='freeze', build='v1')
        report['logs'] = 'private log text'
        with self.assertRaises(CompatError):
            moderate_report(report, 'publish')
        report = build_play_report(record(), scene='intro', problem='freeze', build='v1')
        self.assertEqual(moderate_report(report, 'publish')['moderation'], 'publish')


if __name__ == '__main__':
    unittest.main()
