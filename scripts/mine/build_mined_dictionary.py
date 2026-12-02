"""Package reviewed SKK-derived forms without changing candidate priority."""
import argparse
import collections
import csv
import hashlib
from pathlib import Path
import re


def build(source, reviewed, output):
    mapping = collections.defaultdict(set)
    with reviewed.open(encoding='utf-8', newline='') as stream:
        rows = csv.DictReader(stream, delimiter='\t')
        if rows.fieldnames != ['reading', 'word', 'lemma']:
            raise ValueError('Expected reading, word, lemma TSV columns')
        for row in rows:
            reading, word, lemma = (row[k] for k in rows.fieldnames)
            if not re.fullmatch(r'[\u3041-\u3096]+', reading):
                raise ValueError(f'Invalid reading: {reading!r}')
            if not word or not lemma or any(c.isspace() or c in '/;' or ord(c) < 128 for c in word):
                raise ValueError(f'Invalid surface: {word!r}')
            mapping[reading].add(word)
    if not mapping:
        raise ValueError('Reviewed table is empty')
    header = source.read_text(encoding='utf-8').split(';; okuri-ari entries.', 1)[0]
    if 'GNU General Public License' not in header:
        raise ValueError('SKK source license header is missing')
    header += (';; SKK-JISYO.mined - independently reviewed inflection candidates\n'
               ';; Derived from SKK-JISYO.L; GPL version 2 or later.\n'
               ';; Changes: generated forms, spelling and irregular-inflection exclusions.\n'
               ';; Generation: scripts/mine/mine_full_coverage.ps1; review table below.\n'
               f';; Source SHA256: {hashlib.sha256(source.read_bytes()).hexdigest()}\n'
               f';; Review table: {reviewed.as_posix()}\n'
               f';; Review SHA256: {hashlib.sha256(reviewed.read_bytes()).hexdigest()}\n'
               ';; Supplemental candidates only; no boundary or head-priority authority.\n'
               ';; okuri-nasi entries.\n')
    output.write_text(header + ''.join(r + ' /' + '/'.join(sorted(mapping[r])) + '/\n'
                                      for r in sorted(mapping)), encoding='utf-8')
    print(f'{sum(map(len, mapping.values()))} pairs, {len(mapping)} readings')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=Path('third_party/skk/SKK-JISYO.L.utf8'))
    parser.add_argument('--input', type=Path, default=Path('corpus/coverage/mined.tsv'))
    parser.add_argument('--output', type=Path, default=Path('third_party/skk/SKK-JISYO.mined.utf8'))
    args = parser.parse_args()
    build(args.source, args.input, args.output)
