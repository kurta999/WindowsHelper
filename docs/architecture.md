# Architecture

WindowsHelper is being migrated from a single wxWidgets executable to small,
testable libraries. The CMake build currently exposes these production targets:

| Target | Responsibility | GUI-free |
| --- | --- | --- |
| `windowshelper_protocols` | CAN codecs, ISO-TP support, Modbus client, sensor parsing | Yes |
| `windowshelper_persistence` | SQLite-backed repositories and storage | Yes |
| `windowshelper_automation` | Backup core, script launch policy, string/macro logic | Yes |
| `windowshelper_platform` | Standard filesystem, process, and clock adapters | Yes |
| `windowshelper_gui` | wxWidgets panels, dialogs, frames, and tray UI | No |

The `WindowsHelper` executable is the composition root. It constructs the real
platform adapters and injects them into application services. Older services
that have not moved into a library yet remain in the executable target; new
code should not add platform or wxWidgets dependencies to the four headless
libraries.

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
  decoded frames through a callback and never call the transport singleton.
- `GraphGenerator` returns an owning `GraphData` value. It never mutates
  `Sensors` from its worker thread, so the sensor/database/graph dependency is
  one-way and cross-thread publication is explicit.

Tests link the same headless library targets as production. Fakes implement the
interfaces directly; no test-only conditional compilation is used.

## SOLID status

| Principle | Project rule |
| --- | --- |
| Single responsibility | Keep protocol, persistence, automation, platform, and GUI work in their respective targets. GUI panels remain a legacy boundary and should delegate new behavior to headless services. |
| Open/closed | Add implementations behind an existing port. For example, register another `ScriptInterpreter` or implement `IScriptCommandResolver`; do not add file-type branches to `ScriptLaunchService`. |
| Liskov substitution | Interfaces own virtual destructors and state behavioral contracts. Production adapters and test fakes must be usable by the same service without special cases. |
| Interface segregation | Depend on the narrowest port. Serial lifecycle, COM configuration, TCP endpoint configuration, clock, filesystem, and event sinks are separate contracts. |
| Dependency inversion | Domain/application services receive interfaces in constructors. `MyApp` is the composition root that chooses SQLite, system clock, filesystem, process, and script-policy adapters. |

The remaining `CSingleton`/`wxGetApp()` calls are a legacy compatibility seam
at the GUI and hardware edge, not the pattern for new business logic. Their
lifecycle is centralized in `MyApp::OnExit()`; `TryGet()` must be used during
teardown to prevent service resurrection. Cross-service cycles and worker-to-
GUI singleton calls are prohibited. Touched GUI components should receive
owned services from `MyApp`, as `CmdExecutorPanel` now does.

## Pattern map

| Pattern | Where | Why |
| --- | --- | --- |
| Composition Root + Dependency Injection | `MyApp::OnInit()` | Select concrete adapters once and make dependencies/lifetimes explicit. |
| Ports and Adapters | `src/interface`, `src/platform`, `TimeTrackerStorage` | Keep business rules independent of wxWidgets, Windows APIs, and SQLite. |
| Strategy | `IScriptCommandResolver` / `ScriptCommandResolver`; `ICanDevice`; backup compressor callback | Vary interpreter, CAN framing, or compression policy without changing the coordinating service. |
| Strategy registry / Chain of Responsibility | `ICommandTextResolver` / `CommandTextResolver` | Add named command preparation rules without growing `Command` conditionals. |
| Factory Method | `ICanDeviceFactory` / `CanDeviceFactory` | Keep concrete STM32/Lawicel selection out of the serial transport. |
| Observer | `ICanSubscriber` / `ICanObserver`, sensor observers, event sinks | Publish device/application events without coupling producers to GUI panels. CAN notifications use a locked snapshot so observers may safely unregister in a callback. |
| Repository | `MeasurementRepository`, `ITimeTrackerStorage` / `TimeTrackerStorage` | Isolate persistence queries and make application behavior fakeable in tests. |
| Command | `IKey` implementations in `CustomMacro`, `Command` in `CmdExecutor` | Represent user-configured actions as executable objects. |
| Typed Event Queue | `AppNotification`, `MyFrame::PostNotification` | Transfer worker results to the UI without positional `any` payloads or runtime casts. |
| Value Object | `Measurement`, `LogicalSize`, `CanData`, `BackupSummary` | Move complete, GUI-free state across component boundaries with value semantics. |
| RAII | `unique_ptr`, `jthread`, SQLite `Statement` | Give resources deterministic ownership and cleanup. |

Patterns are used only at variation or ownership boundaries; introducing an
interface with a single fixed implementation and no testing/platform need is
not a project goal.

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
| A command name branch modified execution inside `Command` | Command preparation is an injected, extensible resolver strategy. |
| Measurement copies corrupted the integration sample count | `Measurement` is a regular value object whose aggregation uses the actual accumulated count. |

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
