<!-- Thanks for the pull request. Keep this short — a few lines is fine. -->

## What does this change?

<!-- One or two sentences. Link the issue it fixes with "Fixes #123" if there is one. -->

## Why?

<!-- The problem this solves, or the workflow it improves. -->

## How was it tested?

<!-- Which suites you ran, and any manual testing. Mention the hardware if a hardware-dependent feature is involved. -->

- [ ] `ctest` passes on the core suite (`-DWINDOWSHELPER_BUILD_APP=OFF -DBUILD_TESTING=ON`)
- [ ] Full build and tests pass (if the application was touched)
- [ ] Added or updated tests
- [ ] Builds without new warnings (`-DWINDOWSHELPER_WARNINGS_AS_ERRORS=ON`)
- [ ] New logic stays in the headless libraries where it does not need wxWidgets or Win32 (see [docs/architecture.md](../docs/architecture.md))
