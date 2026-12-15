# What PerkinsOS has

Draft by Claude; Max edits. Written 11 December 2026, from the code as it is today. What is planned is in [ROADMAP.md](ROADMAP.md); this is only what exists.

## Two ways to build it

- **Buildroot image** (about 270 MB): everything built from source, boots straight to the desktop in QEMU. The [PLAN.md](PLAN.md) deliverable.
- **Ubuntu image** (`distro/`): the same desktop on Ubuntu 26.04, so real apps run. `distro/vm.sh` makes the test VM; `distro/usb.sh` makes the 24 GB USB image for the laptop (M4).

## Compositor

`compositor/tinywl.c`: TinyWL from wlroots 0.19.2, about 2,800 lines. Every change is marked `PerkinsOS:`.

- Server-side title bars (name, close and minimise buttons) and borders that change colour with focus. Only for windows that ask for them through xdg-decoration: GTK apps draw their own.
- Maximise, fullscreen (a maximised window is maximised again after fullscreen) and minimise.
- New windows open offset rather than stacked at 0,0.
- Move by dragging the title bar, or Alt+drag anywhere: left button moves, right button resizes.
- Keys:

  | Key | Does |
  | --- | --- |
  | Alt+Tab, Alt+F1 | Next window; also brings minimised windows back |
  | Alt+Enter | Terminal (foot) |
  | Alt+P | Launcher |
  | Alt+Q | Ask the focused window to close |
  | Alt+Shift+Esc | Quit the session |
  | Super+L | Lock the screen |
  | Volume, mute, brightness, play, next, previous | Work with the screen locked too |
  | Ctrl+Alt+F1 to F12 | A text console |

- Protocols: xdg-shell, layer-shell (dock, launcher, wallpaper), xdg-decoration, wlr-foreign-toplevel-management (the list of windows, for the dock), ext-session-lock, ext-idle-notify, idle-inhibit. Copy and paste between Wayland apps.
- Locked means locked: nothing of the desktop is drawn or gets a key, and if the lock program crashes the screen stays black until a new one has started.
- Follows a screen whose resolution changes. Draws with the graphics card (GLES) when there is a real one, otherwise on the CPU (pixman).
- When a window closes, focus goes to the one used most recently. The launcher holds the keyboard while it is open.

## Shell

`shell/`: plain C on wayland-client, cairo and xkbcommon. See [shell/README.md](../shell/README.md).

- **Wallpaper (the cockpit):** sky, sea and cloud; a Typhoon and an F-35 in formation, drawn by a software 3D renderer with lighting and wing-tip vapour; a HUD; a radar and radar warning receiver that show running programs; a centre display with pages for apps, the system, and COMMS (Wi-Fi, Bluetooth and airplane switches, the music that is playing); volume and brightness tapes on the HUD; day and night; a power-up sequence at start; a frame rate that adapts to CPU load.
- **Dock:** launcher button, app buttons (pinned in `~/.config/perkinsos/pinned`, then whatever else is open), clock. A lamp shows which apps are open, in use or minimised; a click brings a window back.
- **Launcher:** type to filter, Enter to start, ↑/↓ to choose, Esc to close. Finds every installed `.desktop` app.
- **New apps add themselves:** anything installed with apt, as a snap or from a `.deb` brings its own `.desktop` file. Commands that install into `~/.local/bin`, such as Claude Code, get one from `perkinsos-add-apps`, within a few seconds. Not covered: AppImages, and commands installed elsewhere.
- **System Info:** kernel, uptime, memory, load.
- **Common code:** one theme (`theme.h`), finding installed apps, Wayland client helpers.

## Session (Ubuntu build)

- Login with greetd and tuigreet. `perkinsos-start` runs the desktop and goes back to the login screen after three quick crashes. `perkinsos-session.target` starts the rest.
- Notifications: mako, in the HUD's colours.
- Sound: PipeWire, WirePlumber, pavucontrol.
- Keyring and password prompts: gnome-keyring, MATE's polkit agent.
- File open/save dialogs: xdg-desktop-portal with the GTK backend.
- Look: GTK 3 and 4 theme, icons and cursors, a Plymouth boot splash and a GRUB theme.
- Locking: swaylock in the HUD's colours, after 5 minutes idle and before sleep (`perkinsos-lock`, `perkinsos-idle.service`).
- `perkinsos-status.service` watches NetworkManager, BlueZ and music players over D-Bus and writes a small file that the cockpit reads; `perkinsos-switch` flips the switches.
- USB image only: NetworkManager for wifi, BlueZ for Bluetooth, and firmware for the laptop's Intel Arc graphics and BE200 wifi.
- Helper scripts: `perkinsos-volume` (tested in the VM), `perkinsos-brightness` (untested: a VM has no backlight), `perkinsos-weather` (off until it has a config file), `perkinsos-report` (hardware and log report for the first boot).

## Apps that work

No XWayland yet, so only apps that speak Wayland. Details in [APPS.md](APPS.md).

- Firefox, Thunar, VS Code (Microsoft's `.deb`), Discord.
- Blender, Inkscape, OBS Studio, DB Browser for SQLite.
- Command line: git, Python 3.14, Node 22 and npm, sqlite3, Docker 29.

## Tooling

- CI (`ci/`): boot test, desktop test, lock test, tests for the tools.
- `make demo`: boots the VM headless and records the README's screenshot and GIF.
- `tools/glb2mesh.py`: converts `.glb` aircraft models to the renderer's mesh format.

## Not there yet

- XWayland, for X11-only apps.
- Screenshots, screen sharing.
- A Settings app.
- Window snapping, virtual desktops.
- Running on real hardware: M4.
