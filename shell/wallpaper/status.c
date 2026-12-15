/*
 * What other programs have found out, for the cockpit to show.
 *
 * Asking about Wi-Fi or the weather can take seconds, and the picture must
 * never wait. So small programs of their own do the asking (see distro/) and
 * leave the answers in files, one name=value per line. Reading one of those
 * takes microseconds. They swap in a whole new file each time, so we never
 * see half of one.
 *
 *   $XDG_RUNTIME_DIR/perkinsos/status   radios and music   perkinsos-status
 *   $XDG_RUNTIME_DIR/perkinsos/level    the last change of volume or
 *                                       brightness         perkinsos-volume
 *   ~/.cache/perkinsos/weather          the weather        perkinsos-weather
 *
 * A file that isn't there is normal (the Buildroot image has none of these
 * programs): then there are no radios, no music, and it is daytime.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "wallpaper.h"

/* Split the next "name=value" line of a file. False at the end. */
static bool next_value(FILE *file, char *line, int size, const char **name,
		const char **value) {
	while (fgets(line, size, file) != NULL) {
		line[strcspn(line, "\n")] = '\0';
		char *equals = strchr(line, '=');
		if (equals != NULL) {
			*equals = '\0';
			*name = line;
			*value = equals + 1;
			return true;
		}
	}
	return false;
}

/* Open `folder`/perkinsos/`name`, where folder is an environment variable's
 * value, or `fallback` under your home folder if it isn't set. */
static FILE *open_file(const char *variable, const char *fallback,
		const char *name) {
	char path[512];
	const char *folder = getenv(variable), *home = getenv("HOME");
	if (folder != NULL && folder[0] != '\0') {
		snprintf(path, sizeof(path), "%s/perkinsos/%s", folder, name);
	} else if (fallback != NULL && home != NULL) {
		snprintf(path, sizeof(path), "%s/%s/perkinsos/%s", home, fallback, name);
	} else {
		return NULL;
	}
	return fopen(path, "r");
}

static enum radio radio_from(const char *value) {
	return strcmp(value, "on") == 0 ? RADIO_ON :
		strcmp(value, "off") == 0 ? RADIO_OFF : RADIO_NONE;
}

static void copy(char *to, size_t size, const char *from) {
	snprintf(to, size, "%s", from);
}

static void read_status(struct status *status) {
	status->wifi = status->bluetooth = RADIO_NONE;
	status->wired = status->airplane = false;
	status->music = MUSIC_NONE;
	status->wifi_signal = 0;
	status->wifi_name[0] = status->bluetooth_name[0] = '\0';
	status->title[0] = status->artist[0] = '\0';

	FILE *file = open_file("XDG_RUNTIME_DIR", NULL, "status");
	if (file == NULL) {
		return;
	}
	char line[512];
	const char *name, *value;
	while (next_value(file, line, sizeof(line), &name, &value)) {
		if (strcmp(name, "wifi") == 0) {
			status->wifi = radio_from(value);
		} else if (strcmp(name, "wifi_name") == 0) {
			copy(status->wifi_name, sizeof(status->wifi_name), value);
		} else if (strcmp(name, "wifi_signal") == 0) {
			status->wifi_signal = atoi(value);
		} else if (strcmp(name, "wired") == 0) {
			status->wired = strcmp(value, "yes") == 0;
		} else if (strcmp(name, "bluetooth") == 0) {
			status->bluetooth = radio_from(value);
		} else if (strcmp(name, "bluetooth_name") == 0) {
			copy(status->bluetooth_name, sizeof(status->bluetooth_name), value);
		} else if (strcmp(name, "airplane") == 0) {
			status->airplane = strcmp(value, "yes") == 0;
		} else if (strcmp(name, "playing") == 0) {
			status->music = strcmp(value, "yes") == 0 ? MUSIC_PLAYING :
				strcmp(value, "no") == 0 ? MUSIC_PAUSED : MUSIC_NONE;
		} else if (strcmp(name, "title") == 0) {
			copy(status->title, sizeof(status->title), value);
		} else if (strcmp(name, "artist") == 0) {
			copy(status->artist, sizeof(status->artist), value);
		}
	}
	fclose(file);
}

/* The last change of volume or brightness. When it happened is the time the
 * file was made. */
static void read_level(struct status *status) {
	status->level_age = 1e9; /* never, unless there is a file */
	FILE *file = open_file("XDG_RUNTIME_DIR", NULL, "level");
	if (file == NULL) {
		return;
	}
	struct stat info;
	if (fstat(fileno(file), &info) == 0) {
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		status->level_age = now.tv_sec - info.st_mtim.tv_sec +
			(now.tv_nsec - info.st_mtim.tv_nsec) / 1e9;
	}
	char line[64];
	const char *name, *value;
	while (next_value(file, line, sizeof(line), &name, &value)) {
		if (strcmp(name, "name") == 0) {
			copy(status->level_name, sizeof(status->level_name), value);
		} else if (strcmp(name, "percent") == 0) {
			status->level = atoi(value);
		} else if (strcmp(name, "muted") == 0) {
			status->level_muted = strcmp(value, "yes") == 0;
		}
	}
	fclose(file);
}

/* Is it dark outside? The weather service knows the real sunrise and sunset
 * where you are. If its answer is old (no network), go by the clock. */
#define WEATHER_FRESH (2 * 60 * 60) /* seconds */

static void read_weather(struct status *status) {
	status->night = false;
	FILE *file = open_file("XDG_CACHE_HOME", ".cache", "weather");
	if (file == NULL) {
		return;
	}
	char line[64];
	const char *name, *value;
	bool is_day = true;
	long long made_at = 0;
	while (next_value(file, line, sizeof(line), &name, &value)) {
		if (strcmp(name, "is_day") == 0) {
			is_day = atoi(value) != 0;
		} else if (strcmp(name, "time") == 0) {
			made_at = atoll(value);
		}
	}
	fclose(file);

	time_t now = time(NULL);
	if (llabs((long long)now - made_at) < WEATHER_FRESH) {
		status->night = !is_day;
	} else {
		int hour = localtime(&now)->tm_hour;
		status->night = hour < 7 || hour >= 19;
	}
}

void status_update(struct status *status, double now) {
	/* Every frame: the tape must keep up with the key. */
	read_level(status);
	if (status->sampled_at == 0 || now - status->sampled_at >= 0.5) {
		status->sampled_at = now;
		read_status(status);
	}
	if (status->weather_at == 0 || now - status->weather_at >= 30) {
		status->weather_at = now;
		read_weather(status);
	}
}

void status_music_line(const struct status *status, char *line, size_t size) {
	bool both = status->artist[0] != '\0' && status->title[0] != '\0';
	snprintf(line, size, "%s%s%s", status->artist, both ? " - " : "",
		status->title);
	if (line[0] == '\0') {
		snprintf(line, size, "UNTITLED");
	}
}
