"""Independent restriction fixtures for the JMdict phrase extractor."""
import importlib.util
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

spec = importlib.util.spec_from_file_location('phrases', Path(__file__).parents[1] / 'scripts/build_phrase_dictionary.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ExtractionTests(unittest.TestCase):
    def parse(self, body):
        return [(r, w) for r, w, _ in module.pairs(ET.fromstring('<entry>' + body + '</entry>'))]

    def test_reading_restriction_prevents_wrong_cross_product(self):
        body = '''<k_ele><keb>甲</keb></k_ele><k_ele><keb>乙</keb></k_ele>
        <r_ele><reb>こう</reb><re_restr>甲</re_restr></r_ele>
        <r_ele><reb>おつ</reb><re_restr>乙</re_restr></r_ele>
        <sense><misc>idiomatic expression</misc></sense>'''
        self.assertEqual(self.parse(body), [('こう', '甲'), ('おつ', '乙')])

    def test_tagged_sense_restrictions_both_apply(self):
        body = '''<k_ele><keb>甲</keb></k_ele><k_ele><keb>乙</keb></k_ele>
        <r_ele><reb>こう</reb></r_ele><r_ele><reb>おつ</reb></r_ele>
        <sense><misc>proverb</misc><stagk>乙</stagk><stagr>おつ</stagr></sense>'''
        self.assertEqual(self.parse(body), [('おつ', '乙')])

    def test_unmarked_word_and_search_only_spelling_excluded(self):
        self.assertEqual(self.parse('<k_ele><keb>甲</keb></k_ele><r_ele><reb>こう</reb></r_ele><sense/>'), [])
        body = '''<k_ele><keb>正</keb></k_ele>
        <k_ele><keb>誤</keb><ke_inf>word containing irregular kanji usage</ke_inf></k_ele>
        <k_ele><keb>検索</keb><ke_inf>search-only kanji form</ke_inf></k_ele>
        <r_ele><reb>せい</reb></r_ele><sense><misc>proverb</misc></sense>'''
        self.assertEqual(self.parse(body), [('せい', '正')])

    def test_kana_only_and_no_kanji_readings_not_crossed(self):
        body = '''<k_ele><keb>甲</keb></k_ele>
        <r_ele><reb>コウ</reb><re_nokanji/></r_ele><sense><misc>idiomatic expression</misc></sense>'''
        self.assertEqual(self.parse(body), [('こう', 'コウ')])

    def test_punctuation_normalized_in_key_preserved_in_candidate(self):
        body = '''<k_ele><keb>甲、乙</keb></k_ele><r_ele><reb>こう、おつ</reb></r_ele>
        <sense><misc>proverb</misc></sense>'''
        self.assertEqual(self.parse(body), [('こうおつ', '甲、乙')])

    def test_only_search_forms_still_keep_valid_kana_word(self):
        body = '''<k_ele><keb>チリツモ</keb><ke_inf>search-only kanji form</ke_inf></k_ele>
        <r_ele><reb>ちりつも</reb></r_ele><sense><misc>idiomatic expression</misc></sense>'''
        self.assertEqual(self.parse(body), [('ちりつも', 'ちりつも')])

    def test_invalid_skk_delimiters_and_invalid_readings(self):
        for word, reading in [('甲/乙', 'こうおつ'), ('甲;乙', 'こうおつ'), ('甲', 'abc')]:
            body = f'<k_ele><keb>{word}</keb></k_ele><r_ele><reb>{reading}</reb></r_ele><sense><misc>proverb</misc></sense>'
            self.assertEqual(self.parse(body), [])


if __name__ == '__main__':
    unittest.main()
