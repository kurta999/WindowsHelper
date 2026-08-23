# ADR-0005: Retire CSingleton in favour of injected collaborators

- Status: Accepted
- Date: 2026-08-23

## Context

Nineteen classes derived from `CSingleton`, and 190 call sites reached one
through `::Get()`. [ADR-0001](0001-headless-libraries-and-composition-root.md)
already named these "legacy GUI-edge services ... [to] be migrated when
touched", but nothing said what migrating one meant, and the count only grew.

The costs were not theoretical:

- **Cycles.** `Sensors` configured `Server` and serialised its settings while
  `Server` reached back through `Sensors::Get()`, and a `Session` erased itself
  from its owner through the same global. Neither class could be constructed,
  or reasoned about, without the other.
- **Untestable drivers.** `SerialPort` and `CorsairHid` pushed what they
  received straight into `CustomMacro::Get()` from their own receive threads,
  so exercising a driver meant booting the macro engine.
- **Resurrection.** `CSingleton::Get()` constructs on demand, so a lookup after
  teardown silently produces a second instance with default settings. The
  hand-ordered destruction sequence in `MyApp::OnExit` was a comment holding
  that off.
- **Hidden fan-out.** `MainPanel` reached nineteen times across seven services.
  Nothing in its interface said so.

## Decision

`MyApp::OnInit()` owns each service and hands it to whatever needs it.
Concretely:

1. A service holds its collaborators as references or pointers set at
   construction, never as a lookup at the point of use.
2. Where the collaborator belongs to a lower layer, it is named by an interface
   in `src/interface` - `IMeasurementSink`, `IKeySink`, `ICanTransport` - so
   the dependency points inwards.
3. Where only a value or an action is needed, the composition root supplies a
   callback rather than the whole service. `Server::SetGraphRefresh` and the
   Explorer share-letter source are of this kind.
4. A settings key belongs to the class whose field it is. `Server` and `Logger`
   read and write their own keys through `LoadSettingsFrom`/`WriteSettingsTo`
   that the owning `ISettingsBinding` calls; the keys stay in the section the
   file already puts them in.
5. A page receives what it reads. Where that list is long enough to be
   unreadable, it is a named struct - `MainPanelPorts` - built with designated
   initialisers.

`tools/check_headless_boundary.py` pins the remaining count and fails the build
if it rises. Lowering it in the same commit is part of the change.

## Consequences

- `::Get()` is down from 190 to 32, and the eight singletons that carried the
  GUI-only lookups are ordinary classes owned by `MyApp`.
- What remains is in two places on purpose: the composition root, where lookups
  belong until the class itself stops being a singleton, and `MainFrame`, which
  still composes pages. The latter is why the frame is on the list to be split.
- Construction order is now explicit and load-bearing. `MyApp` builds
  `CanSerialPort` before the handler that holds it and releases it after;
  `IdlePowerSaver` before `AntiLock`. Getting one wrong is a dangling
  reference rather than a lazily constructed instance, which is a louder
  failure and the reason the order is commented where it matters.
- Services that take a collaborator can be handed a fake. The TCP backend's
  end-to-end suite asserts what a measurement broadcast delivers, which it
  could not do while the executor found the sensor coordinator for itself.
- The logger keeps `CSingleton`. 325 `LOG(...)` sites make injection
  impractical, so `MyApp` owns the *lifetime* through a first-declared member
  that releases it after `OnExit`. That fixes the ordering, not the
  resurrection; `Get()` still constructs on demand.
- A service constructed before its collaborator is available needs a setter
  rather than a constructor argument, and therefore a null check at the point
  of use. `Sensors` and `Settings` both carry one.

## Evidence

- Composition root: [`WindowsHelper.cpp`](../../src/WindowsHelper.cpp)
- The ratchet: [`check_headless_boundary.py`](../../tools/check_headless_boundary.py)
- Ports added for this: [`IKeySink.hpp`](../../src/interface/IKeySink.hpp),
  [`IMeasurementSink.hpp`](../../src/interface/IMeasurementSink.hpp)
- A page's dependencies, named: [`MainPanel.hpp`](../../src/gui/MainPanel.hpp)
