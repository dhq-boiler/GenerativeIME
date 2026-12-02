"""Build a reproducible candidate supplement from KANJIDIC2 and JMdict.

Derived dictionary data: CC BY-SA 4.0, James William BREEN / EDRDG.
Definitions, examples and third-party search codes are not extracted.
"""
import argparse
import collections
import gzip
import hashlib
import json
import re
from pathlib import Path
import xml.etree.ElementTree as ET
import os

KANA = re.compile(r'[\u3041-\u3096ー]+')
ROWS = {
    'u': ('う', 'わ', 'い', 'え', 'お', 'った', 'って'),
    'k': ('く', 'か', 'き', 'け', 'こ', 'いた', 'いて'),
    'g': ('ぐ', 'が', 'ぎ', 'げ', 'ご', 'いだ', 'いで'),
    's': ('す', 'さ', 'し', 'せ', 'そ', 'した', 'して'),
    't': ('つ', 'た', 'ち', 'て', 'と', 'った', 'って'),
    'n': ('ぬ', 'な', 'に', 'ね', 'の', 'んだ', 'んで'),
    'b': ('ぶ', 'ば', 'び', 'べ', 'ぼ', 'んだ', 'んで'),
    'm': ('む', 'ま', 'み', 'め', 'も', 'んだ', 'んで'),
    'r': ('る', 'ら', 'り', 'れ', 'ろ', 'った', 'って'),
    'h': ('ふ', 'は', 'ひ', 'へ', 'ほ', '', ''),
    'd': ('づ', 'だ', 'ぢ', 'で', 'ど', '', ''),
    'y': ('ゆ', 'や', 'い', 'え', 'よ', '', ''),
    'w': ('う', 'わ', 'ゐ', 'ゑ', 'を', '', ''),
    'z': ('ず', 'ざ', 'じ', 'ぜ', 'ぞ', '', ''),
}


def hira(text):
    return ''.join(chr(ord(c) - 0x60) if '\u30a1' <= c <= '\u30f6' else c for c in text)


def modern_forms(stem):
    out = ['', 'る', 'た', 'たら', 'て', 'ない', 'なかった', 'なく', 'なくて', 'なければ',
           'ます', 'ました', 'ません', 'ませんでした', 'れば', 'ろ', 'よ', 'よう', 'ず', 'ぬ']
    return [stem + suffix for suffix in out]


def forms(reading, spelling, pos):
    """Return suffix-derived pairs; None means the classified lemma is unsupported."""
    aliases = {('いず', 'v2d-s'): 'いづ', ('きんず', 'vz'): 'きんずる'}
    if pos == 'adj-ix' and spelling.endswith('イイ'):
        generated = forms(reading, hira(spelling), pos)
        return {(r, ''.join(chr(ord(c) + 0x60) if '\u3041' <= c <= '\u3096' else c for c in w)) for r, w in generated} if generated else None
    if pos == 'v4h' and spelling == '候':
        endings = ['は', 'ひ', 'ふ', 'へ', 'はず', 'はぬ', 'はむ', 'ひて', 'ひけり', 'へば', 'へども']
        return {(reading[:-1] + s, spelling + s) for s in endings}
    if pos == 'v2d-s' and reading.endswith('いず') and spelling.endswith('出ず'):
        return forms(reading[:-1] + 'づ', spelling[:-1] + 'づ', pos)
    if (reading, pos) in aliases and spelling.endswith('ず'):
        old = aliases[reading, pos]
        old_word = spelling[:-1] + ('づ' if pos == 'v2d-s' else 'ずる')
        return forms(old, old_word, pos)
    if pos in {'vr', 'vs-c', 'v2n-s', 'v2h-s'} and spelling in {'有', '也', '為', '寝', '歴', '経'}:
        terminal = {'vr': 'り', 'vs-c': 'す', 'v2n-s': 'ぬ', 'v2h-s': 'ふ'}[pos]
        generated = forms(reading, spelling + terminal, pos)
        suffix_start = len(spelling) + (1 if pos in {'v2n-s', 'v2h-s'} else 0)
        return {(r, spelling + w[suffix_start:]) for r, w in generated} if generated else None
    result = set()
    def replace(old, suffixes, word_old=None):
        word_old = old if word_old is None else word_old
        if not reading.endswith(old) or not spelling.endswith(word_old):
            # JMdict also supplies katakana spellings for inflecting slang.
            if reading.endswith(old) and spelling.endswith(''.join(chr(ord(c) + 0x60) if '\u3041' <= c <= '\u3096' else c for c in word_old)):
                word_old = spelling[-len(word_old):] if word_old else ''
                suffixes = [(s[0], ''.join(chr(ord(c) + 0x60) if '\u3041' <= c <= '\u3096' else c for c in s[1]))
                            if isinstance(s, tuple) else (s, ''.join(chr(ord(c) + 0x60) if '\u3041' <= c <= '\u3096' else c for c in s)) for s in suffixes]
            else:
                return False
        r = reading[:-len(old)] if old else reading
        w = spelling[:-len(word_old)] if word_old else spelling
        for suffix in suffixes:
            if isinstance(suffix, tuple):
                sr, sw = suffix
            else:
                sr = sw = suffix
            result.add((r + sr, w + sw))
        return True

    if pos.startswith('v5'):
        row = 'r' if pos in {'v5aru', 'v5r-i'} else pos[2:3]
        if row not in ROWS:
            return None
        u, a, i, e, o, ta, te = ROWS[row]
        if pos == 'v5k-s':
            ta, te = 'った', 'って'
        elif pos == 'v5u-s':
            ta, te = 'うた', 'うて'
        suffixes = [a, i, u, e, o, ta, te, ta + 'ら', a + 'ない', a + 'なかった',
                    a + 'なく', a + 'なくて', a + 'なければ', a + 'ず', a + 'ぬ',
                    i + 'ます', i + 'ました', i + 'ません', i + 'ませんでした',
                    e + 'ば', o + 'う']
        if pos == 'v5aru':
            suffixes += ['い', 'います', 'いました', 'いません', 'いませんでした']
        if pos == 'v5r-i':
            # ある's negative has no stem; compound 〜がある uses 〜がない.
            suffixes = [s for s in suffixes if not s.startswith('らな')]
            if reading.endswith('ある'):
                word_old = next((s for s in ['ある', '有る', '在る'] if spelling.endswith(s)), None)
                if word_old is not None:
                    replace('ある', ['ない', 'なかった', 'なく', 'なくて', 'なければ'], word_old)
        suffixes += modern_forms(e) + modern_forms(a + 'れ')
        suffixes += modern_forms(a + 'せ') + modern_forms(a + 'せられ')
        if not replace(u, suffixes):
            return None
    elif pos in {'v1', 'v1-s'}:
        suffixes = modern_forms('') + modern_forms('られ') + modern_forms('させ') + modern_forms('させられ')
        if pos == 'v1-s':
            suffixes = [s for s in suffixes if s != 'ろ']
        if not replace('る', suffixes):
            return None
    elif pos in {'vs', 'vs-i', 'vs-s'}:
        if spelling.endswith('為る'):
            generated = forms(reading, spelling[:-2] + 'する', pos)
            prefix = spelling[:-2]
            return {(r, prefix + ('出来' + w[len(prefix) + 2:] if w[len(prefix):].startswith('でき')
                     else '為' + w[len(prefix) + 1:]))
                    for r, w in generated} if generated else None
        suffixes = ['し', 'せ', 'する', 'すれ', 'した', 'して', 'したら', 'しない',
                    'しなかった', 'しなく', 'しなくて', 'しなければ', 'します',
                    'しました', 'しません', 'しませんでした', 'すれば', 'しよう',
                    'しろ', 'せよ', 'せず', 'せぬ']
        suffixes += modern_forms('され') + modern_forms('させ') + modern_forms('させられ')
        if pos != 'vs-s':
            suffixes += modern_forms('でき')
        else:
            suffixes += ['さない', 'さなかった', 'さなく', 'さなくて', 'さなければ', 'さず', 'さぬ'] + modern_forms('せ')
        if pos == 'vs' and not reading.endswith('する'):
            replace('', suffixes)
        elif not replace('する', suffixes):
            return None
    elif pos == 'vz':
        suffixes = ['じ', 'ずる', 'ずれば', 'じた', 'じて', 'じない', 'じなかった',
                    'じます', 'じました', 'じろ', 'ぜよ', 'ぜず', 'じよう']
        suffixes += modern_forms('じ') + modern_forms('じられ') + modern_forms('じさせ') + modern_forms('ぜられ')
        if not replace('ずる', suffixes):
            return None
    elif pos == 'vk':
        suffixes = [('こ', ''), ('き', ''), ('くる', 'る'), ('くれ', 'れ'),
                    ('きた', 'た'), ('きて', 'て'), ('こない', 'ない'),
                    ('こなかった', 'なかった'), ('きます', 'ます'),
                    ('きました', 'ました'), ('きません', 'ません'), ('きませんでした', 'ませんでした'),
                    ('こなく', 'なく'), ('こなくて', 'なくて'), ('こなければ', 'なければ'),
                    ('きたら', 'たら'), ('くれば', 'れば'), ('こよう', 'よう'),
                    ('こい', 'い'), ('こず', 'ず'), ('こぬ', 'ぬ')]
        for r, w in [('こられ', 'られ'), ('こさせ', 'させ'), ('こさせられ', 'させられ')]:
            suffixes += [(r + x, w + x) for x in modern_forms('')]
        if reading.endswith('くる') and spelling.endswith('来る'):
            replace('くる', suffixes, 'る')
            # Reading suffix includes the whole irregular stem, unlike spelling.
            result = {(r, w) for r, w in result}
        elif not replace('くる', [(r, r) for r, _ in suffixes]):
            return None
    elif pos in {'adj-i', 'adj-ix'}:
        suffixes = ['い', 'く', 'くて', 'かった', 'かったら', 'くない', 'くなかった',
                    'くなく', 'くなくて', 'くなければ', 'ければ', 'かろう', 'さ', 'そう']
        if pos == 'adj-ix':
            suffixes = ['さそう' if s == 'そう' else s for s in suffixes]
        if pos == 'adj-ix' and reading.endswith('いい'):
            if spelling.endswith('いい'):
                replace('いい', [('よ' + s, 'よ' + s) for s in suffixes if s != 'い'])
            elif spelling.endswith('い'):
                replace('いい', [('よ' + s, s) for s in suffixes if s != 'い'], 'い')
            else:
                return None
        else:
            if reading == 'ない':
                suffixes = ['さそう' if s == 'そう' else s for s in suffixes]
            if not replace('い', suffixes):
                return None
    elif pos in {'adj-na', 'adj-nari', 'adj-t'}:
        endings = {'adj-na': ['だ', 'な', 'に', 'で', 'だった', 'なら', 'だろう', 'ではない', 'ではなかった'],
                   'adj-nari': ['なら', 'なり', 'なる', 'なれ', 'なれど', 'なれども'],
                   'adj-t': ['たら', 'たり', 'たる', 'たれ', 'たれど', 'たれども', 'と']}[pos]
        replace('', endings)
    elif pos in {'adj-ku', 'adj-shiku'}:
        endings = ['く', 'し', 'き', 'けれ', 'ければ', 'けれども', 'くば', 'から', 'かり', 'かる', 'かれ']
        if pos == 'adj-shiku':
            endings = ['し' + s for s in endings]
            endings[1] = 'し'
        if reading.endswith('じ') and pos == 'adj-shiku':
            endings = [s.replace('し', 'じ') for s in endings]
            if not replace('じ', endings): return None
        elif not replace('し', endings):
            return None
    elif pos.startswith('v4'):
        row = pos[2:3]
        if row not in ROWS:
            return None
        u, a, i, e, _, _, _ = ROWS[row]
        suffixes = [a, i, u, e, a + 'ず', a + 'ぬ', a + 'む', i + 'て', i + 'けり', e + 'ば', e + 'ども']
        if row == 'h' and reading.endswith('う') and spelling.endswith('ふ'):
            if not replace('う', suffixes, 'ふ'): return None
        elif not replace(u, suffixes):
            return None
    elif pos.startswith('v2'):
        row = pos[2:3]
        if row == 'a':
            u, stem = 'う', 'え'
        elif row in ROWS:
            u = ROWS[row][0]
            stem = ROWS[row][2 if pos.endswith('-k') else 3]
        else:
            return None
        if row == 'h' and reading.endswith('う'):
            u = 'う'
            stem = 'い' if pos.endswith('-k') else 'え'
        suffixes = [stem, u, u + 'る', u + 'れ', stem + 'よ', stem + 'ず',
                    stem + 'ぬ', stem + 'む', stem + 'て', stem + 'けり', u + 'れば', u + 'れども']
        if row == 'a' and reading.endswith('うる') and spelling.endswith('る'):
            if not replace('うる', [('え', ''), ('う', ''), ('うる', 'る'), ('うれ', 'れ'), ('えよ', 'よ'), ('えず', 'ず'), ('えぬ', 'ぬ'), ('えむ', 'む'), ('えて', 'て'), ('えけり', 'けり'), ('うれば', 'れば'), ('うれども', 'れども')], 'る'): return None
        elif row == 'a' and reading.endswith('う') and not spelling.endswith('う'):
            if not replace('う', [('え', ''), ('う', ''), ('うる', 'る'), ('うれ', 'れ'), ('えよ', 'よ'), ('えず', 'ず'), ('えぬ', 'ぬ'), ('えむ', 'む'), ('えて', 'て'), ('えけり', 'けり'), ('うれば', 'れば'), ('うれども', 'れども')], ''): return None
        elif row == 'h' and reading.endswith('う') and spelling.endswith('ふ'):
            if not replace('う', [(s, s.replace('う', 'ふ').replace('い', 'ひ').replace('え', 'へ')) for s in suffixes], 'ふ'): return None
        elif not replace(u, suffixes):
            return None
    elif pos in {'vn', 'vr', 'vs-c'}:
        old, suffixes = {
            'vn': ('ぬ', ['な', 'に', 'ぬ', 'ぬる', 'ぬれ', 'ね', 'なず', 'なむ', 'にけり', 'ぬれば']),
            'vr': ('り', ['ら', 'り', 'る', 'れ', 'らず', 'らむ', 'りけり', 'れば', 'れども']),
            'vs-c': ('す', ['せ', 'し', 'す', 'する', 'すれ', 'せよ', 'せず', 'せぬ', 'せむ', 'しけり', 'すれば'])
        }[pos]
        if not replace(old, suffixes):
            return None
    else:
        return None
    return {(r, w) for r, w in result if KANA.fullmatch(r) and w and not any(c in w for c in '/;\t\r\n')}


def jmdict_pairs(entry, entities):
    spellings = [(k.findtext('keb', ''), {entities.get(i.text) for i in k.findall('ke_inf')}) for k in entry.findall('k_ele')]
    previous_pos = set()
    for sense in entry.findall('sense'):
        pos = {entities.get(p.text, p.text) for p in sense.findall('pos')}
        if pos:
            previous_pos = pos
        else:
            pos = previous_pos
        stagk = {x.text for x in sense.findall('stagk')}
        stagr = {x.text for x in sense.findall('stagr')}
        for r in entry.findall('r_ele'):
            original = r.findtext('reb', '')
            if stagr and original not in stagr or any(entities.get(i.text) == 'sk' for i in r.findall('re_inf')):
                continue
            reading = hira(original)
            if not KANA.fullmatch(reading):
                continue
            restricted = {x.text for x in r.findall('re_restr')}
            allowed = [(original, set())] if not spellings or r.find('re_nokanji') is not None else spellings
            for spelling, flags in allowed:
                if 'sK' in flags or restricted and spelling not in restricted or stagk and spelling not in stagk:
                    continue
                if spelling and not any(c in spelling for c in '/;\t\r\n'):
                    yield reading, spelling, pos


def build(kanjidic, jmdict, output, report, audit):
    mapping = collections.defaultdict(set)
    character_rows = []
    missing_readings = []
    name_fallback = []
    for char in ET.parse(gzip.open(kanjidic, 'rb')).getroot().findall('character'):
        literal = char.findtext('literal')
        grade = char.findtext('misc/grade')
        if char.find("codepoint/cp_value[@cp_type='jis208']") is None and grade not in {'1', '2', '3', '4', '5', '6', '8'}:
            continue
        pairs = set()
        for r in char.findall('reading_meaning/rmgroup/reading'):
            if r.get('r_type') not in {'ja_on', 'ja_kun'}:
                continue
            reading = hira(r.text).strip('-').replace('-', '')
            stem, _, okuri = reading.partition('.')
            key = stem + okuri
            if KANA.fullmatch(key):
                pairs.add((key, literal + okuri))
        if not pairs:
            missing_readings.append(literal)
            names = char.findall('reading_meaning/nanori') + char.findall('misc/rad_name')
            for name in names:
                key = hira(name.text)
                if KANA.fullmatch(key):
                    pairs.add((key, literal))
                    name_fallback.append((literal, key))
        for r, w in pairs:
            mapping[r].add(w)
            character_rows.append((literal, r, w))
    raw = gzip.open(jmdict, 'rb').read().decode('utf-8')
    entities = {v: k for k, v in re.findall(r'<!ENTITY\s+(\S+)\s+"([^"]+)"', raw)}
    lemmas = collections.defaultdict(set)
    no_pairs = []
    for e in ET.fromstring(raw).findall('entry'):
        pairs = list(jmdict_pairs(e, entities))
        if not pairs:
            no_pairs.append(e.findtext('ent_seq'))
        for r, w, pos in pairs:
            mapping[r].add(w)
            lemmas[r, w].update(pos)
    word_pairs = sum(len(words) for words in mapping.values())
    unsupported = []
    classes = collections.Counter()
    paradigms = set()
    rules = {}
    expected = Path('tests/build/kanken-sources/generated-forms.tsv')
    expected.parent.mkdir(parents=True, exist_ok=True)
    fixture = expected.open('w', encoding='utf-8')
    form_count = 0
    for (r, w), tags in sorted(lemmas.items()):
        for tag in sorted(tags):
            if not (tag.startswith('v') and tag not in {'vi', 'vt'} or tag.startswith('adj') and tag not in {'adj-f', 'adj-no', 'adj-pn'}):
                continue
            generated = forms(r, w, tag)
            if generated is None:
                unsupported.append((r, w, tag))
                continue
            classes[tag] += 1
            sr = os.path.commonprefix([key for key, _ in generated])
            sw = os.path.commonprefix([word for _, word in generated])
            endings = tuple(sorted((key[len(sr):], word[len(sw):]) for key, word in generated))
            rule = rules.setdefault(endings, len(rules))
            paradigms.add((sr, sw, rule))
            for key, word in generated:
                fixture.write(key + '\t' + word + '\n')
                form_count += 1
    fixture.close()
    paradigm_path = output.with_name('coverage-paradigms.tsv')
    with paradigm_path.open('w', encoding='utf-8') as p:
        p.write('# Derived JMdict POS inflections; CC BY-SA 4.0; James William BREEN / EDRDG\n')
        for endings, rule in sorted(rules.items(), key=lambda item: item[1]):
            for sr, sw in endings:
                p.write(f'R\t{rule}\t{sr}\t{sw}\n')
        for sr, sw, rule in sorted(paradigms):
            p.write(f'V\t{rule}\t{sr}\t{sw}\n')
    header = ''';; SKK-JISYO.coverage - KANJIDIC2 / JMdict candidate supplement
;; Copyright: James William BREEN / Electronic Dictionary Research and Development Group.
;; License: CC BY-SA 4.0 https://creativecommons.org/licenses/by-sa/4.0/
;; Source: https://www.edrdg.org/kanjidic/kanjidic2_dtdh.html
;; Source: https://www.edrdg.org/jmdict/j_jmdict.html
;; Changes: Japanese readings, restricted spelling pairs, POS-based inflections.
;; Regenerate: python scripts/build_coverage_dictionary.py --kanjidic FILE --jmdict FILE
;; Candidate supplement only; does not establish bunsetsu boundaries or head priority.
;; okuri-nasi entries.
'''
    output.write_text(header + ''.join(r + ' /' + '/'.join(sorted(mapping[r])) + '/\n' for r in sorted(mapping)), encoding='utf-8')
    audit.mkdir(parents=True, exist_ok=True)
    (audit / 'characters.tsv').write_text('character\treading\tword\n' + ''.join('\t'.join(row) + '\n' for row in sorted(character_rows)), encoding='utf-8')
    (audit / 'unsupported.tsv').write_text('reading\tword\tpos\n' + ''.join('\t'.join(row) + '\n' for row in unsupported), encoding='utf-8')
    data = {'sources': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in (kanjidic, jmdict)},
            'target_characters': len({row[0] for row in character_rows}),
            'characters_without_japanese_readings': missing_readings,
            'name_or_radical_fallback_pairs': name_fallback,
            'character_reading_pairs': len(character_rows), 'jmdict_lemma_pairs': len(lemmas),
            'entries_without_eligible_pairs': no_pairs, 'base_pairs': word_pairs,
            'conjugation_classes': dict(classes), 'unsupported_lemma_classes': len(unsupported),
            'generated_form_records': form_count, 'paradigms': len(paradigms), 'rule_sets': len(rules), 'readings': len(mapping),
            'candidate_pairs': sum(map(len, mapping.values())),
            'max_candidates_per_reading': max(map(len, mapping.values()))}
    report.write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in data.items() if k != 'entries_without_eligible_pairs'}, ensure_ascii=True))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kanjidic', type=Path, required=True)
    parser.add_argument('--jmdict', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=Path('third_party/skk/SKK-JISYO.coverage.utf8'))
    parser.add_argument('--report', type=Path, default=Path('tests/kanken-generation-summary.json'))
    parser.add_argument('--audit', type=Path, default=Path('corpus/coverage'))
    args = parser.parse_args()
    build(args.kanjidic, args.jmdict, args.output, args.report, args.audit)
