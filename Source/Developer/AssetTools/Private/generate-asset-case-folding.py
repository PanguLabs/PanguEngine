"""生成部署逻辑路径使用的 Unicode 大小写折叠与规范分解数据。"""

from pathlib import Path
from urllib.request import urlopen


VERSION = "17.0.0"
DATA_URL = f"https://www.unicode.org/Public/{VERSION}/ucd/CaseFolding.txt"
NORMALIZATION_URL = f"https://www.unicode.org/Public/{VERSION}/ucd/UnicodeData.txt"
LICENSE_URL = "https://www.unicode.org/license.txt"


def write_case_folding(directory):
    with urlopen(DATA_URL, timeout=30) as source:
        source_text = source.read().decode("utf-8")

    ranges = []
    for line in source_text.splitlines():
        entry = line.partition("#")[0].strip()
        if not entry:
            continue
        code, status, mapping, _ = entry.split(";")
        if status.strip() not in {"C", "S"}:
            continue
        codepoint = int(code, 16)
        delta = int(mapping, 16) - codepoint
        if ranges:
            first, last, stride, previous_delta = ranges[-1]
            gap = codepoint - last
            if delta == previous_delta and (gap == stride or (first == last and gap in {1, 2})):
                ranges[-1] = first, codepoint, gap, delta
                continue
        ranges.append((codepoint, codepoint, 1, delta))

    lines = [
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "namespace pg::asset::detail",
        "{",
        "struct AssetCaseFoldRange",
        "{",
        "    char32_t First;",
        "    char32_t Last;",
        "    char32_t Stride;",
        "    std::int32_t Delta;",
        "};",
        "",
        f"// Unicode {VERSION} 简单大小写折叠（C/S）。由 generate-asset-case-folding.py 生成。",
        "// 许可见同目录 AssetCaseFolding.LICENSE。",
        "// clang-format off",
        "inline constexpr auto kAssetCaseFoldRanges = std::to_array<AssetCaseFoldRange>({",
    ]
    lines.extend(
        f"    {{.First = 0x{first:04X}, .Last = 0x{last:04X}, .Stride = {stride}, .Delta = {delta}}},"
        for first, last, stride, delta in ranges
    )
    lines.extend(["});", "// clang-format on", "} // namespace pg::asset::detail", ""])
    (directory / "AssetCaseFolding.h").write_text("\n".join(lines), encoding="utf-8", newline="\n")


def write_normalization(directory):
    with urlopen(NORMALIZATION_URL, timeout=30) as source:
        records = source.read().decode("utf-8").splitlines()

    classes = []
    decompositions = {}
    for record in records:
        code, _, _, combining_class, _, decomposition, *_ = record.split(";")
        codepoint = int(code, 16)
        combining_class = int(combining_class)
        if combining_class:
            if classes and (classes[-1][1] + 1, classes[-1][2]) == (codepoint, combining_class):
                classes[-1] = classes[-1][0], codepoint, combining_class
            else:
                classes.append((codepoint, codepoint, combining_class))
        if decomposition and not decomposition.startswith("<"):
            decompositions[codepoint] = [int(value, 16) for value in decomposition.split()]

    def fully_decompose(codepoint):
        if codepoint not in decompositions:
            return f"\\U{codepoint:08X}"
        return "".join(fully_decompose(value) for value in decompositions[codepoint])

    lines = [
        "#pragma once",
        "",
        "#include <array>",
        "#include <string_view>",
        "",
        "namespace pg::asset::detail",
        "{",
        "struct AssetCombiningClass",
        "{",
        "    char32_t First;",
        "    char32_t Last;",
        "    unsigned int Class;",
        "};",
        "",
        "struct AssetDecomposition",
        "{",
        "    char32_t Codepoint;",
        "    std::u32string_view Mapping;",
        "};",
        "",
        f"// Unicode {VERSION} 规范分解数据。由 generate-asset-case-folding.py 生成。",
        "// 许可见同目录 AssetCaseFolding.LICENSE。",
        "// clang-format off",
        "inline constexpr auto kAssetCombiningClasses = std::to_array<AssetCombiningClass>({",
    ]
    lines.extend(
        f"    {{.First = 0x{first:04X}, .Last = 0x{last:04X}, .Class = {value}}},"
        for first, last, value in classes
    )
    lines.extend(["});", "", "inline constexpr auto kAssetDecompositions = std::to_array<AssetDecomposition>({"])
    lines.extend(
        f'    {{.Codepoint = 0x{code:04X}, .Mapping = U"{fully_decompose(code)}"}},'
        for code in decompositions
    )
    lines.extend(["});", "// clang-format on", "} // namespace pg::asset::detail", ""])
    (directory / "AssetUnicodeNormalization.h").write_text("\n".join(lines), encoding="utf-8", newline="\n")


def main():
    directory = Path(__file__).resolve().parents[3] / "Runtime/Foundation/Public/Detail"
    write_case_folding(directory)
    write_normalization(directory)
    with urlopen(LICENSE_URL, timeout=30) as license_source:
        (directory / "AssetCaseFolding.LICENSE").write_bytes(license_source.read())


if __name__ == "__main__":
    main()
