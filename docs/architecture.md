# Architecture

WindowsHelper is being migrated from a single wxWidgets executable to small,
testable libraries. The CMake build currently exposes these production targets:

| Target | Responsibility | GUI-free |
| --- | --- | --- |
| `windowshelper_protocols` | CAN codecs, ISO-TP support, Modbus client, sensor parsing | Yes |
| `windowshelper_persistence` | SQLite-backed repositories and storage | Yes |
| `windowshelper_automation` | Backup core, script launch policy, string/macro logic | Yes |
| `windowshelper_platform` | Standard filesystem, process, and clock adapters | Yes |
| `windowshelper_core` | Settings, logging, macros, backup, database, commands | Yes |
| `windowshelper_desktop` | Screen capture, idle/anti-lock, image recognition, alarms | Yes |
| `windowshelper_io` | Serial, TCP, HID transports and the sensor pipeline | Yes |
| `windowshelper_can` | CAN devices, entry handling, DID/UDS | Yes |
| `windowshelper_modbus` | Modbus polling, frame log, serial master | Yes |
| `WindowsHelper::Services` | Umbrella over the five above, for consumers that want all of them | Yes |
| `windowshelper_gui` | wxWidgets panels, dialogs, frames, and tray UI | No |

The `WindowsHelper` executable is the composition root, and now contains only
that: `WindowsHelper.cpp` (wiring) and `ExceptionHandler.cpp` (the crash
dialog). It constructs the real platform adapters, registers the settings
bindings and the hotkey chain, and injects them into the application services.

This used to be a convention rather than a fact: every source file began with
`#include "pch.hpp"`, a single precompiled header that pulled in wxWidgets, all
of boost and every GUI panel, so nothing prevented a service from calling
`wxGetApp()`. The header is split in two - `pch_core.hpp` for the standard
library, boost and platform headers, `pch.hpp` for the GUI half - and
`tools/check_headless_boundary.py` runs as the `WindowsHelper.HeadlessBoundary`
test, failing the build if a headless target reaches wxWidgets, `MyApp`,
`MyFrame`, a `gui/` header or `pch.hpp`. It takes the headless file set from the
`add_library(... STATIC ...)` blocks in `CMakeLists.txt`, so adding a source to a
headless target puts it under the rule automatically, and it strips comments
first - the notes throughout this codebase name `wxGetApp()` and `MyFrame` while
explaining why a service must not use them.

```mermaid
flowchart TD
    app["WindowsHelper executable<br/>composition root"] --> gui["windowshelper_gui<br/>wxWidgets adapters"]
    app --> protocols["windowshelper_protocols<br/>CAN, ISO-TP, Modbus, TCP, sensors"]
    app --> persistence["windowshelper_persistence<br/>SQLite repositories"]
    app --> automation["windowshelper_automation<br/>backup, scripts, macros"]
    app --> platform["windowshelper_platform<br/>filesystem, process, clock"]

    gui --> protocols
    gui --> persistence
    gui --> automation
    gui --> platform

    ports["src/interface<br/>narrow ports and event sinks"]
    automation -.-> ports
    persistence -.-> ports
    platform -.-> ports
    gui -.-> ports

    sqlite[("SQLite")]
    os["Windows / POSIX APIs"]
    devices["CAN, serial, HID, TCP devices"]
    persistence --> sqlite
    platform --> os
    protocols --> devices
```

## Dependency boundaries

The small interfaces in `src/interface` are the stable dependency direction:

- `ICanTransport` decouples CAN behavior from `CanSerialPort`. `CanEntryHandler`
  receives it in its constructor, and ISO-TP now supports callbacks per link.
- `ISerialTransport` is the minimal serial lifecycle. The broader legacy
  `ISerialPort` extends it together with the separate configuration interfaces.
- `ICommandRunner` and `IFileSystem` are injected into `ScriptLaunchService`;
  `IScriptCommandResolver` supplies its extensible interpreter policy, and
  `CmdExecutor` receives the command runner and `ICommandTextResolver`.
- `IClock` supplies monotonic time to CAN scheduling and recording.
- `IDatabase` remains the persistence boundary used by repositories.
- `ITimeTrackerStorage` keeps time-tracker behavior independent of SQLite;
  `MyApp` injects the `TimeTrackerStorage` adapter.
- `ICanEventSink`, `IBackupEventSink`, and `IModbusEventSink` keep application
  behavior independent from wxWidgets notifications.
- `ICanDeviceFactory` selects the CAN framing strategy. CAN devices return
  decoded frames through a callback and never call the transport singleton, and
  `ICanDevice::DecodeReceivedBytes` takes a `std::span` rather than the
  transport's `std::mutex&`: buffering and locking belong to the transport.
- `ISettingsBinding` is how a subsystem owns its block of `settings.ini`. Load
  and save sit next to each other in the class that owns the values, so a new
  key is one edit instead of three unchecked ones; `Settings` only walks the
  bindings the composition root registered.
- `IHotkeyHandler` plus `HotkeyRegistry` are the global hotkey chain. One list
  answers both "which feature handles this press" and "which keys are already
  reserved", so the two cannot drift apart.
- `INotificationSink` is the route from a service to the user. `IClipboard`,
  `IBackupFileSystem` and `TerminalHotkey`'s registrar are the other GUI-owned
  capabilities services receive rather than reach for.
- `IModbusValueObserver` and `IModbusLogView` were one `IModbusHelper`;
  `IModbusDeviceCatalog` is the multi-device capability a loader may or may not
  have, instead of three methods every loader had to pretend to implement.
- `GraphGenerator` returns an owning `GraphData` value. It never mutates
  `Sensors` from its worker thread, so the sensor/database/graph dependency is
  one-way and cross-thread publication is explicit.

Tests link the same headless library targets as production. Fakes implement the
interfaces directly; no test-only conditional compilation is used.

## Runtime and concurrency flow

Workers own I/O and parsing. They publish owning values or typed notifications;
only the UI thread touches wxWidgets controls.

```mermaid
sequenceDiagram
    participant Device as Device adapters
    participant Worker as I/O worker
    participant Core as Headless service
    participant Sink as Typed event sink
    participant UI as wxWidgets UI thread
    participant Store as Repository

    Device->>Worker: bytes
    Worker->>Core: bounded span or string_view
    Core-->>Worker: decoded owning value
    Worker->>Store: persistence command
    Worker->>Sink: typed result
    Sink->>UI: CallAfter(notification)
    UI->>UI: mutate controls
    Note over Worker,UI: Workers never retain widget pointers or mutate controls directly
```

## Enforced boundary rules

- Headless targets must not include wxWidgets or call `wxGetApp()`.
- `MyApp::OnInit()` chooses concrete adapters; services receive the narrowest
  useful interface through construction.
- Workers transfer owning values or closed notification variants across thread
  boundaries. GUI mutation is marshalled with `CallAfter`.
- Wire data is parsed from bounded spans or string views. No parser relies on a
  trailing NUL or reinterprets byte storage as an integer.
- New behavior belongs in a headless target first; the GUI remains an adapter.

[ADR-0005](adr/0005-retire-csingleton.md) records how a singleton is retired and
what the eleven that remain are waiting on. The `CSingleton`/`wxGetApp()` calls
left are a legacy compatibility seam at the GUI and hardware edge, not the
pattern for new business logic. How many of them exist is pinned in
`tools/check_headless_boundary.py`, which fails the build when the count rises
and tells you the new number when it falls, so the seam can only narrow. See
[code-style.md](code-style.md#service-lookup).
`wxGetApp()` no longer appears outside `src/gui`, `WindowsHelper.cpp` and
`ExceptionHandler.cpp`, and the boundary check keeps it that way. Their
lifecycle is centralized in `MyApp::OnExit()`; `TryGet()` must be used during
teardown to prevent service resurrection. Cross-service cycles and worker-to-
GUI singleton calls are prohibited. Touched GUI components should receive
owned services from `MyApp`, as `CmdExecutorPanel` now does.

GUI code reaches the main frame through `TryGetMainFrame()`, a checked
`dynamic_cast`. The twenty-four inline `((MyFrame*)(wxGetApp().GetTopWindow()))`
casts it replaced were undefined behaviour whenever the top window was a dialog
or the frame was already gone.

## Architecture decisions

The reasoning and trade-offs behind the important boundaries are recorded as
short architecture decision records:

- [ADR-0001: Headless libraries and a composition root](adr/0001-headless-libraries-and-composition-root.md)
- [ADR-0002: Typed publication from workers to the GUI](adr/0002-typed-worker-to-gui-publication.md)
- [ADR-0003: Length-bounded byte-oriented parsing](adr/0003-length-bounded-byte-oriented-parsing.md)
- [ADR-0004: Maintain CMake and native Visual Studio builds](adr/0004-dual-cmake-and-msbuild-support.md)

## Executable evidence

The rules above are backed by tests that link production libraries rather than
copies of their implementation.

| Invariant | Production code | Regression evidence |
| --- | --- | --- |
| TCP input never requires or writes a trailing NUL, including a full 1024-byte read | [`TcpMessageParser`](../src/TcpMessageParser.cpp), [`Session`](../src/Session.cpp) | [`TcpMessageParserTests`](../tests/TcpMessageParserTests.cpp), [`NetworkMessageFuzz`](../fuzz/NetworkMessageFuzz.cpp) |
| CAN stream decoders recover from noise and keep internal buffers bounded | [`CanCodecs`](../src/CanCodecs.cpp) | [`CanCodecTests`](../tests/CanCodecTests.cpp), [`ProtocolParsersFuzz`](../fuzz/ProtocolParsersFuzz.cpp) |
| ISO-TP handles segmentation, flow control, sequence errors, and timeouts | [`isotp`](../libs/isotp/isotp.c) | [`IsoTpTests`](../tests/IsoTpTests.cpp), [`ProtocolParsersFuzz`](../fuzz/ProtocolParsersFuzz.cpp) |
| Modbus validates CRC, slave/function identity, exception frames, and response sizes | [`ModbusClient`](../src/ModbusClient.cpp) | [`ModbusClientTests`](../tests/ModbusClientTests.cpp), [`ProtocolParsersFuzz`](../fuzz/ProtocolParsersFuzz.cpp) |
| Sensor broadcasts are parsed from explicit lengths | [`SensorDataParser`](../src/SensorDataParser.cpp) | [`SensorDataParserTests`](../tests/SensorDataParserTests.cpp), [`ProtocolParsersFuzz`](../fuzz/ProtocolParsersFuzz.cpp) |
| Observers may detach during a callback without invalidating iteration | [`ICanSubscriber`](../src/interface/ICanSubscriber.hpp) | [`ObserverTests`](../tests/ObserverTests.cpp) |
| Script launching depends on injected policy, filesystem, and process ports | [`ScriptLaunchService`](../src/automation/ScriptLaunchService.cpp) | [`ScriptLaunchServiceTests`](../tests/ScriptLaunchServiceTests.cpp) |
| Time-tracker behavior is independent of its SQLite adapter | [`TimeTrackerStorage`](../src/TimeTrackerStorage.cpp) | [`TimeTrackerStorageTests`](../tests/TimeTrackerStorageTests.cpp) |

## Resolved design violations

| Previous violation | Resolution |
| --- | --- |
| A backup worker captured a pointer into an erasable configuration vector | Jobs capture an immutable `BackupEntry` value; the catalog is mutex-protected and exposed through copy/update operations. |
| CAN protocol strategies called `CanSerialPort::Get()` | Devices emit decoded frames through the injected callback; construction moved to `ICanDeviceFactory`. |
| `GraphGenerator` wrote directly into `Sensors` on a background thread | The generator publishes one owning `GraphData` result, consumed by `Sensors` under its state lock. |
| Observer/helper pointers could outlive wx panels | Panels explicitly detach; helper calls and detach operations share a lifetime mutex; singleton teardown uses non-creating `TryGet()`. |
| Sensor, CAN, and Modbus workers updated wx controls directly | GUI adapters marshal callbacks with `CallAfter`; Modbus polling publishes through `IModbusHelper` and no longer receives panel pointers. |
| UI notifications used `deque<vector<any>>` | A closed `AppNotification` variant makes every payload compile-time checked and queue mutation private. |
| Domain models stored `wxSize` and widget pointers | `LogicalSize`, `TextStyle`, and `DataEntryPresentation` are GUI-free; wx conversion happens in the panel adapter. |
| Server and backup state was publicly mutable across threads | Both components now expose synchronized commands and value snapshots. |
| POSIX `ICommandRunner::Start` blocked despite its contract | It now uses `posix_spawn` plus an asynchronous child reaper. |
| One precompiled header made every service depend on wxWidgets | `pch_core.hpp` carries the GUI-free half; a boundary test fails the build on a violation. |
| `Settings` held a 580-line load/save switchboard over 20 subsystems | Each subsystem implements `ISettingsBinding`; `Settings` walks the registered list. |
| Feature hotkeys were an if-chain, listed a second time in `IsKeyReserved` | One `HotkeyRegistry` answers both questions. |
| Macro actions reached the running application from inside `IKey::Execute` | They receive a `MacroContext`; the parser is one `{token, factory}` table. |
| Four parallel pending-write vectors in `ModbusEntryHandler` | One `ModbusWriteQueue` of a closed `ModbusWrite` variant, drained in submission order. |
| The recording buffer, its cap and its CSV export were loose members of the polling handler | `ModbusFrameLog` owns them and can be exercised without a serial port. |
| The `MBT_*` type set was enumerated separately in seven places | One `modbus_types::kTraits` table. |
| `ModbusItem` mixed protocol data with colours, fonts and scaling | `ModbusItemPresentation` names the presentation half. |
| `ModbusItem` carried three parallel value fields, only one of them live | One `ModbusRegisterValue` variant; its setters also report whether the value changed. |
| wxWidgets headers silently disabled MSVC conversion warnings project-wide | The headless targets see `/W4 /WX` for real; the narrowings it exposed are fixed. |
| A command name branch modified execution inside `Command` | Command preparation is an injected, extensible resolver strategy. |
| Measurement copies corrupted the integration sample count | `Measurement` is a regular value object whose aggregation uses the actual accumulated count. |
| `CanTxEntry`'s copy constructor incremented the frame ID and dropped `m_scale` and `m_font_face` | Copying is `= default`; the TX list's Copy button asks for `Duplicate()`, which renumbers and clears the send history deliberately. |
| `CanEntryBase` and `CanEntryTransmitInfo` copy constructors silently dropped `last_execution` and `count` | Both are `= default`; only `Duplicate()` resets runtime state. |
| `CanLogEntry` packed its ID and direction into a nameless union nothing ever read | Two plain members. The nameless struct was a Microsoft extension that `/W4` rejects. |
| `ISettingsBinding.hpp` and `HotkeyRegistry.hpp` were included inside `#ifdef _WIN32` although both are used unconditionally | Only `<windows.h>` and `<shellapi.h>` stay guarded; the rest compile everywhere on their own. |
| Fifteen of seventeen `TryGetMainFrame()` call sites dereferenced the result without checking it | `PostAppNotification()` performs the check once; the nullable accessor is left for the cases that genuinely need the frame. |
| `windowshelper_services` linked `Boost::headers` and SQLite in a configuration that never looked for them | The target now carries the same guard as `windowshelper_persistence`, so the dependency-free core configuration generates again. |
| `tools/check_headless_boundary.py` was described as enforcing the headless rule but had never been committed | The checker exists, reads the headless file set out of CMakeLists.txt, and ignores comments so the architecture notes do not trip it. |
| `fmt` was a hard `find_package` requirement on every platform, although Logger.hpp guards its includes with `#ifndef _WIN32` | Required only where it is used. |
| Sixteen copies of the same read/write XML prologue across six loaders | `utils::xml::Load` / `utils::xml::Save`. The writer settings that decide what the configuration files look like on disk now exist once. |
| `CanMap` re-declared TextStyle's five presentation fields | It inherits `TextStyle`, as `Command`, `ModbusMap` and `DataEntryPresentation` already did. |
| CAN and Modbus loaders each hand-rolled the same optional presentation read and conditional write | `utils::xml::ReadOptionalTextStyle` / `WriteOptionalTextStyle`, with the five element names declared once. |
| Six near-identical CAN load/save handlers, each repeating the file dialog, the wildcard and the notification | One `CanFileAction` table row each, run by `RunCanFileAction`. Three of them discarded the saver's result and reported success whatever happened. |
| The frame ID was parsed out of a grid cell with `std::stoi` at thirteen call sites | `FrameIdAt` returns `std::optional`. `std::stoi` threw out of a wxWidgets event handler on a cell the user could type anything into, and truncated "12G" to 0x12. |
| Eight wxGrid constructors carried the same twenty lines of setup | `gui::BuildGrid` takes a `GridSpec`; each panel states only its columns and what is unusual about it. |
| `ModbusEntryHandler` published its four register tables, entry counts and mutex as public members; one GUI access in thirty took the lock | The tables are private behind `WithTable`, `RenderItem`, `ItemCount` and `EntryCounts`, each of which takes the lock itself. |
| The Modbus panel identified rows by `ModbusItem*`, so every lookup was a linear pointer scan and every entry dangled after a device change | Rows map to an item index, which survives a reload. |
| Deciding how a register displays - six numeric formats, scaling, conditional colours - happened on the UI thread inside the panel and could not be tested | `RenderModbusItem` is headless, runs under the handler's lock, and has ten tests in the dependency-free build. |
| `ModbusGraphFrame` stored raw `ModbusItem*` and sampled them with no lock and no liveness check; its `RecordSamples` took the table as a parameter and ignored it | Series hold a table plus an index and sample through `SampleValue`, which locks and reports a register that is gone. |
| `ModbusMasterPanel::On10MsTimer` and `CanPanel::On10MsTimer` held the model lock across the whole repaint | Each read takes the lock for as long as it needs it. |
| `CanEntryHandler` published five containers and its mutex; roughly half the GUI accesses locked and half did not | All five are private behind `WithModel`. |
| The CAN log panel walked `m_LogEntries` while the receive thread appended to it, calling wxGrid from inside the loop | New rows are copied out under the lock and drawn afterwards. |
| The CAN RX grid iterated `m_rxData` unlocked, held raw `CanRxData*` per row, and erased from the map with no lock | The grid holds owning row values keyed by frame ID. |
| `m_rxData[frame_id]` inserted a null `unique_ptr` for a frame that was never received and then dereferenced it | Lookups use `find` and skip a missing frame. |
| A new TX entry searched for a free frame ID unlocked and inserted under the lock, so two frames could take the same ID | The search and the insert are one critical section. |
| `CustomMacro` held the macro editor's cursor as two public raw pointers | Removed: nothing had referenced them. |
| Every panel was named in three places - constructed, added to the notebook, and ticked - so a new one that forgot the third simply never updated | `MyFrame::CreatePage` does all three; `if constexpr` picks up `On10MsTimer`/`On100msTimer` when the panel declares one. |
| `MyFrame` owned the backup progress dialog, its pointer and the thirty lines reconciling the two | `gui::BackupProgressDialog` owns its own state and is driven like any other tick. |
| Both timer handlers were hard-coded lists of features | `gui::TickRegistry`; the frame's own ticks are registered around the page list so the original order is unchanged. |
| Context menus were built by hand and dispatched through a `switch` whose cases held their handlers inline - 203 lines in one, 167 in the other | `gui::MenuEntry` describes an item next to what it does; building and dispatch are one loop each, and the case bodies are named methods. |
| 24 menu ids and two id-to-enum mapping functions existed only to carry a choice from the build to the switch | Deleted; the table carries the action directly. |
| 20 `dynamic_cast<wxObject*>` calls were used to compare an event's source against a widget | They were upcasts, so `static_cast` says what is meant without the RTTI lookup. |
| `pch_core.hpp` put boost::asio, OpenCV, lodepng, isotp, sha256, AsyncSerial, gregorian dates and a `using namespace std::chrono_literals;` into all 43 headless translation units | Each is included by the files that use it; the twelve files that write `100ms` say so themselves. |
| The shell headers in `pch_core.hpp` compiled only because `<boost/asio.hpp>` above them included `<Windows.h>` as a side effect | `<Windows.h>` comes first, deliberately. |
| `libs/isotp/isotp_defines.h` did `#define snprintf _snprintf`, which leaked into every header included after it and broke `boost/system` | Removed: nothing in that library calls snprintf. |
| `Utils.hpp` pulled `<atlstr.h>` and boost property_tree into all 41 files that included it | `utils/WindowsCommand.hpp` and `utils/XmlDocument.hpp` carry them for the handful of callers that need them. |
| `UsedPages` was a union over a nameless bitfield struct, restating `settings_schema::PageBit`'s order and relying on a test to keep them in step | One mask with accessors defined from the schema. The nameless struct was also a Microsoft extension that only compiled because a boost header disabled the warning. |
| Sixteen `bool ret = true; ... ret = false; ... return ret;` shells, eight of them left with no reader at all | Direct `return`s. The XML loaders' dead `xml_parser_error` catch went with them, and the surviving message names the file. |
| `windowshelper_services` was one 43-file target, so a change to the HID driver relinked the Modbus tests | Five layered targets - core, desktop, io, can, modbus - whose dependencies run one way. |
| `CustomMacro` called `ImageRecognition` and `Sensors::Get()` directly, the only two edges pointing from the core up towards a feature | `IScreenAutomation` and `IMeasurementSink`, handed in through the `MacroContext` that already existed for exactly this. |
| `ModbusMasterPanel.cpp` held five classes in 1,800 lines and `CanSenderPanel.cpp` four in 1,600 | Split along the natural seam: the data grid and the two CAN grid classes moved to `ModbusDataPanel.cpp` and `CanGrids.cpp`. |
| Nine sources added to CMake targets were never added to `WindowsHelper.vcxproj`, so the native build ADR-0004 promises had not linked since Phase 5 | They are in both, and `tools/check_project_sync.py` runs as the `WindowsHelper.ProjectSync` test. A convention no test enforces is the one that drifts. |
| `WindowsHelperE2ETests` and `WindowsHelperAppTests` did not compile: they reached `CanEntryHandler::m`, `m_rxData` and `m_LogEntries` after those went private, and their source lists never gained `utils/XmlDocument.cpp` or `utils/TextStyleXml.cpp` | The tests go through `WithModel` and `WithTable`, the same accessors the GUI must use; the two sources are listed. 189 end-to-end cases run again. |
| Roughly half of 92 `std::sto*` calls were unguarded, most of them on wxWidgets cells the user can type anything into; the other half wrapped the same ten-line try/catch shell | `utils::TryParse` returns an optional, `utils::ParseOr` takes a fallback. `utils::stoi` still parses a prefix, because `ini_parser` leaves inline comments in settings values. |
| `BitEditorDialog`, `ModbusBitEditorDialog` and `CmdExecutorParamDialog` were the same class three times, 90-100% identical | One `gui::BitFieldEditorDialog` taking `BitFieldRow`s. Its base-switching also no longer shifts values into the wrong field when one of them is not a number. |
| `CmdExecutorEditDialog`, `ModbusDataEditDialog` and `CanSenderEditDialog` each hand-built the same five appearance controls and read them back through their own five accessors | `gui::TextStylePanel` edits a `TextStyleEdit`. The Modbus dialog's group box had been captioned "&CAN style properties" since the copy was made. |
| The Modbus log, time tracker and CAN log panels each carried the same thirty-line Ctrl+C grid copy | `gui::CopySelectedRowsToClipboard`, next to `BuildGrid`. |
| `FrameIdAt` existed twice after the CAN grids were split out, one copy live and one dead | Declared in `CanSenderPanel.hpp`, defined once in `CanGrids.cpp`. |
| `IModbusEntryLoader::Load` took the slave id, four register tables and their counts as six out-parameters, restated in five files | `ModbusDeviceLayout` is one value. `ChangeDevice` can now load into a scratch copy and swap it in under the lock, which the out-parameters made impossible to express. |
| `ClearValues`, `ExportValues` and `ImportValues` walked the four register tables with no lock at all, racing the polling worker they sat next to | `modbus_values::Clear`/`Format`/`Apply` are pure functions of a layout; the handler holds the lock around a call rather than around file I/O. Ten tests in the dependency-free build. |
| `wxGetApp()` appeared 125 times, 92 of them re-fetching the same handler inside individual button lambdas | The Modbus, CAN, DID, alarm and time-tracker panels receive their handler through the constructor. 28 call sites remain, mostly `MyFrame` handing services into `CreatePage`. |
| Twenty-four `wxButton`s were bound with `wxEVT_LEFT_DOWN`, so they did not respond to the keyboard and fired before the mouse was released | `wxEVT_BUTTON`, as the other sixty binds already used. |
| `ModbusDataPanel`'s constructor was 249 lines and its `OnCellValueChanged` was four near-identical per-grid blocks | One `Build*` method per row of the layout; one lookup of which grid was edited, then the two cases that genuinely differ. |

These rules are covered by headless regression tests and by a full application
compile. New code must not reintroduce raw positional events, reverse singleton
callbacks, GUI types in domain models, or worker mutation of GUI-owned state.

## CAN byte order and alignment

CAN payloads are stored as byte arrays and passed as `std::span`. Code must not
reinterpret byte buffers as integer pointers: that is alignment-dependent and
also makes wire order depend on the host. Protocol code should serialize each
byte explicitly, as the STM32 and Modbus codecs do.

## Migration rule

When changing a legacy service, move its non-GUI behavior into the matching
headless target first, inject the smallest required interface, and keep only the
wxWidgets adapter in `windowshelper_gui`. The executable should contain wiring,
not new business logic.
