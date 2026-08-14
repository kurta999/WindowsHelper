# ADR-0002: Typed publication from workers to the GUI

- Status: Accepted
- Date: 2026-08-12

## Context

CAN, Modbus, sensors, backups, and TCP sessions perform work away from the GUI
thread. Direct widget calls from those workers created lifetime races, while
positional `any` payloads made invalid notification shapes possible at runtime.

## Decision

Workers publish owning domain values through typed event sinks or the closed
`AppNotification` variant. GUI adapters marshal those values to the UI thread
with `CallAfter`. A worker must not retain a widget pointer or mutate a control.

Observer iteration uses a protected snapshot so a callback may unregister
itself without invalidating the active traversal.

## Consequences

- Notification payloads are checked by the compiler.
- Cross-thread ownership is explicit and teardown does not depend on widgets
  outliving workers.
- Values may be copied when taking a safe observer snapshot; that cost is
  accepted at GUI event rates.

## Evidence

- Typed notifications: [`AppNotification.hpp`](../../src/AppNotification.hpp)
- Observer regression tests: [`ObserverTests.cpp`](../../tests/ObserverTests.cpp)
- Resolved lifetime failures: [`architecture.md`](../architecture.md#resolved-design-violations)
