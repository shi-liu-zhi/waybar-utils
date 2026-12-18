# waybar-utils

A small collection of utilities for waybar: standalone quick popup panels for volume,
network, CPU and calendar/tasks, written in C++17 with GTK3 (the same native language
ecosystem as waybar itself).

## Project goal

Provide a set of independently usable waybar utilities, wired into existing modules via
`on-click-right` or a `custom` module, so users get practical status-bar functions on demand.

## Design constraints

### 1. Distribution / package manager coverage

Dependency installation detects the system package manager instead of hardcoding a single
distro command:

- Debian / Ubuntu -> `apt`
- Arch / Manjaro -> `pacman`
- Fedora / RHEL -> `dnf`
- openSUSE -> `zypper`
- Alpine -> `apk`
- Void -> `xbps`

At runtime the audio backend is selected automatically (`wpctl` or `pactl`).

### 2. Non-invasive

- Does not modify waybar source code.
- Does not modify sway / waybar configuration files.
- Installation only writes to the user directory (`~/.local/share/waybar-utils`,
  `~/.local/bin/waybar-utils` and this tool's own config directory) and never overwrites
  existing waybar / sway configuration.
- Waybar integration examples are only printed by `waybar-utils config`; you edit your own
  config.

### 3. Install and uninstall

- Installation and removal are quick (one command).
- `uninstall` removes the install directory, command symlink and this tool's config, and
  never touches waybar / sway configuration.

## Language / i18n

The default language is **English**. To switch to Simplified Chinese, create or edit
`~/.config/waybar-utils/config`:

```json
{
  "language": "zh"
}
```

Accepted values: `en` (default), `zh`, `zh_CN`, `zh-CN` (aliases are normalized). Any
unknown value falls back to English. The same config file also stores
`"obsidian_vault": "/path/to/vault"` and the recent Vault list `"vault_history": [...]`
when set from the calendar panel. A legacy
`~/.config/waybar-utils/config.json` is still read if the canonical `config` file does not
exist.

`XDG_CONFIG_HOME` is respected when locating the config directory.

## Features

The UI uses borderless rounded popups anchored to the bottom-right (above the status bar)
via Wayland layer-shell when `gtk-layer-shell` is available, falling back to a normal
window when it is missing. Panels close automatically when they lose focus (Esc also
closes them). Triggering the same panel again closes the open one (toggle).

Right-click an existing module (or invoke the command directly):

1. **Volume** (`waybar-utils volume`)
   - Show and switch input / output devices
   - Adjust speaker and microphone volume
   - Mute / unmute
   - Automatically picks PipeWire/WirePlumber (`wpctl`) or PulseAudio (`pactl`)
2. **Network** (`waybar-utils network`)
   - Shows current Wi-Fi / Ethernet connection state
   - Wi-Fi toggle, scan and connect (password prompt, saved connections)
   - Ethernet connect / disconnect
   - "Open Network Settings" button if `nm-connection-editor` is installed
   - Backed by NetworkManager (`nmcli`)
3. **CPU** (`waybar-utils cpu`)
   - Overall and per-core CPU usage (live refresh)
   - Memory / swap usage
   - Temperature sensor readings
   - Load average, uptime, top processes
4. **Calendar / Todo** (`waybar-utils calendar`)
   - Monthly calendar and tasks due on the selected date
   - Connects to an Obsidian Vault and reads/writes Markdown tasks in Obsidian Tasks format
   - Create (with `📅 YYYY-MM-DD` due date), complete (writes `✅`), inline-edit, delete tasks
   - Calendar shows a small dot under every date from today up to the due date of an
     incomplete task (overdue tasks mark the due date and today)
   - Shows all incomplete tasks by default; optional "Only due on selected date" and
     "Show completed tasks" filters
   - Inline Vault path input in the toolbar: type a path and press Enter or click **Use**;
     recent Vaults are stored in `vault_history` and can be switched from the dropdown
   - Vault discovery order: `obsidian_vault` in `~/.config/waybar-utils/config` ->
     environment variable `OBSIDIAN_VAULT` -> `~/.config/obsidian/obsidian.json`

## Build and install

Runtime dependencies: GTK3 runtime, `wpctl` or `pactl`, `nmcli`, `ps`; recommended:
`gtk-layer-shell` (for bottom-right anchored popups, normal window fallback otherwise).

Build dependencies: a C++17 compiler (`g++`), `make`, `pkg-config`, and the GTK3 development
headers (`gtk+-3.0`), e.g. on Debian/Ubuntu `build-essential pkg-config libgtk-3-dev`.
`install --deps` / `deps --install` only install the runtime packages listed above; build
dependencies must be installed separately when compiling from source.

```sh
# Build the binary (produces build/waybar-utils)
make

# Run unit tests
make test

# Install to the user directory (does not modify waybar/sway config)
./install.sh

# Install runtime dependencies with the system package manager (apt/pacman/dnf/zypper/apk/xbps)
./install.sh --deps

# Check environment
waybar-utils doctor

# Show runtime dependencies and install commands
waybar-utils deps

# Uninstall (keep this tool's config with --keep-config)
./uninstall.sh
# or
waybar-utils uninstall
```

After installation the command is at `~/.local/bin/waybar-utils` (make sure `~/.local/bin`
is in your `PATH`). `make install PREFIX=...` is also available.

For diagnostics, run any command with `WAYBAR_UTILS_DEBUG=1` to print layer-shell and
focus events to stderr.

## waybar integration

This tool never edits your configuration. Run `waybar-utils config` to print the snippet below
at any time.

### Where the waybar config lives

Edit your existing waybar configuration as usual. Common locations:

- `~/.config/waybar/config.jsonc` (or `~/.config/waybar/config`)
- `~/.config/waybar/style.css` is only for styling and does not need changes

Waybar configs are JSONC, so comments (`//`) and trailing commas are allowed. Make sure
`~/.local/bin` is in the `PATH` that waybar uses (for `sway` started from a display manager,
set it in your sway config, e.g. `exec export PATH="$HOME/.local/bin:$PATH"` before starting
waybar, or use the absolute path `~/.local/bin/waybar-utils`).

### Option A: right-click existing modules (recommended)

Add `on-click-right` to the modules you already show in the bar. The left side is your
existing module config; only the `on-click-right` line is new:

```jsonc
"pulseaudio": {
    // ...existing config...
    "on-click-right": "waybar-utils volume"
},
"network": {
    // ...existing config...
    "on-click-right": "waybar-utils network"
},
"cpu": {
    // ...existing config...
    "on-click-right": "waybar-utils cpu"
},
"clock": {
    // ...existing config...
    "on-click-right": "waybar-utils calendar"
}
```

Mapping of module to command:

| Waybar module | Right-click command |
| --- | --- |
| `pulseaudio` (or a custom volume icon) | `waybar-utils volume` |
| `network` | `waybar-utils network` |
| `cpu` | `waybar-utils cpu` |
| `clock` | `waybar-utils calendar` |

You can also add `"on-click": "waybar-utils volume"` if you prefer left-click.

### Option B: use dedicated custom modules

If you do not use the built-in module (for example no `pulseaudio` module), add a `custom`
module. In the bar's `modules-right` (or `modules-left` / `modules-center`) list, add the
custom module name, then define it in the same config file:

```jsonc
"modules-right": [
    // ...your other modules...
    "custom/volume-utils",
    "custom/network-utils",
    "custom/cpu-utils",
    "custom/calendar-utils"
],

"custom/volume-utils": {
    "format": "🔊",
    "tooltip": false,
    "on-click-right": "waybar-utils volume"
},
"custom/network-utils": {
    "format": "🌐",
    "tooltip": false,
    "on-click-right": "waybar-utils network"
},
"custom/cpu-utils": {
    "format": "🧠",
    "tooltip": false,
    "on-click-right": "waybar-utils cpu"
},
"custom/calendar-utils": {
    "format": "📅",
    "tooltip": false,
    "on-click-right": "waybar-utils calendar"
}
```

Use any icon/text in `"format"`; keep it non-empty so the module has a clickable area.

### Apply the changes

Waybar reloads its config on `SIGUSR2`:

```sh
killall -SIGUSR2 waybar
```

If you use sway and your sway config has `exec_always --no-startup-id waybar`, `swaymsg reload`
restarts waybar; otherwise restart it manually:

```sh
pkill -x waybar; waybar &
```

Test the commands directly first to verify they work:

```sh
waybar-utils volume
waybar-utils network
waybar-utils cpu
waybar-utils calendar
```

### sway reload hint

If your sway config uses `exec_always --no-startup-id waybar`, every `swaymsg reload` starts
another waybar. Keep a single instance on reload with:

```sway
exec_always --no-startup-id sh -c 'pkill -x waybar; exec waybar'
```

If you use `exec --no-startup-id waybar`, reload does not restart waybar; restart it manually
after editing its config with `pkill -x waybar; waybar &`.

## Commands

| Command | Description |
| --- | --- |
| `waybar-utils volume` | Volume and audio device panel |
| `waybar-utils network` | Wi-Fi / Ethernet panel |
| `waybar-utils cpu` | Resource usage details panel |
| `waybar-utils calendar` | Calendar and Obsidian Tasks page |
| `waybar-utils install [--deps]` | Install to the user directory, optionally install dependencies |
| `waybar-utils uninstall [--keep-config]` | Uninstall |
| `waybar-utils deps [--install]` | Show or install runtime system dependencies |
| `waybar-utils doctor` | Environment check |
| `waybar-utils config` | Print waybar integration example |

## Directory structure

```
src/
  main.cpp        # CLI, install/uninstall, package manager detection, single instance
  i18n.cpp/.hpp   # Translation table and language selection
  json.cpp/.hpp   # Minimal JSON parser/writer for config files
  util.cpp/.hpp   # Command execution, config paths, helpers
  ui.cpp/.hpp     # GTK3 window, CSS theme, gtk-layer-shell integration
  volume.cpp      # Volume panel
  network.cpp     # Network panel
  cpu.cpp         # CPU / resource panel
  calendar.cpp    # Calendar and Obsidian Tasks editor
bin/waybar-utils  # Source-tree launcher (builds on demand)
tests/            # Unit tests (make test)
Makefile          # Build, test, and install
install.sh / uninstall.sh
```
