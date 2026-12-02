import importlib.util
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

spec = importlib.util.spec_from_file_location('coverage_dictionary', Path(__file__).parents[1] / 'scripts/build_coverage_dictionary.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CoverageDictionaryTests(unittest.TestCase):
    def test_modern_inflections_match_independent_examples(self):
        cases = [
            ('のむ', '飲む', 'v5m', 'のみ', '飲み'),
            ('のむ', '飲む', 'v5m', 'のまなかった', '飲まなかった'),
            ('のむ', '飲む', 'v5m', 'のませられました', '飲ませられました'),
            ('かく', '書く', 'v5k', 'かけば', '書けば'),
            ('かく', '書く', 'v5k', 'かける', '書ける'),
            ('およぐ', '泳ぐ', 'v5g', 'およいだ', '泳いだ'),
            ('いく', '行く', 'v5k-s', 'いった', '行った'),
            ('とう', '問う', 'v5u-s', 'とうて', '問うて'),
            ('くださる', '下さる', 'v5aru', 'ください', '下さい'),
            ('たべる', '食べる', 'v1', 'たべ', '食べ'),
            ('たべる', '食べる', 'v1', 'たべられる', '食べられる'),
            ('きょうりょく', '協力', 'vs', 'きょうりょくした', '協力した'),
            ('くる', '来る', 'vk', 'きました', '来ました'),
            ('くる', '来る', 'vk', 'こない', '来ない'),
            ('いい', '良い', 'adj-ix', 'よかった', '良かった'),
            ('いい', '良い', 'adj-ix', 'よさそう', '良さそう'),
            ('ない', '無い', 'adj-i', 'なさそう', '無さそう'),
            ('すくない', '少ない', 'adj-i', 'すくなそう', '少なそう'),
            ('よい', '良い', 'adj-ix', 'よさそう', '良さそう'),
            ('する', '為る', 'vs-i', 'できる', '出来る'),
            ('する', '為る', 'vs-i', 'する', '為る'),
            ('する', '為る', 'vs-i', 'しました', '為ました'),
            ('いず', '出ず', 'v2d-s', 'いでず', '出でず'),
            ('あり', '有', 'vr', 'ある', '有る'),
            ('ぬ', '寝', 'v2n-s', 'ねず', '寝ず'),
            ('ふ', '経', 'v2h-s', 'へず', '経ず'),
            ('うる', '得る', 'v2a-s', 'えぬ', '得ぬ'),
            ('なさる', '為さる', 'v5aru', 'なさり', '為さり'),
            ('なさる', '為さる', 'v5aru', 'なさいます', '為さいます'),
            ('あいする', '愛する', 'vs-s', 'あいさない', '愛さない'),
            ('あいする', '愛する', 'vs-s', 'あいせる', '愛せる'),
            ('くる', '来る', 'vk', 'きません', '来ません'),
            ('くる', '来る', 'vk', 'こなくて', '来なくて'),
            ('たべる', '食べる', 'v1', 'たべたら', '食べたら'),
            ('ある', '有る', 'v5r-i', 'ない', 'ない'),
            ('たかい', '高い', 'adj-i', 'たかくない', '高くない'),
            ('しずか', '静か', 'adj-na', 'しずかだった', '静かだった'),
            ('おく', '起く', 'v2k-k', 'おきず', '起きず'),
            ('たずぬ', '尋ぬ', 'v2n-s', 'たずぬる', '尋ぬる'),
            ('かく', '書く', 'v4k', 'かかず', '書かず'),
            ('しぬ', '死ぬ', 'vn', 'しぬる', '死ぬる'),
            ('あり', '有り', 'vr', 'あれども', '有れども'),
            ('うる', '得る', 'v2a-s', 'えず', '得ず'),
        ]
        for reading, word, pos, expected_reading, expected_word in cases:
            with self.subTest(word=word, pos=pos, form=expected_word):
                self.assertIn((expected_reading, expected_word), module.forms(reading, word, pos))

    def test_irregulars_do_not_generate_regular_mistakes(self):
        for reading, word, pos, bad in [
            ('いく', '行く', 'v5k-s', ('いいた', '行いた')),
            ('くる', '来る', 'vk', ('くた', '来た')),
            ('ある', '有る', 'v5r-i', ('あらない', '有らない')),
            ('いい', '良い', 'adj-ix', ('いかった', '良かった')),
            ('すくない', '少ない', 'adj-i', ('すくなさそう', '少なさそう')),
            ('する', '為る', 'vs-i', ('できる', '為きる')),
        ]:
            self.assertNotIn(bad, module.forms(reading, word, pos))
        self.assertIsNone(module.forms('っつ', 'っつ', 'v-unspec'))

    def test_reading_and_sense_restrictions_prevent_false_pairs(self):
        e = ET.fromstring('''<entry><k_ele><keb>開く</keb></k_ele><k_ele><keb>空く</keb></k_ele>
            <r_ele><reb>ひらく</reb><re_restr>開く</re_restr></r_ele>
            <r_ele><reb>あく</reb></r_ele>
            <sense><pos>godan</pos><stagk>開く</stagk><stagr>ひらく</stagr></sense></entry>''')
        self.assertEqual(list(module.jmdict_pairs(e, {'godan': 'v5k'})), [('ひらく', '開く', {'v5k'})])

    def test_search_only_and_no_kanji_forms_are_not_crossed(self):
        e = ET.fromstring('''<entry><k_ele><keb>亜</keb><ke_inf>search-kanji</ke_inf></k_ele>
            <r_ele><reb>ア</reb><re_nokanji /></r_ele><r_ele><reb>ああ</reb><re_inf>search-kana</re_inf></r_ele>
            <sense><pos>noun</pos></sense></entry>''')
        self.assertEqual(list(module.jmdict_pairs(e, {'search-kanji': 'sK', 'search-kana': 'sk', 'noun': 'n'})), [('あ', 'ア', {'n'})])


if __name__ == '__main__':
    unittest.main()
