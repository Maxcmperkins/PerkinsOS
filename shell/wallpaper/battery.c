/*
 * The battery, read from /sys, for the FUEL dial and the BINGO light.
 *
 * Linux lists every power source (battery, mains adapter, a wireless
 * mouse's battery) as a folder in /sys/class/power_supply/. Each folder
 * has small text files: "type" says what it is ("Battery", "Mains"...),
 * "capacity" how full it is in percent, and "scope" is "Device" for a
 * gadget's battery rather than the machine's own. A desktop PC or a VM
 * has no battery at all, and then the dial reads full.
 *
 * PERKINSOS_POWER_SUPPLY replaces /sys/class/power_supply, so a test can
 * give a VM a pretend battery made of ordinary files.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wallpaper.h"

/* Read the first line of `folder`/`name` into `out`, without the newline.
 * False if there is no such file. */
static bool read_line(const char *folder, const char *name, char *out,
		size_t size) {
	char path[512];
	snprintf(path, sizeof(path), "%s/%s", folder, name);
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return false;
	}
	bool ok = fgets(out, (int)size, file) != NULL;
	fclose(file);
	if (ok) {
		out[strcspn(out, "\n")] = '\0';
	}
	return ok;
}

void battery_update(struct battery *battery, double now) {
	if (battery->sampled_at != 0 && now - battery->sampled_at < 10.0) {
		return; /* a battery empties slowly: every 10 seconds is plenty */
	}
	battery->sampled_at = now;
	battery->present = false;

	const char *root = getenv("PERKINSOS_POWER_SUPPLY");
	if (root == NULL || root[0] == '\0') {
		root = "/sys/class/power_supply";
	}
	DIR *dir = opendir(root);
	if (dir == NULL) {
		return;
	}
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.') {
			continue;
		}
		char folder[384], text[32];
		snprintf(folder, sizeof(folder), "%s/%s", root, entry->d_name);
		if (!read_line(folder, "type", text, sizeof(text)) ||
				strcmp(text, "Battery") != 0) {
			continue;
		}
		if (read_line(folder, "scope", text, sizeof(text)) &&
				strcmp(text, "Device") == 0) {
			continue; /* a mouse or headphones, not the laptop */
		}
		if (!read_line(folder, "capacity", text, sizeof(text))) {
			continue;
		}
		battery->percent = atoi(text);
		battery->charging = read_line(folder, "status", text, sizeof(text)) &&
			strcmp(text, "Charging") == 0;
		battery->present = true;
		break; /* laptops with two batteries are rare: take the first */
	}
	closedir(dir);
}

double battery_fuel(const struct battery *battery) {
	return battery->present ? battery->percent : 100;
}

bool battery_bingo(const struct battery *battery) {
	return battery->present && !battery->charging &&
		battery->percent < BINGO_PERCENT;
}
