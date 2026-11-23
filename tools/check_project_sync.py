#!/usr/bin/env python3
"""Fail the build when the two build systems disagree about the source list.

ADR-0004 keeps CMake and MSBuild as equal citizens: CMake drives CI and the
headless test targets, WindowsHelper.sln opens the host and plugins in Visual Studio.
Only CMake was ever built by CI, so the project file was free to drift, and it
did - nine sources reached CMake targets without ever being added to MSBuild, so
the native build ADR-0004 promises had not linked since Phase 5. A convention no
test enforces is the one that drifts.

Three ways the halves come apart, in decreasing order of how loudly they fail:

  sources   A .cpp in one build system and not the other. The MSBuild link
            fails, or CMake compiles code MSBuild never sees.

  pch       WindowsHelper.vcxproj forces /Yu"pch.hpp" on every ClCompile, so a
            source that does not include that header needs an explicit
            <PrecompiledHeader>NotUsing</PrecompiledHeader> or MSBuild stops at
            C1010. CMake's precompiled header is per-target, so Ninja builds a
            headless source happily and only MSBuild breaks - which is the drift
            nobody notices until they open the solution.

  listing   Headers carry no build semantics, but a header missing from the
            project (or from the .filters tree) is invisible in the IDE, which
            is the whole reason the project file is maintained by hand.

Run directly, or as the `WindowsHelper.ProjectSync` test:

    python tools/check_project_sync.py
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CMAKELISTS = REPO_ROOT / "CMakeLists.txt"
LIBS_CMAKELISTS = REPO_ROOT / "libs" / "CMakeLists.txt"
VCXPROJ = REPO_ROOT / "WindowsHelper.vcxproj"
PLUGIN_PROPS = REPO_ROOT / "WindowsHelper.PanelPlugins.props"
FILTERS = REPO_ROOT / "WindowsHelper.vcxproj.filters"

# The CMake targets that add up to what the Visual Studio solution builds: the
# executable, the plugins, the GUI library, the headless libraries and the vendored C
# under libs/. Test-only targets are deliberately absent - MSBuild builds the
# application, and the test suites are CMake's alone.
APP_LIBRARIES = (
    "windowshelper_protocols",
    "windowshelper_automation",
    "windowshelper_platform",
    "windowshelper_core",
    "windowshelper_desktop",
    "windowshelper_io",
    "windowshelper_can",
    "windowshelper_modbus",
    "windowshelper_mqtt",
    "windowshelper_protocol_servers",
    "windowshelper_persistence",
)
APP_MODULES = ("WindowsHelperCan", "WindowsHelperModbus", "WindowsHelperMqtt", "WindowsHelperProtocolServers")

# Source lists CMake keeps in variables rather than in the add_library() call.
APP_SOURCE_VARIABLES = (
    "WINDOWSHELPER_SOURCES",
    "WINDOWSHELPER_GUI_SOURCES",
    "WINDOWSHELPER_PLUGIN_GUI_SOURCES",
)

# The vendored third-party target, declared in libs/CMakeLists.txt with paths
# relative to that directory.
VENDORED_TARGET = "windowshelper_protocol"

# Sources one build system needs and the other cannot have.
#
# src/pch.cpp is the /Yc translation unit that creates MSBuild's precompiled
# header. CMake generates its own, per target, so a file whose only job is to
# build a PCH would be compiled for nothing.
VCXPROJ_ONLY_SOURCES = {"src/pch.cpp"}

# Directories whose headers belong in the project file. libs/ is vendored and
# already fully listed; the rule is here to catch new work under src/.
HEADER_ROOTS = ("src",)


def read(path: Path) -> str:
    if not path.is_file():
        sys.exit(f"error: {path} not found")
    # Both project files are written by Visual Studio, which stamps a BOM.
    return path.read_text(encoding="utf-8-sig")


def sources_in_block(block: str) -> set[str]:
    """The .c/.cpp paths named inside one CMake call, normalised to /."""
    return {raw.replace("\\", "/") for raw in re.findall(r"[\w./\\-]+\.(?:cpp|c)\b", block)}


def cmake_sources() -> set[str]:
    """The sources CMake compiles into the application."""
    text = read(CMAKELISTS)
    sources: set[str] = set()

    targets = [(name, "STATIC") for name in APP_LIBRARIES]
    targets += [(name, "MODULE") for name in APP_MODULES]
    for target, kind in targets:
        match = re.search(
            rf"add_library\s*\(\s*{re.escape(target)}\s+{kind}(.*?)\)",
            text,
            re.DOTALL,
        )
        if not match:
            sys.exit(
                f"error: no 'add_library({target} {kind} ...)' in CMakeLists.txt."
            )
        sources |= sources_in_block(match.group(1))

    for variable in APP_SOURCE_VARIABLES:
        # set() declares the list; list(APPEND) is how the platform-specific
        # sources join it, so both spellings have to be read.
        blocks = re.findall(
            r"(?:set|list\s*\(\s*APPEND)\s*\(?\s*" + re.escape(variable) + r"(.*?)\n\s*\)",
            text,
            re.DOTALL,
        )
        if not blocks:
            sys.exit(
                f"error: no 'set({variable} ...)' in CMakeLists.txt. "
                "Update APP_SOURCE_VARIABLES in this script if the variable was renamed."
            )
        for block in blocks:
            sources |= sources_in_block(block)

    libs_text = read(LIBS_CMAKELISTS)
    match = re.search(
        r"add_library\s*\(\s*" + re.escape(VENDORED_TARGET) + r"\s+STATIC(.*?)\)",
        libs_text,
        re.DOTALL,
    )
    if not match:
        sys.exit(
            f"error: no 'add_library({VENDORED_TARGET} STATIC ...)' in libs/CMakeLists.txt. "
            "Update VENDORED_TARGET in this script if the target was renamed."
        )
    # Declared relative to libs/, listed from the repository root in MSBuild.
    sources |= {f"libs/{path}" for path in sources_in_block(match.group(1))}

    return sources


def vcxproj_compile_items(path: Path) -> dict[str, str]:
    """Each ClCompile source in an MSBuild file, mapped to its metadata.

    The body is what carries <PrecompiledHeader>, so the two rules that need the
    project file read it once between them.
    """
    text = read(path)
    items: dict[str, str] = {}
    for match in re.finditer(
        r'<ClCompile\s+Include="([^"]+)"\s*(?:/>|>(.*?)</ClCompile>)', text, re.DOTALL
    ):
        for source in match.group(1).split(";"):
            items[source.strip().replace("\\", "/")] = match.group(2) or ""
    return items


def project_items(text: str) -> set[str]:
    """Every ClCompile and ClInclude path in a project or filters file."""
    return {
        path.replace("\\", "/")
        for path in re.findall(r'<Cl(?:Compile|Include)\s+Include="([^"]+)"', text)
    }


def tracked_headers() -> set[str]:
    """Headers under HEADER_ROOTS, taken from git rather than the filesystem.

    Asking git keeps build trees, vendored checkouts and scratch files out of
    the answer without this script having to know their names.
    """
    patterns = [f"{root}/**/*.hpp" for root in HEADER_ROOTS]
    patterns += [f"{root}/**/*.h" for root in HEADER_ROOTS]
    patterns += [f"{root}/*.hpp" for root in HEADER_ROOTS]
    patterns += [f"{root}/*.h" for root in HEADER_ROOTS]
    result = subprocess.run(
        ["git", "ls-files", "--", *patterns],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        sys.exit(f"error: git ls-files failed: {result.stderr.strip()}")
    return set(result.stdout.split())


def check_sources(compile_items: set[str]) -> list[str]:
    cmake = cmake_sources()
    msbuild = compile_items - VCXPROJ_ONLY_SOURCES

    findings = []
    for path in sorted(cmake - msbuild):
        findings.append(
            f"{path}: CMake compiles it, MSBuild does not - add a <ClCompile> entry"
        )
    for path in sorted(msbuild - cmake):
        findings.append(
            f"{path}: MSBuild compiles it, CMake does not - "
            "add it to the matching target in CMakeLists.txt"
        )
    return findings


def check_precompiled_headers(compile_items: dict[str, str]) -> list[str]:
    """Every source MSBuild compiles without pch.hpp must say NotUsing."""
    findings = []
    for path, body in sorted(compile_items.items()):
        absolute = REPO_ROOT / path
        if not absolute.is_file():
            findings.append(f"{path}: listed in WindowsHelper.vcxproj but does not exist")
            continue
        try:
            text = absolute.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            findings.append(f"{path}: could not be read ({exc})")
            continue

        includes_pch = re.search(r'^\s*#\s*include\s*"pch\.hpp"', text, re.MULTILINE) is not None
        marked_not_using = "NotUsing" in body

        if not includes_pch and not marked_not_using:
            findings.append(
                f"{path}: does not include \"pch.hpp\", so MSBuild's forced /Yu stops at "
                "C1010 - give the <ClCompile> a <PrecompiledHeader>NotUsing</PrecompiledHeader>"
            )
        elif includes_pch and marked_not_using:
            findings.append(
                f'{path}: includes "pch.hpp" yet is marked NotUsing - drop the override '
                "so it uses the precompiled header like its neighbours"
            )
    return findings


def check_listing() -> list[str]:
    listed = project_items(read(VCXPROJ))
    filtered = project_items(read(FILTERS))

    findings = []
    for path in sorted(tracked_headers() - listed):
        findings.append(
            f"{path}: tracked header missing from WindowsHelper.vcxproj - "
            "add a <ClInclude> entry so it appears in the IDE"
        )
    for path in sorted(listed - filtered):
        findings.append(
            f"{path}: in WindowsHelper.vcxproj but not in WindowsHelper.vcxproj.filters - "
            "it lands outside the folder tree in Visual Studio"
        )
    for path in sorted(filtered - listed):
        findings.append(
            f"{path}: filed in WindowsHelper.vcxproj.filters but not in WindowsHelper.vcxproj"
        )
    return findings


def main() -> int:
    host_items = vcxproj_compile_items(VCXPROJ)
    plugin_items = vcxproj_compile_items(PLUGIN_PROPS)
    compile_items = host_items.keys() | plugin_items.keys()

    groups = (
        ("Source lists", check_sources(compile_items)),
        ("Precompiled header", check_precompiled_headers(host_items) + check_precompiled_headers(plugin_items)),
        ("Project listing", check_listing()),
    )

    total = sum(len(findings) for _, findings in groups)
    if total:
        for title, findings in groups:
            if not findings:
                continue
            print(f"{title}:\n")
            for finding in findings:
                print(f"  {finding}")
            print()
        print(
            f"{total} finding(s). ADR-0004 keeps CMakeLists.txt and WindowsHelper.vcxproj "
            "(plus its .filters) describing the same application; a change to one is a "
            "change to all three."
        )
        return 1

    print(f"Project sync OK - {len(compile_items)} sources in both build systems.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
