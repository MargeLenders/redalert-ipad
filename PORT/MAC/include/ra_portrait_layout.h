#ifndef RA_PORTRAIT_LAYOUT_H
#define RA_PORTRAIT_LAYOUT_H

#include <stdlib.h>
#include <string.h>
#include "ra_aspect_viewport.h"

#define RA_PORTRAIT_CANVAS_W 480
#define RA_PORTRAIT_CANVAS_H 640
#define RA_ENGINE_CANVAS_W   640
#define RA_ENGINE_CANVAS_H   400
#define RA_PORTRAIT_MAX_BUFFER_H 1200

struct RAPortraitRect {
	int x;
	int y;
	int w;
	int h;
};

static inline int RAPortrait_RectContains(struct RAPortraitRect const *r, int x, int y)
{
	return (r && x >= r->x && x < (r->x + r->w) && y >= r->y && y < (r->y + r->h)) ? 1 : 0;
}

static inline int RAPortrait_IsActive(int target_w, int target_h)
{
	char const *env = getenv("RA_PORTRAIT");
	if (env && env[0]) {
		if (strcmp(env, "0") == 0 || strcmp(env, "false") == 0 || strcmp(env, "FALSE") == 0 ||
		    strcmp(env, "no") == 0 || strcmp(env, "NO") == 0 || strcmp(env, "force_landscape") == 0) {
			return 0;
		}
		if (strcmp(env, "force_portrait") == 0) {
			return 1;
		}
	}
	char const *orient = getenv("RA_IOS_ORIENTATION");
	if (orient && orient[0]) {
		if (strcmp(orient, "force_portrait") == 0) {
			return 1;
		}
		if (strcmp(orient, "force_landscape") == 0) {
			return 0;
		}
	}
	return (target_h > target_w) ? 1 : 0;
}

enum RAPortraitSwipeResult {
	RA_PORTRAIT_SWIPE_NONE = 0,
	RA_PORTRAIT_SWIPE_BUILDINGS_UP,
	RA_PORTRAIT_SWIPE_BUILDINGS_DOWN,
	RA_PORTRAIT_SWIPE_UNITS_UP,
	RA_PORTRAIT_SWIPE_UNITS_DOWN
};

struct RAPortraitSubRects {
	int canvas_w;
	int canvas_h;

	/* Top bar regions */
	struct RAPortraitRect top_bar_dst;
	struct RAPortraitRect top_options_src;
	struct RAPortraitRect top_options_dst;
	struct RAPortraitRect top_timer_src;
	struct RAPortraitRect top_timer_dst;
	struct RAPortraitRect top_credits_src;
	struct RAPortraitRect top_credits_dst;

	/* Main tactical map */
	struct RAPortraitRect tactical_src;
	struct RAPortraitRect tactical_dst;

	/* Mobile touch HUD tactical bar */
	struct RAPortraitRect hud_bar_dst;

	/* Bottom control deck */
	struct RAPortraitRect deck_dst;

	/* Radar minimap */
	struct RAPortraitRect radar_src;
	struct RAPortraitRect radar_dst;

	/* Power bar */
	struct RAPortraitRect power_src;
	struct RAPortraitRect power_dst;

	/* Action buttons (0: Sell $, 1: Repair wrench, 2: Zoom globe) */
	struct RAPortraitRect action_src[3];
	struct RAPortraitRect action_dst[3];

	/* Cameo strips: row 0 = Buildings, row 1 = Units */
	struct RAPortraitRect strip_dst[2];
	struct RAPortraitRect cameo_src[2][4];
	struct RAPortraitRect cameo_dst[2][4];
	struct RAPortraitRect scroll_src[2][2]; /* [row][0: top (right >), 1: bottom (left <)] */
	struct RAPortraitRect scroll_dst[2][2];
};

struct RAPortraitLayout {
	int active;
	RAAspectViewport viewport;
	struct RAPortraitSubRects rects;
};

static inline void RAPortrait_ComputeSubRects(struct RAPortraitSubRects *r, int target_w, int target_h)
{
	if (!r) return;
	memset(r, 0, sizeof(*r));

	int cw = RA_PORTRAIT_CANVAS_W;
	int ch = (target_w > 0 && target_h > 0) ? (int)(((long long)target_h * cw) / target_w) : RA_PORTRAIT_CANVAS_H;
	if (ch < RA_PORTRAIT_CANVAS_H) {
		ch = RA_PORTRAIT_CANVAS_H;
	}
	r->canvas_w = cw;
	r->canvas_h = ch;

	/* Dynamic tactical height: fills the vertical space between top bar (20) and deck (162) */
	int avail_h = ch - 20 - 162;
	int num_cells = avail_h / 24;
	if (num_cells < 16) {
		num_cells = 16;
	}
	int tactical_h = num_cells * 24;

	/* 1. Top bar: pinned to top of screen (height 20 px) */
	r->top_bar_dst = (struct RAPortraitRect){0, 0, cw, 20};

	/* Options menu area: engine (0, 0, 160, 16) -> portrait (0, 0, 160, 20) */
	r->top_options_src = (struct RAPortraitRect){0, 0, 160, 16};
	r->top_options_dst = (struct RAPortraitRect){0, 0, 160, 20};

	/* Mission timer area: engine (320, 0, 160, 16) -> portrait (160, 0, 160, 20) */
	r->top_timer_src = (struct RAPortraitRect){320, 0, 160, 16};
	r->top_timer_dst = (struct RAPortraitRect){160, 0, 160, 20};

	/* Credits counter: engine (480, 0, 160, 16) -> portrait (320, 0, 160, 20) */
	r->top_credits_src = (struct RAPortraitRect){480, 0, 160, 16};
	r->top_credits_dst = (struct RAPortraitRect){320, 0, 160, 20};

	/* 2. Main tactical viewport: exact 1:1 pixel aspect ratio (480 x tactical_h) */
	r->tactical_src = (struct RAPortraitRect){0, 16, 480, tactical_h};
	r->tactical_dst = (struct RAPortraitRect){0, 20, cw, tactical_h};

	/* 3. Bottom control deck: placed directly below tactical map, fills down to canvas bottom */
	int deck_y = 20 + tactical_h;
	int deck_h = ch - deck_y;
	if (deck_h < 162) {
		deck_h = 162;
	}
	r->deck_dst = (struct RAPortraitRect){0, deck_y, cw, deck_h};

	/* 3A. Pure Radar minimap: without outer frame: engine (486, 21, 146, 130) -> portrait (6, deck_y + 4, 132, 118) */
	r->radar_src = (struct RAPortraitRect){486, 21, 146, 130};
	r->radar_dst = (struct RAPortraitRect){6, deck_y + 4, 132, 118};

	/* 3B. Action buttons horizontal plate directly below pure radar: */
	/* Button 1: Repair wrench -> engine (498, 150, 44, 26), dst (6, deck_y + 126, 44, 26) */
	r->action_src[1] = (struct RAPortraitRect){498, 150, 44, 26};
	r->action_dst[1] = (struct RAPortraitRect){6, deck_y + 126, 44, 26};

	/* Button 0: Sell $ -> engine (543, 150, 44, 26), dst (50, deck_y + 126, 44, 26) */
	r->action_src[0] = (struct RAPortraitRect){543, 150, 44, 26};
	r->action_dst[0] = (struct RAPortraitRect){50, deck_y + 126, 44, 26};

	/* Button 2: Zoom globe -> engine (588, 150, 44, 26), dst (94, deck_y + 126, 44, 26) */
	r->action_src[2] = (struct RAPortraitRect){588, 150, 44, 26};
	r->action_dst[2] = (struct RAPortraitRect){94, deck_y + 126, 44, 26};

	/* 3C. Power bar: next to radar & action buttons: (140, deck_y + 4, 12, 148) */
	r->power_src = (struct RAPortraitRect){480, 176, 16, 204};
	r->power_dst = (struct RAPortraitRect){140, deck_y + 4, 12, 148};

	/* 3D. MobileTouchHUD horizontal bar on right side: (154, deck_y + 2, 324, 38) */
	r->hud_bar_dst = (struct RAPortraitRect){154, deck_y + 2, 324, 38};

	/* 3E. Row 0: Buildings Strip: card (158, deck_y + 44, 316, 52) */
	r->strip_dst[0] = (struct RAPortraitRect){158, deck_y + 44, 316, 52};
	for (int i = 0; i < 4; ++i) {
		r->cameo_src[0][i] = (struct RAPortraitRect){500, 180 + i * 48, 64, 48};
		r->cameo_dst[0][i] = (struct RAPortraitRect){168 + i * 64, deck_y + 46, 64, 48};
	}
	/* Stacked scroll buttons at right: Top (Right >) and Bottom (Left <) */
	r->scroll_src[0][0] = (struct RAPortraitRect){500, 373, 32, 24};
	r->scroll_dst[0][0] = (struct RAPortraitRect){428, deck_y + 46, 28, 24};
	r->scroll_src[0][1] = (struct RAPortraitRect){500, 373, 32, 24};
	r->scroll_dst[0][1] = (struct RAPortraitRect){428, deck_y + 70, 28, 24};

	/* 3F. Row 1: Units Strip: card (158, deck_y + 98, 316, 52) */
	r->strip_dst[1] = (struct RAPortraitRect){158, deck_y + 98, 316, 52};
	for (int i = 0; i < 4; ++i) {
		r->cameo_src[1][i] = (struct RAPortraitRect){570, 180 + i * 48, 64, 48};
		r->cameo_dst[1][i] = (struct RAPortraitRect){168 + i * 64, deck_y + 100, 64, 48};
	}
	/* Stacked scroll buttons at right: Top (Right >) and Bottom (Left <) */
	r->scroll_src[1][0] = (struct RAPortraitRect){570, 373, 32, 24};
	r->scroll_dst[1][0] = (struct RAPortraitRect){428, deck_y + 100, 28, 24};
	r->scroll_src[1][1] = (struct RAPortraitRect){570, 373, 32, 24};
	r->scroll_dst[1][1] = (struct RAPortraitRect){428, deck_y + 124, 28, 24};
}

static inline struct RAPortraitLayout RAPortrait_ComputeLayout(int target_w, int target_h)
{
	struct RAPortraitLayout layout;
	layout.active = RAPortrait_IsActive(target_w, target_h);
	if (layout.active) {
		layout.viewport = (RAAspectViewport){0, 0, target_w, target_h};
	} else {
		layout.viewport = RA_CalculateAspectViewport(RA_ENGINE_CANVAS_W, RA_ENGINE_CANVAS_H, target_w, target_h);
	}
	RAPortrait_ComputeSubRects(&layout.rects, target_w, target_h);
	return layout;
}

static inline int RAPortrait_MapScreenToLogical(
	struct RAPortraitLayout const *layout,
	int screen_x,
	int screen_y,
	int *logical_x,
	int *logical_y)
{
	if (!layout) {
		if (logical_x) *logical_x = 0;
		if (logical_y) *logical_y = 0;
		return 0;
	}

	if (!layout->active) {
		return RA_MapViewportPoint(layout->viewport, RA_ENGINE_CANVAS_W, RA_ENGINE_CANVAS_H, screen_x, screen_y, logical_x, logical_y);
	}

	int cw = (layout->rects.canvas_w > 0) ? layout->rects.canvas_w : RA_PORTRAIT_CANVAS_W;
	int ch = (layout->rects.canvas_h > 0) ? layout->rects.canvas_h : RA_PORTRAIT_CANVAS_H;
	int px = 0;
	int py = 0;
	if (!RA_MapViewportPoint(layout->viewport, cw, ch, screen_x, screen_y, &px, &py)) {
		if (logical_x) *logical_x = 0;
		if (logical_y) *logical_y = 0;
		return 0;
	}

	struct RAPortraitSubRects const *r = &layout->rects;

	/* Zone 1: Top Bar (py < r->tactical_dst.y) */
	if (py < r->tactical_dst.y) {
		if (px < 160) {
			/* Options button */
			if (logical_x) *logical_x = 40;
			if (logical_y) *logical_y = 8;
		} else if (px < 320) {
			/* Timer area */
			if (logical_x) *logical_x = 400;
			if (logical_y) *logical_y = 8;
		} else {
			/* Credits area */
			if (logical_x) *logical_x = 560;
			if (logical_y) *logical_y = 8;
		}
		return 1;
	}

	/* Zone 2: Main Tactical Viewport (tactical_dst.y <= py < deck_dst.y) */
	if (py < r->deck_dst.y) {
		int lx = px;
		int ly = r->tactical_src.y + ((py - r->tactical_dst.y) * r->tactical_src.h) / (r->tactical_dst.h > 0 ? r->tactical_dst.h : 1);

		/* Clamp away from edges to prevent accidental edge scrolling when tapping near borders */
		int max_ly = r->tactical_src.y + r->tactical_src.h - 2;
		lx = RA_ClampInt(lx, 1, 478);
		ly = RA_ClampInt(ly, 16, max_ly);

		if (logical_x) *logical_x = lx;
		if (logical_y) *logical_y = ly;
		return 1;
	}

	/* Zone 3: MobileTouchHUD Tactical Bar on right side */
	if (RAPortrait_RectContains(&r->hud_bar_dst, px, py)) {
		/* Handled by HUD controller; mapped to safe non-scrolling coordinate if queried */
		if (logical_x) *logical_x = 240;
		if (logical_y) *logical_y = 200;
		return 1;
	}

	/* Zone 4: Bottom Control Deck (py >= deck_dst.y) */
	/* 4A. Radar */
	if (RAPortrait_RectContains(&r->radar_dst, px, py)) {
		int lx = r->radar_src.x + ((px - r->radar_dst.x) * r->radar_src.w) / (r->radar_dst.w > 0 ? r->radar_dst.w : 1);
		int ly = r->radar_src.y + ((py - r->radar_dst.y) * r->radar_src.h) / (r->radar_dst.h > 0 ? r->radar_dst.h : 1);
		lx = RA_ClampInt(lx, r->radar_src.x, r->radar_src.x + r->radar_src.w - 2);
		ly = RA_ClampInt(ly, r->radar_src.y, r->radar_src.y + r->radar_src.h - 1);
		if (logical_x) *logical_x = lx;
		if (logical_y) *logical_y = ly;
		return 1;
	}

	/* 4B. Power Bar */
	if (RAPortrait_RectContains(&r->power_dst, px, py)) {
		int lx = 488;
		int ly = r->power_src.y + ((py - r->power_dst.y) * r->power_src.h) / (r->power_dst.h > 0 ? r->power_dst.h : 1);
		ly = RA_ClampInt(ly, r->power_src.y, r->power_src.y + r->power_src.h - 2);
		if (logical_x) *logical_x = lx;
		if (logical_y) *logical_y = ly;
		return 1;
	}

	/* 4C. Action Buttons (0: Sell $, 1: Repair wrench, 2: Zoom globe) */
	if (RAPortrait_RectContains(&r->action_dst[0], px, py)) {
		if (logical_x) *logical_x = 565; /* Center of SellButton (543..587, 150..176) */
		if (logical_y) *logical_y = 163;
		return 1;
	}
	if (RAPortrait_RectContains(&r->action_dst[1], px, py)) {
		if (logical_x) *logical_x = 520; /* Center of RepairButton (498..542, 150..176) */
		if (logical_y) *logical_y = 163;
		return 1;
	}
	if (RAPortrait_RectContains(&r->action_dst[2], px, py)) {
		if (logical_x) *logical_x = 610; /* Center of ZoomButton (588..632, 150..176) */
		if (logical_y) *logical_y = 163;
		return 1;
	}

	/* 4D. Row 0: Buildings Strip */
	for (int i = 0; i < 4; ++i) {
		if (RAPortrait_RectContains(&r->cameo_dst[0][i], px, py)) {
			/* Center of SelectButton[0][i]: X=500..563, Y=180 + i*48 */
			if (logical_x) *logical_x = 532;
			if (logical_y) *logical_y = 180 + i * 48 + 24;
			return 1;
		}
	}
	if (RAPortrait_RectContains(&r->scroll_dst[0][0], px, py)) {
		/* Top button (Right arrow >) advances: DownButton[0] center: X=532..563, Y=373..396 */
		if (logical_x) *logical_x = 548;
		if (logical_y) *logical_y = 384;
		return 1;
	}
	if (RAPortrait_RectContains(&r->scroll_dst[0][1], px, py)) {
		/* Bottom button (Left arrow <) rewinds: UpButton[0] center: X=500..531, Y=373..396 */
		if (logical_x) *logical_x = 516;
		if (logical_y) *logical_y = 384;
		return 1;
	}

	/* 4E. Row 1: Units Strip */
	for (int i = 0; i < 4; ++i) {
		if (RAPortrait_RectContains(&r->cameo_dst[1][i], px, py)) {
			/* Center of SelectButton[1][i]: X=570..633, Y=180 + i*48 */
			if (logical_x) *logical_x = 602;
			if (logical_y) *logical_y = 180 + i * 48 + 24;
			return 1;
		}
	}
	if (RAPortrait_RectContains(&r->scroll_dst[1][0], px, py)) {
		/* Top button (Right arrow >) advances: DownButton[1] center: X=602..633, Y=373..396 */
		if (logical_x) *logical_x = 618;
		if (logical_y) *logical_y = 384;
		return 1;
	}
	if (RAPortrait_RectContains(&r->scroll_dst[1][1], px, py)) {
		/* Bottom button (Left arrow <) rewinds: UpButton[1] center: X=570..601, Y=373..396 */
		if (logical_x) *logical_x = 586;
		if (logical_y) *logical_y = 384;
		return 1;
	}

	/* Default safe deck point */
	if (logical_x) *logical_x = 532;
	if (logical_y) *logical_y = 204;
	return 1;
}

static inline enum RAPortraitSwipeResult RAPortrait_DetectCameoSwipe(
	struct RAPortraitLayout const *layout,
	int start_screen_x,
	int start_screen_y,
	int delta_screen_x)
{
	if (!layout || !layout->active) {
		return RA_PORTRAIT_SWIPE_NONE;
	}

	int cw = (layout->rects.canvas_w > 0) ? layout->rects.canvas_w : RA_PORTRAIT_CANVAS_W;
	int ch = (layout->rects.canvas_h > 0) ? layout->rects.canvas_h : RA_PORTRAIT_CANVAS_H;
	int px = 0;
	int py = 0;
	if (!RA_MapViewportPoint(layout->viewport, cw, ch, start_screen_x, start_screen_y, &px, &py)) {
		return RA_PORTRAIT_SWIPE_NONE;
	}

	static const int min_swipe_px = 24;
	int scaled_delta = (int)(((long long)delta_screen_x * cw) / (layout->viewport.w > 0 ? layout->viewport.w : cw));

	struct RAPortraitSubRects const *r = &layout->rects;

	/* Buildings strip */
	if (RAPortrait_RectContains(&r->strip_dst[0], px, py)) {
		if (scaled_delta > min_swipe_px) {
			return RA_PORTRAIT_SWIPE_BUILDINGS_UP;
		} else if (scaled_delta < -min_swipe_px) {
			return RA_PORTRAIT_SWIPE_BUILDINGS_DOWN;
		}
	}

	/* Units strip */
	if (RAPortrait_RectContains(&r->strip_dst[1], px, py)) {
		if (scaled_delta > min_swipe_px) {
			return RA_PORTRAIT_SWIPE_UNITS_UP;
		} else if (scaled_delta < -min_swipe_px) {
			return RA_PORTRAIT_SWIPE_UNITS_DOWN;
		}
	}

	return RA_PORTRAIT_SWIPE_NONE;
}

#endif /* RA_PORTRAIT_LAYOUT_H */
