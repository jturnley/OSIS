# SPDX-License-Identifier: GPL-3.0-or-later
# OSIS i18n dictionary sync (run with: python -I tools/i18n_sync.py)
#
# Extracts every key from the sources (the English source text) and reports, for each
# language dictionary in dist/SKSE/Plugins/OSIS/lang/, the entries that are MISSING
# (new/upstream text to translate) or ORPHANED (the English text changed, old
# translations stale) - the translator's changelog after every merge.
#
# Keys come from four shapes:
#   - Tr("literal" "pieces...")           direct call sites (adjacent literals concatenate)
#   - I18n::FmtTr("<template>", args)     translated format templates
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

    # Every language dictionary in lang/ (en.json is not one: English is the source keys).
    dictionaries = sorted(
        p for p in glob.glob(os.path.join(LANG, "*.json")) if os.path.basename(p) != "en.json"
    )
    if not dictionaries:
        print("no language dictionaries found in", LANG)

    for path in dictionaries:
        code = os.path.splitext(os.path.basename(path))[0]
        data = load(path)
        missing = sorted(k for k in keys if k not in data)
        orphaned = sorted(k for k in data if k not in keys and not k.startswith("$"))
        print(f"{code}.json: {len(data)} entries, {len(missing)} missing, {len(orphaned)} orphaned")
        for k in missing:
            print("  MISSING:", repr(k[:100]))
        for k in orphaned:
            print("  ORPHANED (English text changed):", repr(k[:60]), "->", repr(data[k][:40]))

    return 0


if __name__ == "__main__":
    sys.exit(main())
