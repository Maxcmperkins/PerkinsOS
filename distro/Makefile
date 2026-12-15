# Build and install PerkinsOS's own programs on an ordinary Linux distro
# (docs/PLAN-DAILY-DRIVER.md, stage 1). The Buildroot image does not use
# this file: its build rules are in buildroot/package/. Both build the same
# compositor/ and shell/ source.
#
#   make -C distro                 build into distro/build/
#   sudo make -C distro install    install into /usr/local
#   make -C distro deb             or build a package, which installs into
#                                  /usr (docs/ROADMAP.md, M5):
#   sudo apt install ./distro/build/deb/perkinsos_*.deb
#   make -C distro clean
#
# Packages needed, by their Ubuntu 26.04 names:
#   build-essential pkg-config libwlroots-0.19-dev libwayland-dev
#   wayland-protocols libxkbcommon-dev libcairo2-dev (shell and compositor)
# and to run it: foot (the terminal) and fonts-dejavu-core. For apps to be
# usable: fonts-noto-* (other scripts, emoji) and xdg-desktop-portal with
# xdg-desktop-portal-gtk (file open and save dialogs for sandboxed apps).
# For apps that only speak X11: xwayland (the X server the compositor
# starts; Ubuntu's wlroots is built with WLR_HAS_XWAYLAND, Buildroot's is
# not), and x11-apps (xeyes, xclock: the simplest X11 programs, to test it).
# The session's services (docs/ROADMAP.md, M3): mako-notifier and
# libnotify-bin (notifications), pipewire-audio, wireplumber and pavucontrol
# (sound), gnome-keyring and libsecret-tools (saved passwords), and
# mate-polkit and pkexec (password prompts). The login screen
# (install-login): greetd and tuigreet. Building also needs python3 (it draws
# the cursors, icons and splash). The lock screen: swaylock, swayidle and
# wayland-utils. The brightness keys: brightnessctl. The boot splash
# (install-splash): plymouth, and plymouth-label for its password question.

PREFIX ?= /usr/local
PKG_CONFIG ?= pkg-config
TOP := $(abspath $(CURDIR)/..)
BUILD := $(CURDIR)/build

# pkg-config tells us where the distro put each tool and protocol file.
WAYLAND_SCANNER := $(shell $(PKG_CONFIG) --variable=wayland_scanner wayland-scanner)
WAYLAND_PROTOCOLS := $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
# layer-shell is not in wayland-protocols. Buildroot takes its XML from the
# wlroots source. Distros' wlroots packages leave it out (and Ubuntu has no
# wlr-protocols package), so distro/protocol/ holds copies of the two
# files we use from wlroots 0.19.2, the version Buildroot pins.
WLR_PROTOCOLS ?= $(CURDIR)/protocol

# Same rule as buildroot/package/perkinsos-shell: every folder shell/NAME/
# with a main.c becomes the program perkinsos-NAME, compiled together with
# everything in shell/common/.
SHELL_PROGRAMS := $(notdir $(patsubst %/main.c,%,$(wildcard $(TOP)/shell/*/main.c)))
SHELL_PKGS := wayland-client xkbcommon cairo
# MODEL_DIR: where the wallpaper looks for its aircraft (see model.c).
SHELL_CFLAGS := -O2 -g -Wall -Werror -I$(BUILD)/protocol -I$(TOP)/shell/common \
	-DMODEL_DIR='"$(PREFIX)/share/perkinsos/models"' \
	$(shell $(PKG_CONFIG) --cflags $(SHELL_PKGS))
SHELL_LIBS := $(shell $(PKG_CONFIG) --libs $(SHELL_PKGS)) -lm
SHELL_PROTOCOLS := $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml \
	$(WLR_PROTOCOLS)/wlr-layer-shell-unstable-v1.xml \
	$(WLR_PROTOCOLS)/wlr-foreign-toplevel-management-unstable-v1.xml

.PHONY: all compositor shell theme install install-login install-splash \
	deb version clean

all: compositor shell theme

# Pictures drawn by scripts, so that no artwork is kept in the repo.
theme:
	rm -rf $(BUILD)/theme $(BUILD)/splash
	python3 theme/make-cursors.py $(BUILD)/theme/cursors
	python3 theme/make-icons.py $(BUILD)/theme
	python3 splash/make-images.py $(BUILD)/splash

# The compositor has its own Makefile (it came with TinyWL). It writes its
# output next to its source, so build a copy and keep compositor/ clean.
compositor:
	mkdir -p $(BUILD)/compositor
	cp $(TOP)/compositor/Makefile $(TOP)/compositor/*.c $(BUILD)/compositor/
	$(MAKE) -C $(BUILD)/compositor WLR_PROTOCOLS=$(WLR_PROTOCOLS)

# wayland-scanner turns each protocol's XML into a C header and a C file;
# then each program is one compiler call.
shell:
	mkdir -p $(BUILD)/protocol
	for xml in $(SHELL_PROTOCOLS); do \
		name=$$(basename $$xml .xml); \
		$(WAYLAND_SCANNER) client-header $$xml $(BUILD)/protocol/$$name-client-protocol.h || exit 1; \
		$(WAYLAND_SCANNER) private-code $$xml $(BUILD)/protocol/$$name-protocol.c || exit 1; \
	done
	for name in $(SHELL_PROGRAMS); do \
		echo "  CC      perkinsos-$$name"; \
		$(CC) $(SHELL_CFLAGS) $(TOP)/shell/$$name/*.c $(TOP)/shell/common/*.c \
			$(BUILD)/protocol/*.c -o $(BUILD)/perkinsos-$$name $(SHELL_LIBS) || exit 1; \
	done

# The session script, terminal colours and aircraft are the same files the
# Buildroot image uses, taken from its overlay. perkinsos-start is new: it
# does the job the image's init script does.
OVERLAY := $(TOP)/buildroot/overlay
install:
	install -D -m 0755 $(BUILD)/compositor/tinywl $(DESTDIR)$(PREFIX)/bin/perkinsos-compositor
	for name in $(SHELL_PROGRAMS); do \
		install -D -m 0755 $(BUILD)/perkinsos-$$name $(DESTDIR)$(PREFIX)/bin/perkinsos-$$name || exit 1; \
	done
	install -D -m 0755 $(OVERLAY)/usr/bin/perkinsos-session $(DESTDIR)$(PREFIX)/bin/perkinsos-session
	for name in start report lock volume brightness weather status switch \
			preload migrate update reload add-apps; do \
		sed 's|@PREFIX@|$(PREFIX)|g' perkinsos-$$name > $(BUILD)/script || exit 1; \
		install -D -m 0755 $(BUILD)/script $(DESTDIR)$(PREFIX)/bin/perkinsos-$$name || exit 1; \
	done
	install -d $(DESTDIR)$(PREFIX)/share/perkinsos/models
	install -m 0644 $(OVERLAY)/usr/share/perkinsos/models/*.mesh $(DESTDIR)$(PREFIX)/share/perkinsos/models/
	# The terminal's colours. Not in /etc/xdg/foot: that file belongs to
	# the foot package. perkinsos-start adds this folder to the places
	# programs look for settings (XDG_CONFIG_DIRS).
	install -D -m 0644 $(OVERLAY)/etc/xdg/foot/foot.ini \
		$(DESTDIR)$(PREFIX)/share/perkinsos/xdg/foot/foot.ini
	# The pixel font VT323 and its licence; fc-cache tells fontconfig, the
	# library apps ask for fonts, that it is there.
	install -D -m 0644 $(OVERLAY)/usr/share/fonts/vt323/VT323-Regular.ttf \
		$(DESTDIR)$(PREFIX)/share/fonts/vt323/VT323-Regular.ttf
	install -D -m 0644 $(OVERLAY)/usr/share/fonts/vt323/OFL.txt \
		$(DESTDIR)$(PREFIX)/share/fonts/vt323/OFL.txt
	[ -n "$(DESTDIR)" ] || fc-cache $(PREFIX)/share/fonts
	install -D -m 0644 perkinsos-portals.conf \
		$(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/perkinsos-portals.conf
	install -D -m 0644 perkinsos-session.target \
		$(DESTDIR)$(PREFIX)/lib/systemd/user/perkinsos-session.target
	install -D -m 0644 perkinsos-polkit-agent.service \
		$(DESTDIR)$(PREFIX)/lib/systemd/user/perkinsos-polkit-agent.service
	install -D -m 0644 mako.config $(DESTDIR)$(PREFIX)/share/perkinsos/mako.config
	# @PREFIX@ in the drop-in becomes where mako.config was installed.
	mkdir -p $(DESTDIR)$(PREFIX)/lib/systemd/user/mako.service.d
	sed 's|@PREFIX@|$(PREFIX)|' mako-perkinsos.conf \
		> $(DESTDIR)$(PREFIX)/lib/systemd/user/mako.service.d/perkinsos.conf
	for unit in idle.service status.service weather.service weather.timer \
			add-apps.service add-apps.path; do \
		sed 's|@PREFIX@|$(PREFIX)|g' perkinsos-$$unit \
			> $(DESTDIR)$(PREFIX)/lib/systemd/user/perkinsos-$$unit || exit 1; \
	done
	# A system service, unlike the ones above, which belong to the session.
	mkdir -p $(DESTDIR)$(PREFIX)/lib/systemd/system
	sed 's|@PREFIX@|$(PREFIX)|g' perkinsos-preload.service \
		> $(DESTDIR)$(PREFIX)/lib/systemd/system/perkinsos-preload.service
	install -d $(DESTDIR)$(PREFIX)/share/perkinsos/migrations
	install -m 0644 migrations/*.sh $(DESTDIR)$(PREFIX)/share/perkinsos/migrations/
	install -D -m 0644 swaylock.config $(DESTDIR)$(PREFIX)/share/perkinsos/swaylock.config
	install -D -m 0644 perkinsos-wifi.desktop \
		$(DESTDIR)$(PREFIX)/share/applications/perkinsos-wifi.desktop
	# The look of apps (theme/): icons and cursors, the GTK theme, and the
	# settings that choose them. The package leaves compiling the settings
	# to dpkg, which does it for any package that adds some.
	mkdir -p $(DESTDIR)$(PREFIX)/share/icons/PerkinsOS
	cp -a $(BUILD)/theme/cursors $(BUILD)/theme/scalable $(DESTDIR)$(PREFIX)/share/icons/PerkinsOS/
	install -m 0644 theme/index.theme $(DESTDIR)$(PREFIX)/share/icons/PerkinsOS/
	install -D -m 0644 theme/default.theme \
		$(DESTDIR)$(PREFIX)/share/perkinsos/icons/default/index.theme
	install -D -m 0644 theme/gtk-common.css $(DESTDIR)$(PREFIX)/share/themes/PerkinsOS/gtk-common.css
	for v in 3 4; do \
		install -D -m 0644 theme/gtk-$$v.css \
			$(DESTDIR)$(PREFIX)/share/themes/PerkinsOS/gtk-$$v.0/gtk.css || exit 1; \
	done
	install -D -m 0644 theme/perkinsos.gschema.override \
		$(DESTDIR)$(PREFIX)/share/glib-2.0/schemas/90_perkinsos.gschema.override
	[ -n "$(DESTDIR)" ] || ! command -v glib-compile-schemas > /dev/null || \
		glib-compile-schemas $(PREFIX)/share/glib-2.0/schemas

# The login screen: greetd with tuigreet (greetd.toml says how). Separate
# from `install` because it replaces the machine's login: afterwards the
# machine boots to the PerkinsOS login, not to the console or another
# desktop's login screen. Needs the packages greetd and tuigreet.
install-login:
	mkdir -p $(BUILD)
	sed 's|@PREFIX@|$(PREFIX)|' greetd.toml > $(BUILD)/greetd.toml
	install -D -m 0644 $(BUILD)/greetd.toml $(DESTDIR)/etc/greetd/config.toml
	[ -n "$(DESTDIR)" ] || systemctl enable --force greetd.service

# The boot splash (splash/). Separate, like the login screen: it changes how
# the machine boots. ignore-serial-consoles: Ubuntu's cloud image also sends
# its console to a serial port, where Plymouth would otherwise fall back to
# text. To undo: remove the grub.d file, then update-grub.
SPLASH := /usr/share/plymouth/themes/perkinsos
install-splash:
	install -d $(DESTDIR)$(SPLASH)
	install -m 0644 splash/perkinsos.plymouth splash/perkinsos.script \
		$(BUILD)/splash/*.png $(DESTDIR)$(SPLASH)/
	install -D -m 0644 splash/grub.cfg $(DESTDIR)/etc/default/grub.d/90-perkinsos-splash.cfg
	[ -n "$(DESTDIR)" ] || { \
		update-alternatives --install /usr/share/plymouth/themes/default.plymouth \
			default.plymouth $(SPLASH)/perkinsos.plymouth 200 && \
		update-initramfs -u && update-grub; }

# The package. It is built from scratch in build/deb/ with PREFIX=/usr,
# where a distro's own packages go (/usr/local is for things installed by
# hand, which apt does not manage). Then three steps:
#   - dpkg-shlibdeps reads which libraries the programs link to and names
#     the packages that provide them, at the versions they were built with;
#   - deb/control.in gets the version, size and those packages filled in;
#   - dpkg-deb packs the folder. --root-owner-group: the files belong to
#     root once installed, whoever built the package.
# VERSION: 0~ (lower than any real release, so a 1.0 will replace it), the
# time of the last commit (so a newer build is a higher version, and apt
# upgrades to it) and its hash. vm.sh passes it in: its copy has no .git.
VERSION ?= 0~$(or $(shell git -C $(TOP) log -1 --date=format:%Y%m%d.%H%M --format=%cd+g%h 2>/dev/null),local)
DEB := $(BUILD)/deb
DEB_ROOT := $(DEB)/root
ELF_PROGRAMS = $(DEB_ROOT)/usr/bin/perkinsos-compositor \
	$(foreach name,$(SHELL_PROGRAMS),$(DEB_ROOT)/usr/bin/perkinsos-$(name))
deb:
	rm -rf $(DEB)
	$(MAKE) BUILD=$(DEB)/build PREFIX=/usr all
	$(MAKE) BUILD=$(DEB)/build PREFIX=/usr DESTDIR=$(DEB_ROOT) install
	# dpkg-shlibdeps only runs inside a source package; a stub is enough.
	mkdir -p $(DEB)/debian
	printf 'Source: perkinsos\n\nPackage: perkinsos\nArchitecture: any\n' \
		> $(DEB)/debian/control
	cd $(DEB) && dpkg-shlibdeps -O $(ELF_PROGRAMS) > shlibs
	mkdir -p $(DEB_ROOT)/DEBIAN
	sed -e 's|@VERSION@|$(VERSION)|' \
		-e "s|@ARCH@|$$(dpkg --print-architecture)|" \
		-e "s|@SIZE@|$$(du -sk $(DEB_ROOT) | cut -f1)|" \
		-e "s|@DEPENDS@|$$(sed -n 's/^shlibs:Depends=//p' $(DEB)/shlibs)|" \
		deb/control.in > $(DEB_ROOT)/DEBIAN/control
	dpkg-deb --root-owner-group --build $(DEB_ROOT) $(DEB)
	@ls $(DEB)/*.deb

version:
	@echo $(VERSION)

clean:
	rm -rf $(BUILD)
