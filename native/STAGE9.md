# Stage 9 — API parity and synchronization

Stage 9 adds the C synchronization client and completes the main HTTP API
surface used by the unchanged Creator dashboard. The Mode Monitor on the SBC
continues to run its existing Python service.

Implemented modules:

- `sync.c`: mDNS resolution, HTTP client, toolchanges/nozzle-hours bidirectional
  synchronization, optional firmwareRes Base64 transfer, atomic local writes,
  mtime preservation, and `/api/synchronization` data collection.
- `dashboard.c`: Moonraker-backed dashboard data, network addresses,
  temperatures, MCU status and External Host status.
- `plugins.c`: installed/available plugin inventory, manifest/catalog metadata,
  plugin report, Git status/update checks and manager state.
- `routes.c`: remaining dashboard, synchronization, plugin and pitemp routes,
  same-host Referer return page and mode restart wait page.
- `moonraker.c`: state is extracted specifically from `print_stats`, not from
  the first generic `state` key in the Moonraker response.

Host regression tests pass. The native target remains marked as not production
ready until the Creator 5 MIPS binary is cross-compiled with the supplied
XBurst2 toolchain and verified on-device.
