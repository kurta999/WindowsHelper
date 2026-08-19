# End-to-end tests

These tests run the production transports for real. Nothing is stubbed at a
seam inside the application: `ModbusMasterSerialPort`, `CanSerialPort`, the
STM32 and Lawicel wire codecs, `CanEntryHandler`'s ISO-TP link and
`DidHandler`'s worker thread all execute exactly as they do in the application,
on their own threads, with bytes travelling over a real socket.

What *is* simulated is the hardware at the far end of the cable.

| File | What it simulates |
| --- | --- |
| `support/TcpWireServer` (in `E2ESupport`) | the cable: a loopback TCP connection the production `AsyncSerial` connects to |
| `support/ModbusSlaveSimulator` | a Modbus slave with a register model, RTU/MBAP framing, CRC, exceptions and silence |
| `support/CanBusSimulator` | a CAN adapter speaking the STM32 binary or Lawicel ASCII protocol, plus the bus behind it |
| `support/UdsEcuSimulator` | an ECU answering UDS over its own ISO-TP link |
| `support/HeadlessLogger` | `Logger`'s out-of-line members without the wxWidgets main frame, so no `wxApp` is needed |

The simulators carry their own framing, CRC and codec implementations rather
than reusing `src/CanCodecs.hpp` or `src/ModbusProtocol.hpp`. A test that
encodes with the same code it decodes with proves nothing.

## Running

The target is part of an application build, because the sources under test
include the wxWidgets precompiled header:

```
cmake -S . -B build/e2e -DWINDOWSHELPER_BUILD_APP=ON -DBUILD_TESTING=ON
cmake --build build/e2e --target WindowsHelperE2ETests
ctest --test-dir build/e2e -R WindowsHelper.EndToEnd --output-on-failure
```

## Modbus RTU over a real UART

`ModbusMasterSerialPort` ties the framing choice to the transport: MBAP framing
goes over a socket, RTU framing goes over a serial port. The RTU tests
therefore need a real UART on both ends and skip themselves unless the host
provides a virtual serial pair:

```
set WINDOWSHELPER_E2E_RTU_MASTER_PORT=10
set WINDOWSHELPER_E2E_RTU_DEVICE_PORT=11
```

The values are COM port numbers on Windows (`com0com` creates such a pair) and
`/dev/ttyUSB` indices on Linux (`socat -d -d pty,raw pty,raw` plus symlinks);
a full device path is also accepted. Everything else the RTU tests need — CRC
checking, exception responses, all seven function codes — is covered over the
socket transport by `ModbusTcpE2ETest`, so skipping them still leaves every
function code exercised end to end.

## Timing

Each test owns loopback sockets and several worker threads, and some paths wait
out real protocol timeouts (`DidHandler` retries the extended session five
times before it gives up). The suite takes roughly a minute; CTest gives it a
900 second budget so a slow CI machine does not fail it spuriously.

## Corner cases these tests cover

The happy paths are the smaller half of the suite. The rest is the behaviour
that only shows up on a real link:

- **Fragmentation** — a response dribbled onto the wire one byte at a time, and
  a CAN frame split across two reads, both have to be reassembled.
- **Stale answers** — a Modbus response that arrives after the master gave up
  must not be mistaken for the answer to the next request; the transaction id
  is the only thing telling them apart.
- **Lying devices** — wrong unit id, wrong function code, a byte count that
  disagrees with the payload, a corrupt CRC or MBAP length.
- **Boundaries** — 120 and 121 registers, 123 registers written, 8 and 9 coils,
  the top of the 16 bit address space, zero-length requests, 7 versus 8 ISO-TP
  payload bytes, CAN identifier 0x7FF versus 0x800, a payload long enough to
  wrap the ISO-TP sequence number.
- **Interference** — unrelated CAN traffic during a segmented transfer, noise
  on the wire between frames, answers on a foreign identifier.
- **Recovery** — a dropped connection on both transports, a request that goes
  unanswered, an aborted DID read, and normal service afterwards.
- **Concurrency** — four threads issuing Modbus reads at once, each getting
  its own answer.
