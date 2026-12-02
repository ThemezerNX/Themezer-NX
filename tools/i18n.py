#!/usr/bin/env python3
"""Keeps the translations in themezer-nx/romfs/lang/ in step with the app's English texts.

The keys are the string literals in tr("..."), trf("...", ...), trIn("...", language), trn("one", "other", count, ...) and an error's
themezer::trError("...", ...) in themezer-nx/source/ (see core/strings.hpp), both arms of a ternary included; a trn's key is its other form, and its
value in a translation is an array of the language's plural forms (core/plural.hpp).

    python3 tools/i18n.py check   fails on a text missing from a language, a stale key, a "{}" too many or too few,
                                  plural arrays of the wrong length, a tr() of something that isn't a literal, and on
                                  English left in the code outside tr() (make -C themezer-nx/desktop test runs it)
    python3 tools/i18n.py sync    writes each language's file with the keys in the order the code has them: missing
                                  ones empty (the app shows the English), stale ones dropped

English that is never shown (file names, the API's words, what's sent to the developers) is told apart from shown text
by where it is: in a call of NOT_SHOWN, in a file of ENGLISH_FILES, or on a line with, or after a line with, the comment
"// i18n: English".
"""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "themezer-nx" / "source"
LANG = ROOT / "themezer-nx" / "romfs" / "lang"
# core/strings.cpp's codes, and how many plural forms each has (pl, tr and uk only from the Language setting)
LANGUAGES = {"ja": 1, "fr": 2, "de": 2, "it": 2, "es": 2, "zh-Hans": 1, "ko": 1, "nl": 2, "pt": 2, "pt-BR": 2, "ru": 3, "zh-Hant": 1,
             "pl": 3, "tr": 2, "uk": 3}

# files with no text the user sees: the log, the autopilot of development builds, formats, others' code
ENGLISH_FILES = (
    "libs/",
    "core/",
    "sys/log.cpp",
    "sys/session_watch.cpp",
    "app/autopilot.cpp",
    "app/config.cpp",
    "domain/autopilot_script.cpp",
    "domain/report.cpp",
    "domain/session.cpp",
    "domain/names.cpp",
    "domain/library.cpp",
    "domain/installed.cpp",
    "domain/outdated.cpp",
    "domain/error.hpp",
    "gfx/",
    "services/local.cpp",
)
# calls whose texts are never shown: the log, file names, the API's and the system's
NOT_SHOWN = {
    "info", "warn", "error", "phase", "fopen", "mkdir", "unlink", "rename", "remove", "rmdir", "opendir", "stat",
    "access", "storageError", "string", "number", "get", "find", "rfind", "starts_with", "ends_with", "contains",
    "static_assert", "getenv", "fputs", "envSetNextLoad", "load", "readFile", "latest", "curl_easy_setopt",
    "SDL_CreateWindow", "SDL_GL_GetProcAddress",
}
MARKER = "// i18n: English"

TOKEN = re.compile(
    r'(?P<comment>//[^\n]*|/\*.*?\*/)|(?P<string>"(?:[^"\\\n]|\\.)*")|(?P<char>\'(?:[^\'\\\n]|\\.)+\')'
    r"|(?P<name>[A-Za-z_]\w*)|(?P<space>\s+)|(?P<other>.)",
    re.S,
)
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", '"': '"', "'": "'", "\\": "\\", "?": "?"}


def unescape(literal):
    def one(match):
        if match.group(1) not in ESCAPES:
            raise ValueError(f"unsupported escape \\{match.group(1)}")
        return ESCAPES[match.group(1)]

    return re.sub(r"\\(.)", one, literal[1:-1])


def tokens(text):
    """(kind, value, line) of the code, without comments and spaces, and the lines that have the marker."""
    line, out, marked = 1, [], set()
    for match in TOKEN.finditer(text):
        kind = match.lastgroup
        if kind == "comment" and match.group().startswith(MARKER):
            marked.update((line, line + 1))
        elif kind not in ("comment", "space"):
            out.append((kind, match.group(), line))
        line += match.group().count("\n")
    return out, marked


def arguments(toks, start):
    """The token lists of a call's arguments, from the token after its "(", and the index after its ")"."""
    args, current, depth, i = [], [], 0, start
    while i < len(toks):
        kind, value, _ = toks[i]
        if kind == "other" and value in "([{":
            depth += 1
        elif kind == "other" and value in ")]}":
            if depth == 0:
                args.append(current)
                return args, i + 1
            depth -= 1
        elif kind == "other" and value == "," and depth == 0:
            args.append(current)
            current = []
            i += 1
            continue
        current.append(toks[i])
        i += 1
    raise ValueError("unclosed call")


def literal(arg):
    """The text of adjacent string literals ("a" "b" is "ab"), or None when the argument is something else."""
    if not arg or any(kind != "string" for kind, _, _ in arg):
        return None
    return "".join(unescape(value) for _, value, _ in arg)


def texts(arg):
    """The literals an argument can be: itself, or both arms of `condition ? "a" : "b"`; None for anything else."""
    if (text := literal(arg)) is not None:
        return [text]
    question = next((i for i, (_, value, _) in enumerate(arg) if value == "?"), None)
    if question is None:
        return None
    colon = question + 1
    while colon < len(arg) and arg[colon][0] == "string":
        colon += 1
    yes, no = literal(arg[question + 1 : colon]), literal(arg[colon + 1 :])
    if colon < len(arg) and arg[colon][1] == ":" and yes is not None and no is not None:
        return [yes, no]
    return None


def sources():
    return sorted(p for p in SOURCE.rglob("*") if p.suffix in (".cpp", ".hpp") and p.stem != "strings")


def is_call(toks, i, names):
    """Whether toks[i] is a call of one of names, as tz's own (not a member, nor another namespace's)."""
    kind, value, _ = toks[i]
    if kind != "name" or value not in names or i + 1 >= len(toks) or toks[i + 1][1] != "(":
        return False
    if i >= 1 and toks[i - 1][1] in (".", "->"):
        return False
    if i >= 2 and toks[i - 1][1] == ":" and toks[i - 2][1] == ":":
        return i >= 3 and toks[i - 3][1] in ("tz", "themezer")
    return True


def extract():
    """{key: {"plural": bool, "one": str, "where": [file:line]}} in the order of the code, and the errors."""
    keys, errors = {}, []
    for path in sources():
        toks, marked = tokens(path.read_text(encoding="utf-8"))
        for i, (_, value, line) in enumerate(toks):
            if not is_call(toks, i, ("tr", "trf", "trn", "trPlural", "trError", "trIn")):
                continue
            if i and toks[i - 1][0] == "name" and toks[i - 1][1] != "return":  # its declaration, not a call
                continue
            where = f"{path.relative_to(ROOT)}:{line}"
            args, _ = arguments(toks, i + 2)
            if line in marked and literal(args[0]) is None:  # passes on a caller's key, as trError() does
                continue
            if value in ("trn", "trPlural"):
                one, other = (literal(args[0]), literal(args[1])) if len(args) >= 3 else (None, None)
                if one is None or other is None:
                    errors.append(f"{where}: trn() needs literals for its one and other forms")
                    continue
                found = [(other, True, one)]
            else:
                found = [(text, False, None) for text in texts(args[0]) or []]
                if not found:
                    errors.append(f"{where}: {value}() of something that isn't a literal, which can't be translated")
            for text, plural, one in found:
                entry = keys.setdefault(text, {"plural": plural, "one": one, "where": []})
                if entry["plural"] != plural:
                    errors.append(f"{where}: {text!r} is both a plural and a plain text")
                entry["where"].append(where)
    return keys, errors


def words(text):
    """Whether a literal reads as text for a person: two words, or a capitalised one ("Back"), not a path or a URL."""
    if "/" in text and " " not in text or "://" in text or text.startswith(("romfs:", "sdmc:")):
        return False
    if re.search(r"[{}$_=]", text):  # GraphQL, JSON
        return False
    return bool(
        re.search(r"[A-Za-z]{2,}", text) and " " in text
        or re.fullmatch(r"\W*([A-Z][a-z]+|OK)\W*", text)
    )


def without_test_code(text):
    """The code without what only the desktop build and development builds have (#ifdef TZ_DESKTOP or TZ_DEVTOOLS up to
    its #else or #endif), its lines kept."""
    out, skipping, depth = [], False, 0
    for line in text.split("\n"):
        directive = line.strip()
        if skipping:
            if directive.startswith("#if"):
                depth += 1
            elif directive.startswith("#endif") and depth:
                depth -= 1
            elif directive.startswith(("#endif", "#else", "#elif")):
                skipping = False
            out.append("")
            continue
        if re.match(r"#\s*ifdef\s+(TZ_DESKTOP|TZ_DEVTOOLS)\b", directive):
            skipping, depth = True, 0
        out.append(line)
    return "\n".join(out)


def english():
    """file:line: text of each literal that reads as text and isn't in a tr(), and isn't marked as never shown."""
    found = []
    for path in sources():
        relative = path.relative_to(SOURCE).as_posix()
        if relative.startswith(ENGLISH_FILES):
            continue
        toks, marked = tokens(without_test_code(path.read_text(encoding="utf-8")))
        # the calls the token is in: their names, None for parentheses that aren't a call
        calls = []
        for i, (kind, value, line) in enumerate(toks):
            if value == "(":
                name = toks[i - 1][1] if i and toks[i - 1][0] == "name" else None
                # std::string("...") is a text, the API's string(node, "name") isn't
                calls.append("std::" + name if name and i >= 4 and toks[i - 4][1] == "std" else name)
            elif value == ")" and calls:
                calls.pop()
            if kind != "string" or line in marked:
                continue
            # the innermost call decides, std::string() and plain parentheses aside
            call = next((c for c in reversed(calls) if c and not c.startswith("std::")), None)
            if call in ("tr", "trf", "trn", "trPlural", "trError", "trIn") or call in NOT_SHOWN:
                continue
            if toks[i - 1][1] == "include":
                continue
            if toks[i - 1][1] == "=" and toks[i - 2][1] in "=!":  # a comparison: what something is, not a text
                continue
            text = unescape(value)
            if words(text):
                found.append(f"{path.relative_to(ROOT)}:{line}: {text!r} isn't in a tr()")
    return found


def placeholders(text):
    return text.count("{}")


def load(path):
    def no_duplicates(pairs):
        seen = {}
        for key, value in pairs:
            if key in seen:
                raise ValueError(f"{key!r} is there twice")
            seen[key] = value
        return seen

    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=no_duplicates)


def check():
    keys, errors = extract()
    errors += english()
    for code, forms in LANGUAGES.items():
        path = LANG / f"{code}.json"
        name = path.relative_to(ROOT)
        if not path.exists():
            errors.append(f"{name} is missing: run tools/i18n.py sync")
            continue
        try:
            translations = load(path)
        except ValueError as error:
            errors.append(f"{name}: {error}")
            continue
        for key, value in translations.items():
            where = f"{name}: {key!r}"
            if key not in keys:
                errors.append(f"{where} isn't in the code any more: run tools/i18n.py sync")
                continue
            if keys[key]["plural"]:
                if not isinstance(value, list) or len(value) != forms or not all(isinstance(t, str) for t in value):
                    errors.append(f"{where} isn't an array of {code}'s {forms} plural forms")
                    continue
                texts_ = value
            elif isinstance(value, str):
                texts_ = [value]
            else:
                errors.append(f"{where} isn't a text")
                continue
            for text in texts_:
                if text and placeholders(text) != placeholders(key):
                    errors.append(f"{where}: {text!r} has {placeholders(text)} {{}} instead of {placeholders(key)}")
            if not all(texts_):
                errors.append(f"{where} isn't translated")
        for key in keys:
            if key not in translations:
                errors.append(f"{name}: {key!r} is missing: run tools/i18n.py sync, then translate it")
    for error in errors:
        print(error, file=sys.stderr)
    if not errors:
        print(f"i18n: {len(keys)} texts, translated in all {len(LANGUAGES)} languages")
    return 1 if errors else 0


def sync():
    keys, errors = extract()
    for error in errors:
        print(error, file=sys.stderr)
    LANG.mkdir(parents=True, exist_ok=True)
    for code, forms in LANGUAGES.items():
        path = LANG / f"{code}.json"
        old = load(path) if path.exists() else {}
        new = {}
        for key, entry in keys.items():
            value = old.get(key)
            if entry["plural"]:
                if not isinstance(value, list) or len(value) != forms:
                    value = [""] * forms
            elif not isinstance(value, str):
                value = ""
            new[key] = value
        path.write_text(json.dumps(new, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return 1 if errors else 0


if __name__ == "__main__":
    command = sys.argv[1] if len(sys.argv) > 1 else ""
    if command not in ("check", "sync"):
        sys.exit(__doc__)
    sys.exit(check() if command == "check" else sync())
