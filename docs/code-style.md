# Code style

Formatting is mechanical and lives in [`.clang-format`](../.clang-format).
Naming is not mechanical, so it is written down here.

## Formatting

The `.clang-format` values were measured against the existing tree rather than
picked from a preset, so running clang-format on a file you are already editing
should produce a small diff, not a rewrite.

```bash
clang-format -i path/to/File.cpp
```

**The tree has deliberately not been reformatted wholesale.** A repo-wide pass
touches every one of the 244 source files and roughly 37,000 lines, which makes
review impossible and conflicts with anything in flight. When you do want to do
it, do it as one commit on a quiet branch and record it so `git blame` skips it:

```bash
git ls-files '*.cpp' '*.hpp' | xargs clang-format -i
```

Then put that commit's full SHA in `.git-blame-ignore-revs`, one per line, and
tell git to use it:

```bash
git config blame.ignoreRevsFile .git-blame-ignore-revs
```

Until then, the 29 tab-indented files stay as they are. Reformat a file when you
are changing it substantially anyway, not as a standalone commit.

## Naming

Three member-naming conventions currently coexist: 334 distinct `m_PascalCase`
members, 181 `m_snake_case`, and a tail of bare `snake_case`. Single classes mix
all three — `ModbusEntryHandler` has `m_slaveId`, `m_Holding`, `auto_send` and
`tx_frame_cnt` side by side. Methods vary too: `getBranchNameByID` sits next to
`GetSelectedDevice`.

New and touched code uses:

| Kind | Convention | Example |
| --- | --- | --- |
| Type (class, struct, enum) | `PascalCase` | `ModbusEntryHandler` |
| Interface / port | `I` + `PascalCase` | `ICanTransport` |
| Free function, method | `PascalCase` | `ResolveAddress` |
| Private/protected data member | `m_` + `camelCase` | `m_slaveId` |
| Public data member | `camelCase`, no prefix | `frameId` |
| Local variable, parameter | `snake_case` | `frame_id` |
| Constant, `constexpr` | `k` + `PascalCase` | `kFrameIdMask` |
| Enum constant | `PascalCase` | `SavedFileKind::Screenshot` |
| Macro | `SCREAMING_SNAKE_CASE` | `MAX_ISOTP_FRAME_LEN` |
| File | `PascalCase.cpp` / `.hpp` | `CanEntryHandler.cpp` |

`m_` marks a member, so it belongs on members that are part of a class's own
state and not on ones the outside world already addresses by name. A public data
member is a design smell in its own right — see the encapsulation work in
[`architecture.md`](architecture.md) — so treat needing the "public member" row
as a hint that the member should be private with an accessor instead.

### Renaming

Do not bulk-rename. A rename commit that touches a file you are not otherwise
changing costs review attention and blame history and buys nothing that day.
Rename the members of a class when you are already restructuring that class,
and rename the whole class's members together so it ends up internally
consistent rather than half-converted.

## Service lookup

A class gets its collaborators through its constructor. It does not fetch them.

```cpp
// no
void CanSenderPanel::RefreshTx()
{
    std::unique_ptr<CanEntryHandler>& handler = wxGetApp().can_entry;
    ...
}

// yes
CmdExecutorPanelBase::CmdExecutorPanelBase(wxWindow* parent, ICmdExecutor& executor);
```

`CSingleton::Get()` and `wxGetApp()` are a legacy seam, not the pattern for new
code. `tools/check_headless_boundary.py` pins how many call sites exist and
fails the build if the number goes **up**. If a change needs a new lookup, the
answer is to inject the collaborator instead.

The check also fails when the count goes **down**, telling you the new number to
write into `LOOKUP_BUDGETS`. That is deliberate: a reduction that nobody records
is a reduction somebody can silently undo.

Do not schedule a bulk conversion. Converting every call site at once is a
rewrite with no test net under it. Convert a class when you are already changing
it for another reason, and lower the budget in the same commit.

The panel clusters have been taken: `ModbusDataPanel`, `ModbusLogPanel`,
`ModbusSpecialRegisterPanel`, `ModbusMasterPanel`, `CanPanel` and its three
subpanels, `DidPanel`, `AlarmPanel` and `TimeTrackerPanel` all receive their
handler through the constructor, which took `wxGetApp()` from 125 call sites to
28. Most of what is left is `MyFrame` passing those services into `CreatePage`,
which is the composition seam doing its job, plus `GetTopWindow`, `CallAfter`,
and `TrayIcon` and `CanUdsRawDialog`, which are the next ones worth taking.

Injecting a panel's collaborator usually means injecting its helper classes too:
`ModbusItemPanel` and `TimeTrackerGrid` both reached for the service their owning
panel now holds. Prefer passing the narrow thing - `TimeTrackerGrid::AddRow`
takes an hourly rate, not a `TimeTracker`.

## Parsing numbers

Do not call `std::stoi`, `std::stof`, `std::stoull` or their siblings. They throw
on input they cannot parse, and roughly half of this project's numeric parsing
starts at a wxWidgets grid cell or dialog field the user can type anything into,
inside an event handler with no catch above it.

`utils::TryParse<T>` in [`utils/NumberParsing.hpp`](../src/utils/NumberParsing.hpp)
returns `std::optional<T>`. It parses at `T`'s width, range-checks the result,
and rejects trailing input, so `"12G"` is not silently `0x12`. Use
`utils::ParseOr<T>(text, fallback)` where the whole error handling is "keep what
was there before".

`utils::stoi<T>` still exists and still throws. It is for settings values only:
`boost::property_tree::ini_parser` does not strip an inline comment, so
`Enable = 0 # Toggle TCP server` arrives as the whole string, and a settings read
has to take the leading number. `Settings::LoadSettings` catches per binding and
reports which key failed, which is the right shape for a malformed settings file
and the wrong one for a grid cell.

That header deliberately includes nothing but the standard library. The
dependency-free core build compiles no source that reaches Boost, so anything a
core test needs to exercise has to stay clear of it.

## Comments

The prevailing style in this codebase is to explain *why*, especially where the
current shape replaced a worse one — see the "Resolved design violations" table
in [`architecture.md`](architecture.md). Keep that. A comment restating the code
is noise; a comment saying which bug the code prevents stops someone reverting
it by accident.

`// !\brief` marks a doc comment. Plain `//` and `/* */` are ordinary comments.
