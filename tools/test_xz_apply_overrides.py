import json
import unittest

from xz_apply_overrides import PREFIX, apply
from xz_i18n import ROOT, digest
from xz_translate import load_authored


def fixture():
    text = 'Plug in the USB'
    key = 'desktop:' + digest(text)[:20]
    entry = {'source': text, 'surface': 'desktop', 'source_sha256': digest(text), 'placeholders': [],
             'protected': ['USB'], 'immutable': False, 'contexts': []}
    old = {'source_sha256': digest(text), 'text': 'Bouchez le USB', 'provenance': {}}
    data = {'source': {'source_revision': 'r', 'entries': {key: entry}},
            'catalogs': {'fr': {'schema': 1, 'product': 'xz-mods', 'locale': 'fr', 'source_revision': 'r',
                                'entries': {key: old}}}}
    return data, key


def authored(key, text):
    return {'entries': {'fr': {key: {'text': text, 'provenance': {'reason': 'test'}}}}}


class ApplyOverridesTests(unittest.TestCase):
    def test_writes_the_override_and_leaves_the_input_alone(self):
        data, key = fixture()
        result = apply(data, authored(key, 'Branchez la clé USB'), 'fr')
        self.assertEqual('Branchez la clé USB', result['catalogs']['fr']['entries'][key]['text'])
        self.assertEqual('Bouchez le USB', data['catalogs']['fr']['entries'][key]['text'])

    def test_rejects_a_lost_protected_token(self):
        data, key = fixture()
        with self.assertRaises(ValueError):
            apply(data, authored(key, 'Branchez la clé'), 'fr')

    def test_committed_french_bundle_matches_the_overrides(self):
        raw = (ROOT / 'ui/xz-l10n-data.js').read_text(encoding='utf-8')
        data = json.loads(raw.removeprefix(PREFIX).strip().removesuffix(';'))
        overrides = load_authored(ROOT / 'localization/authored-overrides.json', data['source'])
        result = apply(data, overrides, 'fr')
        self.assertEqual({k: v['text'] for k, v in data['catalogs']['fr']['entries'].items()},
                         {k: v['text'] for k, v in result['catalogs']['fr']['entries'].items()})


if __name__ == '__main__':
    unittest.main()
