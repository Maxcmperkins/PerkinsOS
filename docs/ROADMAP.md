# PerkinsOS roadmap: from a demo in a VM to the desktop I use

Draft by Claude; Max edits. Written 16 November 2026.

[PLAN-DAILY-DRIVER.md](PLAN-DAILY-DRIVER.md) says why and sets the five stages. This file breaks them into milestones small enough to finish, in the order to do them. Each milestone ends with a check you can run or see.

## What "production" means here

Version 1.0 is: PerkinsOS is installed on my laptop, I use it every day for a month, and I do not need Windows. It is a desktop for one person on one laptop. It is not a distro for other people to install: that would need an installer, support for other hardware and a security process, and is out of scope.

## Where it is today

- Runs in QEMU two ways: the Buildroot image (`make run`) and on Ubuntu 26.04 (`distro/vm.sh`).
- On Ubuntu: the launcher lists installed apps, and Firefox starts from it and loads a page.
- Drawn on the CPU, or on the graphics card where there is a real one (M2). It has never run on real hardware.

## Sizes

S is an evening or two. M is a few weekends. L is a month or more of weekends. These are guesses; hardware milestones can be much longer or much shorter than they look.

## The milestones

### M0. Tidy up (S)

Nothing new; make what exists safe.

- Commit the work in progress, in pieces that each do one thing, and push.
- Get CI green again on the Buildroot image.
- Fill in the F-35 model's licence in the README, or replace the model.
- Make KVM permanent (step 4 of [SETUP.md](SETUP.md)).
- Bring `CLAUDE.md` and `PLAN.md` up to date with how the project is actually run.

**Done when:** `git status` is clean, GitHub shows the cockpit, and CI passes.

**Status, 17 November 2026:** committed and pushed, CI passes, and both aircraft models' licences are recorded in the README. Still to do, both by Max: make KVM permanent, and bring `CLAUDE.md` up to date.

**25 November 2026:** KVM works after a WSL restart (`/etc/wsl.conf`), and `CLAUDE.md` has a draft update for Max to check.

### M1. An hour in the VM without ssh (M)

Everything a normal sitting needs, in the Ubuntu VM, using only the keyboard and mouse.

- Windows: switch with Alt+Tab; move and resize with the mouse; a title bar with a close button on every window (the `xdg-decoration` protocol); minimise.
- Firefox for real: file open and save dialogs (needs the "portal" service: `xdg-desktop-portal` plus a backend), downloads, fullscreen video, copy and paste to and from the terminal.
- Fonts for other languages and emoji (install Noto).
- Launcher: mouse clicks, key repeat, hide the duplicate terminal entries.
- A way to shut down and restart from the desktop.

**Done when:** I browse, download a file, open it, and shut down, without touching ssh or the serial console.

**Status (17 Nov 2026), slice 1 done:** Alt+Tab; Alt+left-drag moves and Alt+right-drag resizes a window; SHUT DOWN and RESTART in the launcher; Noto fonts; `xdg-desktop-portal` with the GTK backend, started through `perkinsos-session.target`, and a portal file dialog opens on the desktop in the VM. Next: title bars with a close button, minimise, launcher clicks and key repeat, and moving "quit the compositor" off Alt+Escape.

**Slice 2 (19 Nov 2026):** title bars. The compositor speaks `xdg-decoration` and draws the title bar for every app that does too (foot, Qt apps): drag it to move the window, click its X to close it. Apps that do not speak it (GTK: Thunar, Firefox's tab strip) keep their own, so no window has two. Tested in CI (closing with the X, dragging the bar) and by hand in the Ubuntu VM. Then minimise: a button on the bar (or the app's own, for GTK apps) hides the window, and Alt+Tab brings it back; tested in CI. Next: the window's name in the bar (needs cairo in the compositor), launcher clicks and key repeat, and quit off Alt+Escape.

**Slice 3 (24 Nov 2026):** the window's name in the title bar (drawn with cairo, shortened to fit); a click starts a launcher result, and held keys repeat there; foot's duplicate entries are gone from the launcher; quitting is Alt+Shift+Escape. All tested in CI's desktop test. The "done when" steps were driven in the Ubuntu VM with injected keys: Firefox downloaded a text file from a server on the host, `xdg-open` in a terminal opened it in Mousepad, and the launcher shut the VM down. Then fullscreen: the focused fullscreen window covers the dock, the launcher still opens over it, and switching to another window shows the dock again; tested in CI, and in the Ubuntu VM with Firefox, by F11 and by a web page asking for it as video players do. Copy and paste between Firefox and the terminal works both ways in the VM (accents, the euro sign, Japanese and two-line text). Still to do: Max doing an hour of it by hand. Known limits: middle-click paste (the primary selection) isn't supported; the title bar's font, VT323, has no letters for many scripts.

### M2. Draw with the graphics card (L)

The biggest technical change. Today wlroots' pixman renderer draws every frame on the CPU.

- Switch the compositor to wlroots' GLES renderer. Test in the VM with virgl first.
- The wallpaper costs 45% of a CPU core all the time. Choose: redraw it on the graphics card, or pause it when a window covers it and when on battery.
- Screen scaling, so everything is a readable size on a high-resolution screen (output scale, and the `fractional-scale` protocol).
- Keep the pixman path working: CI has no graphics card.

**Done when:** the desktop runs at the screen's refresh rate in the VM with the graphics card, and the Buildroot tests still pass on the CPU.

**Status (22 Nov 2026), first step:** `GPU=1 distro/vm.sh start` gives the VM a virgl card (`virtio-vga-gl`), and `perkinsos-start` picks wlroots' GLES renderer whenever there is a real GPU: a render node that is not a VM's plain virtio card (that one only offers OpenGL on the CPU, slower than pixman). Tested in the VM: with `GPU=1` the compositor runs on GLES through virgl; without it, on pixman as before. The compositor now follows a screen whose preferred mode changes (wlroots only reads modes at plug-in, so it asks the kernel on each hotplug event and switches), so in GPU mode, where QEMU sizes the VM's screen to its window, dragging the window resizes the desktop; tested from 640x480 to 1280x800 and down to 1024x768. Still to do: GPU mode starts at 640x480 until the window is resized; screenshots of a GL screen come out black; and none of it is measured yet, because without KVM the VM's CPU is emulated and that, not drawing, is the bottleneck.

### M3. A proper session (M)

The services every desktop app assumes are there.

- Old apps that do not speak Wayland: XWayland.
- A lock screen (the `ext-session-lock` protocol) and locking when idle. Start with `swaylock` and `swayidle`; write my own later if I want.
- Notifications. Start with an existing daemon (`mako`); restyle or replace later.
- Sound: PipeWire, with volume keys.
- A login screen (`greetd`), replacing the automatic console login.
- The plumbing apps expect: a D-Bus session, the portal services, a password store (keyring), a polkit agent for "enter your password" prompts.

**Done when:** I lock and unlock the screen, a notification appears, a video plays with sound, and an X11-only app opens.

**Status (18 Nov 2026), on Ubuntu:** notifications (mako, in the HUD's colours), sound (PipeWire; the test VM has a sound card that plays through Windows), the keyring, and password prompts (MATE's polkit agent; GNOME's crashes without X) all work, started by `perkinsos-session.target`. The XWayland server is installed, waiting for the compositor side. Still to do, all needing compositor code: XWayland itself, the lock screen (`ext-session-lock`), and volume keys.

**Login screen (19 Nov 2026), on Ubuntu:** greetd with tuigreet in the HUD's greens (`distro/greetd.toml`, installed by `sudo make -C distro install-login`). Tested in the VM: it boots to the desktop, quitting the desktop shows the login screen, and logging in with a password starts the desktop again. Opening downloads also works now: pictures, PDFs, text and zip files open in light GTK apps (Ristretto, Atril, Mousepad, Xarchiver), and links in Firefox (`distro/apps.sh`).

**Around the compositor (25 Nov 2026), on Ubuntu:** ready for compositor code to use:

- *Locking:* `perkinsos-lock` (swaylock in the HUD's colours) and `perkinsos-idle.service` (swayidle: after 5 minutes, and before sleep). Skipped until the compositor offers `ext-session-lock` and `ext-idle-notify`. `distro/test-lock.sh` runs in CI and skips itself until then; `STRICT=1` makes it fail. Plain Sway passes it, so a failure is ours.
- *Volume and brightness:* `perkinsos-volume up|down|mute|mic-mute` and `perkinsos-brightness up|down`, for key bindings. Volume is tested in the VM; brightness is not (a VM has no backlight).

**Connected (15 Dec 2026), on Ubuntu:** the compositor speaks `ext-session-lock`, `ext-idle-notify` and idle-inhibit, so the two above work, and binds the volume, brightness and music keys. Tested in the VM: `distro/test-lock.sh` passes; wrong and right passwords; locking by key, when idle, and with a menu open (which took the keyboard until that was fixed); killing swaylock. Not tested: sleep and the lid, and brightness, which need the laptop. Left in M3: XWayland.

### M4. Boot the laptop from a USB stick (L)

Stage 2 of the plan. First contact with real hardware: MSI Prestige 14 AI Studio, Intel Arc graphics, Intel BE200 wifi.

- Build a bootable USB of the Ubuntu system with PerkinsOS on it.
- Screen on the Intel graphics. Leave the NVIDIA card off.
- Keyboard and touchpad, with tap-to-click and scroll direction settings (libinput).
- Wifi: NetworkManager, and a wifi picker on the dock.
- Brightness and volume keys; battery level on the dock.
- An external monitor: plugging in and unplugging while running.

**Done when:** the laptop boots from the USB to the cockpit, joins my wifi, and Firefox loads a page.

**Status (19 Nov 2026), the image:** `distro/usb.sh build` makes `output/usb/perkinsos-usb.img`, 24 GB, for a 32 GB stick: Ubuntu 26.04 with the desktop, the full kernel, firmware for the Arc graphics and BE200 wifi, NetworkManager and Firefox. No automatic login, no ssh, and sudo asks for the password (`perkinsos`: change it with `passwd` after the first login; greetd cannot force the change). `distro/usb.sh test` boots it in QEMU through UEFI with nothing else helping: it reaches the login screen, logs in to the cockpit, and NetworkManager is connected. Next: write it to a stick (Rufus or balenaEtcher, "DD image") and boot the laptop. Wifi, the touchpad and the screen are untested until then.

**25 Nov 2026:** the image now keeps the NVIDIA drivers from loading. `perkinsos-report` writes what the machine is and what works to one file. The image was rebuilt and boots in QEMU; that build does not have the report, theme or crash recovery yet, so build again before writing it to a stick.

**On hold (9 Dec 2026):** no 32 GB stick to hand until the end of December. Work continues in QEMU. The image was rebuilt from commit `6b62c76`, so it now has the report, theme and crash recovery, and `distro/usb.sh test` passes on it (login screen, cockpit, network). `usb.sh build` now starts from a new VM each time: the old one has no ssh after a build, so building again failed. The steps for the day the stick arrives are in [FIRST-BOOT.md](FIRST-BOOT.md).

### M5. Install it beside Windows (M)

Stage 3.

- Package PerkinsOS as a `.deb`, so it installs and updates like any other program.
- Full backup of the laptop. Then shrink Windows from inside Windows and install Ubuntu beside it.
- Sleep when the lid closes, and wake again.
- Bluetooth, webcam, microphone.

**Done when:** the boot menu offers Windows and PerkinsOS, both start, and the laptop sleeps and wakes.

**Status (22 Nov 2026), the package:** `make -C distro deb` builds `perkinsos_VERSION_amd64.deb`, installing into `/usr`. Its library dependencies are worked out from the programs (`dpkg-shlibdeps`); foot and a font are required, the session services (notifications, sound, keyring, portals, XWayland) recommended. The version is the last commit's time and hash, so a newer build upgrades an older one. foot's colours moved out of `/etc/xdg/foot`, which belongs to the foot package, to `/usr/share/perkinsos/xdg`, found through `XDG_CONFIG_DIRS`. The test VM now installs this way, and CI builds the package and installs it with apt in a clean container. The login screen is still a separate `make install-login`: it replaces greetd's own config file, which a package may only do with `dpkg-divert`.

### M6. Survive a working day (L)

Stage 4. Fix what stops me, most painful first. Expected:

- A Settings app: screen, touchpad, wifi, sound, wallpaper.
- Screenshots; screen sharing in video calls (`xdg-desktop-portal-wlr`).
- If the compositor crashes, every open app dies with it. At least: restart the desktop automatically and keep a log of why.
- A second screen that behaves: remembered layout, windows that move with it.
- Battery life within reach of Windows.

**Done when:** one full day of my normal use without booting Windows.

**25 Nov 2026, crash recovery:** `perkinsos-start` restarts the desktop after a crash, keeps the last five logs (`~/.local/state/perkinsos-desktop.log.1` to `.5`), and goes back to the login screen after three quick crashes. Open apps are still lost. Tested in the VM by killing the compositor.

**Look:** GTK apps, file icons and the mouse cursor match the HUD (`distro/theme/`), only in a PerkinsOS session. `make -C distro install-splash` adds a radar boot splash.

### M7. A month, then 1.0 (M)

Stage 5.

- Keep a list of every time I boot Windows and why. Fix or accept each one.
- Automated test for the Ubuntu path in CI, like the Buildroot one.
- Port the compositor to the current wlroots, so it is not tied to one Ubuntu release.
- Write it up.

**Done when:** thirty days without Windows. Tag `v1.0`.

## Borrowed from other systems

Looked at 15 Dec 2026. What is worth taking from each, and what is not.

| From | Take | Leave |
| --- | --- | --- |
| [Omarchy](https://github.com/basecamp/omarchy) | Its own update channel, apart from the distro's, and numbered migration scripts. **Done:** `perkinsos-update` and `perkinsos-migrate` (`distro/migrations/`) | Tiling, theme switcher |
| COSMIC (Pop!_OS) | Settings as small files, one folder per program, reread when they change | One process per panel item: the cockpit is one picture, drawn in one go. The compositor, cockpit and dock are separate programs already, so one can crash without the others |
| Quickshell shells (DankMaterialShell, Noctalia) | Services apart from the drawing: one for each of network, Bluetooth and sound. The cockpit only reads what they report | QML |
| [eDEX-UI](https://github.com/GitSquared/edex-ui) | Dials that show real things; a budget for animation | Anything that listens on a network port: [CVE-2023-30856](https://nvd.nist.gov/vuln/detail/CVE-2023-30856) let a web page run commands in its terminal |

**How a service reports.** The pattern `perkinsos-weather` already uses: a small program outside the cockpit writes `name=value` lines to a file, and the cockpit reads the file. NetworkManager, BlueZ and PipeWire can take a while to answer, and the cockpit must not wait for them in the middle of a frame. `battery.c` can stay as it is: reading `/sys` is instant.

**Working on the cockpit.** `distro/vm.sh reload` builds the cockpit, dock and launcher and restarts them in the running VM, in seconds; open apps and the compositor stay.

**Order:**

1. Updates and migrations (done).
2. The dock shows what is open and brings minimised windows back (done).
3. Services for network, Bluetooth and sound; then the quick switches that read them (done: the COMMS page).
4. Lock screen (done).
5. Volume and brightness tape; day and night sky (done).
6. Settings files, reread when they change; then the Settings page.

## What I do not have to write

The distro provides these; the work is connecting them, not building them: the kernel and drivers, Mesa, PipeWire, NetworkManager, Bluetooth, the portal services, the login manager, XWayland, the browser, the file manager, the office suite.

What stays mine: the compositor, the cockpit, the dock, the launcher, the settings app, and how it all fits together.

## What could stop it

- **The NVIDIA card.** The plan avoids it. If something I need only works on it, that is a real problem.
- **Sleep and wake.** The most common thing that never fully works on a Linux laptop.
- **The lock screen.** It is a security feature: a bug means an unlocked laptop. Use a well-tested locker before trusting my own.
- **Time.** At 5 to 8 hours a week this is many months. Every milestone leaves something that works, so stopping early still leaves a result.
