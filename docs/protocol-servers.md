# Protocol Servers plugin

Add `ProtocolServers` to `[App] UsedPages` in `settings.ini` and restart WindowsHelper. The tab contains independently controlled **Modbus Slave** and **MQTT Broker** pages. Both services start stopped. To start a service on subsequent launches, select **Start with WindowsHelper** on its page and save.

The optional `[ProtocolServers] ConfigFile` path selects the JSON profile on startup. An empty setting uses `protocol-servers.json` in the current user's local application data directory. **Save settings and map** records the current Modbus values, including remote writes. **Save settings** on the MQTT page also preserves the current map. Mosquitto's database is stored in a sibling directory named after the profile with an added `-mqtt` suffix.

## Modbus Slave

The sample map contains unit 1 and wire address 0 in all four tables. Read it from Modbus Master using TCP port 1502. For RTU, choose the serial device, baud rate, parity, and stop bits on the server page. The server uses eight data bits. RTU unit addresses run from 1 through 247. RTU unit 0 addresses broadcast writes and never replies.

Select a unit and a table to edit its values. Addresses are zero-based. The editor accepts Boolean, signed and unsigned 16-bit and 32-bit integers, and 32-bit floating-point values. The 32-bit formats occupy two addresses with the high word first. The grid shows the raw words on the wire. Coils and discrete inputs accept 0 and 1. Local edits can populate all four tables. Remote writes address coils and holding registers.

| Function | Support |
| --- | --- |
| 01–04 | Read coils, discrete inputs, holding registers, or input registers |
| 05, 06 | Write one coil or holding register |
| 15, 16 | Write multiple coils or holding registers |
| 22 | Mask write holding register |
| 23 | Write and then read holding registers atomically |
| 43/14 | Basic and individual device identification |

The server returns standard exceptions for unsupported functions, unmapped ranges, and malformed PDUs. Unknown TCP units receive exception `0x0B`. RTU ignores unknown unit IDs and invalid CRCs. TCP and RTU can share one register map. Keep ordinary Modbus TCP listeners on trusted networks, since the protocol has no built-in authentication. [Modbus application, TCP, and serial specifications](https://www.modbus.org/modbus-specifications)

**Import map** replaces the live map after validation. **Export map** captures the current values. The version 1 JSON format uses an array of `[unit, table, address, value]` rows. Table IDs 0 through 3 are coils, discrete inputs, holding registers, and input registers respectively.

## MQTT Broker

Set a port for each listener to enable TCP, TLS, WebSocket, or secure WebSocket. Set a port to 0 to disable that listener. Use `/mqtt` for WebSocket clients. All listeners share the bind address and authentication settings. A non-loopback bind requires TLS for every enabled listener, a password file, and an ACL file. Use `mosquitto_passwd` to create a hashed password file and Mosquitto topic ACL syntax to define publish and subscribe permissions. A TLS listener needs a PEM certificate and private key. Queue limits apply per client and connection limits apply per listener.

The broker supports MQTT 3.1.1 and 5.0, QoS 0–2, retained messages, session persistence, Last Will, and shared subscriptions. The status shows cumulative accepted connections and publish counts for the current broker run. [Mosquitto configuration reference](https://mosquitto.org/man/mosquitto-conf-5.html)

## Build and package

The native plugin is built with the host. For a Windows release, supply the extracted official Mosquitto 2.1.4 runtime directory. Use `-DWINDOWSHELPER_MOSQUITTO_DIR=<directory>` for CMake, or `/p:WindowsHelperMosquittoDir=<directory>` for MSBuild. CMake also includes the runtime in its install output. The Windows package places the broker, shutdown utility, DLLs, password tool, and license notices in `mosquitto` beside the application. A custom Windows executable must have its matching `mosquitto_signal.exe` alongside it. On Linux, the plugin can launch Mosquitto from the system path. [Official Mosquitto packages](https://mosquitto.org/download/)

## Tests

`WindowsHelper.ProtocolServers` exercises the Modbus responder, TCP listener, and broker configuration. The [MQTT integration runner](../tests/e2e/README.md#mqtt-broker-integration-tests) exercises the managed broker over all four listener types and checks authentication, topic permissions, QoS, retained messages, and session recovery.
