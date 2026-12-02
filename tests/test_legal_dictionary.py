"""Law selection must respect sense and reading restrictions."""
import sys
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).parents[1] / 'scripts'))
from build_phrase_dictionary import pairs


class LegalExtractionTests(unittest.TestCase):
    def parse(self, body):
        return [(r, w) for r, w, _ in pairs(ET.fromstring('<entry>' + body + '</entry>'),
                                            {'law': 'law'}, 'field')]

    def test_only_law_sense_allowed_readings_and_spellings_are_emitted(self):
        body = '''<k_ele><keb>甲</keb></k_ele><k_ele><keb>乙</keb></k_ele>
        <r_ele><reb>こう</reb><re_restr>甲</re_restr></r_ele>
        <r_ele><reb>おつ</reb><re_restr>乙</re_restr></r_ele>
        <sense><field>law</field><stagk>乙</stagk><stagr>おつ</stagr></sense>
        <sense><field>computing</field><stagk>甲</stagk></sense>'''
        self.assertEqual(self.parse(body), [('おつ', '乙')])

    def test_misc_label_does_not_select_a_nonlegal_sense(self):
        body = '<r_ele><reb>こう</reb></r_ele><sense><misc>law</misc></sense>'
        self.assertEqual(self.parse(body), [])

    def test_obsolete_readings_and_search_spellings_are_excluded(self):
        body = '''<k_ele><keb>甲</keb></k_ele>
        <k_ele><keb>乙</keb><ke_inf>search-only kanji form</ke_inf></k_ele>
        <r_ele><reb>こう</reb></r_ele>
        <r_ele><reb>かう</reb><re_inf>obsolete kana usage</re_inf></r_ele>
        <sense><field>law</field></sense>'''
        self.assertEqual(self.parse(body), [('こう', '甲')])


if __name__ == '__main__':
    unittest.main()
