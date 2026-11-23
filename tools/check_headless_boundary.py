#!/usr/bin/env python3
"""Fail the build when a headless target reaches for the GUI.

docs/architecture.md states the rule this script enforces:

    Headless targets must not include wxWidgets or call wxGetApp().

A convention that is only written down is not a boundary. Every source file in
this project used to begin with `#include "pch.hpp"`, a single precompiled
header that pulled in wxWidgets, all of boost and every GUI panel, so nothing
prevented a service from calling `wxGetApp()`. The header was split in two, and
this check is what keeps the split real.

The headless file set is read out of CMakeLists.txt rather than hard-coded, so
adding a source to a headless target automatically puts it under the rule.

Run directly, or as the `WindowsHelper.HeadlessBoundary` test:

    python tools/check_headless_boundary.py
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SRC_ROOT = REPO_ROOT / "src"
CMAKELISTS = REPO_ROOT / "CMakeLists.txt"

# The GUI-free library targets. Anything they compile is subject to the rule.
HEADLESS_TARGETS = (
    "windowshelper_protocols",
    "windowshelper_automation",
    "windowshelper_platform",
    "windowshelper_persistence",
    # The five layers that used to be one windowshelper_services target.
    "windowshelper_core",
    "windowshelper_desktop",
    "windowshelper_io",
    "windowshelper_can",
    "windowshelper_modbus",
    "windowshelper_mqtt",
)

# The composition root and the GUI half of the precompiled header are allowed to
# know about wxWidgets - that is their job. Everything else under src/ that is
# not in src/gui/ or src/plugins/ is headless and gets checked.
EXEMPT_PATHS = {
    Path("src/WindowsHelper.cpp"),
    Path("src/WindowsHelper.hpp"),
    Path("src/ExceptionHandler.cpp"),
    Path("src/pch.hpp"),
    Path("src/pch.cpp"),
}

Rule = tuple[str, re.Pattern[str], str]

RULES: tuple[Rule, ...] = (
    (
        "wx-include",
        re.compile(r'^\s*#\s*include\s*[<"]wx/'),
        "includes a wxWidgets header",
    ),
    (
        "wxgetapp",
        re.compile(r"\bwxGetApp\s*\("),
        "calls wxGetApp()",
    ),
    (
        "app-type",
        re.compile(r"\b(MyApp|MyFrame)\b"),
        "names a GUI application type (MyApp/MyFrame)",
    ),
    (
        "gui-header",
        re.compile(r'^\s*#\s*include\s*"(?:\.\./)*(?:gui|plugins)/'),
        "includes a header from src/gui/ or src/plugins/",
    ),
    (
        "gui-pch",
        re.compile(r'^\s*#\s*include\s*"(?:\.\./)*pch\.hpp"'),
        'includes the GUI precompiled header (use "pch_core.hpp")',
    ),
)


def strip_comments(text: str) -> str:
    """Blank out comments, preserving line structure.

    Replacing rather than deleting keeps line numbers accurate, so a violation
    can be reported at the line the author actually has to edit. Comments are
    excluded because the architecture notes throughout this codebase discuss
    wxGetApp() and MyFrame by name while describing why a service must not use
    them - flagging those would train people to ignore this check.

    String literals are tracked but kept verbatim: the two include rules match
    against a quoted path, so blanking string contents would silently disable
    them. A quoted literal that happens to contain a banned identifier is rare
    enough to be worth the false positive.
    """
    out: list[str] = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""

        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue

        if ch == "/" and nxt == "*":
            out.append("  ")
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            out.append("  ")
            i += 2
            continue

        if ch in ('"', "'"):
            # Consume the literal verbatim. Tracking it matters so that a '//'
            # or '/*' inside a string is not mistaken for a comment opener.
            quote = ch
            out.append(ch)
            i += 1
            while i < n and text[i] != quote:
                if text[i] == "\\" and i + 1 < n:
                    out.append(text[i : i + 2])
                    i += 2
                    continue
                out.append(text[i])
                i += 1
            if i < n:
                out.append(quote)
                i += 1
            continue

        out.append(ch)
        i += 1

    return "".join(out)


def headless_sources() -> set[Path]:
    """The .cpp files CMake compiles into the headless targets."""
    if not CMAKELISTS.is_file():
        sys.exit(f"error: {CMAKELISTS} not found")

    text = CMAKELISTS.read_text(encoding="utf-8")
    sources: set[Path] = set()

    for target in HEADLESS_TARGETS:
        pattern = re.compile(
            r"add_library\s*\(\s*" + re.escape(target) + r"\s+STATIC(.*?)\)",
            re.DOTALL,
        )
        match = pattern.search(text)
        if not match:
            sys.exit(
                f"error: no 'add_library({target} STATIC ...)' in CMakeLists.txt. "
                "Update HEADLESS_TARGETS in this script if the target was renamed."
            )
        for raw in re.findall(r"[\w./\\-]+\.(?:cpp|c)\b", match.group(1)):
            sources.add(Path(raw.replace("\\", "/")))

    return sources


def headless_headers() -> set[Path]:
    """Headers under src/ that a headless target may include.

    Headers are not listed in CMake, so they are taken by location: everything
    under src/ except the GUI, panel plugins and the named exemptions.
    """
    headers: set[Path] = set()
    for path in SRC_ROOT.rglob("*"):
        if path.suffix not in (".hpp", ".h"):
            continue
        rel = path.relative_to(REPO_ROOT)
        if rel.parts[1] in ("gui", "plugins"):
            continue
        headers.add(rel)
    return headers


def check_file(rel: Path) -> list[str]:
    absolute = REPO_ROOT / rel
    try:
        raw = absolute.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        return [f"{rel}: could not be read ({exc})"]

    findings: list[str] = []
    for lineno, line in enumerate(strip_comments(raw).splitlines(), start=1):
        for name, pattern, description in RULES:
            if pattern.search(line):
                findings.append(f"{rel}:{lineno}: [{name}] {description}")
    return findings


# --- service-lookup ratchet ------------------------------------------------
#
# docs/architecture.md calls the remaining CSingleton and wxGetApp() calls "a
# legacy compatibility seam ... not the pattern for new business logic". A seam
# that nothing measures only ever widens, so the counts are pinned here.
#
# The rule is one-directional. Lowering a budget after removing call sites is
# the point. Raising one is not: if a change needs a new lookup, inject the
# collaborator instead - CmdExecutorPanel shows what that looks like.
LOOKUP_BUDGETS = {
    "::Get()": 32,
    "wxGetApp()": 15,
}

LOOKUP_PATTERNS = {
    "::Get()": re.compile(r"::Get\(\)"),
    "wxGetApp()": re.compile(r"\bwxGetApp\(\)"),
}


def count_lookups():
    """Count service lookups across src/, comments excluded."""
    counts = {name: 0 for name in LOOKUP_BUDGETS}
    for path in sorted(SRC_ROOT.rglob("*")):
        if path.suffix not in (".cpp", ".hpp", ".h"):
            continue
        try:
            text = strip_comments(path.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError):
            continue
        for name, pattern in LOOKUP_PATTERNS.items():
            counts[name] += len(pattern.findall(text))
    return counts


def check_lookup_budgets():
    findings = []
    for name, actual in sorted(count_lookups().items()):
        budget = LOOKUP_BUDGETS[name]
        if actual > budget:
            findings.append(
                "%s: %d call sites, budget %d. Inject the collaborator rather than "
                "looking it up; see docs/architecture.md." % (name, actual, budget))
        elif actual < budget:
            findings.append(
                "%s: down to %d from %d - lower LOOKUP_BUDGETS in "
                "tools/check_headless_boundary.py to %d so the gain is held."
                % (name, actual, budget, actual))
    return findings


def main() -> int:
    candidates = (headless_sources() | headless_headers()) - EXEMPT_PATHS

    missing = sorted(p for p in candidates if not (REPO_ROOT / p).is_file())
    if missing:
        for path in missing:
            print(f"error: {path} is listed in CMakeLists.txt but does not exist")
        return 1

    findings: list[str] = []
    for rel in sorted(candidates):
        findings.extend(check_file(rel))

    budget_findings = check_lookup_budgets()

    if findings:
        print("Headless boundary violations:\n")
        for finding in findings:
            print(f"  {finding}")
        print(
            f"\n{len(findings)} violation(s). Headless targets must stay GUI-free; "
            "see docs/architecture.md. Move the behaviour into the headless target "
            "and inject the narrowest interface it needs, or keep the code in "
            "windowshelper_gui."
        )

    if budget_findings:
        print("\nService-lookup budget:\n")
        for finding in budget_findings:
            print(f"  {finding}")

    if findings or budget_findings:
        return 1

    print(f"Headless boundary OK - {len(candidates)} files checked.")
    print("Service-lookup budget OK - " + ", ".join(
        f"{name} {value}" for name, value in sorted(LOOKUP_BUDGETS.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
