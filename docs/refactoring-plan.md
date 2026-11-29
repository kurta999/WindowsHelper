# Refactoring priorities

All seven changes below have been implemented. The original findings and acceptance cases are retained for reference.

## 1. Parse Modbus imports using the register type

`modbus_values::Apply` infers a float from a decimal point and substitutes zero when parsing fails. In an in-memory check, exporting `2.0f` produced `Gain: 2`. Importing it over `5.0f` stored zero and queued a float write of zero. Importing `Setpoint: nope` over an integer value of 7 also stored and queued zero. Resolve the named register first, parse according to its declared type, and change the model and queue only after validation. [Value import and export](../src/ModbusValueIo.cpp)

**Verify** that an integral-valued float and a wide integer round-trip. Cover scientific notation and confirm that a failed conversion preserves the previous value and the write queue.

## 2. Give settings saves one atomic write path

`Settings::SaveFile` truncates the live file before the bindings serialize. The document editor stages its output, but every writer uses the same temporary filename. Give each save an exclusively created sibling file, check write and close, then replace the destination. [Settings bindings](../src/Settings.cpp) · [INI document writer](../src/SettingsIniDocument.cpp)

**Verify** that a binding or write failure leaves the previous file byte for byte intact. Overlap two saves and check that the final file contains a complete version and that each writer cleans up its own temporary file.

## 3. Carry full-width Modbus row indices to the grid

Polling updates the model for every row, then drops notifications for indices above 255. The observer and its pending-update mask also use 8-bit row IDs. Propagate `std::size_t` through the observer and queue, preserving sorted, deduplicated delivery. [Polling](../src/ModbusHandler.cpp) · [Pending updates](../src/PendingModbusRowUpdates.hpp) · [Grid consumer](../src/gui/ModbusDataPanel.cpp)

**Verify** that changes to rows 255, 256 and 300 reach the grid in both bit and register tables. Queue duplicates before one refresh and check that each changed row arrives once.

The large-table regression also found that bit reads were capped at 125, the limit for register reads. Bit reads now use their 2,000-bit limit and split longer contiguous ranges into multiple requests. [Read requests](../src/ModbusProtocol.hpp) · [Bit grouping](../src/ModbusRegisterGrouping.hpp)

## 4. Separate file traversal from wxWidgets tree updates

`FilePanel` calls `wxYield` during traversal. Clear can delete the tree and reset the abort flag before the suspended loop resumes. The panel and its usage map also identify directories solely by path hashes. Publish batches of normalized paths from a cancellable scan, tag each batch with its scan ID, and keep tree handles on the GUI thread. [File panel](../src/gui/FilePanel.cpp) · [Directory totals](../src/DirectoryUsage.cpp)

**Verify** Clear, restart, and close with batches pending. Only the current scan should update the tree. Check directory totals with distinct paths and trailing separators.

## 5. Run each UDS script as one cancellable sequence

The dialog sleeps in its event handler and replaces a default-policy `std::async` future for each frame. A send can be deferred, and continuous incoming traffic can keep the response loop active. Give one worker ownership of send order and the response deadline. Deliver results on the GUI thread while the dialog is open. [Raw UDS dialog](../src/gui/CanPanel/CanUdsRawDialog.cpp)

**Verify** send order, requested delays, a bounded timeout under continuous replies, and cancellation on close using a fake transport and clock.

## 6. Constrain the hex decoder to writable byte destinations

`ConvertHexStringToBuffer` accepts a span of any element type, checks capacity in bytes, then writes one element per decoded byte. Its current callers use byte arrays. Express that contract in the signature and compare counts in the same unit. [Decoder](../src/Utils.hpp) · [Existing tests](../tests/app/UtilsHexTests.cpp)

**Verify** compile-time rejection of wider element types. Keep the exact-fit, invalid-input, and too-small-buffer tests, including their checks that failed conversions preserve the destination.

## 7. Pass the application path to invoice export

The time-tracker panel already receives the executable path. Invoice export looks it up again through `wxStandardPaths::Get()` to find the bundled LibreOffice installation. Pass the existing path through the billing workspace to the exporter. This also resolves the repository's one-call excess in its global service lookup check. [Panel](../src/gui/TimeTrackerPanel.cpp) · [Invoice export](../src/gui/TimeTrackerInvoiceExport.cpp) · [Boundary check](../tools/check_headless_boundary.py)

**Verify** that a supplied installation directory finds the bundled Windows converter, that the fallback search still works, and that the existing boundary check passes at its current limit.
