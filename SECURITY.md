# Security Policy

## Supported versions

This is a solo side project without a long-term support model. Only the latest commit on `master` receives fixes.

## Reporting a vulnerability

Please **do not open a public issue** for a security problem.

Use GitHub's [private vulnerability reporting](https://github.com/kurta999/WindowsHelper/security/advisories/new) instead. If that is unavailable, email `nmsstulaj@gmail.com` with `[SECURITY]` in the subject.

Please include:

- the affected component (CAN/ISO-TP parsing, Modbus, the TCP backend, the HTTP graph server, the settings or XML loaders, …),
- a description of the impact,
- a reproducer — a frame dump, a request, or a configuration file is ideal.

I will acknowledge the report as soon as I can and let you know whether it is accepted. Since this is maintained in spare time, please allow a reasonable window before public disclosure.

## Threat model

Worth knowing before reporting:

- The application is designed to run on a **trusted local machine** for the user's own convenience. It is not hardened against a local attacker who already has code execution on the same account.
- The **TCP backend**, the **HTTP graph server** (port 2005 by default) and the **sensor backend** are unauthenticated by design and are meant for a trusted LAN. Exposing them to the internet is not a supported configuration — but memory-safety issues in their parsers are in scope and are worth reporting.
- **Macros execute arbitrary commands** by design (`BASH[...]`, `CMD[...]`), so a writable `settings.ini` is equivalent to code execution. That is intended behaviour, not a vulnerability.

Memory-safety bugs, crashes and parser issues reachable from untrusted input (CAN frames, Modbus responses, TCP payloads, configuration files) are always in scope. The protocol parsers are continuously checked by ASan/UBSan builds and libFuzzer targets in CI.
