# Contributing

Thanks for taking the time to look at this project. It is a solo side project maintained alongside a full-time job, so pull requests, bug reports and suggestions are all welcome — including small ones.

## Reporting bugs

Open an issue using the **Bug report** template and include:

- what you did and what you expected instead,
- the build you used (release binary, CMake build, or the Visual Studio solution) and the platform,
- the relevant part of `logfile.txt`, and the configuration file involved (`settings.ini`, `Modbus.xml`, `TxList.xml`, …) with any secrets removed.

For hardware-dependent features (CAN, second keyboard, sensors, Corsair G keys), please mention which adapter or board you are using — most of that code cannot be reproduced without it.

## Suggesting features

Open an issue using the **Feature request** template. Describe the workflow you want to speed up rather than only the UI change, since there is often an existing feature that gets close.

## Development setup

See [Building](README.md#building) in the README. The short version:

```bash
cmake -S . -B build-tests -DWINDOWSHELPER_BUILD_APP=OFF -DBUILD_TESTING=ON
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

That builds only the dependency-free core, which needs no wxWidgets, Boost or vcpkg and is the fastest loop for protocol, parser and settings work.

## Before opening a pull request

- **Build and run the tests.** At minimum the core suite above; if you touched the application, run the full `ctest` from a normal build too.
- **Add a test** when you fix a bug or add logic that can live in the headless libraries. Tests live in `tests/` (core), `tests/app/` and `tests/e2e/`.
- **Keep warnings clean.** CI builds with warnings as errors — you can reproduce that locally with `-DWINDOWSHELPER_WARNINGS_AS_ERRORS=ON`.
- **Respect the module boundaries.** New logic belongs in the headless libraries whenever it does not need wxWidgets or the Win32 API; see [docs/architecture.md](docs/architecture.md) and the decision records in [docs/adr](docs/adr).
- **Match the surrounding style.** The codebase targets C++23 and follows Allman braces, `m_` for members and PascalCase for methods.
- **Write a descriptive commit message** — one line saying what changed and why is enough.

CI runs the core build on MSVC, GCC and Clang, an ASan/UBSan pass over the core and the application, a libFuzzer smoke test, CodeQL, and a full Windows Release build. A red CI run is expected to be fixed before merge.

## Scope

The project deliberately stays a single desktop application. Features that require a service, a driver, or an account are usually out of scope. If you are unsure whether something fits, open an issue before writing the code.
