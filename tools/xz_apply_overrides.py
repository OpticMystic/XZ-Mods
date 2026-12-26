"""Apply hand-written corrections to the committed XZ catalog, without the translation model.

localization/authored-overrides.json is the source of truth for corrections: the generator reads it on
every run, so an entry there survives the next regeneration. This command writes the same entries into
the committed ui/xz-l10n-data.js, so a correction can ship without regenerating every language.

    python tools/xz_apply_overrides.py fr          # apply
    python tools/xz_apply_overrides.py fr --check  # fail if the bundle does not match the overrides
"""
import argparse
import copy
import json
from pathlib import Path
import sys

from xz_i18n import LOCALES, ROOT, script
from xz_translate import atomic, derive_search_entries, load_authored, restore_checked
import xz_translate
from xz_translation_quality import LiteralPolicy, validate_quality

PREFIX = 'window.XZ_L10N_DATA='


def apply(data, authored, locale):
    """Return a copy of data with the authored overrides of one locale applied."""
    result = copy.deepcopy(data)
    source = result['source']
    catalog = result['catalogs'][locale]
    xz_translate.POLICY = policy = LiteralPolicy(source)
    derived = {row['id'] for row in source.get('manual_search_sections', [])}
    for key, override in authored.get('entries', {}).get(locale, {}).items():
        entry = source['entries'].get(key)
        if not entry or key in derived:
            continue  # left over from an earlier source, or rebuilt from the manual below
        text = restore_checked(override['text'], [], entry, allow_punct_only=True)
        previous = catalog['entries'].get(key)
        if previous and previous['text'] == text:
            continue
        repair = dict(override['provenance'], method='authored-override')
        catalog['entries'][key] = {
            'source_sha256': entry['source_sha256'], 'text': text,
            'provenance': {'review': 'machine-unreviewed', 'context': 'whole-input',
                           'protection': 'authored-override', 'repair': repair}}
    # Manual search excerpts are derived from the translated manual, never written by hand.
    catalog['entries'].update(derive_search_entries(source, catalog))
    errors = validate_quality(source, catalog, policy)
    if errors:
        raise ValueError(locale + ': ' + '; '.join(errors[:10]))
    return result


def main(argv=None, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('locale', choices=LOCALES)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args(argv)
    try:
        output = root / 'ui/xz-l10n-data.js'
        data = json.loads(output.read_text(encoding='utf-8').removeprefix(PREFIX).strip().removesuffix(';'))
        authored = load_authored(root / 'localization/authored-overrides.json', data['source'])
        result = apply(data, authored, args.locale)
        before, after = (d['catalogs'][args.locale]['entries'] for d in (data, result))
        changed = sum(before.get(key, {}).get('text') != value['text'] for key, value in after.items())
        if args.check:
            if changed:
                raise ValueError(f'{changed} entries differ from the overrides; run without --check')
        elif changed:
            atomic(output, script(result))
        print(f'{args.locale}: {changed} entries {"differ" if args.check else "written"}')
        return 0
    except (OSError, ValueError, KeyError) as exc:
        print(f'XZ localization: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
