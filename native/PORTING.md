# Native backend parity checklist

The Python implementation retained in `scripts/api_server.py` is the behavioral
reference. The native backend is built from `native/src/`. The SBC Mode Monitor
(now the separate `oc-tunneled-mode-monitor` plugin) remains Python and the frontend assets remain unchanged.

## Implemented in C

- [x] Threaded HTTP listener on TCP 8765 and static frontend delivery.
- [x] Dynamic IPv4 access policy based on active private LAN interfaces;
      loopback is allowed and VPN/container interfaces are excluded.
- [x] `GET /`, `/dashboard.js`, `/dashboard.css`.
- [x] `GET /api/dashboard`, `/api/plugins`, `/api/plugins/report`.
- [x] `GET /api/external-host`, `/api/synchronization`.
- [x] `GET /status`, `/api/status`, `/api/printer/info`, `/api/commands`.
- [x] `GET /api/config` and allowlisted `/api/config/{name}` with JSON
      validation and comment stripping.
- [x] `GET /api/calibration/bed_mesh`, `/api/calibration/extruder`,
      `/api/calibration/zoffset`.
- [x] `GET /api/native/status`, `/api/native/print-state`.
- [x] `GET /go_soc`, `/go_tunneled`, `/on`, `/off`, plus dashboard aliases.
- [x] `POST /api/mode/{soc,tunneled}` with current-mode Moonraker safety check.
- [x] `POST /api/screen/{grumpy,helix,happy}`.
- [x] `POST /api/pitemp` with bounded numeric validation and atomic update.
- [x] `POST /api/plugins/{plugin_id}/check-updates`.
- [x] `POST /api/synchronization/{toolchanges,nozzle_hours,extruder,zoffset}`.
- [x] Toolchanges validation and atomic synchronization in both directions.
- [x] Nozzle-hours validation and atomic synchronization in both directions,
      preserving unrelated file content, comments, whitespace and line endings.
- [x] Optional firmwareRes synchronization in both directions, including
      Base64 validation, 1 MiB bounds, atomic replacement and remote mtime
      preservation.
- [x] Avahi-based IPv4 resolution for `.local` names; no hard-coded SBC IP.
- [x] Blocked mode-switch page returns to the exact same-host Referer after
      five seconds; external Referer redirects are rejected.

## Safety invariants

- A mode switch checks the Moonraker instance serving the current mode.
- When Moonraker returns a valid state, only `idle`, `complete`, `cancelled`,
  `standby`, and `error` are accepted. `printing`, `paused`, and `busy` block.
- A Moonraker connection failure or non-200 response does not block recovery
  mode changes. A successful but malformed/unverifiable response does block.
- Remote synchronization runs before the mode marker changes. If the remote
  host is unreachable, the switch continues with local data. If the host is
  reachable but synchronization fails, the switch is aborted.
- FirmwareRes synchronization is skipped unless
  `sync_firmware_res` is true in `/usr/data/opencreator/api-server.json`.
- The launcher executes the compiled MIPS binary directly; the SBC service
  remains Python.

## Validation

```sh
make -C native clean test
```

The host suite uses mock Moonraker and SBC HTTP services. It covers dashboard
payloads, plugin inventory/report, pitemp, blocked Referer return, mode safety,
toolchanges and nozzle-hours in both directions, invalid remote data, firmware
calibration upload/download, and synchronization JSON structure. The suite is
also run under AddressSanitizer and UndefinedBehaviorSanitizer.

The target cross-build must use `native/build-mipsel.sh`, which applies the
Creator 5 XBurst2 toolchain flags and checks the resulting ELF metadata. The
native launcher must not be deployed until the MIPS executable has been built
and verified on the Creator 5 hardware.
