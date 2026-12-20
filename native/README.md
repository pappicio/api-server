# Native C API Server for Creator 5

The Creator 5 API Server backend is implemented in C and launched directly as a
native MIPS executable. The Mode Monitor installed on the external SBC remains
Python and is not changed by this port. The existing frontend assets are served
unchanged.

## Build and test

Host regression suite:

```sh
make -C native clean test
```

Cross-compile on the Ubuntu machine with the Creator 5 XBurst2 toolchain:

```sh
native/build-mipsel.sh
```

The script uses the matching MIPS32r2, little-endian, O32, NaN2008 ABI and
produces `native/build/api-server-native-mipsel`, which is the executable used
by `scripts/api-server.sh`. Set `TC_DIR` if the toolchain is installed in a
different directory. The toolchain's configured sysroot is used automatically.

## Runtime

- TCP port: `8765`
- Backend: native C, pthread-based HTTP server
- Frontend: existing `frontend/` files, unchanged
- SBC Mode Monitor: separate plugin `oc-tunneled-mode-monitor` (Python, on the SBC)
- Remote discovery: Avahi mDNS resolver, preferring configured host names over
  hard-coded addresses
- Remote synchronization: toolchanges, nozzle hours, and optional firmwareRes
  calibration files

The native binary is not installed or selected automatically by the build
process. The installer refuses to start the plugin if the MIPS executable is
missing. No Python API backend is packaged or launched on the Creator 5. Only the SBC
Mode Monitor remains Python, as before.

`production_ready` remains false in `/api/native/status` until the compiled
XBurst2 binary is verified on the Creator 5 hardware. Host tests do not replace
that final device validation. During a mode switch, a Moonraker connection
failure does not block recovery; a valid non-idle state or malformed successful
response does block.
