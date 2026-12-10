"""检查第一方预处理指令中对平台宏的存在性判断。"""

from bisect import bisect_right
import os
from pathlib import Path
import re
import sys


# 在逻辑行上识别指令，保留字符偏移以便诊断指向原始源码行。
LEXEME = re.compile(
    r'//[^\n]*|/\*.*?(?:\*/|\Z)|'
    r"(?:\d|\.\d)(?:[eEpP][+-]|[\w.]|'[\w])*|"
    r'R"(?P<delimiter>[^\s()\\]{0,16})\(.*?\)(?P=delimiter)"|'
    r'"(?:\\.|[^"\\\n])*"|'
    r"'(?:\\.|[^'\\\n])*'",
    re.DOTALL,
)
DIRECTIVE = re.compile(r'^[ \t\v\f]*(?:#|%:)[ \t\v\f]*(if|ifdef|ifndef|elif|elifdef|elifndef)\b(.*)$')
MACRO = r'(PG_PLATFORM_\w+)\b'
DEFINED = re.compile(r'\bdefined\b\s*(?:\(\s*)?' + MACRO)
EXISTS = re.compile(r'\s*' + MACRO)


def diagnostics(source, path):
    if "PG_PLATFORM_" not in source and "\\" not in source:
        return []
    parts = []
    starts = []
    offset = 0
    for line in source.splitlines(keepends=True):
        starts.append(offset)
        part = re.sub(r"\\[ \t\v\f]*\n$", "", line)
        parts.append(part)
        offset += len(part)

    def mask(match):
        token = match.group()
        fill = " " if token.startswith("/") else "@"
        return fill * len(token)

    masked = LEXEME.sub(mask, "".join(parts))
    messages = []
    offset = 0
    for line in masked.split("\n"):
        directive = DIRECTIVE.match(line)
        if directive:
            kind, condition = directive.groups()
            if kind in ("if", "elif"):
                uses = DEFINED.finditer(condition)
            else:
                first = EXISTS.match(condition)
                uses = [first] if first else []
            for use in uses:
                position = offset + directive.start(2) + use.start(1)
                number = bisect_right(starts, position)
                messages.append(f"{path}:{number}: 对 {use[1]} 应按值判断")
        offset += len(line) + 1
    return messages


def scan_directory(relative):
    name = relative.name.lower()
    return (not name.startswith((".", "build-"))
            and name not in {"build", "cmakefiles", "vcpkg_installed"}
            and relative != Path("Source/ThirdParty"))


def source_files(root):
    suffixes = {".h", ".hh", ".hpp", ".hxx", ".inl", ".cc", ".cpp", ".cxx", ".mm"}
    for folder, directories, files in os.walk(root):
        directory = Path(folder)
        directories[:] = [name for name in directories
                          if scan_directory(directory.relative_to(root) / name)
                          and not (directory / name).is_symlink()]
        for filename in files:
            path = directory / filename
            source = path.with_suffix("") if path.suffix == ".in" else path
            if source.suffix.lower() in suffixes:
                yield path


def check_examples():
    for name in ("Build", "build-debug", "CMakeFiles", "vcpkg_installed"):
        assert not scan_directory(Path("Projects/OriginGame") / name)
    assert not scan_directory(Path("Source/ThirdParty"))
    assert scan_directory(Path("Tests/Toolchain/ThirdParty"))
    path = Path("Example.cpp")
    for directive in ("ifdef", "ifndef", "elifdef", "elifndef"):
        messages = diagnostics(f"\n# {directive} PG_PLATFORM_ANDROID\n", path)
        assert messages == [f"{path}:2: 对 PG_PLATFORM_ANDROID 应按值判断"], messages

    for condition in ("defined(PG_PLATFORM_APPLE)", "defined PG_PLATFORM_APPLE",
                      "defined /*说明*/ ( PG_PLATFORM_APPLE )"):
        messages = diagnostics("#if OTHER || \\\n " + condition + "\n", path)
        assert messages == [f"{path}:2: 对 PG_PLATFORM_APPLE 应按值判断"], messages

    for split in ("/* 注释\n*/ ", "\\  \n"):
        messages = diagnostics("#ifdef " + split + "PG_PLATFORM_WINDOWS\n", path)
        assert messages == [f"{path}:2: 对 PG_PLATFORM_WINDOWS 应按值判断"], messages

    valid = '''#if PG_PLATFORM_WINDOWS && !PG_PLATFORM_ANDROID
#elif PG_PLATFORM_IOS
#ifdef __ANDROID__
auto count = 1'000; /* comment's first line
#ifdef PG_PLATFORM_WINDOWS
*/
// #ifdef PG_PLATFORM_ANDROID
/* 注释
#ifdef PG_PLATFORM_MACOS
*/
auto text = "#ifdef PG_PLATFORM_LINUX";
auto raw = R"tag(
#ifdef PG_PLATFORM_APPLE
)tag";
#define PG_PLATFORM_TEST 0
'''
    assert diagnostics(valid, path) == []


if __name__ == "__main__":
    check_examples()
    root = Path(__file__).resolve().parents[2]
    failures = []
    for path in source_files(root):
        failures.extend(diagnostics(path.read_text(encoding="utf-8-sig"), path.relative_to(root)))
    for failure in failures:
        print(failure, file=sys.stderr)
    sys.exit(bool(failures))
