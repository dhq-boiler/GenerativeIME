"""Extract law-tagged JMdict reading/spelling pairs into a tail-merged SKK dictionary."""
import argparse
import collections
import gzip
import hashlib
import json
import re
from pathlib import Path
import xml.etree.ElementTree as ET

from build_phrase_dictionary import pairs


def build(source, output, report, supplement):
    mapping = collections.defaultdict(set)
    selected = 0
    for _, entry in ET.iterparse(gzip.open(source, 'rb'), events=('end',)):
        if entry.tag != 'entry':
            continue
        if any(f.text == 'law' for s in entry.findall('sense') for f in s.findall('field')):
            selected += 1
            for reading, spelling, _ in pairs(entry, {'law': 'law'}, 'field'):
                mapping[reading].add(spelling)
        entry.clear()
    supplement_pairs = set()
    for line in supplement.read_text(encoding='utf-8').splitlines():
        if not line or line.startswith('#'):
            continue
        reading, spelling = line.split('\t')
        if not re.fullmatch('[\u3041-\u3096ー]+', reading) or any(c in spelling for c in '/;\r\n') or not spelling:
            raise ValueError('Invalid legal supplement pair: ' + line)
        mapping[reading].add(spelling)
        supplement_pairs.add((reading, spelling))
    header = ''';; SKK-JISYO.legal - JMdict law and curated legal reading/spelling pairs
;; Copyright: James William BREEN and the Electronic Dictionary Research and Development Group.
;; License: CC BY-SA 4.0 https://creativecommons.org/licenses/by-sa/4.0/
;; Source: https://www.edrdg.org/pub/Nihongo/JMdict_e.gz
;; Changes: select law-tagged senses; preserve reading/sense restrictions;
;; exclude irregular/obsolete/search-only forms; normalize kana; merge pairs.
;; No definitions or example sentences are included.
;; Curated compound readings: legal-supplement.tsv (CC BY-SA 4.0).
;; Compound references and reading policy: docs/e2e/legal-dictionary-2026-11-17.md
;; Regenerate: python scripts/build_legal_dictionary.py --source JMdict_e.gz
;; okuri-ari entries.
;; okuri-nasi entries.
'''
    output.write_text(header + ''.join(
        reading + ' /' + '/'.join(sorted(mapping[reading])) + '/\n'
        for reading in sorted(mapping)), encoding='utf-8')
    summary = {'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
               'supplement_sha256': hashlib.sha256(supplement.read_bytes()).hexdigest(),
               'supplement_pairs': len(supplement_pairs),
               'law_entries': selected, 'readings': len(mapping),
               'pairs': sum(len(words) for words in mapping.values()),
               'dictionary_sha256': hashlib.sha256(output.read_bytes()).hexdigest()}
    report.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(summary))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--supplement', type=Path, default=Path('third_party/skk/legal-supplement.tsv'))
    parser.add_argument('--output', type=Path, default=Path('third_party/skk/SKK-JISYO.legal.utf8'))
    parser.add_argument('--report', type=Path, default=Path('tests/legal-dictionary-summary.json'))
    args = parser.parse_args()
    build(args.source, args.output, args.report, args.supplement)
