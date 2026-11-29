# SPDX-License-Identifier: GPL-3.0-or-later
# OSIS i18n dictionary sync (run with: python -I tools/i18n_sync.py)
#
# Extracts every Tr() key from the sources and:
#   1. regenerates dist/SKSE/Plugins/OSIS/lang/en.json (the English display text);
#   2. reports zh-CN.json entries that are missing (new/upstream text) or orphaned (the English
#      text changed), so translations can be brought over one by one.
#
# Keys come from three shapes:
#   - Tr("literal" "pieces...")           direct call sites (adjacent literals concatenate)
#   - Tr(kName[i]) / TrItems(kName, n)    combo-item and label arrays: every element is a key
#   - Tr(kName)                           single constexpr strings (kHeader, kReloadNote)

import io, json, os, re, glob, sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "src")
LANG = os.path.join(REPO, "dist", "SKSE", "Plugins", "OSIS", "lang")


def unescape(body):
    out, i = [], 0
    simple = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"', "'": "'"}
    while i < len(body):
        c = body[i]
        if c != "\\":
            out.append(c)
            i += 1
            continue
        n = body[i + 1]
        out.append(simple.get(n, n))
        i += 2
    return "".join(out)


LIT = r'"(?:[^"\\]|\\.)*"'
TR_CALL = re.compile(r"\bTr\(\s*(" + LIT + r"(?:\s*" + LIT + r")*)\s*\)")
# I18n::FmtTr("<template>", args...) - translated format templates (their first argument is
# the key; the English fallback formats that same key, so these are dictionary keys too)
FMT_TR = re.compile(r"\bI18n::FmtTr\(\s*(" + LIT + r"(?:\s*" + LIT + r")*)\s*[,)]")
# Tr(<identifier>[...]) or TrItems(<identifier>, ...) - keys come from the named array's elements
TR_ARRAY_USE = re.compile(r"\b(?:Tr|TrItems)\(\s*(k[A-Za-z]\w*)\b")


def extract_keys():
    keys = {}
    sources = {}
    for path in glob.glob(os.path.join(SRC, "**", "*.cpp"), recursive=True):
        sources[path] = io.open(path, encoding="utf-8").read()

    def add(content, path):
        keys.setdefault(content, path)

    for path, s in sources.items():
        for m in TR_CALL.finditer(s):
            pieces = re.findall(LIT, m.group(1))
            add("".join(unescape(p[1:-1]) for p in pieces), path)
        for m in FMT_TR.finditer(s):
            pieces = re.findall(LIT, m.group(1))
            add("".join(unescape(p[1:-1]) for p in pieces), path)

    # which named arrays are used through Tr / TrItems?
    used = set()
    for s in sources.values():
        used.update(TR_ARRAY_USE.findall(s))

    for name in sorted(used):
        pattern = re.compile(r"\b" + name + r"\b[^;]*?=\s*\{([^{}]*?)\}", re.S)
        for path, s in sources.items():
            m = pattern.search(s)
            if m:
                for lit in re.findall(LIT, m.group(1)):
                    add(unescape(lit[1:-1]), path)

    # single constexpr strings referenced by Tr(<identifier>)
    ident_singles = set()
    for s in sources.values():
        ident_singles.update(re.findall(r"\bTr\(\s*(k[A-Za-z]\w*)\s*\)", s))
    for name in sorted(ident_singles):
        pattern = re.compile(r"\b" + name + r"\b[^;]*?=\s*\n?\s*((?:" + LIT + r"\s*)+);", re.S)
        for path, s in sources.items():
            m = pattern.search(s)
            if m:
                pieces = re.findall(LIT, m.group(1))
                add("".join(unescape(p[1:-1]) for p in pieces), path)

    return keys


def load(path):
    if not os.path.exists(path):
        return {}
    raw = io.open(path, encoding="utf-8").read()
    stripped = re.sub(r"^\s*//.*$", "", raw, flags=re.M)  # tolerate our // header comments
    return json.loads(stripped)


def save(path, data, header):
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(header)
        json.dump(data, f, ensure_ascii=False, indent=2, sort_keys=True)
        f.write("\n")


def main():
    keys = extract_keys()
    print(f"Tr keys in sources: {len(keys)}")

    os.makedirs(LANG, exist_ok=True)

    # 1. en.json: the English display text, identity-mapped.
    en_path = os.path.join(LANG, "en.json")
    en = load(en_path)
    en_header = (
        "// OSIS English dictionary: keys are the English source text. This file is the base layer\n"
        "// every other language overlays; edit values here to correct English without a rebuild.\n"
    )
    added = sorted(k for k in keys if k not in en)
    removed = sorted(k for k in en if k not in keys and not k.startswith("$"))
    en_new = {k: v for k, v in en.items() if k.startswith("$")}  # metadata ("$name") survives
    for k in sorted(k for k in en if k in keys):
        en_new[k] = en[k]
    for k in added:
        en_new[k] = k
    en_new = dict(sorted(en_new.items()))
    save(en_path, en_new, en_header)
    print(f"en.json: {len(en_new)} entries ({len(added)} added, {len(removed)} removed)")
    for k in removed:
        print("  REMOVED from en.json:", repr(k[:70]))

    # 2. zh-CN.json coverage report.
    zh_path = os.path.join(LANG, "zh-CN.json")
    zh = load(zh_path)
    missing = sorted(k for k in keys if k not in zh)
    orphaned = sorted(k for k in zh if k not in keys and k not in en_new and not k.startswith("$"))
    print(f"zh-CN.json: {len(zh)} entries, {len(missing)} missing, {len(orphaned)} orphaned")
    for k in missing:
        print("  MISSING:", repr(k[:100]))
    for k in orphaned:
        print("  ORPHANED (English text changed):", repr(k[:60]), "->", repr(zh[k][:40]))

    return 0


if __name__ == "__main__":
    sys.exit(main())
