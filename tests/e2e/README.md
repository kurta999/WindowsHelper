# End-to-end tests

These tests run the production protocol paths. `ModbusMasterSerialPort`, `ModbusEntryHandler`,
`CanSerialPort`, the STM32 and Lawicel wire codecs, `CanEntryHandler`'s ISO-TP
link, `CanScriptHandler`'s interpreter, `DidHandler`'s worker thread, `Sensors`
and the `Server`/`Session`/`TcpMessageExecutor` TCP backend all execute exactly
as they do in the application, on their own threads. Bytes travel over loopback
sockets or virtual serial ports.

What *is* simulated is the hardware at the far end of the cable, and the two
collaborators that only exist to talk to the GUI.

| File | What it simulates |
| --- | --- |
| `support/TcpWireServer` (in `E2ESupport`) | the cable: a loopback TCP connection the production `AsyncSerial` connects to |
| `support/SerialWireLink` | the device side of a virtual serial connection |
| `support/ModbusSlaveSimulator` | a Modbus slave with a register model, RTU/MBAP framing, CRC, exceptions and silence |
| `support/CanBusSimulator` | a CAN adapter speaking the STM32 binary or Lawicel ASCII protocol, plus the bus behind it |
| `support/UdsEcuSimulator` | an ECU answering UDS over its own ISO-TP link |
| `support/TestLoaders` | in-memory CAN and DID configurations, so transport tests do not go through XML |
| `support/ModbusTestLoaders` | an in-memory multi-device Modbus configuration, plus recording stand-ins for the event sink and the panel helper |
| `support/HeadlessLogger` | `Logger`'s out-of-line members without the wxWidgets main frame, so no `wxApp` is needed |
| `support/HeadlessAppServices` | `DatabaseLogic` reduced to a recording stand-in, so no test opens the measurement database or starts a graph worker |

The simulators carry their own framing, CRC and codec implementations rather
than reusing `src/CanCodecs.hpp` or `src/ModbusProtocol.hpp`. A test that
encodes with the same code it decodes with proves nothing.

## What each file covers

| File | Subject |
| --- | --- |
| `ModbusE2ETests` | Every supported master function code, TCP and RTU responses and faults, and exchange with the production slave listener across a restart |
| `ModbusEntryHandlerE2ETests` | `ModbusEntryHandler`: polling, register grouping, writes, bitfields, recording, supervision, multi-device configurations |
| `CanTransportE2ETests` | STM32 and Lawicel over TCP and virtual serial, including bidirectional traffic after a TCP reconnect |
| `ProtocolServersTests` | Modbus slave request validation, TCP fragmentation and pipelining, and RTU broadcast writes |
| `IsoTpUdsE2ETests` | `CanEntryHandler`'s ISO-TP link |
| `CanScriptE2ETests` | `CanScriptHandler`: the script language, from source text to bytes on the bus |
| `DidReaderE2ETests` | `DidHandler`: reads, writes, negative responses, the XML list and the on-disk cache |
| `TcpBackendE2ETests` | `Server`, `Session` and `TcpMessageExecutor`: where the listener binds, request framing, graph serving, session lifetime |
| `SensorPipelineE2ETests` | `Sensors` behind that backend: parsing, integration windows, the rolling display window, forwarding and graph rendering |

## Running

The target is part of an application build, because the sources under test
include the wxWidgets precompiled header:

```
cmake -S . -B build/e2e -DWINDOWSHELPER_BUILD_APP=ON -DBUILD_TESTING=ON
cmake --build build/e2e --target WindowsHelperE2ETests
ctest --test-dir build/e2e -R WindowsHelper.EndToEnd --output-on-failure
```

CTest runs the suite with `--gtest_shuffle`. These tests share one process with
singletons, the working directory and the loopback interface, so a fixed order
would hide a test that only passes because another ran first. The seed is
printed with the results, and `--gtest_shuffle --gtest_random_seed=N` replays a
failing order. `--gtest_repeat=N` is worth a run before touching anything that
holds a lock or a thread.

The Ubuntu CI sanitizer job runs the suites with Clang under AddressSanitizer,
UndefinedBehaviorSanitizer and LeakSanitizer:

```
cmake -S . -B build/asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER=clang-19 -DCMAKE_CXX_COMPILER=clang++-19 \
    -DWINDOWSHELPER_BUILD_APP=ON -DWINDOWSHELPER_ENABLE_SANITIZERS=ON -DBUILD_TESTING=ON
cmake --build build/asan --parallel
ctest --test-dir build/asan --output-on-failure
```

Neither suite creates a `wxApp`, so no display is needed.

## The sibling target

`WindowsHelperAppTests` (`tests/app`, CTest name `WindowsHelper.App`) shares
this target's configuration but is not end to end: it holds unit tests for code
that cannot leave the application build because it includes the wxWidgets
precompiled header.

| File | Subject |
| --- | --- |
| `AlarmTests` | the alarm handler, its countdown and the alarm XML |
| `CmdExecutorTests` | the command board: pages, columns, parameters and the command XML |
| `CryptoPriceTests` | what the price holder does with a response, without a network |
| `DirectoryBackupWrapperTests` | the backup entry registry and a real backup onto scratch directories |
| `MeasurementPersistenceTests` | the measurement database and the graph queries, against real SQLite |
| `SettingsPagesTests` | the bridge between `UsedPages` and `settings_schema` |
| `UtilsHexTests` | the hex and colour helpers every configuration format depends on |
| `XmlLoaderTests` | the transmit list, receive list and frame mapping loaders |

## Virtual serial ports

On Linux, CTest uses Python 3 to create and connect a pair of raw
pseudoterminals for each test executable. The Modbus master and slave RTU
cases and both CAN adapter cases run automatically through the production
serial code with simulated devices.

On Windows, the serial cases run when a connected pair, such as a pair created
by com0com, is supplied. Use the same pair for all cases when running CTest
serially. The test binaries also accept these variables when run directly.

| Cases | Host or client port | Device or server port |
| --- | --- | --- |
| Modbus master | `WINDOWSHELPER_E2E_RTU_MASTER_PORT` | `WINDOWSHELPER_E2E_RTU_DEVICE_PORT` |
| CAN adapters | `WINDOWSHELPER_E2E_CAN_HOST_PORT` | `WINDOWSHELPER_E2E_CAN_ADAPTER_PORT` |
| Modbus slave | `WINDOWSHELPER_SLAVE_RTU_CLIENT_PORT` | `WINDOWSHELPER_SLAVE_RTU_PORT` |

The Modbus master and CAN tests accept a COM number or full device path. The
slave test accepts a full device name such as `COM7` and uses 9600 baud with
no parity and two stop bits.

## Timing

Each test owns loopback sockets and several worker threads, and some paths wait
out real protocol timeouts (`DidHandler` retries the extended session five
times before it gives up). The suite takes roughly a minute and a half; CTest
gives it a 900 second budget so a slow CI machine does not fail it spuriously.

Polling tests are written against the order the Modbus worker walks its tables
in — coils, discrete inputs, holding registers, input registers. Waiting for a
value from the *last* table is what proves a full round completed; waiting for
an earlier one and then asserting on a later one is a race, and the shuffled
runs will eventually find it.

## Corner cases these tests cover

The happy paths are the smaller half of the suite. The rest is the behaviour
that only shows up on a real link:

- **Fragmentation** — a response dribbled onto the wire one byte at a time, a
  CAN frame split across two reads, and an HTTP request delivered one byte per
  TCP segment all have to be reassembled.
- **Stale answers** — a Modbus response that arrives after the master gave up
  must not be mistaken for the answer to the next request; the transaction id
  is the only thing telling them apart.
- **Lying devices** — wrong unit id, wrong function code, a byte count that
  disagrees with the payload, a corrupt CRC or MBAP length.
- **Boundaries** — 120 and 121 registers, 123 registers written, 8 and 9 coils,
  the top of the 16 bit address space, zero-length requests, 7 versus 8 ISO-TP
  payload bytes, CAN identifier 0x7FF versus 0x800, a payload long enough to
  wrap the ISO-TP sequence number, a request longer than the 1024 byte TCP
  receive buffer.
- **Interference** — unrelated CAN traffic during a segmented transfer, noise
  on the wire between frames, answers on a foreign identifier.
- **Recovery** — a dropped connection on both transports, a request that goes
  unanswered, a device silent long enough to cost the Modbus link, an aborted
  DID read or write, and normal service afterwards.
- **Concurrency** — four threads issuing Modbus reads at once, eight clients
  hitting the TCP backend at once, each getting its own answer.
- **Malformed input** — scripts with unknown functions, wrong operand counts,
  non-hex payloads and oversized frames; a DID cache that is truncated or names
  DIDs that do not exist; forwarding endpoints without a port.
- **Whole loops** — a measurement posted by a sensor is averaged, rendered
  into a graph, and then served back out of the same server to a browser.
- **Security-relevant defaults** — the TCP backend binds loopback, falls back
  to loopback rather than widening when the configured address is unparseable,
  and only ever serves the graph files its routing table names.

## MQTT broker integration tests

Build the `WindowsHelperMqttTests` CMake target. `WindowsHelper.Mqtt` runs the
configuration cases. On Windows, configure CMake with
`-DWINDOWSHELPER_MOSQUITTO_DIR=<runtime-directory>` and
`-DWINDOWSHELPER_MQTT_TEST_OPENSSL=<openssl-executable>` to register
`WindowsHelper.MqttBroker` as well. The Windows Release CI job uses this setup.
You can also point the runner at Mosquitto, OpenSSL, and the built test executable.
Place `mosquitto_passwd` next to the broker executable and use a broker build
with TLS and WebSocket support.

```sh
python tests/e2e/run_mqtt_broker_tests.py --mosquitto /path/to/mosquitto \
  --openssl /path/to/openssl --tests /path/to/WindowsHelperMqttTests
```

The runner chooses loopback ports, creates temporary test certificates, and
restarts its own broker to verify reconnects and subscription recovery.
The same runner also exercises the plugin's process manager with an isolated
broker. Use Mosquitto 2.1 or later on Windows and place `mosquitto_signal.exe`
next to the broker to test graceful shutdown and persistence.
