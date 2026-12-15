/*
 * The pages of the cockpit's centre display.
 *
 * A real cockpit display shows one page at a time, and the buttons round
 * its frame do whatever the page says they do: each button's name is lit on
 * the glass beside it. Ours has four:
 *
 *   HOME     the pinned apps, and the radar's target (drawn by scene.c)
 *   APPS     every installed app, twelve at a time, to click
 *   SYSTEM   kernel, uptime, memory, disk, load
 *   COMMS    switches for the radios, and the music that is playing
 *
 * A page is two things: what its ten buttons do, worked out by key_for(),
 * and what is on the glass between the two rows of names.
 *
 * The mouse works everything. There is no typing here, because a wallpaper
 * never gets the keyboard; to search by name, use the launcher (Alt+P).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "client.h"
#include "theme.h"
#include "wallpaper.h"

#define SYSINFO_COMMAND "perkinsos-sysinfo"
/* Choosing a network and typing its password: NetworkManager's own program,
 * in a terminal. */
#define NETWORKS_COMMAND "foot --title=NETWORKS nmtui connect"
#define LOCK_COMMAND "perkinsos-lock"

/* The list on the APPS page. */
#define LIST_COLUMNS 3
#define LIST_ROWS 4
#define LIST_SIZE (LIST_COLUMNS * LIST_ROWS)

/* ---- what the buttons do ---- */

enum action { DO_NOTHING, DO_START, DO_PAGE, DO_SCROLL, DO_SWITCH, DO_MUSIC };

/* The rows of the COMMS page. The first three are switches. */
enum { ROW_WIFI, ROW_BLUETOOTH, ROW_AIRPLANE, ROW_MUSIC, COMMS_ROWS };
#define SWITCH_ROWS 3

/* The last button of the HOME page. */
#define COMMS_SLOT (PAGE_KEYS - 1)

struct key {
	enum action action;
	const char *label;
	const char *command;  /* the program, for START, SWITCH and MUSIC */
	int value;            /* DO_PAGE: which; DO_SCROLL: how many apps;
	                       * DO_SWITCH: the row */
};

/* A key for an app. System Info has a page of its own here. */
static struct key app_key(const struct app *app) {
	if (strcmp(app->command, SYSINFO_COMMAND) == 0) {
		return (struct key){ DO_PAGE, app->name, NULL, PAGE_SYSTEM };
	}
	return (struct key){ DO_START, app->name, app->command, 0 };
}

/* Is this row's switch on, off, or is there nothing to switch? */
static enum radio switch_state(const struct status *status, int row) {
	if (row == ROW_WIFI) {
		return status->wifi;
	} else if (row == ROW_BLUETOOTH) {
		return status->bluetooth;
	}
	if (status->wifi == RADIO_NONE && status->bluetooth == RADIO_NONE) {
		return RADIO_NONE;
	}
	return status->airplane ? RADIO_ON : RADIO_OFF;
}

/* The COMMS page's buttons, and its rows, which are slots too. */
static struct key comms_key(const struct pages *pages, int slot) {
	static const struct key switches[SWITCH_ROWS] = {
		{ DO_SWITCH, "WI-FI", "perkinsos-switch wifi", ROW_WIFI },
		{ DO_SWITCH, "BLUETOOTH", "perkinsos-switch bluetooth", ROW_BLUETOOTH },
		{ DO_SWITCH, "AIRPLANE", "perkinsos-switch airplane", ROW_AIRPLANE },
	};
	const struct status *status = &pages->status;
	int row = slot - PAGE_KEYS;
	if (row >= 0 && row < SWITCH_ROWS &&
			switch_state(status, row) != RADIO_NONE) {
		return switches[row];
	}
	if (slot == 4) {
		return (struct key){ DO_START, "LOCK", LOCK_COMMAND, 0 };
	}
	if (slot == 9 && status->wifi != RADIO_NONE) {
		return (struct key){ DO_START, "NETWORKS", NETWORKS_COMMAND, 0 };
	}
	if (status->music != MUSIC_NONE) {
		if (slot == 5) {
			return (struct key){ DO_MUSIC, "PREVIOUS",
				"perkinsos-switch previous", 0 };
		} else if (slot == 6) {
			return (struct key){ DO_MUSIC,
				status->music == MUSIC_PLAYING ? "PAUSE" : "PLAY",
				"perkinsos-switch play", 0 };
		} else if (slot == 7) {
			return (struct key){ DO_MUSIC, "NEXT", "perkinsos-switch next", 0 };
		}
	}
	return (struct key){ .action = DO_NOTHING };
}

static struct key key_for(const struct pages *pages, int slot) {
	const struct key nothing = { .action = DO_NOTHING };
	if (pages->current == PAGE_COMMS && slot > 1) {
		return comms_key(pages, slot);
	}
	if (slot >= PAGE_KEYS) {
		/* Not a button: an entry in the APPS list. */
		int index = pages->first + slot - PAGE_KEYS;
		if (pages->current != PAGE_APPS || slot >= PAGE_KEYS + LIST_SIZE ||
				index >= pages->all.count) {
			return nothing;
		}
		return app_key(&pages->all.items[index]);
	}

	if (pages->current == PAGE_HOME) {
		if (slot == 0) {
			return (struct key){ DO_PAGE, "APPS", NULL, PAGE_APPS };
		}
		if (slot == COMMS_SLOT) {
			return (struct key){ DO_PAGE, "COMMS", NULL, PAGE_COMMS };
		}
		if (slot > pages->pinned.count) {
			return nothing; /* more buttons than apps */
		}
		return app_key(&pages->pinned.items[slot - 1]);
	}

	/* The other pages have the same first two buttons. */
	if (slot == 0) {
		return (struct key){ DO_PAGE, "HOME", NULL, PAGE_HOME };
	}
	if (slot == 1) {
		return pages->current == PAGE_APPS ?
			(struct key){ DO_PAGE, "SYSTEM", NULL, PAGE_SYSTEM } :
			(struct key){ DO_PAGE, "APPS", NULL, PAGE_APPS };
	}
	if (pages->current == PAGE_APPS) {
		if (slot == 3 && pages->first > 0) {
			return (struct key){ DO_SCROLL, "PREVIOUS", NULL, -LIST_SIZE };
		}
		if (slot == 4 && pages->first + LIST_SIZE < pages->all.count) {
			return (struct key){ DO_SCROLL, "NEXT", NULL, LIST_SIZE };
		}
	} else if (slot == 5) {
		return (struct key){ DO_START, "WINDOW", SYSINFO_COMMAND, 0 };
	}
	return nothing;
}

const char *pages_label(const struct pages *pages, int slot) {
	return key_for(pages, slot).label;
}

void pages_show(struct pages *pages, int page) {
	if (page == PAGE_APPS) {
		/* Look again each time: something may have been installed. */
		apps_free(&pages->all);
		apps_load_installed(&pages->all);
		pages->first = 0;
	}
	pages->machine_read_at = 0; /* old figures: read them afresh */
	pages->current = page;
}

void pages_press(struct pages *pages, int slot) {
	struct key key = key_for(pages, slot);
	switch (key.action) {
	case DO_START:
		spawn(key.command);
		pages_show(pages, PAGE_HOME); /* that was what you came for */
		break;
	case DO_PAGE:
		pages_show(pages, key.value);
		break;
	case DO_SCROLL:
		pages->first += key.value;
		break;
	case DO_SWITCH:
		spawn(key.command);
		pages->switching = key.value;
		pages->switching_from = switch_state(&pages->status, key.value);
		pages->switching_at = 0;
		break;
	case DO_MUSIC:
		spawn(key.command);
		break;
	case DO_NOTHING:
		break;
	}
}

void pages_init(struct pages *pages) {
	if (pages->pinned.count == 0) {
		apps_load_pinned(&pages->pinned);
		pages->switching = -1;
	}
}

/* ---- where things are ---- */

/* The glass between the two rows of button names. */
#define EDGE 8          /* kept clear at the sides */
#define NAMES_HEIGHT 24 /* each row of names */

/* The box of entry `i` of the APPS list. */
static void list_box(const struct page_area *area, int i,
		double *x, double *y, double *w, double *h) {
	*w = (area->w - 2 * EDGE) / LIST_COLUMNS;
	*h = (area->h - 2 * NAMES_HEIGHT - 4) / LIST_ROWS;
	/* Down each column in turn, as in a printed list. */
	*x = area->x + EDGE + i / LIST_ROWS * *w;
	*y = area->y + NAMES_HEIGHT + 2 + i % LIST_ROWS * *h;
}

/* The box of a row of the COMMS page. */
static void row_box(const struct page_area *area, int row,
		double *x, double *y, double *w, double *h) {
	*w = area->w - 2 * EDGE;
	*h = (area->h - 2 * NAMES_HEIGHT - 4) / COMMS_ROWS;
	*x = area->x + EDGE;
	*y = area->y + NAMES_HEIGHT + 2 + row * *h;
}

int pages_slot_at(const struct pages *pages, const struct page_area *area,
		double px, double py) {
	if (pages->current == PAGE_COMMS) {
		for (int row = 0; row < SWITCH_ROWS; row++) {
			double x, y, w, h;
			row_box(area, row, &x, &y, &w, &h);
			if (px >= x && px < x + w && py >= y && py < y + h &&
					pages_label(pages, PAGE_KEYS + row) != NULL) {
				return PAGE_KEYS + row;
			}
		}
		return -1;
	}
	for (int i = 0; i < LIST_SIZE; i++) {
		double x, y, w, h;
		list_box(area, i, &x, &y, &w, &h);
		if (px >= x && px < x + w && py >= y && py < y + h &&
				pages_label(pages, PAGE_KEYS + i) != NULL) {
			return PAGE_KEYS + i;
		}
	}
	return -1;
}

/* ---- drawing ---- */

static void draw_apps(const struct pages *pages, cairo_t *cr,
		const struct page_area *area, int hover) {
	cairo_set_font_size(cr, FONT_SIZE(11));
	for (int i = 0; i < LIST_SIZE; i++) {
		const char *name = pages_label(pages, PAGE_KEYS + i);
		if (name == NULL) {
			break;
		}
		double x, y, w, h;
		list_box(area, i, &x, &y, &w, &h);
		if (hover == PAGE_KEYS + i) {
			cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2);
			cairo_set_source_rgb(cr, HUD_GREEN);
			cairo_fill(cr);
			cairo_set_source_rgb(cr, HUD_BLACK);
		} else {
			cairo_set_source_rgb(cr, HUD_GREEN);
		}
		char text[32];
		shorten_name(name, 22, text, sizeof(text));
		draw_text(cr, text, x + 7, y + h / 2);
	}

	/* Which screenful this is, among the names along the bottom. */
	int screens = (pages->all.count + LIST_SIZE - 1) / LIST_SIZE;
	char note[48];
	snprintf(note, sizeof(note), "%d APPS   PAGE %d/%d", pages->all.count,
		pages->first / LIST_SIZE + 1, screens);
	cairo_set_source_rgb(cr, HUD_DIM);
	draw_text(cr, note, area->x + area->w - EDGE - 6 - text_width(cr, note),
		area->y + area->h - NAMES_HEIGHT / 2.0);
}

/* A row of the SYSTEM page. `part` is how full its bar is, 0 to 1, or
 * negative for no bar. */
static void draw_figure(cairo_t *cr, const struct page_area *area, int row,
		const char *label, const char *value, double part) {
	double height = (area->h - 2 * NAMES_HEIGHT - 4) / 5;
	double y = area->y + NAMES_HEIGHT + 2 + (row + 0.5) * height;
	cairo_set_source_rgb(cr, HUD_DIM);
	draw_text(cr, label, area->x + 14, y);
	cairo_set_source_rgb(cr, HUD_GREEN);
	draw_text(cr, value, area->x + 84, y);
	if (part >= 0) {
		double x = area->x + area->w * 0.60, w = area->w * 0.40 - 14;
		cairo_rectangle(cr, x, y - 4, w, 8);
		cairo_set_source_rgb(cr, HUD_FAINT);
		cairo_fill(cr);
		cairo_rectangle(cr, x, y - 4, w * fmin(part, 1), 8);
		cairo_set_source_rgb(cr, HUD_GREEN);
		cairo_fill(cr);
	}
}

static void draw_system(struct pages *pages, cairo_t *cr,
		const struct page_area *area, double t) {
	if (pages->machine_read_at == 0 || t - pages->machine_read_at >= 1) {
		machine_read(&pages->machine);
		pages->machine_read_at = t;
	}
	const struct machine *m = &pages->machine;
	const double gigabyte = 1024.0 * 1024 * 1024;
	char value[64];
	cairo_set_font_size(cr, FONT_SIZE(11));

	shorten_name(m->kernel, 60, value, sizeof(value));
	draw_figure(cr, area, 0, "KERNEL", value, -1);

	int seconds = (int)m->uptime;
	snprintf(value, sizeof(value), "%d h %02d min %02d s", seconds / 3600,
		seconds / 60 % 60, seconds % 60);
	draw_figure(cr, area, 1, "UPTIME", value, -1);

	snprintf(value, sizeof(value), "%ld of %ld MB", m->memory_used_kb / 1024,
		m->memory_total_kb / 1024);
	draw_figure(cr, area, 2, "MEMORY", value, m->memory_total_kb > 0 ?
		(double)m->memory_used_kb / m->memory_total_kb : 0);

	snprintf(value, sizeof(value), "%.1f of %.1f GB", m->disk_used / gigabyte,
		m->disk_total / gigabyte);
	draw_figure(cr, area, 3, "DISK", value,
		m->disk_total > 0 ? m->disk_used / m->disk_total : 0);

	/* A load of 2 fills the bar, as on the LOAD dial. */
	snprintf(value, sizeof(value), "%.2f (1 min)", m->load_average);
	draw_figure(cr, area, 4, "LOAD", value, m->load_average / 2);
}

/* Draw text from outside, in any alphabet, cut to fit in `width`. */
void draw_outside_text(cairo_t *cr, const char *text, double size, double x,
		double y, double width) {
	char shown[256];
	int most = (int)strlen(text);
	cairo_save(cr);
	select_font_for(cr, text, size);
	shorten_name(text, most, shown, sizeof(shown));
	while (text_width(cr, shown) > width && most > 3) {
		shorten_name(text, --most, shown, sizeof(shown));
	}
	draw_text(cr, shown, x, y);
	cairo_restore(cr);
}

/* A switch: a slot with a block in it, right and lit when on. */
static void draw_switch(cairo_t *cr, double x, double y, bool on, bool hover) {
	const double w = 34, h = 13;
	cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, x + 0.5, y - h / 2, w, h);
	cairo_set_source_rgb(cr, HUD_FAINT);
	cairo_fill_preserve(cr);
	if (hover || on) {
		cairo_set_source_rgb(cr, HUD_GREEN);
	} else {
		cairo_set_source_rgb(cr, HUD_DIM);
	}
	cairo_stroke(cr);
	cairo_rectangle(cr, on ? x + w / 2 + 1 : x + 3, y - h / 2 + 2.5,
		w / 2 - 3, h - 5);
	cairo_fill(cr); /* in the same colour as the outline */
}

/* What to say beside a switch. Returns whether it is worth full brightness. */
static bool switch_detail(const struct status *status, int row, char *text,
		size_t size) {
	enum radio state = switch_state(status, row);
	if (state == RADIO_NONE) {
		snprintf(text, size, "NO DEVICE");
		return false;
	}
	if (state == RADIO_OFF) {
		snprintf(text, size, "OFF");
		return false;
	}
	if (row == ROW_AIRPLANE) {
		snprintf(text, size, "ALL RADIOS OFF");
		return true;
	}
	const char *name = row == ROW_WIFI ? status->wifi_name :
		status->bluetooth_name;
	if (name[0] == '\0') {
		snprintf(text, size, "NOT CONNECTED");
		return false;
	}
	if (row == ROW_WIFI) {
		snprintf(text, size, "%s  %d%%", name, status->wifi_signal);
	} else {
		snprintf(text, size, "%s", name);
	}
	return true;
}

static void draw_comms(struct pages *pages, cairo_t *cr,
		const struct page_area *area, int hover, double t) {
	static const char *const names[COMMS_ROWS] = {
		"WI-FI", "BLUETOOTH", "AIRPLANE", "NOW PLAYING",
	};
	const struct status *status = &pages->status;

	/* Has the switch that was pressed done its work? */
	if (pages->switching >= 0) {
		if (pages->switching_at == 0) {
			pages->switching_at = t;
		}
		if ((int)switch_state(status, pages->switching) !=
				pages->switching_from || t - pages->switching_at > 6) {
			pages->switching = -1;
		}
	}

	cairo_set_font_size(cr, FONT_SIZE(11));
	for (int row = 0; row < COMMS_ROWS; row++) {
		double x, y, w, h;
		row_box(area, row, &x, &y, &w, &h);
		double middle = y + h / 2;
		char detail[sizeof(status->title) + sizeof(status->artist) + 8];
		bool bright;

		if (row < SWITCH_ROWS) {
			draw_switch(cr, x + 6, middle,
				switch_state(status, row) == RADIO_ON,
				hover == PAGE_KEYS + row);
			bright = switch_detail(status, row, detail, sizeof(detail));
			if (pages->switching == row) {
				snprintf(detail, sizeof(detail), "SWITCHING");
				bright = true;
			}
		} else {
			bright = status->music == MUSIC_PLAYING;
			if (status->music == MUSIC_NONE) {
				snprintf(detail, sizeof(detail), "NOTHING");
			} else {
				status_music_line(status, detail, sizeof(detail));
			}
			/* A play triangle, or the two bars of a pause. */
			if (bright) {
				cairo_set_source_rgb(cr, HUD_GREEN);
				cairo_move_to(cr, x + 18, middle - 6);
				cairo_line_to(cr, x + 29, middle);
				cairo_line_to(cr, x + 18, middle + 6);
				cairo_close_path(cr);
			} else {
				cairo_set_source_rgb(cr, HUD_DIM);
				cairo_rectangle(cr, x + 18, middle - 6, 3.5, 12);
				cairo_rectangle(cr, x + 25, middle - 6, 3.5, 12);
			}
			cairo_fill(cr);
		}
		cairo_set_source_rgb(cr, HUD_GREEN);
		draw_text(cr, names[row], x + 52, middle);
		if (!bright) {
			cairo_set_source_rgb(cr, HUD_DIM);
		}
		draw_outside_text(cr, detail, 11, x + 150, middle, w - 156);
	}
}

void pages_draw(struct pages *pages, cairo_t *cr,
		const struct page_area *area, int hover, double t) {
	if (pages->current == PAGE_APPS) {
		draw_apps(pages, cr, area, hover);
	} else if (pages->current == PAGE_SYSTEM) {
		draw_system(pages, cr, area, t);
	} else if (pages->current == PAGE_COMMS) {
		draw_comms(pages, cr, area, hover, t);
	}
}
