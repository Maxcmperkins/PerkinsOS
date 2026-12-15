# PerkinsOS

A custom Linux-based desktop OS. The kernel is real Linux; the desktop on top of it is this repo: a Wayland compositor, dock, launcher and an app, booting straight to the desktop in QEMU. The desktop is the view from a fighter cockpit: a Typhoon and an F-35 fly in formation either side of you over sea and cloud, and the instrument panel has a radar and a radar warning receiver that show the machine's running programs, plus keys that start apps. The aircraft are 3D models, lit and drawn by a small software renderer. They are downloaded models converted to a simple mesh format (see Credits).

[![CI](https://github.com/Maxcmperkins/PerkinsOS/actions/workflows/ci.yml/badge.svg)](https://github.com/Maxcmperkins/PerkinsOS/actions/workflows/ci.yml)

![The PerkinsOS desktop: the view from a fighter cockpit](docs/screenshot.png)

![Locking a radar contact, starting an app from the cockpit, the launcher, a terminal](docs/demo.gif)

Both are produced by `make demo` from headless boots: every frame is a screenshot of the real VM, driven by injected key presses and mouse clicks. The still is at 1920x1080; the GIF is half-size and limited to 252 colours.

## What it is

| Part | Source |
| --- | --- |
| Linux kernel, Mesa, libinput, wlroots, foot | Upstream, built from source by Buildroot |
| Compositor (`compositor/`) | Forked from TinyWL (wlroots 0.19.2); wallpaper, borders, keybindings, layer-shell, maximize, Alt+Tab and Alt+drag move/resize added |
| Wallpaper, dock, launcher, System Info app (`shell/`) | Written for this project: plain C on wayland-client, cairo and xkbcommon |
| Aircraft models | Downloaded from Sketchfab (see Credits) and converted by [tools/glb2mesh.py](tools/glb2mesh.py) |
| Boot-to-desktop init (`buildroot/overlay/`) | Written for this project |
| Build and test VM for Ubuntu (`distro/`) | Written for this project |
| Build, tests, CI (`Makefile`, `buildroot/`, `ci/`) | Written for this project |

The code written for this project was written with AI assistance (Claude). Every change to the TinyWL fork is marked `PerkinsOS:` in [compositor/tinywl.c](compositor/tinywl.c), and `git diff 068d7ce -- compositor/` shows exactly what was added to stock TinyWL.

## Architecture

```
QEMU (x86_64, virtio-gpu)
└── Linux kernel
    └── init (boots straight to desktop)
        └── PerkinsOS compositor (wlroots)
            ├── wallpaper    (layer-shell client, background layer)
            ├── dock         (layer-shell client, bottom edge)
            ├── launcher     (layer-shell client, overlay, takes the keyboard)
            └── apps         (xdg-shell clients)
```

More in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Using it

| Key | Action |
| --- | --- |
| Alt+P, or the dock's Apps button | Open the launcher: type to filter, Enter or a click to start, Escape to cancel |
| Alt+Enter | Open a terminal |
| Alt+Q | Close the focused window |
| Alt+Tab, or Alt+F1 | Switch to the next window, minimised ones included |
| Super+L | Lock the screen. It also locks after 5 minutes, and before sleep |
| Volume, brightness and music keys | What they say; the HUD shows volume and brightness as a tape |
| Alt+left-drag | Move the window under the pointer, from anywhere in it |
| Alt+right-drag | Resize the window under the pointer, from the corner nearest the pointer |
| Alt+Shift+Escape | Quit the compositor |

Click a window to focus it. Drag a title bar to move a window. A lamp on each dock button shows how its app is doing: green is open, a long bright bar is the window in use, amber is minimised, and no lamp is not running. A click starts the app or brings its window back, a click on the one in use minimises it, and the middle button opens another window. To shut down or restart, open the launcher and type "shut" or "restart".

On a system with installed apps (see "On Ubuntu" below), the launcher lists every app that has a `.desktop` file, and any app named in `~/.config/perkinsos/pinned` gets a button on the dock and in the cockpit.

The cockpit is live:

- **Buttons** round the centre display start apps, like the dock's buttons. Each has its name lit on the glass beside it, as on a real cockpit screen, and lights up under the pointer.

- **COMMS**, the last of those buttons, opens a page with switches for Wi-Fi, Bluetooth and airplane mode, what is playing, with previous, pause and next, and LOCK.

- **Radar** (left screen): every contact is a running program. Older programs sit near the centre; one you have just started appears at the edge. Bigger dots use more memory. Hover a contact to see what it is in the data display between the screens; click to lock it and keep its name, PID, memory and CPU there. Click again to break the lock.
- **RWR** (right screen): every symbol is a program using the CPU right now, labelled with the first two letters of its name. The busier it is, the closer to the centre; the busiest gets a diamond.

- **Dials** (on a wide screen): CPU, memory, load average and number of running programs. Beside them, four small standby gauges show the flight: speed, altitude, heading and climb rate.

The flight (heading, speed, altitude, and the standby gauges that show it) is a simulation; the radar, RWR and dials are real data from `/proc`. Night falls when the sun sets where you are, if the weather fetcher is on (`distro/perkinsos-weather`); otherwise it is always day.

### Frame rate

Nothing here uses a graphics card: every pixel is computed by the CPU, inside a virtual machine. Without KVM (hardware virtualisation) QEMU emulates that CPU in software and the desktop manages about 13 frames a second at 1920x1080. With KVM it should reach its cap of 30. See step 4 of [docs/SETUP.md](docs/SETUP.md). The wallpaper measures itself and writes its frame rate, and where the time goes, to `/var/log/desktop.log` every ten seconds. `make run SCREEN=1280x720` is also much lighter.

## Build and run

Requires Linux (WSL2 Ubuntu on Windows works). Setup is in [docs/SETUP.md](docs/SETUP.md).

```sh
make image          # build the Buildroot image (first build ~25 min)
make run            # boot it in QEMU at 1920x1080 (SCREEN=1280x720 for smaller)
make test           # boot headless, log in over serial, power off
make test-desktop   # boot headless and exercise the desktop
make demo           # record docs/demo.gif and docs/screenshot.png
make compositor     # rebuild only compositor/ (seconds)
make shell          # rebuild only shell/ (seconds)
```

### On Ubuntu, with real apps

The same `compositor/` and `shell/` also build on Ubuntu 26.04, where apps come from the package manager. It is the first step towards using PerkinsOS as an everyday desktop: see the [plan](docs/PLAN-DAILY-DRIVER.md) and the [roadmap](docs/ROADMAP.md).

```sh
distro/vm.sh create    # once: make a test VM from Ubuntu's cloud image
distro/vm.sh start     # boot it; a window opens (default 1920x1080, SCREEN=1280x800 for another size, GPU=1 to draw on the GPU)
distro/vm.sh install   # copy this repo in, build the package, install it
distro/vm.sh ssh PerkinsOS/distro/apps.sh       # a file manager, VS Code, Discord, Blender, Inkscape, OBS, ...
distro/vm.sh ssh PerkinsOS/distro/apps.sh pin   # put the main ones on the dock
distro/vm.sh stop
```

On any Ubuntu 26.04 machine, PerkinsOS installs as a package, so apt can upgrade and remove it like any other program:

```sh
make -C distro deb
sudo apt install ./distro/build/deb/perkinsos_*.deb
perkinsos-start        # from a console login; or the login screen: sudo make -C distro install-login PREFIX=/usr
```

Tested there: the Thunar file manager, Firefox (with file dialogs), VS Code, Discord, Blender, Inkscape, OBS Studio and DB Browser for SQLite open and work, with Noto fonts for other languages and emoji. Which apps work and why some needed help: [docs/APPS.md](docs/APPS.md). Apps that only speak X11 (Steam, IntelliJ, PyCharm) need XWayland, which is next; the VM already has the XWayland server installed. CI builds this path on every push, in an Ubuntu 26.04 container against Ubuntu's own wlroots (the `distro` job), checks that `make install` has every file it copies, and builds the `.deb` and installs it with apt; it does not start the desktop there.

## Repo layout

```
buildroot/    Buildroot external tree: configs, packages, rootfs overlay, init
distro/       build and test VM for running the desktop on Ubuntu instead
compositor/   the Wayland compositor
shell/        dock, launcher, apps, and code they share
ci/           headless tests; screenshot, mouse and GIF tools
tools/        glb2mesh.py: turns a downloaded 3D model into the wallpaper's mesh format
docs/         plan, setup, architecture, week-by-week notes, write-up
```

## Roadmap

- [x] Week 1: boot a Buildroot image in QEMU
- [x] Week 2: graphics stack + stock TinyWL running
- [x] Week 3: compositor made my own
- [x] Week 4: layer-shell protocol
- [x] Week 5: dock
- [x] Week 6: launcher + first app
- [x] Week 7: boot to desktop + CI
- [x] Week 8: polish + write-up

Since then: the cockpit, and the start of a longer goal, using PerkinsOS in place of Windows. The milestones are in [docs/ROADMAP.md](docs/ROADMAP.md).

- [x] The desktop runs on Ubuntu 26.04 in a VM, and Firefox starts from the launcher
- [ ] An hour of normal use in the VM: title bars, minimise, launcher clicks
  - [x] Alt+Tab, Alt+drag move and resize, shut down and restart from the launcher
  - [x] File dialogs, fonts for other languages, everyday apps installed and pinned (`distro/apps.sh`)
  - [x] Title bars with a close button, for apps that let the compositor draw them (`xdg-decoration`)
  - [x] Minimise, from the title bar or the app's own button; Alt+Tab brings the window back
  - [x] Launcher clicks and key repeat; the window's name in the title bar
  - [x] Fullscreen
- [ ] XWayland, for apps that only speak X11 (Steam, IntelliJ, PyCharm)
- [ ] Draw with the graphics card
- [x] Lock screen, notifications, sound, login
  - [x] Lock screen (`ext-session-lock`, with swaylock), also when idle
  - [x] Notifications in the HUD style, sound, saved passwords, password prompts
  - [x] Login screen (greetd and tuigreet)
- [ ] Boot my laptop from a USB stick
  - [x] A USB image that boots through UEFI to the login screen and the cockpit, in QEMU (`distro/usb.sh`)
- [ ] Install beside Windows
- [ ] A month without Windows: 1.0

## Credits

The Typhoon and F-35 meshes in `buildroot/overlay/usr/share/perkinsos/models/` are converted from Sketchfab models with [tools/glb2mesh.py](tools/glb2mesh.py):

- Eurofighter Typhoon (UK) by 42manako, [CC BY-NC 4.0](http://creativecommons.org/licenses/by-nc/4.0/): https://sketchfab.com/3d-models/eurofighter-typhoon-uk-716c3c241f4b42059ec976de5cfb3e34
- F-35 Lightning II - Fighter Jet - Free by bohmerang, [CC BY-NC-SA 4.0](http://creativecommons.org/licenses/by-nc-sa/4.0/): https://sketchfab.com/3d-models/f-35-lightning-ii-fighter-jet-free-b1ab1c0090e34b0fbfe667e706023e6d

Both were changed for this project: reduced in detail, landing gear removed, and each vertex given one colour taken from the model's texture. Both licences allow non-commercial use only, and the F-35's also requires anything made from it to carry the same licence. So `typhoon.mesh` is under CC BY-NC 4.0 and `f35.mesh` under CC BY-NC-SA 4.0, not under whatever covers the rest of this repo. The same notice is in [LICENSE.txt](buildroot/overlay/usr/share/perkinsos/models/LICENSE.txt) beside the files.

The pixel font, VT323 (Copyright 2011, The VT323 Project Authors), is under the [SIL Open Font License 1.1](buildroot/overlay/usr/share/fonts/vt323/OFL.txt), taken unchanged from [Google Fonts](https://github.com/google/fonts/tree/main/ofl/vt323).

## Later (not now)

Ideas parked here so they don't derail the plan. The long-term goal, running real apps and using this instead of Windows, has its own plan, [docs/PLAN-DAILY-DRIVER.md](docs/PLAN-DAILY-DRIVER.md), and a roadmap of milestones, [docs/ROADMAP.md](docs/ROADMAP.md).

- Icons on the dock
- Try building the USB image with [mkosi](https://github.com/systemd/mkosi): one evening, in a branch. Switch if it gives a stick that boots and grows its root partition from a config file instead of `distro/usb.sh`. If not, drop it, and note which parts of `usb.sh` are really unusual
- Read how Pop!_OS does two things before settling on GRUB for good: systemd-boot, and "Refresh" (reinstall the system, keep your files)
- A Settings page on the cockpit's centre display
- Energy saver (`power-profiles-daemon`) as a fourth switch on the COMMS page
- A weather readout on the HUD (temperature, wind) from the same file as the real weather below
- Eject to shut down: the PULL TO EJECT handle shuts the machine down, with a canopy flash, a shake and a fade to white first
- Orange light on the canopy frame at sunset
- The battery as a FUEL dial, with a BINGO FUEL caution light under 20% (M4's battery level, in the cockpit's style)
- Windows open with a scan-line wipe or fade (scene buffers have their own opacity) and shrink into their dock button when minimised
- Notifications flash the MASTER CAUTION light on the panel
- The lock screen as the canopy closing, in place of swaylock
- A budget for the cockpit: at most 30 frames a second (now), fewer on battery, none when covered; measured on the laptop in watts, with and without the cockpit
- For every animation: ask for frames only while something moves, or the VM without a GPU draws on the CPU for nothing
- Title bars for GTK apps too (they draw their own: GTK does not speak `xdg-decoration`)
- Multiple screens: layer surfaces and maximize currently assume the first one
- Real weather outside the jet: the cloud deck matches the real cloud cover where I am. A fetcher (systemd timer, Open-Meteo, location from a config file) writes a small weather file; the wallpaper reads it and sets the sea/cloud threshold in `sky.c` to the matching percentile of the cloud texture. The fetcher is written (`distro/perkinsos-weather`, off until you make its config file). It reads only `is_day` so far, for the night sky. Later: rain on the canopy, wind speed
