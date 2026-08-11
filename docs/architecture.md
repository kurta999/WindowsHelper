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
  `CmdExecutor` also receives the command runner.
- `IClock` supplies monotonic time to CAN scheduling and recording.
- `IDatabase` remains the persistence boundary used by repositories.
- `ITimeTrackerStorage` keeps time-tracker behavior independent of SQLite;
  `MyApp` injects the `TimeTrackerStorage` adapter.
- `ICanEventSink` and `IBackupEventSink` keep application behavior independent
  from wxWidgets notifications.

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

The remaining `CSingleton`/`wxGetApp()` calls are a legacy Service Locator at
the GUI and hardware edge, not the pattern for new code. Their lifecycle is
centralized in `MyApp::OnExit()` and the singleton helper is resettable and
serializes construction, but touched services should migrate to constructor
injection.

## Pattern map

| Pattern | Where | Why |
| --- | --- | --- |
| Composition Root + Dependency Injection | `MyApp::OnInit()` | Select concrete adapters once and make dependencies/lifetimes explicit. |
| Ports and Adapters | `src/interface`, `src/platform`, `TimeTrackerStorage` | Keep business rules independent of wxWidgets, Windows APIs, and SQLite. |
| Strategy | `IScriptCommandResolver` / `ScriptCommandResolver`; `ICanDevice`; backup compressor callback | Vary interpreter, CAN framing, or compression policy without changing the coordinating service. |
| Observer | `ICanSubscriber` / `ICanObserver`, sensor observers, event sinks | Publish device/application events without coupling producers to GUI panels. CAN notifications use a locked snapshot so observers may safely unregister in a callback. |
| Repository | `MeasurementRepository`, `ITimeTrackerStorage` / `TimeTrackerStorage` | Isolate persistence queries and make application behavior fakeable in tests. |
| Command | `IKey` implementations in `CustomMacro`, `Command` in `CmdExecutor` | Represent user-configured actions as executable objects. |
| RAII | `unique_ptr`, `jthread`, SQLite `Statement` | Give resources deterministic ownership and cleanup. |

Patterns are used only at variation or ownership boundaries; introducing an
interface with a single fixed implementation and no testing/platform need is
not a project goal.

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
