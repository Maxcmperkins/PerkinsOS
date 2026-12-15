#include <assert.h>
#include <cairo.h> /* PerkinsOS: the text in title bars */
#include <drm_fourcc.h> /* PerkinsOS: names of pixel formats */
#include <getopt.h>
#include <linux/input-event-codes.h> /* PerkinsOS: BTN_LEFT, BTN_RIGHT */
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/drm.h>
#include <wlr/backend/session.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <xf86drmMode.h> /* PerkinsOS: reading a screen's modes */
#include <xkbcommon/xkbcommon.h>

/*
 * PerkinsOS compositor. Forked from TinyWL (wlroots 0.19.2); everything
 * marked "PerkinsOS:" is a change from the stock file.
 */

/* PerkinsOS: look and feel. Colours are RGBA, each channel 0.0 to 1.0. */
#define BORDER_WIDTH 2
/* HUD theme: the same greens as shell/common/theme.h. wallpaper_color is
 * only what shows before perkinsos-wallpaper has drawn its first frame. */
static const float wallpaper_color[4] = {0.005f, 0.025f, 0.012f, 1.0f};
static const float border_focused[4] = {0.20f, 1.00f, 0.40f, 1.0f};
static const float border_unfocused[4] = {0.06f, 0.30f, 0.13f, 1.0f};
/* PerkinsOS: server-side title bars (toplevel_update_titlebar()). The
 * close button's X is CLOSE_X_STEPS squares of CLOSE_PIXEL on each
 * diagonal: blocky, like the VT323 font the shell uses. The X takes the
 * border's colour, so it is bright on the focused window only. */
#define TITLE_HEIGHT 24
#define CLOSE_SIZE 16
#define CLOSE_PIXEL 2
#define CLOSE_X_STEPS 5
/* The window's name on its title bar: the shell's font, and the gap kept
 * clear at each end of the text. */
#define TITLE_FONT "VT323"
#define TITLE_FONT_SIZE 18
#define TITLE_PADDING 8
static const float title_focused[4] = {0.03f, 0.16f, 0.07f, 1.0f};
static const float title_unfocused[4] = {0.02f, 0.07f, 0.04f, 1.0f};
static const float fullscreen_backdrop[4] = {0.0f, 0.0f, 0.0f, 1.0f};
static const float close_background[4] = {0.05f, 0.24f, 0.11f, 1.0f};
/* What covers everything while the screen is locked, until the lock
 * program has drawn its own picture, and if it crashes. */
static const float lock_background[4] = {0.0f, 0.0f, 0.0f, 1.0f};

/* For brevity's sake, struct members are annotated where they are used. */
enum tinywl_cursor_mode {
	TINYWL_CURSOR_PASSTHROUGH,
	TINYWL_CURSOR_MOVE,
	TINYWL_CURSOR_RESIZE,
};

/* PerkinsOS: the parts of one of our title bars (see titlebar_at()). */
enum titlebar_part {
	TITLEBAR_NONE,
	TITLEBAR_BAR,
	TITLEBAR_MINIMIZE,
	TITLEBAR_CLOSE,
};

struct tinywl_server {
	struct wl_display *wl_display;
	struct wlr_backend *backend;
	/* PerkinsOS: the login session wlroots opened the hardware through
	 * (NULL when nested in another desktop), and the graphics cards in
	 * it we watch for screens changing size (tinywl_gpu). */
	struct wlr_session *session;
	struct wl_list gpus;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;

	/* PerkinsOS: the scene is split into trees, created back to front. A
	 * scene tree draws its children in order, so anything in wallpaper_tree
	 * is always behind anything in window_tree.
	 *
	 * layer_trees holds the four layers of the layer-shell protocol,
	 * indexed by the protocol's own numbers: background (0), bottom (1),
	 * top (2), overlay (3). Front to back the whole stack is:
	 *   overlay, fullscreen, top, windows, bottom, background, wallpaper */
	struct wlr_scene_tree *wallpaper_tree;
	struct wlr_scene_tree *window_tree;
	/* Holds the focused window while it is fullscreen, and nothing else.
	 * It sits between the top layer (so it covers the dock) and the
	 * overlay (so the launcher still opens over it). */
	struct wlr_scene_tree *fullscreen_tree;
	struct wlr_scene_tree *layer_trees[4];

	/* PerkinsOS: layer-shell, the protocol docks and launchers use. */
	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;
	/* The layer surface that currently holds the keyboard, if any. */
	struct tinywl_layer_surface *focused_layer;

	/* PerkinsOS: xdg-decoration, the protocol a window and the compositor
	 * use to agree on who draws its title bar. */
	struct wlr_xdg_decoration_manager_v1 *decoration_manager;
	struct wl_listener new_decoration;
	/* The window whose close or minimise button the left button went
	 * down on (NULL if none), and which of the two. The button acts only
	 * if the mouse button also comes up on it, so you can change your
	 * mind by sliding off before letting go. */
	struct tinywl_toplevel *button_pressed;
	enum titlebar_part pressed_part;

	/* PerkinsOS: the list of open windows, offered to clients (the dock)
	 * through wlr-foreign-toplevel-management. See toplevel_announce(). */
	struct wlr_foreign_toplevel_manager_v1 *toplevel_manager;

	/* PerkinsOS: screen locking (ext-session-lock). `locked` stays true
	 * until the right password is given, even if the lock program dies;
	 * `lock` is that program's lock object, NULL if it died. lock_tree is
	 * in front of everything else and is only shown while locked. */
	struct wlr_session_lock_manager_v1 *lock_manager;
	struct wl_listener new_lock;
	bool locked;
	struct wlr_session_lock_v1 *lock;
	struct wlr_scene_tree *lock_tree;
	struct wl_listener lock_new_surface;
	struct wl_listener lock_unlock;
	struct wl_listener lock_destroy;

	/* PerkinsOS: telling clients how long nobody has touched anything
	 * (ext-idle-notify), and letting a video player say "someone is
	 * watching" (idle-inhibit): how many are saying so now. */
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wlr_idle_inhibit_manager_v1 *inhibit_manager;
	struct wl_listener new_inhibitor;
	int inhibitors;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_list toplevels;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener request_set_selection;
	struct wl_list keyboards;
	enum tinywl_cursor_mode cursor_mode;
	struct tinywl_toplevel *grabbed_toplevel;
	double grab_x, grab_y;
	struct wlr_box grab_geobox;
	uint32_t resize_edges;
	/* PerkinsOS: the mouse button that started a move or resize of ours
	 * (Alt+drag, or dragging our title bar), or 0. Its press was not
	 * passed on to the window, so its release must not be either. */
	uint32_t grab_button;

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct wl_listener new_output;
};

/* PerkinsOS: a graphics card, watched for "hotplug" events: a screen
 * plugged in or out, or one whose modes changed. */
struct tinywl_gpu {
	struct wl_list link; /* tinywl_server.gpus */
	struct tinywl_server *server;
	struct wl_listener change;
	struct wl_listener remove;
};

struct tinywl_output {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_output *wlr_output;
	/* PerkinsOS: every commit to this screen, to catch a new size. */
	struct wl_listener commit;
	/* PerkinsOS: a filled rectangle the size of this screen. */
	struct wlr_scene_rect *wallpaper;
	/* PerkinsOS: the layer surfaces shown on this screen, and the part of
	 * the screen left over for windows once docks and panels have claimed
	 * their edges. */
	struct wl_list layer_surfaces; /* tinywl_layer_surface.link */
	struct wlr_box usable_area;
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

struct tinywl_toplevel {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_xdg_toplevel *xdg_toplevel;
	struct wlr_scene_tree *scene_tree;
	/* PerkinsOS: four thin rectangles around the window: top, bottom,
	 * left, right. They are children of scene_tree, so they move with it. */
	struct wlr_scene_rect *border[4];
	/* PerkinsOS: the title bar, drawn by us for windows whose client
	 * speaks xdg-decoration (decoration is then set). Its nodes are
	 * children of scene_tree, sitting just above the window: titlebar
	 * holds the bar's background and the close button, and the close
	 * button holds its own background and the squares of its X. */
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wlr_scene_tree *titlebar;
	struct wlr_scene_rect *titlebar_background;
	/* The window's name: a picture drawn by toplevel_update_title(), and
	 * what it was drawn for, so it is only redrawn when that changes. */
	struct wlr_scene_buffer *title;
	int title_width;
	bool title_changed;
	bool focused_look;
	struct wl_listener set_title;
	struct wlr_scene_tree *close_button;
	struct wlr_scene_rect *close_x[2 * CLOSE_X_STEPS];
	struct wlr_scene_tree *minimize_button;
	struct wlr_scene_rect *minimize_line;
	struct wl_listener decoration_request_mode;
	struct wl_listener decoration_destroy;
	/* PerkinsOS: maximized and fullscreen can both be set: a maximized
	 * window that goes fullscreen is maximized again afterwards. restore
	 * is where the window goes once neither is. */
	bool maximized, fullscreen;
	/* Black behind a fullscreen window, the size of the screen, in case
	 * the app draws itself smaller than that. */
	struct wlr_scene_rect *backdrop;
	struct wlr_box restore;
	/* PerkinsOS: hidden by minimise. The window stays in the toplevels
	 * list (at the back) and its app keeps running; focusing it again,
	 * with Alt+Tab, shows it. */
	bool minimized;
	/* PerkinsOS: this window's entry in the list the dock sees, NULL while
	 * it is not mapped, and what the dock can ask of it. */
	struct wlr_foreign_toplevel_handle_v1 *handle;
	struct wl_listener handle_activate;
	struct wl_listener handle_minimize;
	struct wl_listener handle_close;
	struct wl_listener set_app_id;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_minimize;
	struct wl_listener request_fullscreen;
};

/* PerkinsOS: our state for one layer surface (a dock, a launcher...). */
struct tinywl_layer_surface {
	struct wl_list link; /* tinywl_output.layer_surfaces */
	struct tinywl_server *server;
	struct tinywl_output *output;
	struct wlr_layer_surface_v1 *layer_surface;
	/* wlroots helper that owns the scene node and does the anchor maths */
	struct wlr_scene_layer_surface_v1 *scene;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct tinywl_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct tinywl_keyboard {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_keyboard *wlr_keyboard;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

/* PerkinsOS: one screen's part of the lock program's picture. */
struct tinywl_lock_surface {
	struct tinywl_server *server;
	struct wl_listener map;
	struct wl_listener destroy;
};

/* PerkinsOS: a window that wants the screen kept on. */
struct tinywl_inhibitor {
	struct tinywl_server *server;
	struct wl_listener destroy;
};

/* PerkinsOS: run a shell command as a separate program. */
static void spawn(const char *command) {
	/* fork() duplicates this process. It returns 0 in the copy (the child)
	 * and the child's PID in the original. Only the child goes on to exec,
	 * which replaces it with /bin/sh running the command. The compositor
	 * itself carries straight on. */
	if (fork() == 0) {
		/* Detach from the compositor's session so the program isn't tied
		 * to it for signals. */
		setsid();
		execl("/bin/sh", "/bin/sh", "-c", command, (void *)NULL);
		/* Only reached if exec failed. Never fall back into compositor
		 * code in the child. */
		_exit(1);
	}
}

/* PerkinsOS: a block of pixels that cairo draws into and wlroots shows.
 * wlroots only knows its own wlr_buffer type; making one of our own means
 * putting a wlr_buffer inside our struct and giving it a table of
 * functions (title_buffer_impl) that wlroots calls to get at the pixels. */
struct title_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surface;
};

/* Nobody needs the buffer any more: neither us (wlr_buffer_drop()) nor the
 * scene (which locks it while it is on show). */
static void title_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct title_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	wlr_buffer_finish(wlr_buffer);
	cairo_surface_destroy(buffer->surface);
	free(buffer);
}

/* The renderer wants to read the pixels. cairo's ARGB32 and DRM's ARGB8888
 * are the same layout, and both expect colours premultiplied by alpha. */
static bool title_buffer_begin_access(struct wlr_buffer *wlr_buffer,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct title_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) {
		return false;
	}
	*data = cairo_image_surface_get_data(buffer->surface);
	*format = DRM_FORMAT_ARGB8888;
	*stride = cairo_image_surface_get_stride(buffer->surface);
	return true;
}

static void title_buffer_end_access(struct wlr_buffer *wlr_buffer) {
	/* Nothing to undo: the pixels are ordinary memory. */
}

static const struct wlr_buffer_impl title_buffer_impl = {
	.destroy = title_buffer_destroy,
	.begin_data_ptr_access = title_buffer_begin_access,
	.end_data_ptr_access = title_buffer_end_access,
};

/* PerkinsOS: clicks go through the name to the bar behind it, so the bar
 * can be dragged by its text (see titlebar_at()). */
static bool title_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	return false;
}

/* PerkinsOS: shorten text, in place, until it fits in width pixels,
 * ending it with "...". There must be room for 4 more bytes after it. */
static void shorten_to_fit(cairo_t *cr, char *text, double width) {
	cairo_text_extents_t extents;
	cairo_text_extents(cr, text, &extents);
	size_t length = strlen(text);
	while (extents.x_advance > width && length > 0) {
		/* Drop one character. In UTF-8 that can be several bytes: all
		 * but the first of them look like 10xxxxxx. */
		do {
			length--;
		} while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80);
		strcpy(text + length, "...");
		cairo_text_extents(cr, text, &extents);
	}
}

/* PerkinsOS: draw the window's name, if it or the room for it changed.
 * Text needs a font library, which wlroots does not have, so cairo draws
 * it into a picture and the scene shows that. */
static void toplevel_update_title(struct tinywl_toplevel *toplevel) {
	if (!toplevel->title_changed) {
		return;
	}
	toplevel->title_changed = false;
	const char *title = toplevel->xdg_toplevel->title;
	int width = toplevel->title_width;
	if (title == NULL || title[0] == '\0' || width <= 0) {
		wlr_scene_buffer_set_buffer(toplevel->title, NULL);
		return;
	}

	struct title_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		return;
	}
	/* A new image surface starts fully transparent: the bar shows through. */
	buffer->surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		width, TITLE_HEIGHT);
	if (cairo_surface_status(buffer->surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(buffer->surface);
		free(buffer);
		return;
	}
	wlr_buffer_init(&buffer->base, &title_buffer_impl, width, TITLE_HEIGHT);

	cairo_t *cr = cairo_create(buffer->surface);
	cairo_select_font_face(cr, TITLE_FONT, CAIRO_FONT_SLANT_NORMAL,
		CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, TITLE_FONT_SIZE);
	const float *color = toplevel->focused_look ?
		border_focused : border_unfocused;
	cairo_set_source_rgb(cr, color[0], color[1], color[2]);

	/* A name can be any length; no screen shows more than this much. */
	char text[512];
	snprintf(text, sizeof(text) - 4, "%s", title);
	/* If that cut a character in half, cairo would refuse the whole text. */
	size_t length = strlen(text);
	while (length > 0 && ((unsigned char)title[length] & 0xC0) == 0x80) {
		length--;
	}
	text[length] = '\0';
	shorten_to_fit(cr, text, width);
	cairo_font_extents_t font;
	cairo_font_extents(cr, &font);
	cairo_move_to(cr, 0, (int)(TITLE_HEIGHT / 2.0 +
		(font.ascent - font.descent) / 2));
	cairo_show_text(cr, text);
	cairo_destroy(cr);
	cairo_surface_flush(buffer->surface);

	wlr_scene_buffer_set_buffer(toplevel->title, &buffer->base);
	/* The scene holds its own lock on the buffer; we are done with it. */
	wlr_buffer_drop(&buffer->base);
}

/* PerkinsOS: colour a window's border and title bar for focused or not. */
static void toplevel_set_focused_look(struct tinywl_toplevel *toplevel,
		bool focused) {
	const float *border = focused ? border_focused : border_unfocused;
	for (int i = 0; i < 4; i++) {
		wlr_scene_rect_set_color(toplevel->border[i], border);
	}
	wlr_scene_rect_set_color(toplevel->titlebar_background,
		focused ? title_focused : title_unfocused);
	for (int i = 0; i < 2 * CLOSE_X_STEPS; i++) {
		wlr_scene_rect_set_color(toplevel->close_x[i], border);
	}
	wlr_scene_rect_set_color(toplevel->minimize_line, border);
	if (toplevel->handle != NULL) {
		wlr_foreign_toplevel_handle_v1_set_activated(toplevel->handle, focused);
	}
	if (toplevel->focused_look != focused) {
		toplevel->focused_look = focused;
		toplevel->title_changed = true;
		toplevel_update_title(toplevel);
	}
}

/* PerkinsOS: does this window get our title bar? Only if its client
 * speaks xdg-decoration: we always tell those to leave the title bar to
 * us (toplevel_use_server_side()). Others, like GTK apps, draw their own,
 * and a second bar from us would sit on top of theirs. */
static bool toplevel_has_titlebar(struct tinywl_toplevel *toplevel) {
	return toplevel->decoration != NULL && !toplevel->fullscreen;
}

static int toplevel_titlebar_height(struct tinywl_toplevel *toplevel) {
	return toplevel_has_titlebar(toplevel) ? TITLE_HEIGHT : 0;
}

/* PerkinsOS: fit the title bar to the window's width, close button at
 * the right-hand end and minimise just left of it. Called from
 * toplevel_update_borders(). */
static void toplevel_update_titlebar(struct tinywl_toplevel *toplevel) {
	bool show = toplevel_has_titlebar(toplevel);
	wlr_scene_node_set_enabled(&toplevel->titlebar->node, show);
	if (!show) {
		return;
	}
	struct wlr_box *geo = &toplevel->xdg_toplevel->base->geometry;
	wlr_scene_node_set_position(&toplevel->titlebar->node, 0, -TITLE_HEIGHT);
	wlr_scene_rect_set_size(toplevel->titlebar_background,
		geo->width, TITLE_HEIGHT);
	const int margin = (TITLE_HEIGHT - CLOSE_SIZE) / 2;
	wlr_scene_node_set_position(&toplevel->close_button->node,
		geo->width - margin - CLOSE_SIZE, margin);
	wlr_scene_node_set_position(&toplevel->minimize_button->node,
		geo->width - 2 * (margin + CLOSE_SIZE), margin);
	/* The name gets the room left of the buttons. */
	wlr_scene_node_set_position(&toplevel->title->node, TITLE_PADDING, 0);
	int title_width = geo->width - 2 * (margin + CLOSE_SIZE) -
		2 * TITLE_PADDING;
	if (title_width != toplevel->title_width) {
		toplevel->title_width = title_width;
		toplevel->title_changed = true;
	}
	toplevel_update_title(toplevel);
}

/* PerkinsOS: resize and reposition the border to hug the window. */
static void toplevel_update_borders(struct tinywl_toplevel *toplevel) {
	/* "Geometry" is the visible part of the window. We only need its size:
	 * wlr_scene_xdg_surface_create() already shifts the surface so that the
	 * geometry's top-left corner sits at 0,0 of scene_tree. Positions below
	 * are therefore relative to the window's visible corner. */
	struct wlr_box *geo = &toplevel->xdg_toplevel->base->geometry;
	if (geo->width <= 0 || geo->height <= 0) {
		return; /* no size yet: the client hasn't drawn anything */
	}
	/* Fullscreen, the window is all there is: no border, no bar. */
	for (int i = 0; i < 4; i++) {
		wlr_scene_node_set_enabled(&toplevel->border[i]->node,
			!toplevel->fullscreen);
	}
	const int bw = BORDER_WIDTH;
	/* With a title bar, the border goes round the bar too: the top edge
	 * moves up by the bar's height and the sides grow by it. */
	const int th = toplevel_titlebar_height(toplevel);
	/* top and bottom span the full width including the corners */
	wlr_scene_rect_set_size(toplevel->border[0], geo->width + 2 * bw, bw);
	wlr_scene_node_set_position(&toplevel->border[0]->node, -bw, -th - bw);
	wlr_scene_rect_set_size(toplevel->border[1], geo->width + 2 * bw, bw);
	wlr_scene_node_set_position(&toplevel->border[1]->node, -bw, geo->height);
	/* left and right fill the gap between them */
	wlr_scene_rect_set_size(toplevel->border[2], bw, th + geo->height);
	wlr_scene_node_set_position(&toplevel->border[2]->node, -bw, -th);
	wlr_scene_rect_set_size(toplevel->border[3], bw, th + geo->height);
	wlr_scene_node_set_position(&toplevel->border[3]->node, geo->width, -th);
	toplevel_update_titlebar(toplevel);
}

/* PerkinsOS: put a window in the part of the scene it belongs in. Only the
 * focused window covers the dock; a fullscreen one you Alt+Tab away from
 * goes back among the other windows, or it would hide the one you chose. */
static void toplevel_update_tree(struct tinywl_toplevel *toplevel,
		bool focused) {
	struct wlr_scene_tree *tree = toplevel->fullscreen && focused ?
		toplevel->server->fullscreen_tree : toplevel->server->window_tree;
	if (toplevel->scene_tree->node.parent != tree) {
		/* This also puts it on top of everything else in there. */
		wlr_scene_node_reparent(&toplevel->scene_tree->node, tree);
	}
}

static void focus_toplevel(struct tinywl_toplevel *toplevel) {
	/* Note: this function only deals with keyboard focus. */
	if (toplevel == NULL) {
		return;
	}
	struct tinywl_server *server = toplevel->server;
	/* PerkinsOS: a minimised window comes back when it is focused. This
	 * goes before the "already focused" check below, so that however we
	 * got here, a window that ends up focused is always on screen. */
	if (toplevel->minimized) {
		toplevel->minimized = false;
		wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
		wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->handle, false);
	}
	/* PerkinsOS: before the raise below, so this window ends up above a
	 * fullscreen one coming back to window_tree. */
	struct tinywl_toplevel *each;
	wl_list_for_each(each, &server->toplevels, link) {
		toplevel_update_tree(each, each == toplevel);
	}
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *prev_surface = seat->keyboard_state.focused_surface;
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	if (prev_surface == surface) {
		/* Don't re-focus an already focused surface. */
		return;
	}
	if (prev_surface) {
		/*
		 * Deactivate the previously focused surface. This lets the client know
		 * it no longer has focus and the client will repaint accordingly, e.g.
		 * stop displaying a caret.
		 */
		struct wlr_xdg_toplevel *prev_toplevel =
			wlr_xdg_toplevel_try_from_wlr_surface(prev_surface);
		if (prev_toplevel != NULL) {
			wlr_xdg_toplevel_set_activated(prev_toplevel, false);
		}
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	/* Move the toplevel to the front */
	wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
	wl_list_remove(&toplevel->link);
	wl_list_insert(&server->toplevels, &toplevel->link);
	/* Activate the new surface */
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
	/* PerkinsOS: highlight the focused window's border and title bar,
	 * dim the rest. */
	struct tinywl_toplevel *other;
	wl_list_for_each(other, &server->toplevels, link) {
		toplevel_set_focused_look(other, other == toplevel);
	}
	/*
	 * Tell the seat to have the keyboard enter this surface. wlroots will keep
	 * track of this and automatically send key events to the appropriate
	 * clients without additional work on your part.
	 */
	/* PerkinsOS: while a layer surface (the launcher) holds the keyboard,
	 * the window is still raised and marked active but typing keeps going
	 * to the layer surface. Focus comes back in layer_surface_unmap(). */
	/* The same while the screen is locked: typing a password must never
	 * end up in a window. Focus comes back in lock_unlock(). */
	if (keyboard != NULL && server->focused_layer == NULL &&
			!server->locked) {
		wlr_seat_keyboard_notify_enter(seat, surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
}

static void keyboard_handle_modifiers(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a modifier key, such as shift or alt, is
	 * pressed. We simply communicate this to the client. */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	/*
	 * A seat can only have one keyboard, but this is a limitation of the
	 * Wayland protocol - not wlroots. We assign all connected keyboards to the
	 * same seat. You can swap out the underlying wlr_keyboard like this and
	 * wlr_seat handles this transparently.
	 */
	wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
	/* Send modifiers to the client. */
	wlr_seat_keyboard_notify_modifiers(keyboard->server->seat,
		&keyboard->wlr_keyboard->modifiers);
}

static bool handle_keybinding(struct tinywl_server *server,
		uint32_t modifiers, xkb_keysym_t sym) {
	/*
	 * Here we handle compositor keybindings. This is when the compositor is
	 * processing keys, rather than passing them on to the client for its own
	 * processing.
	 *
	 * This function assumes Alt is held down.
	 */
	switch (sym) {
	case XKB_KEY_Escape:
		/* PerkinsOS: quitting takes every open app with it, so it needs
		 * Shift as well. Plain Alt+Escape goes to the window. */
		if (!(modifiers & WLR_MODIFIER_SHIFT)) {
			return false;
		}
		wl_display_terminate(server->wl_display);
		break;
	case XKB_KEY_F1:
	case XKB_KEY_Tab: /* PerkinsOS: Alt+Tab, the usual key for this. */
		/* Cycle to the next toplevel */
		if (wl_list_empty(&server->toplevels)) {
			break;
		}
		/* PerkinsOS: the back of the list is where minimised windows
		 * go, so Alt+Tab is also how you get them back. A lone window
		 * is cycled to only if it is minimised; otherwise it already
		 * has focus. */
		struct tinywl_toplevel *next_toplevel =
			wl_container_of(server->toplevels.prev, next_toplevel, link);
		if (server->toplevels.prev == server->toplevels.next &&
				!next_toplevel->minimized) {
			break;
		}
		focus_toplevel(next_toplevel);
		break;
	case XKB_KEY_Return:
		/* PerkinsOS: Alt+Enter opens a terminal. */
		spawn("foot");
		break;
	case XKB_KEY_p:
		/* PerkinsOS: Alt+P opens the launcher, unless one is already
		 * open (pidof succeeds, so the part after || doesn't run). */
		spawn("pidof perkinsos-launcher > /dev/null || perkinsos-launcher");
		break;
	case XKB_KEY_q:
		/* PerkinsOS: Alt+Q asks the focused window to close. The list is
		 * kept in focus order, so the first entry is the focused one. This
		 * is a polite request (xdg_toplevel.close); the client decides
		 * how to shut down. */
		if (!wl_list_empty(&server->toplevels)) {
			struct tinywl_toplevel *focused =
				wl_container_of(server->toplevels.next, focused, link);
			/* PerkinsOS: if the first one is minimised, they all are
			 * and nothing has focus: don't close a window you can't
			 * see. */
			if (!focused->minimized) {
				wlr_xdg_toplevel_send_close(focused->xdg_toplevel);
			}
		}
		break;
	default:
		return false;
	}
	return true;
}

/* PerkinsOS: someone touched something, so the idle timers start again. */
static void notify_activity(struct tinywl_server *server) {
	wlr_idle_notifier_v1_notify_activity(server->idle_notifier, server->seat);
}

/* PerkinsOS: keys that work everywhere, with the screen locked too, and
 * need no Alt: volume, brightness, play and pause, and changing to a text
 * console. The work is done by small programs (distro/perkinsos-volume and
 * so on), which also tell the cockpit what to show. */
static bool handle_system_key(struct tinywl_server *server, xkb_keysym_t sym) {
	/* Ctrl+Alt+F1 to F12 arrive as these. Each console asks for a login,
	 * so this is no way round the lock; it is the way out if the desktop
	 * is stuck. */
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (server->session != NULL) {
			wlr_session_change_vt(server->session,
				sym - XKB_KEY_XF86Switch_VT_1 + 1);
		}
		return true;
	}
	switch (sym) {
	case XKB_KEY_XF86AudioRaiseVolume:
		spawn("perkinsos-volume up");
		break;
	case XKB_KEY_XF86AudioLowerVolume:
		spawn("perkinsos-volume down");
		break;
	case XKB_KEY_XF86AudioMute:
		spawn("perkinsos-volume mute");
		break;
	case XKB_KEY_XF86AudioMicMute:
		spawn("perkinsos-volume mic-mute");
		break;
	case XKB_KEY_XF86MonBrightnessUp:
		spawn("perkinsos-brightness up");
		break;
	case XKB_KEY_XF86MonBrightnessDown:
		spawn("perkinsos-brightness down");
		break;
	case XKB_KEY_XF86AudioPlay:
	case XKB_KEY_XF86AudioPause:
		spawn("perkinsos-switch play");
		break;
	case XKB_KEY_XF86AudioNext:
		spawn("perkinsos-switch next");
		break;
	case XKB_KEY_XF86AudioPrev:
		spawn("perkinsos-switch previous");
		break;
	default:
		return false;
	}
	return true;
}

static void keyboard_handle_key(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a key is pressed or released. */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, key);
	struct tinywl_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	/* Translate libinput keycode -> xkbcommon */
	uint32_t keycode = event->keycode + 8;
	/* Get a list of keysyms based on the keymap for this keyboard */
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
			keyboard->wlr_keyboard->xkb_state, keycode, &syms);

	notify_activity(server);

	bool handled = false;
	uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
	bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	for (int i = 0; i < nsyms && pressed && !handled; i++) {
		handled = handle_system_key(server, syms[i]);
		/* PerkinsOS: Super+L locks, as on Windows. */
		if (!handled && !server->locked && (modifiers & WLR_MODIFIER_LOGO) &&
				(syms[i] == XKB_KEY_l || syms[i] == XKB_KEY_L)) {
			spawn("perkinsos-lock");
			handled = true;
		}
	}
	/* PerkinsOS: none of the Alt keys while locked: one of them quits the
	 * compositor, another opens a terminal. */
	if (!handled && !server->locked && (modifiers & WLR_MODIFIER_ALT) &&
			event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		/* If alt is held down and this button was _pressed_, we attempt to
		 * process it as a compositor keybinding. */
		for (int i = 0; i < nsyms; i++) {
			handled = handle_keybinding(server, modifiers, syms[i]);
		}
	}

	if (!handled) {
		/* Otherwise, we pass it along to the client. */
		wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, event->time_msec,
			event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	/* This event is raised by the keyboard base wlr_input_device to signal
	 * the destruction of the wlr_keyboard. It will no longer receive events
	 * and should be destroyed.
	 */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static void server_new_keyboard(struct tinywl_server *server,
		struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct tinywl_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;

	/* We need to prepare an XKB keymap and assign it to the keyboard. This
	 * assumes the defaults (e.g. layout = "us"). */
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, NULL,
		XKB_KEYMAP_COMPILE_NO_FLAGS);

	wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);

	/* Here we set up listeners for keyboard events. */
	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);

	/* And add the keyboard to our list of keyboards */
	wl_list_insert(&server->keyboards, &keyboard->link);
}

static void server_new_pointer(struct tinywl_server *server,
		struct wlr_input_device *device) {
	/* We don't do anything special with pointers. All of our pointer handling
	 * is proxied through wlr_cursor. On another compositor, you might take this
	 * opportunity to do libinput configuration on the device to set
	 * acceleration, etc. */
	wlr_cursor_attach_input_device(server->cursor, device);
}

static void server_new_input(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new input device becomes
	 * available. */
	struct tinywl_server *server =
		wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(server, device);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		server_new_pointer(server, device);
		break;
	default:
		break;
	}
	/* We need to let the wlr_seat know what our capabilities are, which is
	 * communiciated to the client. In TinyWL we always have a cursor, even if
	 * there are no pointer devices, so we always include that capability. */
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct tinywl_server *server = wl_container_of(
			listener, server, request_cursor);
	/* This event is raised by the seat when a client provides a cursor image */
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	struct wlr_seat_client *focused_client =
		server->seat->pointer_state.focused_client;
	/* This can be sent by any client, so we check to make sure this one is
	 * actually has pointer focus first. */
	if (focused_client == event->seat_client) {
		/* Once we've vetted the client, we can tell the cursor to use the
		 * provided surface as the cursor image. It will set the hardware cursor
		 * on the output that it's currently on and continue to do so as the
		 * cursor moves between outputs. */
		wlr_cursor_set_surface(server->cursor, event->surface,
				event->hotspot_x, event->hotspot_y);
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	/* This event is raised by the seat when a client wants to set the selection,
	 * usually when the user copies something. wlroots allows compositors to
	 * ignore such requests if they so choose, but in tinywl we always honor
	 */
	struct tinywl_server *server = wl_container_of(
			listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static struct tinywl_toplevel *desktop_toplevel_at(
		struct tinywl_server *server, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy) {
	/* This returns the topmost node in the scene at the given layout coords.
	 * We only care about surface nodes as we are specifically looking for a
	 * surface in the surface tree of a tinywl_toplevel. */
	struct wlr_scene_node *node = wlr_scene_node_at(
		&server->scene->tree.node, lx, ly, sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
		return NULL;
	}
	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(scene_buffer);
	if (!scene_surface) {
		return NULL;
	}

	*surface = scene_surface->surface;
	/* Find the node corresponding to the tinywl_toplevel at the root of this
	 * surface tree, it is the only one for which we set the data field. */
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	/* PerkinsOS: stock TinyWL assumes every surface belongs to a toplevel.
	 * That stops being true once other kinds of surface exist (the dock),
	 * so a surface with no toplevel above it is reported as "no toplevel"
	 * instead of dereferencing NULL. *surface is still set, so the caller
	 * can send it pointer events. */
	return tree != NULL ? tree->node.data : NULL;
}

/* PerkinsOS: which part of one of our title bars is at a point. The bar
 * is made of scene rects, not client surfaces, so desktop_toplevel_at()
 * (which only looks at surfaces) never finds it. */
static struct tinywl_toplevel *titlebar_at(struct tinywl_server *server,
		double lx, double ly, enum titlebar_part *part) {
	*part = TITLEBAR_NONE;
	double sx, sy;
	struct wlr_scene_node *node = wlr_scene_node_at(
		&server->scene->tree.node, lx, ly, &sx, &sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_RECT) {
		return NULL;
	}
	/* Walk up to the window's scene tree, the only one with data set, as
	 * desktop_toplevel_at() does. */
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	if (tree == NULL) {
		return NULL; /* the wallpaper colour, not a window */
	}
	struct tinywl_toplevel *toplevel = tree->node.data;
	/* The rectangle's parent says which part it is: each button's
	 * background and drawing are children of its tree, the bar's
	 * background a child of titlebar. Anything else is the border. */
	if (node->parent == toplevel->close_button) {
		*part = TITLEBAR_CLOSE;
	} else if (node->parent == toplevel->minimize_button) {
		*part = TITLEBAR_MINIMIZE;
	} else if (node->parent == toplevel->titlebar) {
		*part = TITLEBAR_BAR;
	} else {
		return NULL;
	}
	return toplevel;
}

static void reset_cursor_mode(struct tinywl_server *server) {
	/* Reset the cursor mode to passthrough. */
	server->cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server->grabbed_toplevel = NULL;
}

/* PerkinsOS: give the keyboard to the most recently used window still on
 * screen. If every window is minimised (or there are none), nothing gets
 * it, rather than a window you can't see. */
static void focus_most_recent(struct tinywl_server *server) {
	struct tinywl_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		if (!toplevel->minimized) {
			focus_toplevel(toplevel);
			return;
		}
	}
	/* While a layer surface (the launcher) holds the keyboard, leave it
	 * there. */
	if (server->focused_layer == NULL && !server->locked) {
		wlr_seat_keyboard_notify_clear_focus(server->seat);
	}
}

/* PerkinsOS: hide a window. Disabling its scene node takes the whole
 * tree (window, popups, title bar, border) off the screen, and
 * wlr_scene_node_at() skips disabled nodes, so clicks fall through to
 * what is underneath. xdg-shell has no "minimised" state to configure,
 * so the app is not told; it just stops being shown. */
static void toplevel_minimize(struct tinywl_toplevel *toplevel) {
	struct tinywl_server *server = toplevel->server;
	if (toplevel->minimized) {
		return;
	}
	toplevel->minimized = true;
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
	wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->handle, true);
	if (server->grabbed_toplevel == toplevel) {
		reset_cursor_mode(server);
	}
	/* Least recently used now: move it to the back of the focus order,
	 * where Alt+Tab looks first. */
	wl_list_remove(&toplevel->link);
	wl_list_insert(server->toplevels.prev, &toplevel->link);
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, false);
	toplevel_set_focused_look(toplevel, false);
	/* If it had focus, the next window on screen gets it. If another
	 * window had it, that one is now first and keeps it. */
	focus_most_recent(server);
}

static void process_cursor_move(struct tinywl_server *server) {
	/* Move the grabbed toplevel to the new position. */
	struct tinywl_toplevel *toplevel = server->grabbed_toplevel;
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		server->cursor->x - server->grab_x,
		server->cursor->y - server->grab_y);
}

static void process_cursor_resize(struct tinywl_server *server) {
	/*
	 * Resizing the grabbed toplevel can be a little bit complicated, because we
	 * could be resizing from any corner or edge. This not only resizes the
	 * toplevel on one or two axes, but can also move the toplevel if you resize
	 * from the top or left edges (or top-left corner).
	 *
	 * Note that some shortcuts are taken here. In a more fleshed-out
	 * compositor, you'd wait for the client to prepare a buffer at the new
	 * size, then commit any movement that was prepared.
	 */
	struct tinywl_toplevel *toplevel = server->grabbed_toplevel;
	double border_x = server->cursor->x - server->grab_x;
	double border_y = server->cursor->y - server->grab_y;
	int new_left = server->grab_geobox.x;
	int new_right = server->grab_geobox.x + server->grab_geobox.width;
	int new_top = server->grab_geobox.y;
	int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

	if (server->resize_edges & WLR_EDGE_TOP) {
		new_top = border_y;
		if (new_top >= new_bottom) {
			new_top = new_bottom - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
		new_bottom = border_y;
		if (new_bottom <= new_top) {
			new_bottom = new_top + 1;
		}
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		new_left = border_x;
		if (new_left >= new_right) {
			new_left = new_right - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_RIGHT) {
		new_right = border_x;
		if (new_right <= new_left) {
			new_right = new_left + 1;
		}
	}

	struct wlr_box *geo_box = &toplevel->xdg_toplevel->base->geometry;
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		new_left - geo_box->x, new_top - geo_box->y);

	int new_width = new_right - new_left;
	int new_height = new_bottom - new_top;
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, new_width, new_height);
}

static void process_cursor_motion(struct tinywl_server *server, uint32_t time) {
	/* If the mode is non-passthrough, delegate to those functions. */
	if (server->cursor_mode == TINYWL_CURSOR_MOVE) {
		process_cursor_move(server);
		return;
	} else if (server->cursor_mode == TINYWL_CURSOR_RESIZE) {
		process_cursor_resize(server);
		return;
	}

	/* Otherwise, find the toplevel under the pointer and send the event along. */
	double sx, sy;
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *surface = NULL;
	struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
			server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	if (!toplevel) {
		/* If there's no toplevel under the cursor, set the cursor image to a
		 * default. This is what makes the cursor image appear when you move it
		 * around the screen, not over any toplevels. */
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
	if (surface) {
		/*
		 * Send pointer enter and motion events.
		 *
		 * The enter event gives the surface "pointer focus", which is distinct
		 * from keyboard focus. You get pointer focus by moving the pointer over
		 * a window.
		 *
		 * Note that wlroots will avoid sending duplicate enter/motion events if
		 * the surface has already has pointer focus or if the client is already
		 * aware of the coordinates passed.
		 */
		wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(seat, time, sx, sy);
	} else {
		/* Clear pointer focus so future button events and such are not sent to
		 * the last client to have the cursor over it. */
		wlr_seat_pointer_clear_focus(seat);
	}
}

static void server_cursor_motion(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a _relative_
	 * pointer motion event (i.e. a delta) */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	notify_activity(server);
	/* The cursor doesn't move unless we tell it to. The cursor automatically
	 * handles constraining the motion to the output layout, as well as any
	 * special configuration applied for the specific input device which
	 * generated the event. You can pass NULL for the device if you want to move
	 * the cursor around without any input. */
	wlr_cursor_move(server->cursor, &event->pointer->base,
			event->delta_x, event->delta_y);
	process_cursor_motion(server, event->time_msec);
}

static void server_cursor_motion_absolute(
		struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an _absolute_
	 * motion event, from 0..1 on each axis. This happens, for example, when
	 * wlroots is running under a Wayland window rather than KMS+DRM, and you
	 * move the mouse over the window. You could enter the window from any edge,
	 * so we have to warp the mouse there. There is also some hardware which
	 * emits these events. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	notify_activity(server);
	wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x,
		event->y);
	process_cursor_motion(server, event->time_msec);
}

/* PerkinsOS: defined further down; Alt+drag starts one. */
static void begin_interactive(struct tinywl_toplevel *toplevel,
		enum tinywl_cursor_mode mode, uint32_t edges);

/*
 * PerkinsOS: Alt+drag. With Alt held, the left button moves the window
 * under the pointer and the right button resizes it, from wherever on
 * the window you press. Stock TinyWL only moves or resizes when the app
 * asks to (because you dragged its own title bar or edge), so a window
 * with no title bar could not be moved at all.
 * Returns true if this button press started a move or resize.
 */
static bool begin_alt_drag(struct tinywl_server *server, uint32_t button) {
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
	if (keyboard == NULL ||
			!(wlr_keyboard_get_modifiers(keyboard) & WLR_MODIFIER_ALT) ||
			(button != BTN_LEFT && button != BTN_RIGHT)) {
		return false;
	}
	double sx, sy;
	struct wlr_surface *surface = NULL;
	struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
			server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	if (toplevel == NULL || toplevel->maximized ||
			toplevel->fullscreen) {
		return false; /* nothing there, or it fills the screen */
	}
	focus_toplevel(toplevel);
	if (button == BTN_LEFT) {
		begin_interactive(toplevel, TINYWL_CURSOR_MOVE, 0);
	} else {
		/* Resize by the corner nearest the pointer: work out which half
		 * of the window, across and down, the pointer is in. */
		struct wlr_box *box = &toplevel->xdg_toplevel->base->geometry;
		double x = server->cursor->x - toplevel->scene_tree->node.x - box->x;
		double y = server->cursor->y - toplevel->scene_tree->node.y - box->y;
		uint32_t edges =
			(x < box->width / 2.0 ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT) |
			(y < box->height / 2.0 ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM);
		begin_interactive(toplevel, TINYWL_CURSOR_RESIZE, edges);
	}
	server->grab_button = button;
	return true;
}

static void server_cursor_button(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a button
	 * event. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;
	notify_activity(server);
	/* PerkinsOS: an Alt+drag is ours from press to release; the window
	 * under the pointer never hears about either. */
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED &&
			begin_alt_drag(server, event->button)) {
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
			server->grab_button != 0 &&
			event->button == server->grab_button) {
		server->grab_button = 0;
		reset_cursor_mode(server);
		return;
	}
	/* PerkinsOS: the left button on our title bar. No client draws there,
	 * so the press is ours: the bar focuses the window and drags it, the
	 * close and minimise buttons act once the button comes up over the
	 * same one again. */
	if (event->button == BTN_LEFT) {
		enum titlebar_part part;
		struct tinywl_toplevel *toplevel = titlebar_at(server,
			server->cursor->x, server->cursor->y, &part);
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED &&
				toplevel != NULL) {
			focus_toplevel(toplevel);
			if (part != TITLEBAR_BAR) {
				server->button_pressed = toplevel;
				server->pressed_part = part;
			} else if (!toplevel->maximized) {
				begin_interactive(toplevel, TINYWL_CURSOR_MOVE, 0);
				server->grab_button = BTN_LEFT;
			}
			return;
		}
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
				server->button_pressed != NULL) {
			if (toplevel == server->button_pressed &&
					part == server->pressed_part) {
				if (part == TITLEBAR_CLOSE) {
					/* Ask the app to close, as its own close
					 * button would: it may first ask to save
					 * your work. */
					wlr_xdg_toplevel_send_close(
						toplevel->xdg_toplevel);
				} else {
					toplevel_minimize(toplevel);
				}
			}
			server->button_pressed = NULL;
			return;
		}
	}
	/* Notify the client with pointer focus that a button press has occurred */
	wlr_seat_pointer_notify_button(server->seat,
			event->time_msec, event->button, event->state);
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		/* If you released any buttons, we exit interactive move/resize mode. */
		reset_cursor_mode(server);
	} else {
		/* Focus that client if the button was _pressed_ */
		double sx, sy;
		struct wlr_surface *surface = NULL;
		struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
				server->cursor->x, server->cursor->y, &surface, &sx, &sy);
		focus_toplevel(toplevel);
	}
}

static void server_cursor_axis(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an axis event,
	 * for example when you move the scroll wheel. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	notify_activity(server);
	/* Notify the client with pointer focus of the axis event. */
	wlr_seat_pointer_notify_axis(server->seat,
			event->time_msec, event->orientation, event->delta,
			event->delta_discrete, event->source, event->relative_direction);
}

static void server_cursor_frame(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an frame
	 * event. Frame events are sent after regular pointer events to group
	 * multiple events together. For instance, two axis events may happen at the
	 * same time, in which case a frame event won't be sent in between. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_frame);
	/* Notify the client with pointer focus of the frame event. */
	wlr_seat_pointer_notify_frame(server->seat);
}

static void output_frame(struct wl_listener *listener, void *data) {
	/* This function is called every time an output is ready to display a frame,
	 * generally at the output's refresh rate (e.g. 60Hz). */
	struct tinywl_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;

	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		scene, output->wlr_output);

	/* Render the scene if needed and commit the output */
	wlr_scene_output_commit(scene_output, NULL);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	/* This function is called when the backend requests a new state for
	 * the output. For example, Wayland and X11 backends request a new mode
	 * when the output window is resized. */
	struct tinywl_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static void output_destroy(struct wl_listener *listener, void *data) {
	struct tinywl_output *output = wl_container_of(listener, output, destroy);

	/* PerkinsOS: a layer surface cannot outlive its screen. Destroying one
	 * runs layer_surface_destroy(), which unlinks it, hence the _safe loop. */
	struct tinywl_layer_surface *l, *tmp;
	wl_list_for_each_safe(l, tmp, &output->layer_surfaces, link) {
		wlr_layer_surface_v1_destroy(l->layer_surface);
	}

	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->commit.link);
	wl_list_remove(&output->link);
	/* PerkinsOS: the wallpaper rectangle goes with its screen, unless
	 * the whole scene went first (at exit: see main()). */
	if (output->wallpaper != NULL) {
		wlr_scene_node_destroy(&output->wallpaper->node);
	}
	free(output);
}

/*
 * PerkinsOS: layer-shell.
 *
 * A layer surface is a client surface that asks to be pinned to the screen
 * instead of being an ordinary window: "bottom edge, full width, 48 pixels
 * high, and keep windows off me". The client states what it wants (layer,
 * anchor, size, exclusive zone); the compositor decides the actual position
 * and size and tells the client with a configure event; the client then
 * draws a buffer of exactly that size.
 */

/* Work out where every layer surface on one screen goes, and what part of
 * the screen is left over for windows. */
static void arrange_layers(struct tinywl_output *output) {
	struct tinywl_server *server = output->server;

	/* full_area: the whole screen, in layout coordinates.
	 * usable_area: starts as the whole screen and shrinks each time a
	 * surface claims an edge with an exclusive zone. */
	struct wlr_box full_area;
	wlr_output_layout_get_box(server->output_layout, output->wlr_output,
		&full_area);
	struct wlr_box usable_area = full_area;

	/* Two passes: surfaces that claim an edge go first, so that everything
	 * else is laid out in the space that remains. */
	for (int pass = 0; pass < 2; pass++) {
		struct tinywl_layer_surface *l;
		wl_list_for_each(l, &output->layer_surfaces, link) {
			struct wlr_layer_surface_v1 *ls = l->layer_surface;
			if (!ls->initialized) {
				continue; /* the client hasn't done its first commit */
			}
			bool claims_edge = ls->current.exclusive_zone > 0;
			if (claims_edge != (pass == 0)) {
				continue;
			}
			/* This wlroots helper applies the anchor and margin rules,
			 * positions the scene node, sends the configure event, and
			 * subtracts the exclusive zone from usable_area. */
			wlr_scene_layer_surface_v1_configure(l->scene,
				&full_area, &usable_area);
		}
	}
	output->usable_area = usable_area;
}

/* PerkinsOS: make a fullscreen window the size of the first screen. */
static void toplevel_fill_screen(struct tinywl_toplevel *toplevel) {
	struct tinywl_server *server = toplevel->server;
	if (wl_list_empty(&server->outputs)) {
		return;
	}
	struct tinywl_output *output =
		wl_container_of(server->outputs.next, output, link);
	struct wlr_box box;
	wlr_output_layout_get_box(server->output_layout, output->wlr_output, &box);
	wlr_scene_node_set_position(&toplevel->scene_tree->node, box.x, box.y);
	wlr_scene_rect_set_size(toplevel->backdrop, box.width, box.height);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width, box.height);
}

/* PerkinsOS: place a maximized window over the part of the first screen
 * the dock leaves free. Our title bar sits above the window, so the
 * window starts that much lower and is that much shorter. Used when a
 * window is maximized, and again when the screen changes size. */
static void toplevel_fill_usable_area(struct tinywl_toplevel *toplevel) {
	struct tinywl_server *server = toplevel->server;
	if (wl_list_empty(&server->outputs)) {
		return;
	}
	struct tinywl_output *output =
		wl_container_of(server->outputs.next, output, link);
	const int th = toplevel_titlebar_height(toplevel);
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		output->usable_area.x, output->usable_area.y + th);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel,
		output->usable_area.width, output->usable_area.height - th);
}

/* PerkinsOS: a locked screen changed size: so must the lock program's
 * picture on it. */
static void lock_resize(struct tinywl_output *output) {
	struct tinywl_server *server = output->server;
	if (server->lock == NULL) {
		return;
	}
	struct wlr_session_lock_surface_v1 *surface;
	wl_list_for_each(surface, &server->lock->surfaces, link) {
		if (surface->output == output->wlr_output) {
			int width, height;
			wlr_output_effective_resolution(output->wlr_output,
				&width, &height);
			wlr_session_lock_surface_v1_configure(surface, width, height);
		}
	}
}

/* PerkinsOS: a screen changed. If its size did (a new mode, scale or
 * rotation), everything sized to it follows: the wallpaper rectangle,
 * the layer surfaces (arrange_layers() sends the cockpit and the dock
 * their new size, and they redraw), and maximized windows. */
static void output_commit(struct wl_listener *listener, void *data) {
	struct tinywl_output *output = wl_container_of(listener, output, commit);
	const struct wlr_output_event_commit *event = data;
	if (!(event->state->committed & (WLR_OUTPUT_STATE_MODE |
			WLR_OUTPUT_STATE_SCALE | WLR_OUTPUT_STATE_TRANSFORM))) {
		return;
	}
	int width, height;
	wlr_output_effective_resolution(output->wlr_output, &width, &height);
	wlr_scene_rect_set_size(output->wallpaper, width, height);
	arrange_layers(output);
	lock_resize(output);
	struct tinywl_toplevel *toplevel;
	wl_list_for_each(toplevel, &output->server->toplevels, link) {
		if (toplevel->fullscreen) {
			toplevel_fill_screen(toplevel);
		} else if (toplevel->maximized) {
			toplevel_fill_usable_area(toplevel);
		}
	}
}

/* PerkinsOS: switch a screen to its preferred mode, if that changed
 * since we set it. In a VM this is how the screen follows QEMU's window:
 * resizing the window makes the virtual card report a new preferred
 * mode and send a hotplug event. A real monitor changing its preferred
 * mode while plugged in is rare, so there this does nothing.
 *
 * wlroots reads a screen's list of modes only when it is plugged in, so
 * we ask the kernel ourselves (drmModeGetConnector re-reads them) and
 * hand the new mode to wlroots as a "custom" one. */
static void output_follow_preferred_mode(struct tinywl_output *output) {
	struct wlr_output *wlr_output = output->wlr_output;
	if (!wlr_output_is_drm(wlr_output) || !wlr_output->enabled) {
		return;
	}
	int fd = wlr_backend_get_drm_fd(wlr_output->backend);
	drmModeConnector *connector = drmModeGetConnector(fd,
		wlr_drm_connector_get_id(wlr_output));
	if (connector == NULL) {
		return;
	}
	drmModeModeInfo preferred;
	bool found = false;
	for (int i = 0; i < connector->count_modes; i++) {
		if (connector->modes[i].type & DRM_MODE_TYPE_PREFERRED) {
			preferred = connector->modes[i];
			found = true;
			break;
		}
	}
	drmModeFreeConnector(connector);
	if (!found || (preferred.hdisplay == wlr_output->width &&
			preferred.vdisplay == wlr_output->height)) {
		return;
	}
	/* wlroots only takes modes marked as made up by the user. */
	preferred.type = DRM_MODE_TYPE_USERDEF;
	struct wlr_output_mode *mode =
		wlr_drm_connector_add_mode(wlr_output, &preferred);
	if (mode == NULL) {
		return;
	}
	wlr_log(WLR_INFO, "%s: preferred mode is now %dx%d, switching",
		wlr_output->name, mode->width, mode->height);
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_mode(&state, mode);
	wlr_output_commit_state(wlr_output, &state); /* runs output_commit() */
	wlr_output_state_finish(&state);
}

/* PerkinsOS: a graphics card's hotplug event. wlroots handles screens
 * being plugged in and out itself (server_new_output(), output_destroy());
 * what it leaves to us is a screen that stays plugged in but changes its
 * preferred mode. */
static void gpu_change(struct wl_listener *listener, void *data) {
	struct tinywl_gpu *gpu = wl_container_of(listener, gpu, change);
	const struct wlr_device_change_event *event = data;
	if (event->type != WLR_DEVICE_HOTPLUG) {
		return;
	}
	struct tinywl_output *output;
	wl_list_for_each(output, &gpu->server->outputs, link) {
		output_follow_preferred_mode(output);
	}
}

static void gpu_forget(struct tinywl_gpu *gpu) {
	wl_list_remove(&gpu->change.link);
	wl_list_remove(&gpu->remove.link);
	wl_list_remove(&gpu->link);
	free(gpu);
}

static void gpu_remove(struct wl_listener *listener, void *data) {
	struct tinywl_gpu *gpu = wl_container_of(listener, gpu, remove);
	gpu_forget(gpu);
}

/* PerkinsOS: watch every graphics card the session has open. Call after
 * wlr_backend_autocreate(), which opens them, and before
 * wlr_backend_start(), which opens the input devices too: only cards
 * are in the list then.
 *
 * wlroots closes a card's file when the card goes away or the backend
 * is destroyed, and it asserts that nothing is listening for that card's
 * changes by then. So server_forget_gpus() must run before
 * wlr_backend_destroy(), and our "remove" listener must run before the
 * DRM backend's (which closes the file). wl_signal_add() would put ours
 * last, so it goes at the head of the list instead. */
static void server_watch_gpus(struct tinywl_server *server) {
	wl_list_init(&server->gpus);
	if (server->session == NULL) {
		return; /* nested in another desktop: no cards of our own */
	}
	struct wlr_device *device;
	wl_list_for_each(device, &server->session->devices, link) {
		struct tinywl_gpu *gpu = calloc(1, sizeof(*gpu));
		gpu->server = server;
		gpu->change.notify = gpu_change;
		wl_signal_add(&device->events.change, &gpu->change);
		gpu->remove.notify = gpu_remove;
		wl_list_insert(&device->events.remove.listener_list,
			&gpu->remove.link);
		wl_list_insert(&server->gpus, &gpu->link);
	}
}

static void server_forget_gpus(struct tinywl_server *server) {
	struct tinywl_gpu *gpu, *tmp;
	wl_list_for_each_safe(gpu, tmp, &server->gpus, link) {
		gpu_forget(gpu);
	}
}

static void layer_surface_commit(struct wl_listener *listener, void *data) {
	struct tinywl_layer_surface *l = wl_container_of(listener, l, commit);
	struct wlr_layer_surface_v1 *ls = l->layer_surface;

	/* Only rearrange when something that affects layout changed: the
	 * first commit (the client is waiting for its configure), or a commit
	 * that changed size, anchor, zone, margin or layer. arrange_layers()
	 * sends configure events, and clients commit in reply, so rearranging
	 * on every commit would loop forever. */
	if (ls->initial_commit || ls->current.committed != 0) {
		/* The client may have asked to move to a different layer. */
		wlr_scene_node_reparent(&l->scene->tree->node,
			l->server->layer_trees[ls->current.layer]);
		arrange_layers(l->output);
	}
}

static void layer_surface_map(struct wl_listener *listener, void *data) {
	/* Mapped: the surface has a buffer and is now visible. */
	struct tinywl_layer_surface *l = wl_container_of(listener, l, map);
	struct tinywl_server *server = l->server;
	struct wlr_layer_surface_v1 *ls = l->layer_surface;

	/* An exclusive zone only counts once the surface is visible. */
	arrange_layers(l->output);

	/* A surface above the windows that asked for the keyboard gets it.
	 * This is how the launcher receives typing while it is open. */
	bool wants_keyboard = ls->current.keyboard_interactive !=
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
	bool above_windows = ls->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
	if (wants_keyboard && above_windows) {
		server->focused_layer = l;
		struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
		if (keyboard != NULL && !server->locked) {
			wlr_seat_keyboard_notify_enter(server->seat, ls->surface,
				keyboard->keycodes, keyboard->num_keycodes,
				&keyboard->modifiers);
		}
	}
}

static void layer_surface_unmap(struct wl_listener *listener, void *data) {
	struct tinywl_layer_surface *l = wl_container_of(listener, l, unmap);
	struct tinywl_server *server = l->server;

	/* Give back any edge it had claimed. */
	arrange_layers(l->output);

	/* If it held the keyboard, hand the keyboard back to the window that
	 * had it before (the list is in focus order, so that's the first). */
	if (server->focused_layer == l) {
		server->focused_layer = NULL;
		if (!server->locked) {
			wlr_seat_keyboard_notify_clear_focus(server->seat);
		}
		focus_most_recent(server);
	}
}

static void layer_surface_destroy(struct wl_listener *listener, void *data) {
	/* The client destroyed the surface or disconnected. wlroots raises
	 * unmap before this if it was visible, and removes the scene node. */
	struct tinywl_layer_surface *l = wl_container_of(listener, l, destroy);

	if (l->server->focused_layer == l) {
		l->server->focused_layer = NULL;
	}
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->link);
	free(l);
}

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
	/* A client created a layer surface. */
	struct tinywl_server *server =
		wl_container_of(listener, server, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	/* The client may name a screen or leave the choice to us. If it left
	 * it to us, use the first screen. With no screen at all, refuse. */
	if (ls->output == NULL) {
		if (wl_list_empty(&server->outputs)) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		struct tinywl_output *first =
			wl_container_of(server->outputs.next, first, link);
		ls->output = first->wlr_output;
	}

	struct tinywl_layer_surface *l = calloc(1, sizeof(*l));
	l->server = server;
	l->layer_surface = ls;
	/* wlr_output.data points back at our struct (set in server_new_output) */
	l->output = ls->output->data;

	/* Add it to the scene under the tree for the layer it asked for. Which
	 * tree it is in is what decides whether it draws above or below windows.
	 * "pending" because nothing is committed yet at creation time. */
	l->scene = wlr_scene_layer_surface_v1_create(
		server->layer_trees[ls->pending.layer], ls);
	/* Popups opened by this surface look up their parent tree here. */
	ls->data = l->scene->tree;

	l->commit.notify = layer_surface_commit;
	wl_signal_add(&ls->surface->events.commit, &l->commit);
	l->map.notify = layer_surface_map;
	wl_signal_add(&ls->surface->events.map, &l->map);
	l->unmap.notify = layer_surface_unmap;
	wl_signal_add(&ls->surface->events.unmap, &l->unmap);
	l->destroy.notify = layer_surface_destroy;
	wl_signal_add(&ls->events.destroy, &l->destroy);

	wl_list_insert(&l->output->layer_surfaces, &l->link);
}

static void server_new_output(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new output (aka a display or
	 * monitor) becomes available. */
	struct tinywl_server *server =
		wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	/* Configures the output created by the backend to use our allocator
	 * and our renderer. Must be done once, before commiting the output */
	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	/* The output may be disabled, switch it on. */
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);

	/* Some backends don't have modes. DRM+KMS does, and we need to set a mode
	 * before we can use the output. The mode is a tuple of (width, height,
	 * refresh rate), and each monitor supports only a specific set of modes. We
	 * just pick the monitor's preferred mode, a more sophisticated compositor
	 * would let the user configure it. */
	struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
	if (mode != NULL) {
		wlr_output_state_set_mode(&state, mode);
	}

	/* Atomically applies the new output state. */
	wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);

	/* Allocates and configures our state for this output */
	struct tinywl_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;
	/* PerkinsOS: let code that only has the wlr_output find our struct. */
	wlr_output->data = output;
	wl_list_init(&output->layer_surfaces);

	/* Sets up a listener for the frame event. */
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);

	/* Sets up a listener for the state request event. */
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);

	/* Sets up a listener for the destroy event. */
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&server->outputs, &output->link);

	/* PerkinsOS: wallpaper. One filled rectangle covering this screen, in
	 * the tree that sits behind all windows. The size is the resolution we
	 * just committed above. */
	int width, height;
	wlr_output_effective_resolution(wlr_output, &width, &height);
	output->wallpaper = wlr_scene_rect_create(server->wallpaper_tree,
		width, height, wallpaper_color);

	/* Adds this to the output layout. The add_auto function arranges outputs
	 * from left-to-right in the order they appear. A more sophisticated
	 * compositor would let the user configure the arrangement of outputs in the
	 * layout.
	 *
	 * The output layout utility automatically adds a wl_output global to the
	 * display, which Wayland clients can see to find out information about the
	 * output (such as DPI, scale factor, manufacturer, etc).
	 */
	struct wlr_output_layout_output *l_output = wlr_output_layout_add_auto(server->output_layout,
		wlr_output);
	struct wlr_scene_output *scene_output = wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);

	/* PerkinsOS: put the wallpaper where the layout placed this screen. */
	wlr_scene_node_set_position(&output->wallpaper->node,
		l_output->x, l_output->y);

	/* PerkinsOS: no layer surfaces yet, so this just sets usable_area to
	 * the whole screen. */
	arrange_layers(output);

	/* PerkinsOS: follow changes of size. Added after the output layout's
	 * own listener (in wlr_output_layout_add_auto()), so by the time ours
	 * runs the layout already knows the new size. */
	output->commit.notify = output_commit;
	wl_signal_add(&wlr_output->events.commit, &output->commit);
}

/* PerkinsOS: make a window maximized, fullscreen, both (fullscreen wins) or
 * neither. Fullscreen fills the first screen. Maximized means filling the
 * usable area of it: the screen minus whatever the dock and
 * other layer surfaces have claimed. That is the reason usable_area exists. */
static void toplevel_set_filling(struct tinywl_toplevel *toplevel,
		bool maximized, bool fullscreen) {
	struct tinywl_server *server = toplevel->server;
	struct wlr_xdg_toplevel *xdg_toplevel = toplevel->xdg_toplevel;
	if ((maximized == toplevel->maximized &&
			fullscreen == toplevel->fullscreen) ||
			wl_list_empty(&server->outputs)) {
		/* Nothing to change, but the protocol still requires a reply. */
		wlr_xdg_surface_schedule_configure(xdg_toplevel->base);
		return;
	}
	struct wlr_scene_node *node = &toplevel->scene_tree->node;
	if (!toplevel->maximized && !toplevel->fullscreen) {
		/* Remember where the window was so it can be put back. */
		toplevel->restore.x = node->x;
		toplevel->restore.y = node->y;
		toplevel->restore.width = xdg_toplevel->base->geometry.width;
		toplevel->restore.height = xdg_toplevel->base->geometry.height;
	}
	toplevel->maximized = maximized;
	toplevel->fullscreen = fullscreen;
	if (server->grabbed_toplevel == toplevel) {
		reset_cursor_mode(server); /* it is no longer being dragged */
	}

	if (fullscreen) {
		toplevel_fill_screen(toplevel);
	} else if (maximized) {
		toplevel_fill_usable_area(toplevel);
	} else {
		/* A restore size of 0x0 (the window started out filling the
		 * screen) means "client, pick your own size". */
		wlr_scene_node_set_position(node,
			toplevel->restore.x, toplevel->restore.y);
		wlr_xdg_toplevel_set_size(xdg_toplevel,
			toplevel->restore.width, toplevel->restore.height);
	}
	/* Tell the client its new state so it can redraw to match (for
	 * example, swap its maximize button for a restore button, or hide a
	 * browser's toolbars). */
	wlr_xdg_toplevel_set_maximized(xdg_toplevel, maximized);
	wlr_xdg_toplevel_set_fullscreen(xdg_toplevel, fullscreen);

	wlr_scene_node_set_enabled(&toplevel->backdrop->node, fullscreen);
	toplevel_update_borders(toplevel);
	/* The list is in focus order, so the first window is the focused one.
	 * A window that is not mapped yet is not in it: xdg_toplevel_map()
	 * focuses it, which puts it in the right tree. */
	toplevel_update_tree(toplevel, !toplevel->minimized &&
		server->toplevels.next == &toplevel->link);
}

/* PerkinsOS: tell a window's client that we draw its title bar. Whatever
 * mode it asks for, the answer is server-side, so every window that
 * speaks xdg-decoration looks the same. Setting the mode sends the client
 * a configure, which is only allowed after its first commit; before that,
 * xdg_toplevel_commit() calls this again at the first commit. */
static void toplevel_use_server_side(struct tinywl_toplevel *toplevel) {
	if (toplevel->decoration != NULL &&
			toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_toplevel_decoration_v1_set_mode(toplevel->decoration,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
}

static void decoration_request_mode(struct wl_listener *listener,
		void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, decoration_request_mode);
	toplevel_use_server_side(toplevel);
}

static void decoration_destroy(struct wl_listener *listener, void *data) {
	/* The client dropped its decoration object: from now on it draws its
	 * own title bar, if any, so ours goes. */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, decoration_destroy);
	wl_list_remove(&toplevel->decoration_request_mode.link);
	wl_list_remove(&toplevel->decoration_destroy.link);
	toplevel->decoration = NULL;
	toplevel_update_borders(toplevel);
}

/* A client made a decoration object for one of its windows: it speaks
 * xdg-decoration and will let us draw the title bar. */
static void server_new_decoration(struct wl_listener *listener, void *data) {
	struct wlr_xdg_toplevel_decoration_v1 *decoration = data;
	/* server_new_xdg_toplevel() put the window's scene tree in base->data,
	 * and the tinywl_toplevel in that tree's node.data. */
	struct wlr_scene_tree *tree = decoration->toplevel->base->data;
	struct tinywl_toplevel *toplevel = tree->node.data;
	toplevel->decoration = decoration;
	toplevel->decoration_request_mode.notify = decoration_request_mode;
	wl_signal_add(&decoration->events.request_mode,
		&toplevel->decoration_request_mode);
	toplevel->decoration_destroy.notify = decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &toplevel->decoration_destroy);
	toplevel_use_server_side(toplevel);
	toplevel_update_borders(toplevel);
}

/*
 * PerkinsOS: the list of windows (wlr-foreign-toplevel-management).
 *
 * xdg-shell only lets a program know about its own windows. This protocol
 * lets a trusted one, our dock, see all of them: for each window there is a
 * "handle" with its name, its app id and whether it is minimised or has
 * focus. The dock can ask for a window to be focused, minimised or closed,
 * and the request arrives here as a signal on the handle.
 */
static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, handle_activate);
	focus_toplevel(toplevel); /* shows it again if it was minimised */
}

static void handle_request_minimize(struct wl_listener *listener, void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, handle_minimize);
	const struct wlr_foreign_toplevel_handle_v1_minimized_event *event = data;
	if (event->minimized) {
		toplevel_minimize(toplevel);
	} else {
		focus_toplevel(toplevel);
	}
}

static void handle_request_close(struct wl_listener *listener, void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, handle_close);
	wlr_xdg_toplevel_send_close(toplevel->xdg_toplevel);
}

/* Put a window in the list. When it maps, not when it is created: before
 * that it has nothing to show, and often no name yet. */
static void toplevel_announce(struct tinywl_toplevel *toplevel) {
	struct tinywl_server *server = toplevel->server;
	struct wlr_foreign_toplevel_handle_v1 *handle =
		wlr_foreign_toplevel_handle_v1_create(server->toplevel_manager);
	toplevel->handle = handle;
	if (toplevel->xdg_toplevel->title != NULL) {
		wlr_foreign_toplevel_handle_v1_set_title(handle,
			toplevel->xdg_toplevel->title);
	}
	if (toplevel->xdg_toplevel->app_id != NULL) {
		wlr_foreign_toplevel_handle_v1_set_app_id(handle,
			toplevel->xdg_toplevel->app_id);
	}
	toplevel->handle_activate.notify = handle_request_activate;
	wl_signal_add(&handle->events.request_activate, &toplevel->handle_activate);
	toplevel->handle_minimize.notify = handle_request_minimize;
	wl_signal_add(&handle->events.request_minimize, &toplevel->handle_minimize);
	toplevel->handle_close.notify = handle_request_close;
	wl_signal_add(&handle->events.request_close, &toplevel->handle_close);
}

/* Take it out again; the dock is told that the window closed. */
static void toplevel_withdraw(struct tinywl_toplevel *toplevel) {
	wl_list_remove(&toplevel->handle_activate.link);
	wl_list_remove(&toplevel->handle_minimize.link);
	wl_list_remove(&toplevel->handle_close.link);
	wlr_foreign_toplevel_handle_v1_destroy(toplevel->handle);
	toplevel->handle = NULL;
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
	/* Called when the surface is mapped, or ready to display on-screen. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, map);

	/* PerkinsOS: stock TinyWL opens every window at 0,0, exactly on top of
	 * the last one. Step each new window down and right so they cascade. */
	int n = wl_list_length(&toplevel->server->toplevels) % 8;
	if (toplevel->maximized || toplevel->fullscreen) {
		/* It asked to start that way and is already in place; make the
		 * cascade slot the spot it returns to afterwards. */
		toplevel->restore.x = 40 + 32 * n;
		toplevel->restore.y = 40 + 32 * n;
	} else {
		wlr_scene_node_set_position(&toplevel->scene_tree->node,
			40 + 32 * n, 40 + 32 * n);
	}
	toplevel_update_borders(toplevel);

	/* PerkinsOS: a window minimised when it unmapped comes back shown. */
	toplevel->minimized = false;
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);

	wl_list_insert(&toplevel->server->toplevels, &toplevel->link);
	toplevel_announce(toplevel); /* before focusing, which updates it */

	focus_toplevel(toplevel);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
	/* Called when the surface is unmapped, and should no longer be shown. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, unmap);

	/* Reset the cursor mode if the grabbed toplevel was unmapped. */
	if (toplevel == toplevel->server->grabbed_toplevel) {
		reset_cursor_mode(toplevel->server);
	}

	wl_list_remove(&toplevel->link);
	toplevel_withdraw(toplevel);

	/* PerkinsOS: xdg-shell says a window that unmaps forgets its state. If
	 * it is shown again, it asks again. */
	toplevel->maximized = toplevel->fullscreen = false;
	wlr_scene_node_set_enabled(&toplevel->backdrop->node, false);
	toplevel_update_tree(toplevel, false);

	/* PerkinsOS: stock TinyWL leaves nothing focused when the focused
	 * window closes, so typing goes nowhere until you click. Hand focus
	 * to the most recently used window that is left on screen. */
	focus_most_recent(toplevel->server);
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
	/* Called when a new surface state is committed. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, commit);

	if (toplevel->xdg_toplevel->base->initial_commit) {
		/* When an xdg_surface performs an initial commit, the compositor must
		 * reply with a configure so the client can map the surface. tinywl
		 * configures the xdg_toplevel with 0,0 size to let the client pick the
		 * dimensions itself. */
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
		/* PerkinsOS: the decoration mode could not be sent before now
		 * either (toplevel_use_server_side()). */
		toplevel_use_server_side(toplevel);
		/* PerkinsOS: a client may ask to be maximized before this first
		 * commit (`foot --maximized`). The request could not be answered
		 * then, so apply it now; it replaces the 0,0 size above. */
		if (toplevel->xdg_toplevel->requested.maximized ||
				toplevel->xdg_toplevel->requested.fullscreen) {
			toplevel_set_filling(toplevel,
				toplevel->xdg_toplevel->requested.maximized,
				toplevel->xdg_toplevel->requested.fullscreen);
		}
		return;
	}

	/* PerkinsOS: a commit is the moment a client's new state (including a
	 * new size) takes effect, so it is the right time to refit the border. */
	toplevel_update_borders(toplevel);
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
	/* Called when the xdg_toplevel is destroyed. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, destroy);

	wl_list_remove(&toplevel->map.link);
	wl_list_remove(&toplevel->unmap.link);
	wl_list_remove(&toplevel->commit.link);
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->request_move.link);
	wl_list_remove(&toplevel->request_resize.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_minimize.link);
	wl_list_remove(&toplevel->request_fullscreen.link);
	wl_list_remove(&toplevel->set_title.link);
	wl_list_remove(&toplevel->set_app_id.link);
	/* PerkinsOS: wlroots destroys the decoration object when the window
	 * goes, but after this function has freed toplevel. Stop listening
	 * now, or decoration_destroy() would write to freed memory. */
	if (toplevel->decoration != NULL) {
		wl_list_remove(&toplevel->decoration_request_mode.link);
		wl_list_remove(&toplevel->decoration_destroy.link);
	}
	if (toplevel->server->button_pressed == toplevel) {
		toplevel->server->button_pressed = NULL;
	}

	free(toplevel);
}

static void begin_interactive(struct tinywl_toplevel *toplevel,
		enum tinywl_cursor_mode mode, uint32_t edges) {
	/* This function sets up an interactive move or resize operation, where the
	 * compositor stops propegating pointer events to clients and instead
	 * consumes them itself, to move or resize windows. */
	struct tinywl_server *server = toplevel->server;

	server->grabbed_toplevel = toplevel;
	server->cursor_mode = mode;

	if (mode == TINYWL_CURSOR_MOVE) {
		server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
		server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
	} else {
		struct wlr_box *geo_box = &toplevel->xdg_toplevel->base->geometry;

		double border_x = (toplevel->scene_tree->node.x + geo_box->x) +
			((edges & WLR_EDGE_RIGHT) ? geo_box->width : 0);
		double border_y = (toplevel->scene_tree->node.y + geo_box->y) +
			((edges & WLR_EDGE_BOTTOM) ? geo_box->height : 0);
		server->grab_x = server->cursor->x - border_x;
		server->grab_y = server->cursor->y - border_y;

		server->grab_geobox = *geo_box;
		server->grab_geobox.x += toplevel->scene_tree->node.x;
		server->grab_geobox.y += toplevel->scene_tree->node.y;

		server->resize_edges = edges;
	}
}

static void xdg_toplevel_request_move(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * move, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, request_move);
	/* PerkinsOS: a fullscreen window stays where it is. */
	if (!toplevel->fullscreen) {
		begin_interactive(toplevel, TINYWL_CURSOR_MOVE, 0);
	}
}

static void xdg_toplevel_request_resize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * resize, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct wlr_xdg_toplevel_resize_event *event = data;
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, request_resize);
	if (!toplevel->fullscreen) {
		begin_interactive(toplevel, TINYWL_CURSOR_RESIZE, event->edges);
	}
}

static void xdg_toplevel_request_maximize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to maximize itself,
	 * typically because the user clicked on the maximize button on client-side
	 * decorations. tinywl doesn't support maximization, but to conform to
	 * xdg-shell protocol we still must send a configure.
	 * wlr_xdg_surface_schedule_configure() is used to send an empty reply.
	 * However, if the request was sent before an initial commit, we don't do
	 * anything and let the client finish the initial surface setup. */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_maximize);
	/* PerkinsOS: stock TinyWL ignores maximize. "requested" holds what the
	 * client just asked for. Before the first commit we can't reply yet;
	 * xdg_toplevel_commit() picks the request up then. */
	if (toplevel->xdg_toplevel->base->initialized) {
		toplevel_set_filling(toplevel,
			toplevel->xdg_toplevel->requested.maximized,
			toplevel->fullscreen);
	}
}

static void xdg_toplevel_request_minimize(
		struct wl_listener *listener, void *data) {
	/* PerkinsOS: the app's own minimise button (GTK apps have one). Only
	 * a window on screen can be hidden: before it maps it is not in the
	 * toplevels list yet. */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_minimize);
	if (toplevel->xdg_toplevel->base->surface->mapped) {
		toplevel_minimize(toplevel);
	}
}

static void xdg_toplevel_request_fullscreen(
		struct wl_listener *listener, void *data) {
	/* PerkinsOS: as with maximize, stock TinyWL only replies; a request
	 * made before the first commit waits for xdg_toplevel_commit(). */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_fullscreen);
	if (toplevel->xdg_toplevel->base->initialized) {
		toplevel_set_filling(toplevel, toplevel->maximized,
			toplevel->xdg_toplevel->requested.fullscreen);
	}
}

/* PerkinsOS: the app renamed its window (a browser changing page, say). */
static void xdg_toplevel_set_title(struct wl_listener *listener, void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, set_title);
	toplevel->title_changed = true;
	if (toplevel_has_titlebar(toplevel)) {
		toplevel_update_title(toplevel);
	}
	if (toplevel->handle != NULL && toplevel->xdg_toplevel->title != NULL) {
		wlr_foreign_toplevel_handle_v1_set_title(toplevel->handle,
			toplevel->xdg_toplevel->title);
	}
}

static void xdg_toplevel_set_app_id(struct wl_listener *listener, void *data) {
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, set_app_id);
	if (toplevel->handle != NULL && toplevel->xdg_toplevel->app_id != NULL) {
		wlr_foreign_toplevel_handle_v1_set_app_id(toplevel->handle,
			toplevel->xdg_toplevel->app_id);
	}
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new toplevel (application window). */
	struct tinywl_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	/* Allocate a tinywl_toplevel for this surface */
	struct tinywl_toplevel *toplevel = calloc(1, sizeof(*toplevel));
	toplevel->server = server;
	toplevel->xdg_toplevel = xdg_toplevel;
	toplevel->scene_tree =
		wlr_scene_xdg_surface_create(toplevel->server->window_tree, xdg_toplevel->base);
	toplevel->scene_tree->node.data = toplevel;
	xdg_toplevel->base->data = toplevel->scene_tree;

	toplevel->backdrop = wlr_scene_rect_create(toplevel->scene_tree,
		0, 0, fullscreen_backdrop);
	wlr_scene_node_lower_to_bottom(&toplevel->backdrop->node);
	wlr_scene_node_set_enabled(&toplevel->backdrop->node, false);
	/* PerkinsOS: create the border rectangles. They start with no size;
	 * toplevel_update_borders() fits them once the window has one. */
	for (int i = 0; i < 4; i++) {
		toplevel->border[i] = wlr_scene_rect_create(toplevel->scene_tree,
			0, 0, border_unfocused);
	}

	/* PerkinsOS: the title bar's nodes, hidden until the client turns
	 * out to speak xdg-decoration (server_new_decoration()). The X is
	 * one square per step down each diagonal: (a, a) runs top-left to
	 * bottom-right, (b, a) top-right to bottom-left. */
	toplevel->titlebar = wlr_scene_tree_create(toplevel->scene_tree);
	toplevel->titlebar_background = wlr_scene_rect_create(
		toplevel->titlebar, 0, 0, title_unfocused);
	toplevel->title = wlr_scene_buffer_create(toplevel->titlebar, NULL);
	toplevel->title->point_accepts_input = title_accepts_input;
	toplevel->title_changed = true;
	toplevel->close_button = wlr_scene_tree_create(toplevel->titlebar);
	wlr_scene_rect_create(toplevel->close_button,
		CLOSE_SIZE, CLOSE_SIZE, close_background);
	const int inset = (CLOSE_SIZE - CLOSE_X_STEPS * CLOSE_PIXEL) / 2;
	for (int i = 0; i < CLOSE_X_STEPS; i++) {
		int a = inset + i * CLOSE_PIXEL;
		int b = inset + (CLOSE_X_STEPS - 1 - i) * CLOSE_PIXEL;
		toplevel->close_x[2 * i] = wlr_scene_rect_create(
			toplevel->close_button, CLOSE_PIXEL, CLOSE_PIXEL,
			border_unfocused);
		wlr_scene_node_set_position(&toplevel->close_x[2 * i]->node, a, a);
		toplevel->close_x[2 * i + 1] = wlr_scene_rect_create(
			toplevel->close_button, CLOSE_PIXEL, CLOSE_PIXEL,
			border_unfocused);
		wlr_scene_node_set_position(&toplevel->close_x[2 * i + 1]->node, b, a);
	}
	/* The minimise button: the same square, with a line along the
	 * bottom row of where the X would be. */
	toplevel->minimize_button = wlr_scene_tree_create(toplevel->titlebar);
	wlr_scene_rect_create(toplevel->minimize_button,
		CLOSE_SIZE, CLOSE_SIZE, close_background);
	toplevel->minimize_line = wlr_scene_rect_create(toplevel->minimize_button,
		CLOSE_X_STEPS * CLOSE_PIXEL, CLOSE_PIXEL, border_unfocused);
	wlr_scene_node_set_position(&toplevel->minimize_line->node,
		inset, inset + (CLOSE_X_STEPS - 1) * CLOSE_PIXEL);
	wlr_scene_node_set_enabled(&toplevel->titlebar->node, false);

	/* Listen to the various events it can emit */
	toplevel->map.notify = xdg_toplevel_map;
	wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = xdg_toplevel_unmap;
	wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);
	toplevel->commit.notify = xdg_toplevel_commit;
	wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);

	toplevel->destroy.notify = xdg_toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);

	/* cotd */
	toplevel->request_move.notify = xdg_toplevel_request_move;
	wl_signal_add(&xdg_toplevel->events.request_move, &toplevel->request_move);
	toplevel->request_resize.notify = xdg_toplevel_request_resize;
	wl_signal_add(&xdg_toplevel->events.request_resize, &toplevel->request_resize);
	toplevel->request_maximize.notify = xdg_toplevel_request_maximize;
	wl_signal_add(&xdg_toplevel->events.request_maximize, &toplevel->request_maximize);
	toplevel->request_minimize.notify = xdg_toplevel_request_minimize;
	wl_signal_add(&xdg_toplevel->events.request_minimize, &toplevel->request_minimize);
	toplevel->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen, &toplevel->request_fullscreen);
	toplevel->set_title.notify = xdg_toplevel_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &toplevel->set_title);
	toplevel->set_app_id.notify = xdg_toplevel_set_app_id;
	wl_signal_add(&xdg_toplevel->events.set_app_id, &toplevel->set_app_id);
}

static void xdg_popup_commit(struct wl_listener *listener, void *data) {
	/* Called when a new surface state is committed. */
	struct tinywl_popup *popup = wl_container_of(listener, popup, commit);

	if (popup->xdg_popup->base->initial_commit) {
		/* When an xdg_surface performs an initial commit, the compositor must
		 * reply with a configure so the client can map the surface.
		 * tinywl sends an empty configure. A more sophisticated compositor
		 * might change an xdg_popup's geometry to ensure it's not positioned
		 * off-screen, for example. */
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void xdg_popup_destroy(struct wl_listener *listener, void *data) {
	/* Called when the xdg_popup is destroyed. */
	struct tinywl_popup *popup = wl_container_of(listener, popup, destroy);

	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);

	free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new popup. */
	struct wlr_xdg_popup *xdg_popup = data;

	struct tinywl_popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;

	/* We must add xdg popups to the scene graph so they get rendered. The
	 * wlroots scene graph provides a helper for this, but to use it we must
	 * provide the proper parent scene node of the xdg popup. To enable this,
	 * we always set the user data field of xdg_surfaces to the corresponding
	 * scene node. */
	/* PerkinsOS: stock TinyWL asserts the parent is an xdg surface. A popup
	 * can now also belong to a layer surface, and both kinds store their
	 * scene tree in their data field. */
	struct wlr_scene_tree *parent_tree = NULL;
	if (xdg_popup->parent != NULL) {
		struct wlr_xdg_surface *xdg_parent =
			wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
		struct wlr_layer_surface_v1 *layer_parent =
			wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup->parent);
		if (xdg_parent != NULL) {
			parent_tree = xdg_parent->data;
		} else if (layer_parent != NULL) {
			parent_tree = layer_parent->data;
		}
	}
	if (parent_tree == NULL) {
		/* No parent we know how to draw under: refuse the popup. */
		wlr_xdg_popup_destroy(xdg_popup);
		free(popup);
		return;
	}
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);

	popup->commit.notify = xdg_popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

	popup->destroy.notify = xdg_popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

/*
 * PerkinsOS: locking the screen (ext-session-lock).
 *
 * A lock program (swaylock) asks for a lock. From that moment we show
 * nothing but a black rectangle, and on it the pictures the program makes,
 * one per screen; and only they get the keyboard and the mouse. The program
 * checks the password, not us, and then asks to unlock.
 *
 * Why a protocol of its own, and not just a big window on top: if a window
 * crashes, what was under it shows. Here, if the lock program crashes the
 * screen stays black and locked, because `locked` is ours. We start another.
 */

/* Give the keyboard to the lock program, if it has drawn something. */
static void lock_focus(struct tinywl_server *server) {
	struct wlr_session_lock_surface_v1 *surface;
	wl_list_for_each(surface, &server->lock->surfaces, link) {
		if (!surface->surface->mapped) {
			continue;
		}
		struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
		if (keyboard != NULL) {
			wlr_seat_keyboard_notify_enter(server->seat, surface->surface,
				keyboard->keycodes, keyboard->num_keycodes,
				&keyboard->modifiers);
		}
		return;
	}
}

static void lock_surface_map(struct wl_listener *listener, void *data) {
	struct tinywl_lock_surface *l = wl_container_of(listener, l, map);
	lock_focus(l->server);
}

static void lock_surface_destroy(struct wl_listener *listener, void *data) {
	struct tinywl_lock_surface *l = wl_container_of(listener, l, destroy);
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->destroy.link);
	free(l);
}

/* The lock program made a picture for one screen: show it there. wlroots
 * takes its scene nodes away again when it is destroyed. */
static void lock_new_surface(struct wl_listener *listener, void *data) {
	struct tinywl_server *server =
		wl_container_of(listener, server, lock_new_surface);
	struct wlr_session_lock_surface_v1 *lock_surface = data;

	struct tinywl_lock_surface *l = calloc(1, sizeof(*l));
	l->server = server;
	l->map.notify = lock_surface_map;
	wl_signal_add(&lock_surface->surface->events.map, &l->map);
	l->destroy.notify = lock_surface_destroy;
	wl_signal_add(&lock_surface->events.destroy, &l->destroy);

	struct wlr_scene_tree *tree = wlr_scene_subsurface_tree_create(
		server->lock_tree, lock_surface->surface);
	struct wlr_box box;
	wlr_output_layout_get_box(server->output_layout, lock_surface->output,
		&box);
	wlr_scene_node_set_position(&tree->node, box.x, box.y);
	wlr_session_lock_surface_v1_configure(lock_surface, box.width, box.height);
}

/* The right password was given. */
static void lock_unlock(struct wl_listener *listener, void *data) {
	struct tinywl_server *server =
		wl_container_of(listener, server, lock_unlock);
	server->locked = false;
	wlr_scene_node_set_enabled(&server->lock_tree->node, false);
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	wlr_seat_pointer_clear_focus(server->seat);
	/* The keyboard goes back to whatever had it: the launcher if it is
	 * open, or the last window used. */
	if (server->focused_layer != NULL) {
		struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
		if (keyboard != NULL) {
			wlr_seat_keyboard_notify_enter(server->seat,
				server->focused_layer->layer_surface->surface,
				keyboard->keycodes, keyboard->num_keycodes,
				&keyboard->modifiers);
		}
	} else {
		focus_most_recent(server);
	}
}

/* The lock object is gone: after unlocking, or because the program died. */
static void lock_destroy(struct wl_listener *listener, void *data) {
	struct tinywl_server *server =
		wl_container_of(listener, server, lock_destroy);
	wl_list_remove(&server->lock_new_surface.link);
	wl_list_remove(&server->lock_unlock.link);
	wl_list_remove(&server->lock_destroy.link);
	server->lock = NULL;
	if (server->locked) {
		wlr_log(WLR_ERROR, "the lock program died: still locked");
		/* Wait a moment, so that one that always crashes does not keep
		 * the machine busy. */
		spawn("sleep 1; perkinsos-lock");
	}
}

static void server_new_lock(struct wl_listener *listener, void *data) {
	struct tinywl_server *server = wl_container_of(listener, server, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (server->lock != NULL) {
		/* Somebody is already doing it. The protocol's way to say no. */
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	server->lock = lock;
	server->lock_new_surface.notify = lock_new_surface;
	wl_signal_add(&lock->events.new_surface, &server->lock_new_surface);
	server->lock_unlock.notify = lock_unlock;
	wl_signal_add(&lock->events.unlock, &server->lock_unlock);
	server->lock_destroy.notify = lock_destroy;
	wl_signal_add(&lock->events.destroy, &server->lock_destroy);

	server->locked = true;
	server->button_pressed = NULL;
	reset_cursor_mode(server); /* drop a window being dragged */
	/* An open menu has a "grab": until it closes, its app gets every key
	 * and click, whatever we focus. Close it, or the password would be
	 * typed into that app. */
	wlr_seat_pointer_end_grab(server->seat);
	wlr_seat_keyboard_end_grab(server->seat);
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	wlr_seat_pointer_clear_focus(server->seat);
	wlr_scene_node_set_enabled(&server->lock_tree->node, true);
	/* "It is locked": the next frame drawn has none of the desktop in it.
	 * swaylock -f waits for this, so that the machine can go to sleep. */
	wlr_session_lock_v1_send_locked(lock);
}

/* PerkinsOS: idle-inhibit. A video player holds an inhibitor while it
 * plays, and the idle timers stand still while there is any. */
static void inhibitor_destroy(struct wl_listener *listener, void *data) {
	struct tinywl_inhibitor *inhibitor =
		wl_container_of(listener, inhibitor, destroy);
	struct tinywl_server *server = inhibitor->server;
	server->inhibitors--;
	wlr_idle_notifier_v1_set_inhibited(server->idle_notifier,
		server->inhibitors > 0);
	wl_list_remove(&inhibitor->destroy.link);
	free(inhibitor);
}

static void server_new_inhibitor(struct wl_listener *listener, void *data) {
	struct tinywl_server *server =
		wl_container_of(listener, server, new_inhibitor);
	struct wlr_idle_inhibitor_v1 *wlr_inhibitor = data;
	struct tinywl_inhibitor *inhibitor = calloc(1, sizeof(*inhibitor));
	inhibitor->server = server;
	inhibitor->destroy.notify = inhibitor_destroy;
	wl_signal_add(&wlr_inhibitor->events.destroy, &inhibitor->destroy);
	server->inhibitors++;
	wlr_idle_notifier_v1_set_inhibited(server->idle_notifier, true);
}

int main(int argc, char *argv[]) {
	wlr_log_init(WLR_DEBUG, NULL);
	char *startup_cmd = NULL;

	int c;
	while ((c = getopt(argc, argv, "s:h")) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		default:
			printf("Usage: %s [-s startup command]\n", argv[0]);
			return 0;
		}
	}
	if (optind < argc) {
		printf("Usage: %s [-s startup command]\n", argv[0]);
		return 0;
	}

	/* PerkinsOS: we start programs with fork() and never wait() for them.
	 * Ignoring SIGCHLD tells the kernel to clean up finished children
	 * itself, so they don't pile up as zombie processes. */
	signal(SIGCHLD, SIG_IGN);

	struct tinywl_server server = {0};
	/* The Wayland display is managed by libwayland. It handles accepting
	 * clients from the Unix socket, manging Wayland globals, and so on. */
	server.wl_display = wl_display_create();
	/* The backend is a wlroots feature which abstracts the underlying input and
	 * output hardware. The autocreate option will choose the most suitable
	 * backend based on the current environment, such as opening an X11 window
	 * if an X11 server is running. */
	/* PerkinsOS: keep the session (stock TinyWL passes NULL here). */
	server.backend = wlr_backend_autocreate(
		wl_display_get_event_loop(server.wl_display), &server.session);
	if (server.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_backend");
		return 1;
	}
	server_watch_gpus(&server);

	/* Autocreates a renderer, either Pixman, GLES2 or Vulkan for us. The user
	 * can also specify a renderer using the WLR_RENDERER env var.
	 * The renderer is responsible for defining the various pixel formats it
	 * supports for shared memory, this configures that for clients. */
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (server.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_renderer");
		return 1;
	}

	wlr_renderer_init_wl_display(server.renderer, server.wl_display);

	/* Autocreates an allocator for us.
	 * The allocator is the bridge between the renderer and the backend. It
	 * handles the buffer creation, allowing wlroots to render onto the
	 * screen */
	server.allocator = wlr_allocator_autocreate(server.backend,
		server.renderer);
	if (server.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_allocator");
		return 1;
	}

	/* This creates some hands-off wlroots interfaces. The compositor is
	 * necessary for clients to allocate surfaces, the subcompositor allows to
	 * assign the role of subsurfaces to surfaces and the data device manager
	 * handles the clipboard. Each of these wlroots interfaces has room for you
	 * to dig your fingers in and play with their behavior if you want. Note that
	 * the clients cannot set the selection directly without compositor approval,
	 * see the handling of the request_set_selection event below.*/
	wlr_compositor_create(server.wl_display, 5, server.renderer);
	wlr_subcompositor_create(server.wl_display);
	wlr_data_device_manager_create(server.wl_display);

	/* Creates an output layout, which a wlroots utility for working with an
	 * arrangement of screens in a physical layout. */
	server.output_layout = wlr_output_layout_create(server.wl_display);

	/* Configure a listener to be notified when new outputs are available on the
	 * backend. */
	wl_list_init(&server.outputs);
	server.new_output.notify = server_new_output;
	wl_signal_add(&server.backend->events.new_output, &server.new_output);

	/* Create a scene graph. This is a wlroots abstraction that handles all
	 * rendering and damage tracking. All the compositor author needs to do
	 * is add things that should be rendered to the scene graph at the proper
	 * positions and then call wlr_scene_output_commit() to render a frame if
	 * necessary.
	 */
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);

	/* PerkinsOS: the scene's layers, back to front (see struct). */
	server.wallpaper_tree = wlr_scene_tree_create(&server.scene->tree);
	server.layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] =
		wlr_scene_tree_create(&server.scene->tree);
	server.layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] =
		wlr_scene_tree_create(&server.scene->tree);
	server.window_tree = wlr_scene_tree_create(&server.scene->tree);
	server.layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] =
		wlr_scene_tree_create(&server.scene->tree);
	server.fullscreen_tree = wlr_scene_tree_create(&server.scene->tree);
	server.layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] =
		wlr_scene_tree_create(&server.scene->tree);
	/* Last, so in front of everything. The black behind the lock picture
	 * is far bigger than any arrangement of screens, so that a screen
	 * plugged in while locked is covered from its first frame. */
	server.lock_tree = wlr_scene_tree_create(&server.scene->tree);
	struct wlr_scene_rect *cover = wlr_scene_rect_create(server.lock_tree,
		65536, 65536, lock_background);
	wlr_scene_node_set_position(&cover->node, -32768, -32768);
	wlr_scene_node_set_enabled(&server.lock_tree->node, false);

	/* Set up xdg-shell version 3. The xdg-shell is a Wayland protocol which is
	 * used for application windows. For more detail on shells, refer to
	 * https://drewdevault.com/2018/07/29/Wayland-shells.html.
	 */
	wl_list_init(&server.toplevels);
	server.xdg_shell = wlr_xdg_shell_create(server.wl_display, 3);
	server.new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server.xdg_shell->events.new_toplevel, &server.new_xdg_toplevel);
	server.new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server.xdg_shell->events.new_popup, &server.new_xdg_popup);

	/* PerkinsOS: advertise xdg-decoration. Clients that bind it (foot,
	 * Firefox, Qt apps) ask us about their title bar, and we draw it;
	 * see server_new_decoration(). */
	server.decoration_manager =
		wlr_xdg_decoration_manager_v1_create(server.wl_display);
	server.new_decoration.notify = server_new_decoration;
	wl_signal_add(&server.decoration_manager->events.new_toplevel_decoration,
		&server.new_decoration);

	/* PerkinsOS: advertise layer-shell (version 4) to clients. From here
	 * on `wayland-info` lists zwlr_layer_shell_v1, and a client that binds
	 * it and creates a surface lands in server_new_layer_surface(). */
	server.layer_shell = wlr_layer_shell_v1_create(server.wl_display, 4);
	server.new_layer_surface.notify = server_new_layer_surface;
	wl_signal_add(&server.layer_shell->events.new_surface,
		&server.new_layer_surface);

	/* PerkinsOS: the window list for the dock, locking, and idle times. */
	server.toplevel_manager =
		wlr_foreign_toplevel_manager_v1_create(server.wl_display);
	server.lock_manager = wlr_session_lock_manager_v1_create(server.wl_display);
	server.new_lock.notify = server_new_lock;
	wl_signal_add(&server.lock_manager->events.new_lock, &server.new_lock);
	server.idle_notifier = wlr_idle_notifier_v1_create(server.wl_display);
	server.inhibit_manager = wlr_idle_inhibit_v1_create(server.wl_display);
	server.new_inhibitor.notify = server_new_inhibitor;
	wl_signal_add(&server.inhibit_manager->events.new_inhibitor,
		&server.new_inhibitor);

	/*
	 * Creates a cursor, which is a wlroots utility for tracking the cursor
	 * image shown on screen.
	 */
	server.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server.cursor, server.output_layout);

	/* Creates an xcursor manager, another wlroots utility which loads up
	 * Xcursor themes to source cursor images from and makes sure that cursor
	 * images are available at all scale factors on the screen (necessary for
	 * HiDPI support). */
	server.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);

	/*
	 * wlr_cursor *only* displays an image on screen. It does not move around
	 * when the pointer moves. However, we can attach input devices to it, and
	 * it will generate aggregate events for all of them. In these events, we
	 * can choose how we want to process them, forwarding them to clients and
	 * moving the cursor around. More detail on this process is described in
	 * https://drewdevault.com/2018/07/17/Input-handling-in-wlroots.html.
	 *
	 * And more comments are sprinkled throughout the notify functions above.
	 */
	server.cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server.cursor_motion.notify = server_cursor_motion;
	wl_signal_add(&server.cursor->events.motion, &server.cursor_motion);
	server.cursor_motion_absolute.notify = server_cursor_motion_absolute;
	wl_signal_add(&server.cursor->events.motion_absolute,
			&server.cursor_motion_absolute);
	server.cursor_button.notify = server_cursor_button;
	wl_signal_add(&server.cursor->events.button, &server.cursor_button);
	server.cursor_axis.notify = server_cursor_axis;
	wl_signal_add(&server.cursor->events.axis, &server.cursor_axis);
	server.cursor_frame.notify = server_cursor_frame;
	wl_signal_add(&server.cursor->events.frame, &server.cursor_frame);

	/*
	 * Configures a seat, which is a single "seat" at which a user sits and
	 * operates the computer. This conceptually includes up to one keyboard,
	 * pointer, touch, and drawing tablet device. We also rig up a listener to
	 * let us know when new input devices are available on the backend.
	 */
	wl_list_init(&server.keyboards);
	server.new_input.notify = server_new_input;
	wl_signal_add(&server.backend->events.new_input, &server.new_input);
	server.seat = wlr_seat_create(server.wl_display, "seat0");
	server.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&server.seat->events.request_set_cursor,
			&server.request_cursor);
	server.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&server.seat->events.request_set_selection,
			&server.request_set_selection);

	/* Add a Unix socket to the Wayland display. */
	const char *socket = wl_display_add_socket_auto(server.wl_display);
	if (!socket) {
		server_forget_gpus(&server);
		wlr_backend_destroy(server.backend);
		return 1;
	}

	/* Start the backend. This will enumerate outputs and inputs, become the DRM
	 * master, etc */
	if (!wlr_backend_start(server.backend)) {
		server_forget_gpus(&server);
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.wl_display);
		return 1;
	}

	/* Set the WAYLAND_DISPLAY environment variable to our socket and run the
	 * startup command if requested. */
	setenv("WAYLAND_DISPLAY", socket, true);
	if (startup_cmd) {
		if (fork() == 0) {
			execl("/bin/sh", "/bin/sh", "-c", startup_cmd, (void *)NULL);
		}
	}
	/* Run the Wayland event loop. This does not return until you exit the
	 * compositor. Starting the backend rigged up all of the necessary event
	 * loop configuration to listen to libinput events, DRM events, generate
	 * frame events at the refresh rate, and so on. */
	wlr_log(WLR_INFO, "Running Wayland compositor on WAYLAND_DISPLAY=%s",
			socket);
	wl_display_run(server.wl_display);


	/* Once wl_display_run returns, we destroy all clients then shut down the
	 * server. */
	wl_display_destroy_clients(server.wl_display);

	wl_list_remove(&server.new_xdg_toplevel.link);
	wl_list_remove(&server.new_xdg_popup.link);
	wl_list_remove(&server.new_layer_surface.link);
	wl_list_remove(&server.new_decoration.link);
	wl_list_remove(&server.new_lock.link);
	wl_list_remove(&server.new_inhibitor.link);

	wl_list_remove(&server.cursor_motion.link);
	wl_list_remove(&server.cursor_motion_absolute.link);
	wl_list_remove(&server.cursor_button.link);
	wl_list_remove(&server.cursor_axis.link);
	wl_list_remove(&server.cursor_frame.link);

	wl_list_remove(&server.new_input.link);
	wl_list_remove(&server.request_cursor.link);
	wl_list_remove(&server.request_set_selection.link);

	wl_list_remove(&server.new_output.link);

	/* PerkinsOS: destroying the scene frees every node in it, our
	 * wallpaper rectangles included. The screens are destroyed after
	 * that, by wlr_backend_destroy(), and output_destroy() must not
	 * destroy their rectangles a second time. */
	struct tinywl_output *output;
	wl_list_for_each(output, &server.outputs, link) {
		output->wallpaper = NULL;
	}
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.cursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	server_forget_gpus(&server);
	wlr_backend_destroy(server.backend);
	wl_display_destroy(server.wl_display);
	return 0;
}
