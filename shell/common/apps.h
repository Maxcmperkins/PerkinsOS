/*
 * The applications the desktop can start. There are two lists:
 *
 *   pinned   the few apps that get a button on the dock and in the
 *            cockpit: the built-in ones, then any you name in the file
 *            ~/.config/perkinsos/pinned (or /etc/perkinsos/pinned)
 *   all      the pinned ones, then every app installed on the system,
 *            then SHUT DOWN and RESTART. The launcher searches this list.
 *
 * "Installed" means the app has a .desktop file: a small text file that
 * every Linux desktop app ships to describe itself (its name, and the
 * command that starts it). The Buildroot image has none, so there both
 * lists are just the built-in apps. See apps.c.
 */
#ifndef PERKINSOS_APPS_H
#define PERKINSOS_APPS_H

#include <stdbool.h>

struct app {
	char name[41];      /* shown to the user; capitals, HUD style */
	char command[512];  /* run with /bin/sh -c */
	/* For knowing this app's windows: the name of its .desktop file, without
	 * the ending, and its StartupWMClass ("my windows say they are ..."),
	 * which is empty for most. See app_owns_window(). */
	char id[64];
	char window_class[64];
};

struct app_list {
	struct app *items;
	int count;
};

/* Fill `list` (which must start out zeroed). Free it with apps_free(). */
void apps_load_pinned(struct app_list *list);
/* The launcher's list without SHUT DOWN and RESTART. */
void apps_load_installed(struct app_list *list);
void apps_load_all(struct app_list *list);
void apps_free(struct app_list *list);

/* Does a window with this app id belong to this app? */
bool app_owns_window(const struct app *app, const char *window_app_id);

/* Shuts the machine down: the launcher's SHUT DOWN and the cockpit's
 * ejection handle. systemd's command first (a normal distro, where a
 * logged-in user is allowed to), then the plain one (the Buildroot image,
 * where we are root). */
#define SHUT_DOWN_COMMAND "systemctl poweroff 2> /dev/null || poweroff"

/* Opens the launcher, unless one is already open. */
#define LAUNCHER_COMMAND \
	"pidof perkinsos-launcher > /dev/null || perkinsos-launcher"

#endif
