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
  `CmdExecutor` also receives the command runner.
- `IClock` supplies monotonic time to CAN scheduling and recording.
- `IDatabase` remains the persistence boundary used by repositories.
- `ICanEventSink` and `IBackupEventSink` keep application behavior independent
  from wxWidgets notifications.

Tests link the same headless library targets as production. Fakes implement the
interfaces directly; no test-only conditional compilation is used.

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
