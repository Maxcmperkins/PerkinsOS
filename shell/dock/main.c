/*
 * perkinsos-dock: a bar along the bottom of the screen with a button for
 * the launcher, a button per app, and a clock.
 *
 * It also knows which windows are open, because the compositor tells it
 * (the wlr-foreign-toplevel-management protocol). A lamp on each button says
 * how its app is doing:
 *   off     not running: a click starts it
 *   green   open: a click brings its window to the front
 *   bright  the window in use: a click minimises it, or with several
 *           windows goes to the next
 *   amber   minimised: a click brings it back
 * The middle mouse button always opens another window. An app that is open
 * but not pinned gets a button at the end for as long as it is.
 *
 * It is a Wayland client that uses the layer-shell protocol: instead of
 * asking for a window, it asks to be pinned to the bottom edge and for
 * other windows to be kept off it (an "exclusive zone").
 *
 * The life of this program:
 *   1. connect to the compositor and collect the globals we need
 *   2. create a surface and give it the layer-shell role
 *   3. commit with no buffer; the compositor replies with a configure
 *      event carrying our real size
 *   4. on configure: draw a buffer that size, attach it, commit
 *   5. loop: redraw when the pointer moves over a button, one is pressed,
 *      a window opens, closes or changes, or the minute changes
 */
#include <linux/input-event-codes.h> /* BTN_LEFT */
#include <stdbool.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "apps.h"
#include "client.h"
#include "theme.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define DOCK_HEIGHT 48
#define BUTTON_WIDTH 120     /* narrower when there is not room for all */
#define BUTTON_WIDTH_MIN 40
#define BUTTON_HEIGHT 34
#define BUTTON_GAP 8

#define CLOCK_WIDTH 96
#define CLOCK_SPACE (CLOCK_WIDTH + 34)  /* with its frame and fastener */

/* Button 0 is the launcher; then the pinned apps (see common/apps.h),
 * loaded once in main(); then apps that are open but not pinned. */
static struct app_list pinned, extra;
#define BUTTON_COUNT (1 + pinned.count + extra.count)

/* One open window, as the compositor describes it. */
struct window {
	struct wl_list link;       /* dock.windows */
	struct dock *dock;
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char app_id[64];
	bool minimized, focused;
	unsigned int focused_order; /* the higher, the more recently in use */
};

struct dock {
	/* Globals: objects the compositor offers to every client. */
	struct wl_display *display;
	struct wl_compositor *compositor;      /* creates surfaces */
	struct wl_shm *shm;                    /* shared-memory buffers */
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_seat *seat;                  /* input devices */
	struct wl_pointer *pointer;
	struct zwlr_foreign_toplevel_manager_v1 *toplevel_manager;

	struct wl_list windows;       /* struct window.link, oldest first */
	unsigned int focus_count;     /* for window.focused_order */

	/* Our one surface and its layer-shell role. */
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct buffer *buffer;
	int width, height; /* 0 until the first configure */

	double pointer_x, pointer_y;  /* -1, -1 when it is elsewhere */
	int hover;      /* index of the button under the pointer, or -1 */
	int pressed;    /* the button held down by the mouse, or -1 */
	bool running;
};

/* The app a button is for. Not for button 0. */
static struct app *button_app(int index) {
	index--;
	return index < pinned.count ? &pinned.items[index] :
		&extra.items[index - pinned.count];
}

static const char *button_label(int index) {
	return index == 0 ? "APPS" : button_app(index)->name;
}

/* How wide each button is, so that they all fit left of the clock. */
static int button_width(const struct dock *dock) {
	int each = (dock->width - CLOCK_SPACE - BUTTON_GAP) / BUTTON_COUNT -
		BUTTON_GAP;
	if (each > BUTTON_WIDTH) {
		return BUTTON_WIDTH;
	}
	return each < BUTTON_WIDTH_MIN ? BUTTON_WIDTH_MIN : each;
}

/* Left edge of button `index`, in surface coordinates. */
static int button_x(const struct dock *dock, int index) {
	return BUTTON_GAP + index * (button_width(dock) + BUTTON_GAP);
}

/* Which button contains this point? -1 for none. */
static int button_at(const struct dock *dock, double x, double y) {
	int top = (DOCK_HEIGHT - BUTTON_HEIGHT) / 2;
	if (y < top || y >= top + BUTTON_HEIGHT) {
		return -1;
	}
	for (int i = 0; i < BUTTON_COUNT; i++) {
		int left = button_x(dock, i);
		if (x >= left && x < left + button_width(dock)) {
			return i;
		}
	}
	return -1;
}

/* ---- which windows belong to a button ---- */

enum lamp { LAMP_OFF, LAMP_MINIMIZED, LAMP_OPEN, LAMP_FOCUSED };

/* The lamp for a button: the best state any of its windows is in. */
static enum lamp button_lamp(const struct dock *dock, int index) {
	enum lamp lamp = LAMP_OFF;
	struct window *window;
	wl_list_for_each(window, &dock->windows, link) {
		if (index == 0 || !app_owns_window(button_app(index), window->app_id)) {
			continue;
		}
		enum lamp this = window->focused ? LAMP_FOCUSED :
			window->minimized ? LAMP_MINIMIZED : LAMP_OPEN;
		if (this > lamp) {
			lamp = this;
		}
	}
	return lamp;
}

/* A button was clicked: start its app, or deal with its windows. */
static void button_clicked(struct dock *dock, int index, bool new_window) {
	if (index == 0) {
		spawn(LAUNCHER_COMMAND);
		return;
	}
	const struct app *app = button_app(index);
	/* Find the window in use, and the ones used last and longest ago. */
	struct window *window, *focused = NULL, *latest = NULL, *oldest = NULL;
	wl_list_for_each(window, &dock->windows, link) {
		if (!app_owns_window(app, window->app_id)) {
			continue;
		}
		if (window->focused) {
			focused = window;
		}
		if (latest == NULL || window->focused_order > latest->focused_order) {
			latest = window;
		}
		if (oldest == NULL || window->focused_order < oldest->focused_order) {
			oldest = window;
		}
	}
	if (latest == NULL || new_window) {
		spawn(app->command);
	} else if (focused == NULL) {
		zwlr_foreign_toplevel_handle_v1_activate(latest->handle, dock->seat);
	} else if (focused != oldest) {
		/* Several windows: each click goes to the one not seen for the
		 * longest, so clicking on goes round them all. */
		zwlr_foreign_toplevel_handle_v1_activate(oldest->handle, dock->seat);
	} else {
		zwlr_foreign_toplevel_handle_v1_set_minimized(focused->handle);
	}
}

/* Work out which open apps need a button of their own. */
static void update_extra(struct dock *dock) {
	struct app_list old = extra;
	extra = (struct app_list){ 0 };
	struct window *window;
	wl_list_for_each(window, &dock->windows, link) {
		bool has_button = window->app_id[0] == '\0';
		for (int i = 1; i < BUTTON_COUNT && !has_button; i++) {
			has_button = app_owns_window(button_app(i), window->app_id);
		}
		if (has_button) {
			continue;
		}
		/* Until we find out more, it is called what its window says. */
		struct app app = { 0 };
		snprintf(app.name, sizeof(app.name), "%.40s", window->app_id);
		for (char *c = app.name; *c != '\0'; c++) {
			*c = (char)toupper((unsigned char)*c);
		}
		snprintf(app.id, sizeof(app.id), "%s", window->app_id);

		/* It had a button already? Otherwise look through the installed
		 * apps. That reads many files, so only for a new one. */
		struct app_list installed = { 0 };
		const struct app_list *search = &old;
		bool found = false;
		for (int round = 0; round < 2 && !found; round++) {
			for (int i = 0; i < search->count && !found; i++) {
				found = app_owns_window(&search->items[i], window->app_id);
				if (found) {
					app = search->items[i];
				}
			}
			if (!found && round == 0) {
				apps_load_installed(&installed);
				search = &installed;
			}
		}
		apps_free(&installed);
		extra.items = realloc(extra.items, (extra.count + 1) * sizeof(app));
		extra.items[extra.count++] = app;
	}
	apps_free(&old);
}

/* ---- drawing ----
 *
 * The dock is the bottom edge of the cockpit's instrument panel: the same
 * dark painted metal as shell/wallpaper draws above it, with push buttons
 * and a clock let into it. Light comes from above, so top edges are bright
 * and bottom edges dark; a thing let in has those the other way round.
 */

/* Paint a shape with a blend of two greys, from y0 down to y1. */
static void set_greys(cairo_t *cr, double y0, double y1, double top, double bottom) {
	cairo_pattern_t *pattern = cairo_pattern_create_linear(0, y0, 0, y1);
	/* A little bluer than grey, like the rest of the metal. */
	cairo_pattern_add_color_stop_rgb(pattern, 0, top, top * 1.05, top * 1.13);
	cairo_pattern_add_color_stop_rgb(pattern, 1, bottom, bottom * 1.05, bottom * 1.13);
	cairo_set_source(cr, pattern);
	cairo_pattern_destroy(pattern);
}

/* A recess: a rounded hole with a lit lower lip, dark inside. */
static void draw_recess(cairo_t *cr, double x, double y, double w, double h) {
	rounded_rect(cr, x, y + 1, w, h, 5);
	set_greys(cr, y, y + h + 1, 0.05, 0.30);
	cairo_fill(cr);
	rounded_rect(cr, x, y, w, h, 5);
	cairo_set_source_rgb(cr, 0.018, 0.02, 0.023);
	cairo_fill(cr);
}

/* The metal, its top edge and a fastener at each end. */
static void draw_panel(struct buffer *buffer) {
	cairo_t *cr = buffer->cr;
	cairo_set_line_width(cr, 1);
	set_greys(cr, 0, DOCK_HEIGHT, 0.135, 0.070);
	cairo_paint(cr);

	/* Grain: nudge each pixel up or down a little, at random but the same
	 * every time (a small hash of its position). */
	cairo_surface_flush(buffer->cairo_surface);
	for (int y = 0; y < buffer->height; y++) {
		uint32_t *row = (uint32_t *)buffer->pixels + (size_t)y * buffer->width;
		for (int x = 0; x < buffer->width; x++) {
			uint32_t n = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
			n = (n ^ (n >> 13)) * 1274126177u;
			/* 0 to 4 on each of red, green and blue. None of them is
			 * near 255 here, so the sum can't overflow. */
			row[x] += (n >> 16) % 5 * 0x00010101u;
		}
	}
	cairo_surface_mark_dirty(buffer->cairo_surface);

	/* A seam where the panel above ends: a dark groove, then a lit edge. */
	cairo_rectangle(cr, 0, 0, buffer->width, 2);
	cairo_set_source_rgb(cr, 0.01, 0.01, 0.012);
	cairo_fill(cr);
	cairo_rectangle(cr, 0, 2, buffer->width, 1);
	cairo_set_source_rgb(cr, 0.30, 0.32, 0.35);
	cairo_fill(cr);
}

static void draw_button(const struct dock *dock, cairo_t *cr, int index,
		bool hover, bool pressed) {
	double width = button_width(dock);
	double x = button_x(dock, index), y = (DOCK_HEIGHT - BUTTON_HEIGHT) / 2 + 1;
	draw_recess(cr, x, y, width, BUTTON_HEIGHT);

	/* The cap. Pressed, it is further in: smaller, lower, and darker. */
	double in = pressed ? 4 : 2.5, down = pressed ? 1 : 0;
	double cx = x + in, cy = y + in + down;
	double cw = width - 2 * in, ch = BUTTON_HEIGHT - 2 * in;
	rounded_rect(cr, cx, cy, cw, ch, 4);
	if (pressed) {
		set_greys(cr, cy, cy + ch, 0.06, 0.10);
	} else {
		set_greys(cr, cy, cy + ch, hover ? 0.25 : 0.20, hover ? 0.13 : 0.10);
	}
	cairo_fill(cr);
	if (!pressed) {
		/* Light along the top edge. */
		cairo_set_source_rgba(cr, 0.8, 0.88, 1.0, 0.28);
		cairo_rectangle(cr, cx + 4, cy + 0.5, cw - 8, 1);
		cairo_fill(cr);
	}

	/* The legend, on a dark window in the cap, lit from behind. It is
	 * brighter under the pointer, and turns inside out when pressed. */
	rounded_rect(cr, cx + 4, cy + 5, cw - 8, ch - 10, 2);
	if (pressed) {
		cairo_set_source_rgb(cr, HUD_GREEN);
	} else if (hover) {
		cairo_set_source_rgb(cr, 0.02, 0.22, 0.09);
	} else {
		cairo_set_source_rgb(cr, HUD_BLACK);
	}
	cairo_fill_preserve(cr);
	/* The launcher's button, and the one under the pointer, are outlined. */
	if (hover || index == 0) {
		cairo_set_source_rgba(cr, HUD_GREEN, hover ? 0.9 : 0.45);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
	cairo_new_path(cr);

	/* The lamp: a strip along the bottom of the cap. */
	enum lamp lamp = button_lamp(dock, index);
	if (lamp != LAMP_OFF) {
		double length = lamp == LAMP_FOCUSED ? cw - 16 : 22;
		if (lamp == LAMP_MINIMIZED) {
			cairo_set_source_rgb(cr, HUD_AMBER);
		} else {
			cairo_set_source_rgba(cr, HUD_GREEN, lamp == LAMP_FOCUSED ? 1 : 0.7);
		}
		cairo_rectangle(cr, cx + (cw - length) / 2, cy + ch - 3.5, length, 2);
		cairo_fill(cr);
	}

	/* As much of the name as there is room for. */
	char label[16];
	int most = 14;
	cairo_set_font_size(cr, FONT_SIZE(11.5));
	do {
		shorten_name(button_label(index), most, label, sizeof(label));
	} while (text_width(cr, label) > cw - 10 && --most > 2);
	if (pressed) {
		cairo_set_source_rgb(cr, HUD_BLACK);
	} else {
		cairo_set_source_rgb(cr, HUD_GREEN);
	}
	draw_text(cr, label, cx + (cw - text_width(cr, label)) / 2, cy + ch / 2);
}

/* The clock: a small screen let into the panel. The VM's clock runs on
 * UTC, which aviation writes with a Z ("Zulu time"). */

static void draw_clock(cairo_t *cr, int width) {
	double x = width - CLOCK_WIDTH - 22, y = (DOCK_HEIGHT - BUTTON_HEIGHT) / 2 + 1;
	draw_recess(cr, x - 3, y - 1, CLOCK_WIDTH + 6, BUTTON_HEIGHT + 2);
	rounded_rect(cr, x, y + 2, CLOCK_WIDTH, BUTTON_HEIGHT - 4, 3);
	cairo_set_source_rgb(cr, HUD_BLACK);
	cairo_fill(cr);

	char text[16];
	time_t now = time(NULL);
	strftime(text, sizeof(text), "%H:%MZ", gmtime(&now));
	cairo_set_font_size(cr, FONT_SIZE(17));
	double tx = x + (CLOCK_WIDTH - text_width(cr, text)) / 2;
	cairo_set_source_rgb(cr, HUD_GREEN);
	draw_text(cr, text, tx, DOCK_HEIGHT / 2.0 + 1);

	/* The glass over it reflects the sky, in its upper half. */
	rounded_rect(cr, x, y + 2, CLOCK_WIDTH, (BUTTON_HEIGHT - 4) / 2.0, 3);
	cairo_set_source_rgba(cr, 0.75, 0.88, 1.0, 0.07);
	cairo_fill(cr);

	/* A fastener beside it. */
	cairo_new_sub_path(cr);
	cairo_arc(cr, width - 9, DOCK_HEIGHT / 2.0 + 1, 3.4, 0, 6.2832);
	set_greys(cr, DOCK_HEIGHT / 2.0 - 3, DOCK_HEIGHT / 2.0 + 5, 0.42, 0.12);
	cairo_fill(cr);
	cairo_move_to(cr, width - 11, DOCK_HEIGHT / 2.0 + 2.5);
	cairo_line_to(cr, width - 7, DOCK_HEIGHT / 2.0 - 0.5);
	cairo_set_source_rgb(cr, 0.02, 0.02, 0.025);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);
}

static void draw(struct dock *dock) {
	if (dock->width == 0) {
		return; /* not configured yet: we don't know our size */
	}
	/* (Re)create the buffer if this is the first draw or the size changed. */
	if (dock->buffer == NULL || dock->buffer->width != dock->width ||
			dock->buffer->height != dock->height) {
		buffer_destroy(dock->buffer);
		dock->buffer = buffer_create(dock->shm, dock->width, dock->height);
		if (dock->buffer == NULL) {
			fprintf(stderr, "dock: could not create a buffer\n");
			dock->running = false;
			return;
		}
	}
	cairo_t *cr = dock->buffer->cr;

	draw_panel(dock->buffer);
	cairo_select_font_face(cr, UI_FONT, CAIRO_FONT_SLANT_NORMAL,
		CAIRO_FONT_WEIGHT_NORMAL);
	for (int i = 0; i < BUTTON_COUNT; i++) {
		draw_button(dock, cr, i, i == dock->hover, i == dock->pressed);
	}
	draw_clock(cr, dock->width);

	/* Make sure cairo has written everything to the shared memory. */
	cairo_surface_flush(dock->buffer->cairo_surface);

	/* attach: "this buffer is the surface's new content".
	 * damage: "this part of it changed" (all of it).
	 * commit: "apply everything I just said, atomically". */
	wl_surface_attach(dock->surface, dock->buffer->wl_buffer, 0, 0);
	wl_surface_damage_buffer(dock->surface, 0, 0, dock->width, dock->height);
	wl_surface_commit(dock->surface);
}

/* ---- layer surface events ---- */

static void layer_surface_configure(void *data,
		struct zwlr_layer_surface_v1 *layer_surface,
		uint32_t serial, uint32_t width, uint32_t height) {
	/* The compositor has decided our size. We must acknowledge with the
	 * same serial before attaching a buffer, so it knows which configure
	 * the buffer answers. */
	struct dock *dock = data;
	dock->width = width;
	dock->height = height;
	zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
	draw(dock);
}

static void layer_surface_closed(void *data,
		struct zwlr_layer_surface_v1 *layer_surface) {
	/* The compositor took the surface away (e.g. the screen went away). */
	struct dock *dock = data;
	dock->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

/* ---- pointer events ---- */

static void pointer_moved(struct dock *dock, double x, double y) {
	dock->pointer_x = x;
	dock->pointer_y = y;
	int hover = button_at(dock, x, y);
	if (hover != dock->hover) {
		dock->hover = hover;
		draw(dock); /* repaint so the highlight follows the pointer */
	}
}

static void pointer_enter(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface,
		wl_fixed_t x, wl_fixed_t y) {
	/* Coordinates arrive as fixed-point numbers; convert to doubles. */
	pointer_moved(data, wl_fixed_to_double(x), wl_fixed_to_double(y));
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface) {
	/* Forget a held button too: if what it opened took the pointer, we may
	 * never hear that it was let go. */
	struct dock *dock = data;
	dock->pressed = -1;
	dock->hover = -1;
	dock->pointer_x = dock->pointer_y = -1;
	draw(dock);
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
		uint32_t time, wl_fixed_t x, wl_fixed_t y) {
	pointer_moved(data, wl_fixed_to_double(x), wl_fixed_to_double(y));
}

static void pointer_button(void *data, struct wl_pointer *pointer,
		uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	struct dock *dock = data;
	if (button != BTN_LEFT && button != BTN_MIDDLE) {
		return;
	}
	/* Act on press of the mouse button over a button, which stays down
	 * until the mouse button is let go. */
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	dock->pressed = down ? dock->hover : -1;
	draw(dock);
	if (dock->pressed >= 0) {
		button_clicked(dock, dock->pressed, button == BTN_MIDDLE);
	}
}

static void pointer_axis(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
	/* Scroll wheel: nothing to scroll. */
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
};

/* ---- the windows ----
 *
 * The manager announces each window with a "handle". Its details follow as
 * separate events, then "done": only then do we look at them all together,
 * so nothing is drawn from half a description. */

static void windows_changed(struct dock *dock) {
	update_extra(dock);
	/* The buttons may have moved under a pointer that did not. */
	dock->hover = button_at(dock, dock->pointer_x, dock->pointer_y);
	draw(dock);
}

static void window_title(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title) {
}

static void window_app_id(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id) {
	struct window *window = data;
	snprintf(window->app_id, sizeof(window->app_id), "%s", app_id);
}

static void window_output(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle,
		struct wl_output *output) {
}

static void window_state(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle,
		struct wl_array *states) {
	/* A list of what is true of the window now; what is missing is not. */
	struct window *window = data;
	bool was_focused = window->focused;
	window->minimized = window->focused = false;
	uint32_t *state;
	wl_array_for_each(state, states) {
		if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) {
			window->minimized = true;
		} else if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) {
			window->focused = true;
		}
	}
	if (window->focused && !was_focused) {
		window->focused_order = ++window->dock->focus_count;
	}
}

static void window_done(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct window *window = data;
	windows_changed(window->dock);
}

static void window_closed(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct window *window = data;
	struct dock *dock = window->dock;
	wl_list_remove(&window->link);
	zwlr_foreign_toplevel_handle_v1_destroy(handle);
	free(window);
	windows_changed(dock);
}

static const struct zwlr_foreign_toplevel_handle_v1_listener window_listener = {
	.title = window_title,
	.app_id = window_app_id,
	.output_enter = window_output,
	.output_leave = window_output,
	.state = window_state,
	.done = window_done,
	.closed = window_closed,
};

static void manager_toplevel(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *manager,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct dock *dock = data;
	struct window *window = calloc(1, sizeof(*window));
	window->dock = dock;
	window->handle = handle;
	wl_list_insert(dock->windows.prev, &window->link); /* at the end */
	zwlr_foreign_toplevel_handle_v1_add_listener(handle, &window_listener,
		window);
}

static void manager_finished(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *manager) {
}

static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
	.toplevel = manager_toplevel,
	.finished = manager_finished,
};

/* ---- seat events ---- */

static void seat_capabilities(void *data, struct wl_seat *seat,
		uint32_t capabilities) {
	/* The seat tells us which kinds of input device exist. Ask for the
	 * pointer object once there is a pointer. */
	struct dock *dock = data;
	if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && dock->pointer == NULL) {
		dock->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(dock->pointer, &pointer_listener, dock);
	}
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
};

/* ---- registry events ---- */

static void registry_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	/* Called once per global the compositor offers. "Binding" one creates
	 * our own object for it. The number is the protocol version we speak. */
	struct dock *dock = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		dock->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		dock->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		dock->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		dock->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
		wl_seat_add_listener(dock->seat, &seat_listener, dock);
	} else if (strcmp(interface,
			zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		dock->toplevel_manager = wl_registry_bind(registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface, 1);
		zwlr_foreign_toplevel_manager_v1_add_listener(dock->toplevel_manager,
			&manager_listener, dock);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	/* A global went away. Nothing we use is ever removed. */
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

int main(void) {
	struct dock dock = { .hover = -1, .pressed = -1, .running = true,
		.pointer_x = -1, .pointer_y = -1 };
	wl_list_init(&dock.windows);
	apps_load_pinned(&pinned);

	/* NULL: connect to the compositor named by $WAYLAND_DISPLAY. */
	dock.display = wl_display_connect(NULL);
	if (dock.display == NULL) {
		fprintf(stderr, "dock: cannot connect to a Wayland compositor\n");
		return 1;
	}

	/* Ask for the list of globals. The answers arrive as events, and a
	 * roundtrip blocks until the compositor has processed everything we
	 * sent so far, so after it registry_global has run for every global. */
	struct wl_registry *registry = wl_display_get_registry(dock.display);
	wl_registry_add_listener(registry, &registry_listener, &dock);
	wl_display_roundtrip(dock.display);

	if (dock.compositor == NULL || dock.shm == NULL) {
		fprintf(stderr, "dock: compositor is missing a core global\n");
		return 1;
	}
	if (dock.layer_shell == NULL) {
		fprintf(stderr, "dock: compositor does not support layer-shell\n");
		return 1;
	}

	/* A surface is just a rectangle of pixels with no meaning yet. Giving
	 * it a role (here: layer surface) says how it should be shown. */
	dock.surface = wl_compositor_create_surface(dock.compositor);
	dock.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		dock.layer_shell, dock.surface,
		NULL,                           /* output: let the compositor pick */
		ZWLR_LAYER_SHELL_V1_LAYER_TOP,  /* above normal windows */
		"dock");                        /* namespace: a label for our role */
	zwlr_layer_surface_v1_add_listener(dock.layer_surface,
		&layer_surface_listener, &dock);

	/* Stick to the bottom edge and stretch between left and right. Width 0
	 * means "whatever the anchors give me". */
	zwlr_layer_surface_v1_set_anchor(dock.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(dock.layer_surface, 0, DOCK_HEIGHT);
	/* Reserve our height: maximized windows stop above the dock. */
	zwlr_layer_surface_v1_set_exclusive_zone(dock.layer_surface, DOCK_HEIGHT);

	/* First commit, deliberately without a buffer. The compositor answers
	 * with configure, and layer_surface_configure() draws the first frame. */
	wl_surface_commit(dock.surface);

	while (dock.running) {
		/* Sleep until the next minute starts, or until an event arrives. */
		time_t now = time(NULL);
		int ms_to_next_minute = (60 - (int)(now % 60)) * 1000;
		if (dispatch_with_timeout(dock.display, ms_to_next_minute) < 0) {
			break; /* the compositor went away */
		}
		/* Redraw if the minute rolled over, so the clock stays right. */
		if (time(NULL) / 60 != now / 60) {
			draw(&dock);
		}
	}

	buffer_destroy(dock.buffer);
	wl_display_disconnect(dock.display);
	return 0;
}
