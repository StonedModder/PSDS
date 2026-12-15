"""Compatibility reporting: per-game test results -> wiki-worded tables.

Implements U01-U05 of ``wiki/41-Compatibility.md``:

- every record is keyed by program, region, revision, update, add-on set, mod
  order, runtime version, renderer, GamePad mode and setup — a changed update,
  mod, renderer or GamePad mode requires another result (U01);
- phone, desktop, emulator, PS5 and PS5 with GamePad results stay in separate
  tables and no combined score is ever computed;
- labels use the exact wording of the wiki's label table, and every cell and
  feature combination still marked Untested is stated (U05);
- optional play reports preview every field, remove private data and require
  consent before sending (U03);
- moderation can mark conflicting or outdated results and links reproducible
  regressions to the exact build; publishing never carries private game files
  or logs (U04).

CLI::

    python3 -m tools.compat_report results.json   # records list -> markdown

"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

# Exact label wording from wiki/41-Compatibility.md. Nothing else is accepted.
LABELS = ('Untested', 'Build failed', 'Failed to start', 'Boots', 'Limited',
          'Playable', 'Completed')
REQUIREMENTS = {
    'Untested': 'No matching observation.',
    'Build failed': 'Valid inputs did not produce a checked artifact.',
    'Failed to start': 'A checked title failed to reach its first interactive screen.',
    'Boots': 'Reached an interactive screen. Gameplay not established.',
    'Limited': 'Name the exercised scene and the specific limitation.',
    'Playable': ('Repeatable gameplay, working controls, acceptable audio and '
                 'graphics, and save/reload when applicable. State the tested extent.'),
    'Completed': 'The specified build was played through to the end.',
}
# Keep phone, desktop, emulator, PS5 and PS5 with GamePad results separate.
SETUPS = ('phone', 'desktop', 'emulator', 'PS5', 'PS5 with GamePad')
# Combinations recorded separately; nothing combines them into one score.
FEATURES = ('ordinary play', 'touch', 'motion', 'mic', 'camera', 'NFC', 'multiplayer')
COLUMNS = ('Build', 'Boot', 'Play', 'Save / reload', 'GamePad')
KEY_FIELDS = ('program', 'region', 'revision', 'update', 'addons', 'mods',
              'runtime', 'renderer', 'gamepad_mode', 'setup')

class CompatError(ValueError):
    """Fixed, non-identifying validation message."""


def _text(value, field: str, *, allow_list=True) -> str:
    if isinstance(value, list) and allow_list:
        if not value or not all(isinstance(item, str) and item.strip() for item in value):
            raise CompatError(f'invalid {field}')
        return ', '.join(item.strip() for item in value)
    if not isinstance(value, str) or not value.strip():
        raise CompatError(f'invalid {field}')
    return value.strip()


def _label(value, field: str) -> str:
    if value not in LABELS:
        raise CompatError(f'invalid label for {field}: use the wiki label wording')
    return value


def validate_record(record: dict) -> dict:
    """Normalize one result record or raise ``CompatError``."""
    if not isinstance(record, dict):
        raise CompatError('invalid record')
    out = {}
    for name in KEY_FIELDS:
        if name not in record:
            raise CompatError(f'missing {name}')
        out[name] = _text(record[name], name)
    if out['setup'] not in SETUPS:
        raise CompatError('invalid setup: keep phone, desktop, emulator, PS5 and PS5 with GamePad separate')
    results = record.get('results')
    if not isinstance(results, dict) or set(results) != set(COLUMNS):
        raise CompatError('invalid results: one label per column')
    out['results'] = {column: _label(results[column], column) for column in COLUMNS}
    features = record.get('features', {})
    if not isinstance(features, dict) or not set(features) <= set(FEATURES):
        raise CompatError('invalid features')
    out['features'] = {name: _label(features.get(name, 'Untested'), name) for name in FEATURES}
    evidence = record.get('evidence', '')
    if evidence is None:
        evidence = ''
    if not isinstance(evidence, str):
        raise CompatError('invalid evidence')
    out['evidence'] = evidence.strip()
    out['repeatable_gameplay'] = record.get('repeatable_gameplay') is True
    out['save_applicable'] = record.get('save_applicable', True) is not False
    out['save_checked'] = record.get('save_checked') is True
    _promote_check(out)
    return out


def _promote_check(record: dict):
    """Never promote Boots to Playable without repeatable gameplay and a save check."""
    play = record['results']['Play']
    if play not in ('Playable', 'Completed'):
        if record['results']['Play'] == 'Limited' and not record['evidence']:
            raise CompatError('Limited requires evidence naming the scene and the limitation')
        return
    if not record['evidence']:
        raise CompatError('Playable and Completed require evidence')
    if not record['repeatable_gameplay']:
        raise CompatError('Playable and Completed require a repeatable gameplay test')
    if record['save_applicable'] and not record['save_checked']:
        raise CompatError('Playable and Completed require a save check where supported')


def record_key(record: dict) -> tuple:
    return tuple(record[name] for name in KEY_FIELDS)


def validate_records(records: list) -> list[dict]:
    if not isinstance(records, list) or not records:
        raise CompatError('invalid records')
    out, seen = [], set()
    for record in records:
        item = validate_record(record)
        key = record_key(item)
        if key in seen:
            raise CompatError('duplicate result: a changed update, mod, renderer or GamePad mode requires another result')
        seen.add(key)
        out.append(item)
    return out


def case_cell(record: dict) -> str:
    return (f"{record['program']} · {record['region']} · rev {record['revision']} · "
            f"update {record['update']} · add-ons {record['addons']} · "
            f"mods {record['mods']} · runtime {record['runtime']} · "
            f"renderer {record['renderer']} · GamePad mode {record['gamepad_mode']}")


def render_report(records: list) -> str:
    """Markdown compatibility table(s) with the exact wiki wording."""
    items = validate_records(records)
    out = ['# Compatibility — PSDS', '',
           'Scores are never combined across setups. Every setup is reported separately.', '']
    for setup in SETUPS:
        rows = [item for item in items if item['setup'] == setup]
        if not rows:
            continue
        out += [f'## {setup}', '',
                '| Case | Build | Boot | Play | Save / reload | GamePad | Evidence |',
                '| --- | --- | --- | --- | --- | --- | --- |']
        for item in rows:
            cells = [case_cell(item), *[item['results'][c] for c in COLUMNS],
                     item['evidence'] or 'None']
            out.append('| ' + ' | '.join(cells) + ' |')
        out.append('')
    out += ['## Feature combinations', '',
            '| Case | Setup | ' + ' | '.join(FEATURES) + ' |',
            '| --- | --- | ' + ' | '.join('---' for _ in FEATURES) + ' |']
    for item in items:
        cells = [case_cell(item), item['setup'], *[item['features'][f] for f in FEATURES]]
        out.append('| ' + ' | '.join(cells) + ' |')
    out.append('')
    untested = []
    for item in items:
        gaps = [column for column in COLUMNS if item['results'][column] == 'Untested']
        gaps += [name for name in FEATURES if item['features'][name] == 'Untested']
        if gaps:
            untested.append(f"- {case_cell(item)} ({item['setup']}): " + ', '.join(gaps))
    out += ['## Still untested', '']
    out += untested or ['Nothing is still untested in these records.']
    out += ['', '## Labels', '',
            '| Label | Requirement |', '| --- | --- |']
    for label in LABELS:
        out.append(f'| {label} | {REQUIREMENTS[label]} |')
    out.append('')
    return '\n'.join(out)


# -- play reports (U03) and moderation (U04) -----------------------------

PRIVATE_FIELDS = {'log', 'logs', 'save', 'saves', 'key', 'keys', 'dump', 'dumps',
                  'file', 'files', 'path', 'paths', 'recording', 'recordings'}
_ABSOLUTE = re.compile(r'(?:[A-Za-z]:[\\/]|/)(?:\S*/)+\S*')
_DIGEST = re.compile(r'\b[0-9a-fA-F]{64}\b')
_DUMP_NAME = re.compile(r'\b\S+\.(?:3ds|cci|cxi|cia|3dsx|app|sav)\b', re.IGNORECASE)
_KEY_NAME = re.compile(r'\b(?:prod\.keys?|aes_keys?|boot9(?:\.bin)?|otp(?:\.bin)?|movable\.sed|seeddb)\b',
                       re.IGNORECASE)
# Fixed replacement tokens: redaction never echoes what it removed.
_REDACTED = '[redacted]'


def redact_text(text: str) -> str:
    """Remove paths, digests, dump names and key material from free text."""
    for pattern in (_ABSOLUTE, _DIGEST, _DUMP_NAME, _KEY_NAME):
        text = pattern.sub(_REDACTED, text)
    return text


def redact_play_report(report: dict) -> dict:
    """Return the report with private fields dropped and free text redacted."""
    clean = {}
    for name, value in report.items():
        if str(name).lower() in PRIVATE_FIELDS:
            continue
        if isinstance(value, str):
            clean[name] = redact_text(value)
        elif isinstance(value, dict):
            clean[name] = redact_play_report(value)
        else:
            clean[name] = value
    return clean


def has_private_data(payload) -> bool:
    """True if any private field name or marker survives in the payload."""
    if isinstance(payload, dict):
        for name, value in payload.items():
            if str(name).lower() in PRIVATE_FIELDS:
                return True
            if has_private_data(value):
                return True
        return False
    if isinstance(payload, list):
        return any(has_private_data(item) for item in payload)
    if isinstance(payload, str):
        return any(pattern.search(payload)
                   for pattern in (_ABSOLUTE, _DIGEST, _DUMP_NAME, _KEY_NAME))
    return False


def build_play_report(record: dict, *, scene: str, problem: str, build: str,
                      consent: bool = False) -> dict:
    """Optional play report carrying the tested scene and the problem."""
    item = validate_record(record)
    if not isinstance(build, str):
        raise CompatError('invalid build')
    report = {
        'record': {name: item[name] for name in KEY_FIELDS},
        'scene': _text(scene, 'scene', allow_list=False),
        'problem': _text(problem, 'problem', allow_list=False),
        'build': build.strip(),
        'consent': consent is True,
    }
    return report


def preview_play_report(report: dict) -> str:
    """Preview every field of the report before anything is sent."""
    if not isinstance(report, dict):
        raise CompatError('invalid report')
    lines = ['play report preview:']
    for name in sorted(report):
        value = report[name]
        if isinstance(value, dict):
            lines.append(f'  {name}:')
            for sub in sorted(value):
                lines.append(f'    {sub}: {value[sub]}')
        else:
            lines.append(f'  {name}: {value}')
    return '\n'.join(lines)


def send_play_report(report: dict, *, consent: bool = False) -> dict:
    """Consent-gated send of a redacted report; never carries files or logs."""
    if not isinstance(report, dict):
        raise CompatError('invalid report')
    if not (consent is True and report.get('consent') is True):
        raise CompatError('consent required before sending')
    clean = redact_play_report(report)
    clean['consent'] = True
    return clean


def link_regression(report: dict, *, build: str, steps: str) -> dict:
    """Link a reproducible regression to the exact build."""
    if not isinstance(report, dict):
        raise CompatError('invalid report')
    exact = _text(build, 'build', allow_list=False)
    repro = _text(steps, 'steps', allow_list=False)
    if not report.get('build') or report['build'] != exact:
        raise CompatError('regression must link to the exact build')
    report['regression'] = {'build': exact, 'steps': repro}
    return report


def moderate_report(report: dict, decision: str) -> dict:
    """Mark conflicting or outdated results; publishing is privacy-gated."""
    if not isinstance(report, dict):
        raise CompatError('invalid report')
    if decision not in ('publish', 'conflicting', 'outdated', 'reject'):
        raise CompatError('invalid decision')
    if decision in ('conflicting', 'outdated'):
        report['moderation'] = decision
        return report
    if decision == 'reject':
        report['moderation'] = 'reject'
        return report
    if not report.get('build'):
        raise CompatError('publishing requires the exact build')
    if has_private_data(report):
        raise CompatError('never publish private game files or logs')
    report['moderation'] = 'publish'
    return report


def main(argv=None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 1:
        print('usage: python3 -m tools.compat_report results.json', file=sys.stderr)
        return 3
    try:
        records = json.loads(Path(args[0]).read_text(encoding='utf-8'))
        print(render_report(records))
    except (OSError, ValueError, CompatError) as exc:
        print(f'error: {exc}', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
