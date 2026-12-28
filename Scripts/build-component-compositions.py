#!/usr/bin/env python3
"""Build ComponentCompositions.db, the table behind Ctrl+/ (木木 -> 林).

Usage: Scripts/build-component-compositions.py LEXICON.db OUT.db

The parts come from Packaging/ComponentCompositions. compositions maps the readings of a character's
parts to the characters they form, likeliest first, each preceded by its own reading. characters maps
the parts themselves, for Traditional Mandarin, where each part is picked. readings holds up to two
readings of each character formed, likeliest first, shown above the list.

Extension B characters, which the lexicon keeps in a table of their own, are formed but are never parts.
"""
import collections
import itertools
import os
import pathlib
import sqlite3
import sys

IDS_PATH = (pathlib.Path(__file__).resolve().parent.parent /
            "Packaging/ComponentCompositions/ids_babelstone.txt")

FORMS = {}
for row in """氵水 氺水 亻人 扌手 忄心 㣺心 艹草 艹艸 䒑草 ⺮竹 𥫗竹 灬火 犭犬 衤衣 礻示 飠食 饣食
糹糸 纟糸 釒金 钅金 訁言 讠言 刂刀 罒网 罒四 ⺼肉 爫爪 𤣩玉 𤣩王 牜牛 ⻊足 𧾷足 ⺌小 覀西 攵攴 攵文
疒病 宀冖 辶走 ⻌走 廴走 彳行 冫冰 阝阜 阝邑 阝耳 阝都 丬床 爿床 囗口 勹包 卩耳 虍虎 髟長 豸貓
𦍌羊 ⺶羊 旡既""".split():
    FORMS.setdefault(row[0], []).append(row[1:])

ARITY = {chr(c): 2 for c in range(0x2FF0, 0x2FFC)}
ARITY.update({"⿲": 3, "⿳": 3, "⿼": 2, "⿽": 2, "⿾": 1, "⿿": 1, "㇯": 2})


def parse(text):
    at = 0

    def node():
        nonlocal at
        c = text[at]
        at += 1
        if c == "{":  # an unencoded part
            at = text.index("}", at) + 1
            return None
        if c in ARITY:
            return tuple(node() for _ in range(ARITY[c]))
        return c

    tree = node()
    if at != len(text):
        raise ValueError(text)
    return tree


def main(lexicon_path, out_path):
    lexicon = sqlite3.connect(pathlib.Path(lexicon_path).resolve().as_uri() + "?mode=ro", uri=True)
    readings = collections.defaultdict(dict)
    usage = collections.Counter()
    for q, word, p in lexicon.execute("SELECT qstring, current, probability FROM unigrams"):
        if p >= 0 or len(q) != 2 * len(word):
            continue
        if len(word) == 1 and word >= "\u3400":
            readings[word][q] = max(p, readings[word].get(q, -99))
        for c in word:
            usage[c] += 10**p

    extension = collections.defaultdict(dict)
    for q, c in lexicon.execute('SELECT key, value FROM "ExtensionB-bpmf"'):
        if c not in readings:
            extension[c][q] = -99

    trees = {}
    with open(IDS_PATH, encoding="utf-8") as lines:
        for line in lines:
            fields = line.rstrip("\n").split("\t")
            for text in [fields[1]] + [t for t in "".join(fields[2:3]).split(";") if t]:
                try:
                    trees.setdefault(fields[0], []).append(parse(text))
                except (ValueError, IndexError):
                    pass

    def spell(tree):
        if tree is None:
            return []
        if isinstance(tree, str):
            return [(c,) for c in [tree] + FORMS.get(tree, []) if c in readings]
        parts = [spell(t) for t in tree]
        return [sum(p, ()) for p in itertools.product(*parts)] if all(parts) else []

    # a reading more likely means its commoner characters: 木木 is 林 before 相
    heard = collections.Counter()
    for c in readings:
        for q, p in readings[c].items():
            heard[q] += 10**p

    formed = {**readings, **extension}
    # Smart Mandarin puts a character under a reading the lexicon can type
    typed = {c: max((q for q in formed[c] if q in heard), key=formed[c].get, default=None) for c in formed}
    rows = collections.defaultdict(dict)
    characters = collections.defaultdict(set)
    for target in formed:
        spellings = set()
        for tree in trees.get(target, []):
            spellings.update(spell(tree))
            if isinstance(tree, tuple):
                # any of the parts opened, or all of them: 𧮦 is 誩誩, which people spell 言言言言
                opened = [[p] + trees.get(p, []) if isinstance(p, str) else [p] for p in tree]
                for parts in itertools.product(*opened):
                    spellings.update(spell(parts))
        for parts in spellings:
            if 2 <= len(parts) <= 4:
                characters["".join(parts)].add(target)
                if typed[target] is None:
                    continue
                for key in itertools.product(*(readings[c] for c in parts)):
                    found = rows["".join(key)]
                    score = usage[target]
                    for c, q in zip(parts, key):
                        score *= 10**readings[c][q] / heard[q]
                    found[target] = max(score, found.get(target, 0))

    # 林 from 木木, and 𩼣 from Extension B: a lexicon or parts file that changed shape must stop the build
    wood = max(readings["木"], key=readings["木"].get) if readings["木"] else ""
    if (len(rows) < 100000 or "林" not in rows[wood * 2] or "林" not in characters["木木"] or
            "𩼣" not in characters["魚過"] or "𧮦" not in characters["言言言言"]):
        sys.exit("only %d keys, or 林, 𩼣 or 𧮦 is missing: not writing %s" % (len(rows), out_path))

    if os.path.exists(out_path):
        os.remove(out_path)
    out = sqlite3.connect(out_path)
    out.execute("CREATE TABLE compositions (key TEXT PRIMARY KEY, value TEXT NOT NULL)")
    out.executemany(
        "INSERT INTO compositions VALUES (?, ?)",
        ((key, "".join(typed[c] + c
                       for c in sorted(found, key=lambda c: (-found[c], c))))
         for key, found in sorted(rows.items())))
    out.execute("CREATE TABLE characters (key TEXT PRIMARY KEY, value TEXT NOT NULL)")
    out.executemany("INSERT INTO characters VALUES (?, ?)",
                    ((key, "".join(sorted(found, key=lambda c: (-usage[c], c))))
                     for key, found in sorted(characters.items())))
    out.execute("CREATE TABLE readings (key TEXT PRIMARY KEY, value TEXT NOT NULL)")
    out.executemany("INSERT INTO readings VALUES (?, ?)",
                    ((c, "".join(sorted(formed[c], key=lambda q: (-formed[c][q], q))[:2]))
                     for c in sorted(set().union(*characters.values()))))
    out.commit()
    out.execute("VACUUM")
    out.close()
    print("%d readings, %d part runs, %d bytes" % (len(rows), len(characters), os.path.getsize(out_path)))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
