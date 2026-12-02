"""Extract JMdict proverb/idiom reading-spelling pairs, preserving restrictions.

Source: http://ftp.edrdg.org/pub/Nihongo/JMdict_e.gz
Dictionary output is derived JMdict data under CC BY-SA 4.0.
Run with --source (local gzip); no network requests or long mining jobs.
"""
import argparse
import collections
import gzip
import hashlib
import json
import re
from pathlib import Path
import xml.etree.ElementTree as ET

TAGS = {'proverb': 'proverb', 'idiomatic expression': 'idiom'}
def excluded_form(flags):
    return any(any(marker in flag for marker in ('irregular', 'obsolete', 'out-dated', 'search-only'))
               for flag in flags)


def hiragana(text):
    return ''.join(chr(ord(c) - 0x60) if '\u30a1' <= c <= '\u30f6' else c for c in text)


def pairs(entry, tags=None, category_element='misc'):
    """Yield only spellings/readings allowed by both entry and tagged sense."""
    tags = TAGS if tags is None else tags
    spellings = [(k.findtext('keb'), {i.text for i in k.findall('ke_inf')})
                 for k in entry.findall('k_ele')]
    for sense in entry.findall('sense'):
        categories = {tags[m.text] for m in sense.findall(category_element) if m.text in tags}
        if not categories:
            continue
        sense_spellings = {s.text for s in sense.findall('stagk')}
        sense_readings = {s.text for s in sense.findall('stagr')}
        for reading in entry.findall('r_ele'):
            original = reading.findtext('reb', '')
            if sense_readings and original not in sense_readings:
                continue
            if excluded_form(i.text for i in reading.findall('re_inf')):
                continue
            # Inputting punctuation can commit an IME composition. Offer full
            # proverb spellings from the uninterrupted kana reading as well.
            key = hiragana(original).translate(str.maketrans('', '', '、，, '))
            if not re.fullmatch('[\u3041-\u3096ー]+', key):
                continue
            restricted = {r.text for r in reading.findall('re_restr')}
            candidates = spellings if reading.find('re_nokanji') is None else []
            if not spellings or reading.find('re_nokanji') is not None:
                candidates = [(original, set())]
            # Some kana words carry only search-only kanji variants. Keep
            # the valid kana form without inventing a restricted kanji pair.
            if (not any(not excluded_form(info) for _, info in candidates)
                    and not restricted and not sense_spellings):
                candidates = [(original, set())]
            for spelling, info in candidates:
                if not spelling or excluded_form(info):
                    continue
                if restricted and spelling not in restricted:
                    continue
                if sense_spellings and spelling not in sense_spellings:
                    continue
                if any(c in spelling for c in '/;\t\r\n'):
                    continue
                yield key, spelling, categories


def existing_pairs(directory):
    result = set()
    for path in sorted(directory.glob('SKK-JISYO.*.utf8')):
        if path.name == 'SKK-JISYO.phrases.utf8':
            continue
        for line in path.read_text(encoding='utf-8-sig').splitlines():
            if not line or line.startswith(';') or ' /' not in line:
                continue
            key, values = line.split(' /', 1)
            for value in values.split('/'):
                if value:
                    result.add((key, value.split(';', 1)[0]))
    return result


def build(source, directory, output, report):
    entries = collections.Counter()
    rejected = []
    mapping = collections.defaultdict(dict)
    for _, entry in ET.iterparse(gzip.open(source, 'rb'), events=('end',)):
        if entry.tag != 'entry':
            continue
        labels = {TAGS[m.text] for m in entry.findall('sense/misc') if m.text in TAGS}
        if labels:
            entries.update(labels)
            extracted = list(pairs(entry))
            if not extracted:
                rejected.append(entry.findtext('ent_seq'))
            for key, word, categories in extracted:
                mapping[key].setdefault(word, set()).update(categories)
        entry.clear()
    before = existing_pairs(directory)
    rows = [(key, word) for key in sorted(mapping) for word in mapping[key]]
    header = ''';; SKK-JISYO.phrases - JMdict proverb / idiom reading pairs
;; Copyright: James William BREEN and the Electronic Dictionary Research and Development Group.
;; Derived from JMdict; no definitions or corpus sentences are included.
;; Changes: select proverb/idiomatic expression senses, apply reading and sense
;; restrictions, convert katakana keys to hiragana, merge duplicates, SKK format.
;; License: CC BY-SA 4.0 https://creativecommons.org/licenses/by-sa/4.0/
;; Source: https://www.edrdg.org/jmdict/j_jmdict.html
;; Conditions and attribution: https://www.edrdg.org/edrdg/licence.html
;; Regenerate: python scripts/build_phrase_dictionary.py --source JMdict_e.gz
;; okuri-ari entries.
;; okuri-nasi entries.
'''
    output.write_text(header + ''.join(key + ' /' + '/'.join(mapping[key]) + '/\n'
                                       for key in sorted(mapping)), encoding='utf-8')
    data = {'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
            'tagged_entries': dict(entries), 'no_eligible_pairs_entry_ids': rejected,
            'readings': len(mapping), 'pairs': len(rows),
            'existing_direct_pairs': sum(row in before for row in rows),
            'new_direct_pairs': sum(row not in before for row in rows),
            'category_pairs': {label: sum(label in labels for words in mapping.values()
                                         for labels in words.values()) for label in TAGS.values()}}
    report.write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(data, ensure_ascii=True))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--dictionary-directory', type=Path, default=Path('third_party/skk'))
    parser.add_argument('--output', type=Path, default=Path('third_party/skk/SKK-JISYO.phrases.utf8'))
    parser.add_argument('--report', type=Path, default=Path('tests/phrase-dictionary-summary.json'))
    args = parser.parse_args()
    build(args.source, args.dictionary_directory, args.output, args.report)
