# OpenCreator API Server

OpenCreator API Server is a modular API and dashboard component for the FlashForge Creator 5 running OpenCreator.

> **Disclaimer**
>
> This plugin is provided "as is", without warranty of any kind, express or implied. Whoever installs or uses it does so entirely at
> their own risk and under their own full responsibility. To the maximum extent permitted by law, the author accepts no
> liability of any kind for any damage, loss or injury, direct or indirect, to the printer, to prints, to property, to data or
> to people, arising from installing it, using it or not being able to use it. By installing it you accept these terms.

It provides local printer APIs, a web dashboard, configuration and calibration access, screen management, and SoC / Tunneled mode switching.

It can operate independently on the Creator 5. A remote Linux host is optional and is only required for features that depend on remote monitoring and synchronization.

## Features

- Web dashboard served directly by the API Server.
- Local printer status and information.
- Printer configuration access.
- Firmware calibration file access and synchronization.
- SoC / Tunneled mode switching.
- GrumpyScreen, HelixScreen and HappyScreen switching.
- External Host connectivity and status monitoring.
- Toolchange counter and nozzle usage synchronization.
- Optional firmware calibration synchronization.
- Installed plugin discovery and update information.
- Local operation when the External Host is unavailable.

## Native C backend

The Creator 5 API Server backend is built as a native MIPS executable from
`native/src/`. The existing dashboard frontend is served unchanged. The Mode
Monitor on the external SBC is its own plugin, `oc-tunneled-mode-monitor`,
installed on the SBC by this plugin's installer. No Python API backend is
packaged or launched on the Creator 5.

Build and test on the Ubuntu toolchain host with `make -C native clean test`
and `native/build-mipsel.sh`. The installer requires the resulting
`native/build/api-server-native-mipsel` binary. The package is not considered
production-ready until that exact MIPS executable is verified on the Creator 5;
see `native/README.md` and `native/PORTING.md`.

## Architecture

The integration consists of two independent components.

| Component | Device | Responsibility |
|---|---|---|
| OpenCreator API Server | FlashForge Creator 5 | Local APIs, dashboard, printer management and mode switching |
| Mode Monitor | Raspberry Pi, Radxa ZERO 3W or compatible Linux host | Remote monitoring, synchronization endpoints and External Host integration |

Repository for the companion component:

https://github.com/pappicio/oc-tunneled-mode-monitor

Both components are needed for the complete Creator 5 / remote host integration. However, the API Server does not require the remote component to provide its local functionality.

### Standalone operation

The API Server continues operating when the External Host is:

- Not configured.
- Offline or unreachable.
- Temporarily unavailable.

Local dashboard data, printer APIs, configuration access, calibration access and local controls remain available.

Only features requiring the remote host are unavailable or skipped. Remote connectivity problems must not prevent the Creator 5 from operating in SoC mode.

## Requirements

- FlashForge Creator 5 running OpenCreator.
- Python available at `/usr/data/python-hf/bin/python3`.
- Moonraker available locally on port `7125`.

For remote integration:

- Raspberry Pi, Radxa ZERO 3W or compatible Linux host.
- Remote host (optional): the Mode Monitor is installed on it automatically by this plugin (see below).
- Network connectivity between the Creator 5 and the remote host.

## Installation

Install the API Server plugin on the Creator 5 using the OpenCreator plugin installation mechanism.

The plugin includes:

- `install.sh`
- `update.sh`
- `uninstall.sh`
- `native/src/` (native C API Server)
- `frontend/`

The installer checks the required Creator 5 dependencies, installs the API Server files and configures the optional remote host integration.

Nothing else is needed to run it: `oc-plugin` starts the API Server at boot, as a service, and starts it again if it stops. Script Runner is no longer used.

A remote host is not mandatory for installation or local operation.

### External Host configuration

The API Server configuration is stored in:

```text
/usr/data/opencreator/api-server.json
```

Example:

```json
{
    "remote_host": "192.168.1.50",
    "sync_firmware_res": true
}
```

- `remote_host`: address of the SBC. With OpenCreator's link the API Server keeps it up to date by itself.
- `sync_firmware_res`: enables or disables firmware calibration synchronization.

The remote host is optional. Its absence does not disable the local API Server.

## Dashboard

The API Server includes a web dashboard served by its existing HTTP server.

Open:

```text
http://CREATOR_IP:8765/
```

The dashboard uses the same API Server process and port. It does not start a separate web server.

The dashboard provides access to local printer information, configuration, calibration, mode controls, screen controls, External Host status and synchronization information.

### External Host status

The dashboard reports whether the remote host is configured and reachable.

Remote-dependent information and actions are handled independently from local printer functionality.

When the External Host is unavailable, the dashboard remains usable and local controls remain available.

### Mode controls

The dashboard provides controls for switching between:

- SoC mode.
- Tunneled mode.

A mode transition can proceed even when Moonraker or the External Host is unreachable. Remote synchronization is skipped when the External Host cannot be reached; if it is reachable but synchronization fails, the transition is aborted.

### Screen controls

The dashboard provides controls for switching between:

- GrumpyScreen.
- HelixScreen.
- HappyScreen.

### OpenCreator commands

Under Controls there is a button for each command in `/usr/data/opencreator/startup/commands`
(`oc-switchscreen` is left out: the screens have their own buttons). The folder is read every time,
the output shows in the page, and in Tunneled mode only the ones that work there are shown
(Restart Klipper and Support zip are then in the Mode Monitor, on the SBC).
In Tunneled mode **OpenCreator update** runs OpenCreator's own `oc-tunneled`, with the choice to leave out the firmware
of the boards. **Restart Creator** restarts the printer, in both modes.
Restarting Klipper or the Creator and updating OpenCreator are refused during a print.

A command this plugin does not know is shown but off, because it runs as root. Allow it in
`/usr/data/opencreator/api-server.json`:

```json
"enabled_commands": ["name.sh"]
```

### Plugin information

The dashboard can discover installed plugins by reading their manifests under:

```text
/usr/data/opencreator/plugins/
```

Plugin manifests use the `opencreator-plugin.json` format.

The dashboard can present installed plugin information and available version/update information.

Each card also shows the state of the plugin's `service` startup items, read the same way `oc-plugin status` does (pid file in `plugins/.run`, the runner's marker in `/proc`, the last `===` line of its log in `/tmp`):

| Badge | Meaning |
|---|---|
| Running | the service is up |
| Crashing | it keeps exiting and oc-plugin keeps restarting it; the last error line is shown on the card |
| Stopped | not running |
| Disabled | the plugin is disabled (`oc-plugin enable <id>`) |

Items of type `once` run at boot and exit by design: they are not watched. The **Stopped** filter lists the plugins with a service that is not running.

### Installing and updating plugins

The dashboard runs the official `oc-plugin` for you; it does not replace it:

- **Install** (plugins not installed yet): `oc-plugin install <id>`, or `oc-plugin install <url>` for the ones that only `api-server_my_plugins.json` has
- **Install from URL** (any git repository): `oc-plugin install <url>`
- **Update** (after *Check for updates* found one): `oc-plugin update <id>`
- **Force Update** (the plugin has local changes): `git checkout -- .` in the plugin folder; untracked files that the update brings too (git refuses to overwrite them) are deleted, the repository version replaces them; then `oc-plugin update <id>`. Other untracked files (settings, data) are kept.
- **Remove**: `oc-plugin remove <id> --keep-data`; with the box ticked its saved settings and data are deleted too.
- **Open**: the plugin's web page (its `open_link`).

The buttons at the top of the page open the same links. The darker ones are the plugins installed on the SBC, read through its Mode Monitor: they are there only while the SBC answers.

**Install** and **Remove** ask user and password of an SSH account of the Creator: `opencreator` is suggested, any other administrator account (uid 0) can be typed. They are checked on the Creator, never stored; after 5 wrong tries wait one minute. The connection is plain HTTP, like the rest of the page: use it on your own network.

The job runs in a terminal on the Creator and its output is shown live, so an `install.sh` can ask questions (SSH host, user, password...): type the answer and press Enter; *hide (password)* turns on by itself when a password is asked, and the terminal does not echo it. **Ctrl+C** stops the job. One job runs at a time, never while a print is running or paused nor while Klipper is busy (calibration, homing, any macro), because it can restart Klipper or Moonraker, and it keeps running if the API Server is restarted by its own update. Requests need the `X-OC-Update: 1` header, so a page on another site cannot start a job.

The catalog is the copy `oc-plugin` keeps in `/usr/data/opencreator/plugins/.catalog.json`, downloaded from the [plugin-catalog](https://github.com/FlashForge-C5-Modding-Group/plugin-catalog) repository at boot and at every `oc-plugin search` or install (the older `catalog.json` shipped with OpenCreator is only the fallback), so the **Available** filter lists every catalog plugin that is not installed, with its note and an **Install** button. Plugins whose `requires.modes` does not include the current mode (`soc`, or `sbc` on a tunneled printer) show *Only soc* / *Only tunneled* (oc-plugin itself decides whether they can be installed).

**`api-server_my_plugins.json`**, a file of this plugin, is a second list with the same format, `{"plugins": [ ... ]}`: its plugins are shown and installed like the others, also when the catalog does not have them. A plugin that is in both (same `id` or same repository) is listed once, as it is in the catalog. Each card says where the plugin comes from: *Official* and *Unofficial* (that catalog), *Own* (only in this file). One entry:

```json
{
  "id": "oc-example",
  "name": "OC Example",
  "author": "pappicio",
  "description": "What it does.",
  "url": "https://github.com/pappicio/oc-example.git",
  "note": "Anything to know before installing."
}
```

**SBC Plugins** is there only when an SBC answers (the address of the link, or the saved one). Without one there is **+ Add SBC** instead: it runs `scripts/add-sbc.sh` in the terminal window, which asks the address and the login of the SBC and installs over SSH the oc-plugin manager, the Mode Monitor and mDNS there. The SBC must already have Klipper for tunneled mode ([opencreator-tunnel](https://github.com/FlashForge-C5-Modding-Group/opencreator-tunnel)). The page looks again every minute.

The plugins for the SBC are in `my_tunneled_plugins.json` of the [Mode Monitor](https://github.com/pappicio/oc-tunneled-mode-monitor), and appear here under **SBC Plugins**.

Check for updates uses `git ls-remote` (no GitHub API, no rate limit), also for plugins installed from a URL that are not in the catalog.

## Service

`oc-plugin` runs the API Server as a service (`scripts/api-server.sh`). State and log, over SSH on the printer:

```sh
oc-plugin status
oc-plugin logs api-server
```

The program is at:

```text
/usr/data/opencreator/plugins/api-server/native/build/api-server-native-mipsel
```

The API Server uses the existing HTTP server on port `8765`.

The dashboard and API endpoints share the same server and process.

## Mode switching

The API Server exposes mode-switching endpoints:

- `GET /go_tunneled`
- `GET /go_soc`
- `POST /api/mode/tunneled`
- `POST /api/mode/soc`

The browser endpoints initiate the requested transition and provide the corresponding waiting and redirection behavior.

The POST endpoints are used by the dashboard controls.

### Switch to Tunneled mode

The Creator 5 initiates the transition to Tunneled mode.

When the remote host is available, the API Server coordinates the required synchronization before scheduling the transition.

After the transition, the browser can be redirected to the remote Klipper interface.

### Switch to SoC mode

The remote integration can request a transition back to SoC mode through the Creator 5 API Server.

When the remote host is available, synchronization is performed before the transition.

The Creator 5 then schedules the required reboot and returns to its local interface.

### Legacy mode endpoints

The following endpoints remain available for compatibility:

- `/on`
- `/off`

## On the touchscreen (1.27.0)

With [HappyScreen](https://opencreatorcfw.github.io/happyscreen/) 0.8.0 or newer the touchscreen can have a **Creator + SBC** page. Turn
on **Add to HappyScreen** in the section HappyScreen of the Dashboard and tick what you want there; it is saved at once. It is off
until you want it. On the screen: **Settings**, **HappyPlugins**, or hold a widget on the home screen and add **Creator + SBC**.

- CPU, RAM, temperature, IP and uptime of the two machines, with a graph of their CPU. They are read only while the page is open.
- Switch between SoC and tunneled mode, restart of the SBC and of the Creator: each takes two taps, and is refused during a print or
  while a plugin is being installed. It never goes to tunneled mode while the SBC is off.
- There is no login on the touchscreen: who can touch it, or use the Moonraker of the printer, can use what you ticked.

## Data synchronization

The API Server coordinates synchronization between the Creator 5 and the remote Mode Monitor.

Supported data includes:

| Data | Description |
|---|---|
| Toolchange counters | Synchronization of toolchange counts |
| Nozzle usage | Synchronization of cumulative nozzle usage hours |
| Firmware calibration | Optional synchronization of supported calibration files |
| External Host temperature | Remote system temperature information |

Remote synchronization is skipped when the External Host is unavailable.

### Toolchange counters

Creator 5 toolchange data is stored in:

```text
/usr/data/opencreator/klipper/config/toolchanges.txt
```

The remote Mode Monitor provides the corresponding synchronization API.

### Nozzle usage

Nozzle lifetime counters are stored in:

```text
/usr/data/opencreator/klipper/config/c5_misc_variables.cfg
```

The supported variables are:

- `nozzle_seconds_t0`
- `nozzle_seconds_t1`
- `nozzle_seconds_t2`
- `nozzle_seconds_t3`

The remote Mode Monitor provides the corresponding nozzle usage API.

### Firmware calibration synchronization

Firmware calibration synchronization is optional and controlled by:

```json
"sync_firmware_res": true
```

The Creator 5 calibration directory is:

```text
/usr/data/firmwareRes/config/
```

Supported files:

- `extruder.json`
- `zoffset.json`

`test.json` is intentionally excluded.

The target mode determines the authoritative side: switching to SoC uploads Creator files to the SBC; switching to Tunneled downloads SBC files to the Creator. Original timestamps are preserved and local file replacement is atomic.

When synchronization is disabled, no firmware calibration transfer is performed.

The remote Mode Monitor must support the following endpoints:

```text
GET  /api/firmware_res
POST /api/firmware_res
```

## API endpoints

The API Server listens on:

```text
0.0.0.0:8765
```

The following endpoints are provided by the Creator 5 API Server.

### Status and information

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/` | Dashboard |
| GET | `/status` | Current mode status |
| GET | `/api/status` | API status information |
| GET | `/api/external-host` | External Host configuration and availability |
| GET | `/api/printer/info` | Printer information |
| GET | `/api/config` | Printer configuration |
| GET | `/api/config/` | Configuration access |
| GET | `/api/synchronization` | Synchronization status |

### Calibration

The API provides calibration access through:

```text
/api/calibration/
```

Supported calibration resources include:

- `bed_mesh`
- `extruder`
- `zoffset`

### Mode and screen controls

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/go_tunneled` | Initiate Tunneled mode transition |
| GET | `/go_soc` | Initiate SoC mode transition |
| POST | `/api/mode/tunneled` | Request Tunneled mode |
| POST | `/api/mode/soc` | Request SoC mode |
| POST | `/api/screen/grumpy` | Switch to GrumpyScreen |
| POST | `/api/screen/helix` | Switch to HelixScreen |
| POST | `/api/screen/happy` | Switch to HappyScreen |
| GET | `/api/oc-commands` | OpenCreator commands that can be run |
| POST | `/api/oc-commands/run` | Run one: `{"name":"...","args":"..."}`, header `X-OC-Update: 1` |

### Synchronization and commands

The API also provides:

- `/api/synchronization`
- `/api/commands`
- `/api/pitemp`

`POST /api/pitemp` receives remote host temperature information.

The companion Mode Monitor provides its own synchronization endpoints, including:

```text
/api/toolchanges
/api/nozzle_hours
/api/firmware_res
```

Both components use port `8765` on their respective devices. There is no port conflict.

## Update

Use the OpenCreator Plugin Manager to update the API Server.

The updater:

- Updates the API Server source files.
- Preserves the existing runtime configuration.
- Restarts the API Server.

The updater does not manage personal Klipper configuration, navigation files or user-defined macros.

## Uninstallation

Use the OpenCreator Plugin Manager to remove the API Server.

The uninstaller removes the plugin-managed API Server files and runtime integration.

It does not modify unrelated user configuration.

The following configuration is preserved:

```text
/usr/data/opencreator/api-server.json
```

Personal Klipper configuration, macros and navigation entries are not managed by the API Server installer or uninstaller.

## Troubleshooting

### Dashboard is not responding

Check that it is running, and start it again if it is not:

```sh
oc-plugin status
oc-plugin restart api-server
```

Confirm that the program exists:

```text
/usr/data/opencreator/plugins/api-server/native/build/api-server-native-mipsel
```

Check that port `8765` is listening on the Creator 5.

### External Host is unavailable

Check the `remote_host` value in:

```text
/usr/data/opencreator/api-server.json
```

Verify network connectivity and confirm that Mode Monitor is running on the remote host.

Local API Server functionality does not depend on remote connectivity.

### Mode switching to Tunneled fails

Confirm that the External Host is configured and reachable.

Verify that the remote Mode Monitor service is running and that the required synchronization endpoints are available.

### Screen switching fails

Check that the requested screen is installed and that its corresponding runtime service is available.

### Calibration synchronization fails

Check that `sync_firmware_res` is enabled and that the remote Mode Monitor supports:

```text
GET  /api/firmware_res
POST /api/firmware_res
```

## License

See the repository license.

## Mode Monitor on the SBC (automatic)

Then, if an SBC answers on Moonraker, the installer checks it:

- it asks the SSH user (default `pi`) and port (default `22`), then in one SSH session (password asked by ssh, `scripts/sbc-bootstrap.sh`):
  1. removes leftovers of older versions (`klipper-mode-monitor` and `oc-tunneled-tools` systemd services, `~/klipper_mode_monitor`);
  2. installs or updates the OC plugin manager for SBC (`oc-plugin`, its `install.sh` is re-runnable);
  4. `oc-tunneled-mode-monitor`: `oc-plugin update` if already installed, otherwise install. A local copy is reinstalled from GitHub (`--keep-data`), so `oc-plugin update` works afterwards.
- uses the SBC as Remote Host when none is set.

If no SBC answers, only the SoC part is installed. To redo only the SBC step: `sh scripts/install_sbc.sh` in the plugin folder. Uninstalling this plugin does not touch the SBC; remove the plugins there with `oc-plugin remove`.


## Notifier on the SBC (1.24.0)

With [oc-tunneled-notifier](https://github.com/pappicio/oc-tunneled-notifier) on the SBC, the Klipper module
`klippy/oc_sbc_notifier.py` tells it, in SoC mode, which macros are run on the printer (only the ones chosen in its page), and
passes on the notifications of the plugins that call `127.0.0.1:8888`. It also includes `notifier/notifier.cfg`, the custom
macros that the notifier copies here. Without that notifier, or with `opencreator_notifier` on the printer, it does nothing.

## Fan of the SBC (1.28.1)

With [oc-tunneled-opi-pwm-fan](https://github.com/pappicio/oc-tunneled-opi-pwm-fan) on the SBC, the Klipper module
`klippy/oc_sbc_fan.py` shows `OrangePi3W` in the temperature panel in SoC mode too: temperature, RPM and % of the fan, from the
values that the SBC sends over the bridge, read every second. It appears at the first Klipper start after the first values. Without that plugin, or
with a sensor of that name already in the config, it does nothing.

## Klipper sections for other plugins (1.28.5)

What a plugin of the SBC needs in the Klipper of the printer is in `/usr/data/opencreator/klipper/config/api-server/`, one
`<plugin>.cfg` each. The installer writes `oc-tunneled-notifier.cfg` and `oc-tunneled-opi-pwm-fan.cfg` there, with
`api-server.cfg` for its own macro `TUNNELED_MODE`, and keeps them up to date. Another plugin, or you, can add a file of its own: it is never touched, and it is loaded at the next Klipper start.

`config/api-server.cfg`, linked by `oc-plugin`, loads the folder. It is not in `my-printer.cfg` because then a disabled API Server
would leave sections without their module, and Klipper would not start.

## Safe mode switching (native C backend)

The API checks the Moonraker belonging to the current mode: local Moonraker in SoC mode, External Host Moonraker in Tunneled mode. When Moonraker returns a valid state, only `idle`, `complete`, `cancelled`, `standby`, and `error` are accepted. Known active states such as `printing`, `paused`, and `busy` block the transition. A Moonraker connection failure or non-200 response does not block a recovery mode change; a successful but malformed response does.

Remote synchronization runs before changing the mode marker, and the newest data always wins whatever the mode: toolchanges by the larger `Total`, nozzle hours by the larger value per tool (both sides updated), firmwareRes files by the newer modification time. The oc-zsafe-home flag (`zsafe_last_z.json`) is mirrored from the current mode's side (M84 first, so Klipper saves Z): copied if present, deleted on the other side if absent; best effort, it never blocks the switch. If the External Host is unreachable, the transition continues with local data. If the host is reachable but synchronization fails, the transition is aborted. The browser's blocked page returns to the exact same-host Referer after five seconds.

## Which computer can be the SBC

Any one with Linux and systemd (Debian, Ubuntu, Raspberry Pi OS, Armbian, Mint), on the same network, with SSH on and a user that can use `sudo`: a Raspberry, an Orange Pi, a mini PC, an old notebook.

- **Without Klipper**: it runs the plugins for a printer in SoC mode. The API Server refuses to switch to tunneled mode, because nothing would drive the printer.
- **With Klipper and Moonraker** ([opencreator-tunnel](https://github.com/FlashForge-C5-Modding-Group/opencreator-tunnel)) and the USB cable: tunneled mode too. They can be installed later: the plugins that are already there are loaded at their next start.

The first plugin installed on the printer asks for it once: IP address, user, SSH port, password. It installs there the oc-plugin manager and the Mode Monitor, and links the two; after that nothing is asked any more. To add it later: **+ Add SBC** in the dashboard of the API Server.

OpenCreator copies the settings between the printer and the SBC by itself (`OC_CONFIG_SYNC`), the folders of these plugins included. Each folder belongs to one machine only, `api-server` to the printer and `mode-monitor` to the SBC: the copy on the other one is removed (here `config/mode-monitor`, when the API Server starts), so that it never comes back over newer files.

## Access from other networks

This server answers only to the network where the printer is; to anyone else it says `Access denied`, with the address it sees. For a VPN (Tailscale, WireGuard) or another VLAN: Dashboard, **Infos**, **Allowed networks**, one per line, for example `100.64.0.0/10` or `10.8.0.0/24`. It asks the same password as the plugins, and needs no restart. At most 16; outside the private ranges and `100.64.0.0/10` only up to a `/24`. The SBC has its own list. By hand: `/usr/data/opencreator/api-server-networks.txt`.

Whoever is on an allowed network can do everything the page does. Do not open the port 8765 on the router.

## Printers with 256 MB of memory (1.39.0)

HelixScreen is too big for them, and OpenCreator itself advises against it. On these printers it is not downloaded, unless you answer yes to "Install HelixScreen anyway?", and it is not among the buttons. Once installed it can be used, and both Dashboards have the button **Uninstall Helix to free RAM**, at the right of the screens; if it is the screen in use, HappyScreen is switched on first. If it was there before, install and update ask whether to uninstall it. Every answer is remembered. To have it after a no, on the printer: `sh /usr/data/opencreator/bridge/cmd/oc-screen get-helix`. GrumpyScreen and HappyScreen come from the OpenCreator repositories. With 512 MB nothing changes.

## Tunneled mode only with the cable (1.38.0)

The switch to tunneled mode is there only while the printer sees the SBC on its USB port: in the Dashboard, in the Mainsail menu and on the HappyScreen page of API Server. Without the cable the macro `TUNNELED_MODE` refuses too, and says why, so that the printer is never left with nobody that drives it. The comparison of the counters between the two machines follows the same rule: without the cable only the counters of the printer are shown. Connect the cable and everything is there again.

The way back to SoC mode is always there in tunneled mode, also with a broken cable.

## Names instead of addresses (1.37.0)

Dashboard, **Infos**, **Try opencreatorsoc.local and opencreatorsbc.local instead of the IP addresses**. Off by default. It is one setting for both machines: changed on one page, it is on the other in a few seconds; if the other machine is off, when it is back (the last change wins).

- On: API Server answers for `opencreatorsoc.local` and Mode Monitor for `opencreatorsbc.local`, with the address of the moment. The mDNS plugins and Avahi are not needed. They are the names of the machines: every page works with its own port, for example `http://opencreatorsbc.local:8888`.
- The buttons of the Dashboards use a name only if the device you are on finds it, else the IP. The Mainsail menu uses the names for everybody.
- Off: nothing answers, and every link is by IP. The plugins find each other by IP in both cases.
- The names stay in the local network: over a VPN or from another VLAN use the IP. With two printers on the same network, turn it on for one only.

## Between the two machines (1.36.0)

- **Address**: from OpenCreator's link (`<plugins>/.link.json`), else mDNS if it is there, else the saved one. No names needed; links in the pages and in the Mainsail menu are by IP and follow it.
- **Commands that write in the config of the printer** (`oc-config`, `oc-screen`, `ocpm-lines`, `oc-notifier-macros`, `oc-wled-macros`, `oc-midi-files`): the plugins of the SBC send them through the link, which signs them (`/peer/plugin/api-server/api/peer-cmd/<name>?t=<seconds>`, taken only from this machine: the service of the link has checked the signature). What this API Server writes on the SBC goes the same way.
- When both machines are up to date (`oc-ready` and `peer-ready` on the board) and linked, those commands are refused if they are not signed.
- **Temperatures and other values** of the board go directly, as before: they are sent every second, and signing each one would take time from Klipper in SoC mode. The MIDI player too: a tune lasts longer than the 30 s of the link.
- Without the link, or with an older Mode Monitor, everything works as before.

## Bridge (1.17.0): canale generico SBC <-> Creator

Bacheca dati in `/usr/data/opencreator/bridge/data/<chiave>` (chiave `[a-z0-9_-]`, max 32 caratteri, valore max 4 KB):

- `POST /api/data/<chiave>` body = valore (scrittura atomica)
- `GET /api/data/<chiave>` -> `{"key","value","age_s"}`
- `DELETE /api/data/<chiave>`
- `GET /api/data` -> elenco chiavi con eta'

Comandi in `/usr/data/opencreator/bridge/cmd/<nome>` (script eseguibile, non scrivibile da group/other; li installano i plugin):

- `POST /api/cmd/<nome>` body -> stdin, header `X-OC-Timeout` (1..120 s, default 30) -> `{"success","rc","timeout","stdout","stderr"}`
- `GET /api/cmd` -> elenco comandi

Installati da questo plugin, per scrivere nei config della Creator in tunneled, quando il suo Moonraker e' spento (in SoC rifiutano):

| Comando | Usato da | Cosa puo' scrivere |
|---|---|---|
| `ocpm-lines` (1.24.5) | `oc-tunneled-power-manager` | le righe dei suoi trigger, dentro le macro |
| `oc-notifier-macros` (1.24.6) | `oc-tunneled-notifier` | `notifier/notifier.cfg`, solo sezioni `gcode_macro` |
| `oc-wled-macros` (1.24.6) | `oc-tunneled-wled` | le sue macro WLED e la luce della stampante, in `config/api-server/oc-tunneled-wled.cfg` |
| `oc-happyscreen` (1.24.7) | `oc-tunneled-wled`, `oc-wled`, `oc-tunneled-power-manager`, `opencreator_power_manager`, `oc-tunneled-spaghetti`, `oc-spaghetti`, `oc-tunneled-notifier`, `opencreator_notifier`, `oc-midi`, `oc-tunneled-opi-pwm-fan`, `oc-wireguard` (1.30.0), `oc-jukebox`, `oc-tunneled-jukebox` (1.34.0), `oc-tunneled-orca-redirect` (1.41.0) | la loro pagina per lo schermo (HappyPlugin di HappyScreen 0.8.0+), in `/usr/data/happyscreen/plugins`: solo quelle nella cartella `happyscreen/` di questo plugin. Dalla 1.24.13 l'app Android le legge da qui (`{"pages": 0}`, sola lettura) |
| `oc-wg-route` (1.30.1) | `oc-tunneled-wireguard` | niente: mette o toglie la rotta `10.87.92.0/24` verso l'SBC che chiama, solo se il kernel di quell'SBC non ha la NAT |
| `oc-screen` (1.31.0) | `oc-tunneled-display-manager`, le macro `SCREEN_`, i bottoni della dashboard | cambia schermo con `oc-switchscreen` (mai durante una stampa), l'indirizzo di Moonraker nel config dello schermo, e le macro in `config/api-server/oc-tunneled-display-manager.cfg`. Niente resta in memoria |
| `oc-midi-play` (1.32.0) | `oc-tunneled-midi` | niente: in tunneled suona un file MIDI sul buzzer, preso dall'SBC che lo chiede, e finisce col brano. In C: sorgente `native/midi/oc_midi_play.c`, col comando per compilarlo in testa |
| `oc-midi-files` (1.32.0) | `oc-tunneled-midi` | i brani in `config/midi/` e le macro in `config/api-server/oc-tunneled-midi.cfg`, anche in SoC. Le macro le scrive lui dalla lista dei brani |
| `oc-config` (1.33.0) | `oc-tunneled-cfg-sync` | i `.cfg` di `klipper/config` scelti e confermati nella sua pagina, coi backup in `config/oc-cfg-sync-backup/`, anche in SoC. Cancella solo quelli e i `.conflict`, `.mine`, `.before-save-fix`. Mai attraverso un link |

Variabili passate allo script: `OC_BRIDGE_PEER` (IP chiamante), `OC_BRIDGE_DIR`.
`POST /api/pitemp` resta per compatibilita' e scrive anche la chiave `sbc_temp`.

Proxy verso l'SBC (per i plugin della Creator, che cosi' non devono risolvere nomi `.local`):

- `GET|POST|DELETE /api/sbc/data/<chiave>`, `GET /api/sbc/data`
- `POST /api/sbc/cmd/<nome>` (header `X-OC-Timeout`), `GET /api/sbc/cmd`

L'api-server inoltra a `http://<IP dell'SBC>:8765/api/...` (nome risolto e tenuto in cache 30 s). Se l'SBC non risponde: `502 {"error":"SBC unreachable"}`.

## What it installs or checks

The OpenCreator plugins work together, so installing or updating any of them checks that these are present on both
machines, and installs the missing ones:

| Machine | Plugin | What it is for |
|---|---|---|
| Creator 5 (SoC) | `api-server` (this plugin) | dashboard of the Creator, SoC / tunneled switch, sync with the SBC |
| SBC | [oc-plugin manager for SBC](https://github.com/pappicio/oc-plugin-manager-for-SBC-) | `oc-plugin` on the SBC: installs and starts its plugins |
| SBC | [oc-tunneled-mode-monitor](https://github.com/pappicio/oc-tunneled-mode-monitor) | dashboard of the SBC, SoC / tunneled switch, sync with the Creator |

The two machines find each other with OpenCreator's own link ([oc-plugin link](https://opencreatorcfw.github.io/cfw/rpi-klipper/link/)): mDNS is not needed any more. The plugins opencreator-mdns and oc-tunneled-mdns are removed when all the plugins on both machines are up to date.

For itself, this plugin also installs or checks:

- the macro `TUNNELED_MODE` in `klipper/config/api-server/api-server.cfg` (until 1.28.6 it was in `my-printer.cfg`) and the Mainsail menu entry
- on the SBC, over SSH: updates the Mode Monitor, only if it is older than this API Server needs. To always have the latest, run `oc-plugin update` on the SBC

- **At install** it asks if an SBC is connected. If yes, it asks IP address (suggested when the two are linked), user `[pi]`,
  SSH port `[22]` and password. Without an SBC, only the Creator side is installed.
- What is already there is updated only when its repository has a newer version; its settings stay. The password goes to `ssh` only and is not stored.
- **An update** asks for the other machine only if something is missing there or too old.
- If the other machine is off or the password is wrong, this plugin is installed all the same.
- The link of OpenCreator between the printer and the SBC ([oc-plugin link](https://opencreatorcfw.github.io/cfw/rpi-klipper/link/)): if the two did not link by themselves over the USB cable, it asks `Link the printer and the SBC? [Y/n]` once and then does it for you. The key travels over SSH only. Later, from the plugin folder: `sh scripts/oc-link.sh --ask`; to undo it: `oc-plugin link --remove` on both.
- After the link, the plugins complete the other machine **without SSH and without a password**, in tunneled and in SoC mode (`scripts/oc_setup.py`): requests between API Server and Mode Monitor signed with the key of the link. Only plugins of github.com/pappicio, never during a print. When it is not possible (no link, or an SBC where sudo wants a password) they ask for SSH as before. `oc-plugin link --remove` ends this too.
- During a print nothing of this is installed. To run the check later, from the plugin folder: `sh scripts/oc-peer.sh`
- **Uninstalling** removes only this plugin, never the ones in the table.
