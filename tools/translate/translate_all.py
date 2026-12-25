#!/usr/bin/env python3
"""
AwowLab Localization - DeepL Translation Script

Fills in the strings each locale file is missing, using the DeepL API.
A string counts as missing when its key is absent or its value is still the
English text (sync_missing.py puts English in as a placeholder). Everything a
translator has already written is kept. Format placeholders (%s, %d, %.1f%%,
etc.) are preserved.

Usage:
    1. Get a free DeepL API key from https://www.deepl.com/pro-api
    2. Put your key in deepl_api_key in awowlab.config.json at the repository root
    3. Run: python translate_all.py          # fill gaps in every locale
            python translate_all.py de_DE    # one locale
            python translate_all.py --all    # retranslate everything
            python translate_all.py --out DIR  # write drafts there instead, and
                                               # carry on from what DIR already has

The game's words ("pull", "stack", "cooldown") come from terms.csv, which is sent
to DeepL as a glossary, one language at a time: the free plan holds one glossary,
so the script removes it after each round. When DeepL is busy it waits and tries
again. Read the result before committing it: short texts without a sentence
round them are the ones it gets wrong.
"""

import argparse
import csv
import html
import re
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "release"))
import awowlab_config  # noqa: E402

try:
    import deepl
    from deepl.api_data import MultilingualGlossaryDictionaryEntries
except ImportError:
    print("Error: deepl package not installed.")
    print("Run: pip install deepl")
    sys.exit(1)


# Locale mapping: our locale code -> DeepL target language code
LOCALES = {
    "de_DE": "DE",
    "fr_FR": "FR",
    "es_MX": "ES-419",   # Latin American Spanish
    "pt_BR": "PT-BR",
    "ru_RU": "RU",
    "ko_KR": "KO",
    "zh_CN": "ZH-HANS",  # Simplified Chinese
    "zh_TW": "ZH-HANT",  # Traditional Chinese
}

# Language display names for progress output
LOCALE_NAMES = {
    "de_DE": "German",
    "fr_FR": "French",
    "es_MX": "Spanish (Mexico)",
    "pt_BR": "Portuguese (Brazil)",
    "ru_RU": "Russian",
    "ko_KR": "Korean",
    "zh_CN": "Chinese (Simplified)",
    "zh_TW": "Chinese (Traditional)",
}

# Regex to find printf-style placeholders
PLACEHOLDER_PATTERN = re.compile(
    r'%(?:'
    r'[-+0#]*'            # Flags (no space: "200% crit" is text, not "% c")
    r'(?:\d+|\*)?'        # Width
    r'(?:\.(?:\d+|\*))?'  # Precision
    r'(?:hh|h|l|ll|j|z|t|L)?'  # Length modifier
    r'[diuoxXeEfFgGaAcspn%]'   # Conversion specifier
    r')'
)


def deepl_key():
    """The DeepL key from awowlab.config.json, or exit saying where it goes."""
    try:
        key = awowlab_config.load().deepl_api_key
    except awowlab_config.ConfigError as error:
        print(f"Error: {error}")
        sys.exit(1)
    if not key:
        print("Error: no DeepL API key. Put it in deepl_api_key in awowlab.config.json")
        print("at the repository root (gitignored; never commit it).")
        sys.exit(1)
    return key


# Words DeepL has to leave alone: values filled in later, keys, names, files
KEEP = re.compile(
    r'\{\w+\}'
    r'|(?:Ctrl|Shift|Alt)\+(?:Shift\+)?[A-Z0-9,]'
    r'|/combatlog\b'
    r'|[\w/\\]*\.(?:exe|obj|json|awsnap|csv|txt)\b'
    r'|\b(?:AwowLabOverlay|AwowLab|WarcraftLogs|World of Warcraft|Battle\.net|GitHub|WoW)\b')

ABOUT = ("Interface text of AwowLab, a Windows program that replays World of Warcraft combat logs on a map, "
         "so raiders can see what happened and play better. A pull is one attempt at a boss. A cast is a spell "
         "being cast, never an actor. A class is a character class. A meter lists damage or healing per player. "
         "A mob is an enemy creature. Buttons and labels are short. ")
PARTS = {
    "mapnotes": "notes and rules that draw a boss ability's area on the map",
    "preview": "checking a saved reference pull, and a preview of each boss ability",
    "home": "the home page with recent fights",
    "benchmark": "comparing your pull with a better player's",
    "meter": "the damage and healing meter",
    "breakdown": "one player's damage or healing, spell by spell",
    "look": "how players and enemies look on the map: shapes, 3D models, colours",
    "baseline": "downloading the season's best pulls to compare against",
    "wcl": "reading reports from WarcraftLogs, where each download costs hourly points",
    "ctx": "the menu for a player or enemy that was clicked",
    "playalong": "practising a fight by pressing the keys along with the recording",
    "spells": "where each spell is shown in the replay",
    "settings": "settings",
    "classify": "giving each of a player's spells a role, such as cooldown or buff",
    "phases": "splitting a boss fight into phases",
    "mobweight": "how much damage to each kind of enemy counts",
    "cleanup": "removing old files",
    "backup": "saving settings to a file and loading them",
    "raidcd": "the raid's defensive and healing cooldowns",
    "overlay": "a small window over the game that shows live damage",
    "band": "the strip of upcoming boss casts",
    "bosscasts": "choosing which boss casts are shown",
}


def load_terms(locale_code):
    """terms.csv for one language: by key, for a whole text, and inside sentences."""
    by_key, whole, words = {}, {}, {}
    with open(Path(__file__).parent / "terms.csv", encoding="utf-8", newline="") as f:
        for row in csv.DictReader(f):
            english, value = row["english"], row[locale_code]
            if row["use"] == "key":
                by_key[english] = value
                continue
            whole[english.lower()] = value
            if row["use"] == "word":
                words[english] = value if locale_code == "de_DE" else lower_first(value)
    return by_key, whole, words


def lower_first(text):
    return text if text[:2].isupper() else text[:1].lower() + text[1:]


def protect(text):
    """Wrap everything DeepL has to leave alone in numbered, ignored tags."""
    kept = []

    def replace(match):
        kept.append(match.group(0))
        return f'<x i="{len(kept) - 1}">{match.group(0)}</x>'

    pattern = re.compile(f"{PLACEHOLDER_PATTERN.pattern}|{KEEP.pattern}")
    return pattern.sub(replace, html.escape(text, quote=False)), kept


def restore(text, kept):
    """
    The text with the kept words back in place of their tags, and the order the
    printf values came back in. That is by tag, since "%s" and "%s" look alike.
    """
    order = []

    def replace(match):
        index = int(match.group(1))
        if index >= len(kept):
            return match.group(0)
        if PLACEHOLDER_PATTERN.fullmatch(kept[index]):
            order.append(index)
        return kept[index]

    return html.unescape(re.sub(r'<x\s+i="(\d+)"\s*>.*?</x>', replace, text)), order


def problem_with(english, translated, kept, order):
    """Why a translation can't be used, or None."""
    values = [i for i, k in enumerate(kept) if PLACEHOLDER_PATTERN.fullmatch(k)]
    if sorted(order) != values or translated.count("%") != english.count("%"):
        return "lost or added a value"
    if order != values:
        return "values in another order"
    for word in set(kept):
        if translated.count(word) < 1:
            return f"lost {word}"
    if sorted(re.findall(r"\{\w+\}", english)) != sorted(re.findall(r"\{\w+\}", translated)):
        return "lost or added a {name}"
    if "<x" in translated or "</x" in translated:
        return "left a tag behind"
    return None


def parse_csv(filepath):
    """
    Parse the localization CSV file.
    Returns list of tuples: (line_type, content)
    - ("comment", "# comment text")
    - ("empty", "")
    - ("header", "key,value")
    - ("entry", (key, value))
    """
    entries = []

    with open(filepath, "r", encoding="utf-8-sig") as f:
        for line in f:
            line = line.rstrip("\r\n")

            if not line:
                entries.append(("empty", ""))
            elif line.startswith("#"):
                entries.append(("comment", line))
            elif line == "key,value":
                entries.append(("header", line))
            else:
                # Parse key,value - handle quoted values
                if "," in line:
                    comma_idx = line.index(",")
                    key = line[:comma_idx]
                    value = line[comma_idx + 1:]
                    # Remove surrounding quotes if present
                    if value.startswith('"') and value.endswith('"'):
                        value = value[1:-1].replace('""', '"')
                    entries.append(("entry", (key, value)))
                else:
                    # Malformed line, treat as comment
                    entries.append(("comment", f"# MALFORMED: {line}"))

    return entries


def existing_translations(filepath):
    """Key -> value for a locale file, or an empty dict if there is none."""
    if not filepath.exists():
        return {}
    return {key: value for line_type, content in parse_csv(filepath)
            if line_type == "entry" for key, value in [content]}


def ask_deepl(translator, texts, part, neighbours, target_lang, glossary):
    """Translate texts from one part of the app, telling DeepL what they are."""
    nearby = "; ".join(neighbours)[:900]
    options = dict(
        source_lang="EN", target_lang=target_lang, preserve_formatting=True, tag_handling="xml",
        ignore_tags=["x"], split_sentences="nonewlines", model_type="prefer_quality_optimized",
        formality="prefer_more" if target_lang in ("FR", "RU") else "prefer_less",
        context=f"{ABOUT}This part: {PARTS.get(part, part)}. Texts beside it: {nearby}",
    )
    return [r.text for r in translator.translate_text(texts, glossary=glossary, **options)]


def when_not_busy(ask):
    """ask(), again after a wait when DeepL has too much to do, for about three minutes in all."""
    for wait in (5, 15, 30, 60, 60, None):
        try:
            return ask()
        except (deepl.TooManyRequestsException, deepl.ConnectionException):
            if wait is None:
                raise
            time.sleep(wait)


def translate_entries(entries, translator, target_lang, locale_code, existing, glossary):
    """
    Return (entries, problems): the English entries with each value replaced by
    the translation in `existing`, by terms.csv, or by a new one from DeepL. One
    that would break the text it goes into stays English and is a problem.
    """
    by_key, whole, _ = load_terms(locale_code)
    values, wanted, problems = {}, {}, []
    for line_type, content in entries:
        if line_type != "entry":
            continue
        key, english = content
        kept = existing.get(key)
        if (kept and kept != english) or not english:
            values[key] = kept or english
        elif key in by_key:
            values[key] = by_key[key]
        elif english.lower() in whole:
            value = whole[english.lower()]
            values[key] = lower_first(value) if english[0].islower() and locale_code != "de_DE" else value
        elif not re.search(r"[A-Za-z]{2}", KEEP.sub("", PLACEHOLDER_PATTERN.sub("", english))):
            values[key] = english   # nothing to translate: "%d MB", "Ctrl+O"
        else:
            wanted.setdefault(key.split(".")[0], []).append((key, english))

    jobs = [(part, texts[i:i + 40], [t for _, t in texts[:60]])
            for part, texts in wanted.items() for i in range(0, len(texts), 40)]
    try:
        for part, texts, neighbours in jobs:
            protected = [protect(english) for _, english in texts]
            replies = when_not_busy(lambda: ask_deepl(translator, [p for p, _ in protected], part, neighbours,
                                                      target_lang, glossary))
            for (key, english), (_, kept), reply in zip(texts, protected, replies):
                text, order = restore(reply, kept)
                why = problem_with(english, text, kept, order)
                values[key] = english if why else text
                if why:
                    problems.append((key, english, text, why))
    except deepl.DeepLException as error:
        print(f"  {locale_code}: stopped early, the rest stays English: {error}")

    return [(t, (c[0], values.get(c[0], c[1])) if t == "entry" else c) for t, c in entries], problems


def write_csv(entries, filepath, locale_code):
    """Write translated entries to CSV file."""
    # Get language name for header
    lang_name = LOCALE_NAMES.get(locale_code, locale_code)

    with open(filepath, "w", encoding="utf-8", newline="") as f:
        # Write header comment
        f.write(f"# AwowLab Localization - {lang_name}\n")
        f.write("# Machine translated with DeepL - community review welcome\n")
        f.write("# Format: key,value\n")
        f.write("# Lines starting with # are comments\n")
        f.write("key,value\n")
        f.write("\n")

        # Skip original header section (first 4 lines typically)
        skip_header = True

        for line_type, content in entries:
            if line_type == "header":
                skip_header = False
                continue  # Skip original header, we wrote our own

            if skip_header and line_type in ("comment", "empty"):
                continue  # Skip original file header comments

            if line_type == "empty":
                f.write("\n")
            elif line_type == "comment":
                f.write(f"{content}\n")
            elif line_type == "entry":
                key, value = content
                # Quote value if it contains commas or quotes
                if "," in value or '"' in value:
                    value = '"' + value.replace('"', '""') + '"'
                f.write(f"{key},{value}\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("locales", nargs="*", help="locales to fill (default: all)")
    parser.add_argument("--all", action="store_true", help="translate everything again, discarding edits")
    parser.add_argument("--out", type=Path, help="write the files here instead, to look at first")
    parser.add_argument("--only", help="only keys that start with this, for a trial")
    args = parser.parse_args()
    unknown = [a for a in args.locales if a not in LOCALES]
    if unknown:
        parser.error(f"unknown locale: {', '.join(unknown)} (known: {', '.join(LOCALES)})")

    lang_dir = Path(__file__).resolve().parent.parent.parent / "AwowLab" / "data" / "lang"
    out_dir = args.out or lang_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    entries = parse_csv(lang_dir / "en_US.csv")
    if args.only:
        entries = [e for e in entries if e[0] != "entry" or e[1][0].startswith(args.only)]
    english = dict(e[1] for e in entries if e[0] == "entry")
    translator = deepl.DeepLClient(deepl_key())
    before = translator.get_usage().character
    print(f"DeepL: {before.count:,} of {before.limit:,} characters used this month")

    def fill(locale_code, glossary):
        existing = {} if args.all else existing_translations(lang_dir / f"{locale_code}.csv")
        if args.out and not args.all:   # carry on from an earlier run that was cut short
            existing |= {k: v for k, v in existing_translations(out_dir / f"{locale_code}.csv").items()
                         if v != english.get(k)}
        done, problems = translate_entries(entries, translator, LOCALES[locale_code], locale_code, existing, glossary)
        write_csv(done, out_dir / f"{locale_code}.csv", locale_code)
        return problems

    # The free plan keeps one glossary, which holds each language once: both
    # kinds of Chinese are "ZH", so they take turns
    codes = args.locales or list(LOCALES)
    rounds = [[c for c in codes if c != "zh_TW"], [c for c in codes if c == "zh_TW"]]
    for codes in filter(None, rounds):
        glossary = translator.create_multilingual_glossary("AwowLab terms", [
            MultilingualGlossaryDictionaryEntries("EN", LOCALES[c].split("-")[0], load_terms(c)[2]) for c in codes])
        try:
            with ThreadPoolExecutor(max_workers=2) as pool:
                for code, problems in zip(codes, pool.map(lambda c: fill(c, glossary), codes)):
                    print(f"{code}: written, {len(problems)} left in English")
                    for problem in problems:
                        print("  {0} | {3} | {1} | {2}".format(*problem))
        finally:
            translator.delete_multilingual_glossary(glossary)

    after = translator.get_usage().character
    print(f"DeepL: {after.count - before.count:,} characters used, {after.limit - after.count:,} left this month")


if __name__ == "__main__":
    main()
