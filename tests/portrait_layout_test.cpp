#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ra_aspect_viewport.h"
#include "ra_portrait_layout.h"
#include "mobile_touch_hud.h"

static void test_portrait_activation(void)
{
	unsetenv("RA_PORTRAIT");
	/* Landscape orientation: not active */
	assert(RAPortrait_IsActive(640, 400) == 0);
	assert(RAPortrait_IsActive(1024, 768) == 0);
	assert(RAPortrait_IsActive(800, 600) == 0);

	/* Portrait orientation: active */
	assert(RAPortrait_IsActive(480, 640) == 1);
	assert(RAPortrait_IsActive(768, 1024) == 1);
	assert(RAPortrait_IsActive(390, 844) == 1);

	/* Env override */
	setenv("RA_PORTRAIT", "force_portrait", 1);
	assert(RAPortrait_IsActive(640, 400) == 1);
	setenv("RA_PORTRAIT", "force_landscape", 1);
	assert(RAPortrait_IsActive(480, 640) == 0);
	setenv("RA_PORTRAIT", "0", 1);
	assert(RAPortrait_IsActive(480, 640) == 0);
	setenv("RA_PORTRAIT", "1", 1);
	assert(RAPortrait_IsActive(640, 400) == 0);
	assert(RAPortrait_IsActive(480, 640) == 1);
	unsetenv("RA_PORTRAIT");
}

static void test_portrait_subrects(void)
{
	struct RAPortraitSubRects r;
	RAPortrait_ComputeSubRects(&r, 480, 640);

	/* Top bar: pinned to top (Y = 0..19), no top black band */
	assert(r.canvas_w == 480);
	assert(r.canvas_h == 640);
	assert(r.top_bar_dst.x == 0);
	assert(r.top_bar_dst.y == 0);
	assert(r.top_bar_dst.w == 480);
	assert(r.top_bar_dst.h == 20);
	assert(r.top_options_src.w == 160 && r.top_options_src.h == 16);
	assert(r.top_timer_src.x == 320 && r.top_timer_src.w == 160);
	assert(r.top_credits_src.x == 480 && r.top_credits_src.w == 160);

	/* Tactical map: dynamically extended to fill space between top bar and deck (19 cells = 456 px) */
	/* Exact 1:1 pixel aspect ratio (480x456) */
	assert(r.tactical_src.x == 0 && r.tactical_src.y == 16 && r.tactical_src.w == 480 && r.tactical_src.h == 456);
	assert(r.tactical_dst.x == 0 && r.tactical_dst.y == 20 && r.tactical_dst.w == 480 && r.tactical_dst.h == 456);

	/* Deck: placed right below tactical map (Y = 20 + 456 = 476, height = 640 - 476 = 164) */
	assert(r.deck_dst.y == 476 && r.deck_dst.h == 164);

	/* Tactical HUD */
	assert(r.hud_bar_dst.x == 154 && r.hud_bar_dst.y == 478 && r.hud_bar_dst.w == 324 && r.hud_bar_dst.h == 38);

	/* Radar minimap (pure radar) */
	assert(r.radar_src.x == 486 && r.radar_src.y == 21 && r.radar_src.w == 146 && r.radar_src.h == 130);
	assert(r.radar_dst.x == 6 && r.radar_dst.y == 480 && r.radar_dst.w == 132 && r.radar_dst.h == 118);

	/* Power bar */
	assert(r.power_src.x == 480 && r.power_src.y == 176 && r.power_src.w == 16 && r.power_src.h == 204);
	assert(r.power_dst.x == 140 && r.power_dst.y == 480 && r.power_dst.w == 12 && r.power_dst.h == 148);

	/* Action buttons */
	assert(r.action_dst[1].x == 6 && r.action_dst[1].y == 602 && r.action_dst[1].w == 44 && r.action_dst[1].h == 26);
	assert(r.action_dst[0].x == 50 && r.action_dst[0].y == 602 && r.action_dst[0].w == 44 && r.action_dst[0].h == 26);
	assert(r.action_dst[2].x == 94 && r.action_dst[2].y == 602 && r.action_dst[2].w == 44 && r.action_dst[2].h == 26);

	/* Cameos */
	for (int i = 0; i < 4; ++i) {
		assert(r.cameo_src[0][i].x == 500 && r.cameo_src[0][i].y == 180 + i * 48);
		assert(r.cameo_dst[0][i].x == 168 + i * 64 && r.cameo_dst[0][i].y == 522 && r.cameo_dst[0][i].w == 64 && r.cameo_dst[0][i].h == 48);
		assert(r.cameo_src[1][i].x == 570 && r.cameo_src[1][i].y == 180 + i * 48);
		assert(r.cameo_dst[1][i].x == 168 + i * 64 && r.cameo_dst[1][i].y == 576 && r.cameo_dst[1][i].w == 64 && r.cameo_dst[1][i].h == 48);
	}

	/* Scroll buttons */
	assert(r.scroll_src[0][0].x == 500 && r.scroll_src[0][0].y == 373);
	assert(r.scroll_dst[0][0].x == 428 && r.scroll_dst[0][0].y == 522 && r.scroll_dst[0][0].w == 28 && r.scroll_dst[0][0].h == 24);
	assert(r.scroll_src[0][1].x == 500 && r.scroll_src[0][1].y == 373);
	assert(r.scroll_dst[0][1].x == 428 && r.scroll_dst[0][1].y == 546 && r.scroll_dst[0][1].w == 28 && r.scroll_dst[0][1].h == 24);

	assert(r.scroll_src[1][0].x == 570 && r.scroll_src[1][0].y == 373);
	assert(r.scroll_dst[1][0].x == 428 && r.scroll_dst[1][0].y == 576 && r.scroll_dst[1][0].w == 28 && r.scroll_dst[1][0].h == 24);
	assert(r.scroll_src[1][1].x == 570 && r.scroll_src[1][1].y == 373);
	assert(r.scroll_dst[1][1].x == 428 && r.scroll_dst[1][1].y == 600 && r.scroll_dst[1][1].w == 28 && r.scroll_dst[1][1].h == 24);

	/* Dynamic viewport extension on elongated screen (e.g. iPad mini 1488x2266) */
	struct RAPortraitSubRects r_mini;
	RAPortrait_ComputeSubRects(&r_mini, 1488, 2266);
	assert(r_mini.canvas_w == 480);
	assert(r_mini.canvas_h == 730); /* (2266 * 480) / 1488 */
	assert(r_mini.top_bar_dst.y == 0);
	assert(r_mini.tactical_dst.y == 20);
	assert(r_mini.tactical_dst.h == 528); /* 22 cells * 24 px = 528 px! Real extra terrain rows! */
	assert(r_mini.deck_dst.y == 548); /* 20 + 528 */
	assert(r_mini.deck_dst.h == 182); /* 730 - 548 */
	assert(r_mini.radar_dst.y == 552); /* 548 + 4 */
	assert(r_mini.action_dst[1].y == 674); /* 548 + 126 */
}

static void test_portrait_coordinate_mapping(void)
{
	/* Perfect 1:1 canvas screen (480x640) */
	struct RAPortraitLayout layout = RAPortrait_ComputeLayout(480, 640);
	assert(layout.active == 1);
	assert(layout.viewport.x == 0 && layout.viewport.y == 0 && layout.viewport.w == 480 && layout.viewport.h == 640);

	int lx = 0, ly = 0;

	/* 1. Top Bar (y=0..19): Options click (px < 160) and Credits (px >= 320) */
	assert(RAPortrait_MapScreenToLogical(&layout, 20, 10, &lx, &ly) == 1);
	assert(lx == 40 && ly == 8);

	assert(RAPortrait_MapScreenToLogical(&layout, 460, 10, &lx, &ly) == 1);
	assert(lx == 560 && ly == 8);

	/* 2. Tactical Map (y=20..475): Center tap and edge safety */
	assert(RAPortrait_MapScreenToLogical(&layout, 240, 248, &lx, &ly) == 1);
	assert(lx == 240);
	assert(ly == 244); /* 16 + (248 - 20) */

	/* Corner tap on tactical map must not trigger edge scroll */
	assert(RAPortrait_MapScreenToLogical(&layout, 0, 20, &lx, &ly) == 1);
	assert(lx >= 1 && lx <= 478);
	assert(ly >= 16 && ly <= 470);

	/* Bottom of tactical map reaches full extended rows */
	assert(RAPortrait_MapScreenToLogical(&layout, 240, 470, &lx, &ly) == 1);
	assert(lx == 240);
	assert(ly == 16 + (470 - 20));

	/* 3. Pure Radar Minimap (y=480..597) */
	assert(RAPortrait_MapScreenToLogical(&layout, 6, 485, &lx, &ly) == 1);
	assert(lx >= 486 && lx <= 631);
	assert(ly >= 21 && ly <= 150);

	assert(RAPortrait_MapScreenToLogical(&layout, 65, 500, &lx, &ly) == 1);
	assert(lx >= 486 && lx <= 631);
	assert(ly >= 21 && ly <= 150);

	/* 4. Power Bar (y=480..627) */
	assert(RAPortrait_MapScreenToLogical(&layout, 142, 500, &lx, &ly) == 1);
	assert(lx == 488);
	assert(ly >= 176 && ly <= 378);

	/* 5. Action Buttons (y=602..627) */
	/* Repair (action 1) */
	assert(RAPortrait_MapScreenToLogical(&layout, 25, 615, &lx, &ly) == 1);
	assert(lx == 520 && ly == 163);

	/* Sell (action 0) */
	assert(RAPortrait_MapScreenToLogical(&layout, 70, 615, &lx, &ly) == 1);
	assert(lx == 565 && ly == 163);

	/* Zoom (action 2) */
	assert(RAPortrait_MapScreenToLogical(&layout, 115, 615, &lx, &ly) == 1);
	assert(lx == 610 && ly == 163);

	/* 6. Cameo Strip 0 (Buildings, y=522..569) */
	/* Slot 0 */
	assert(RAPortrait_MapScreenToLogical(&layout, 180, 535, &lx, &ly) == 1);
	assert(lx == 532 && ly == 204);

	/* Slot 1 */
	assert(RAPortrait_MapScreenToLogical(&layout, 250, 535, &lx, &ly) == 1);
	assert(lx == 532 && ly == 252);

	/* Slot 2 */
	assert(RAPortrait_MapScreenToLogical(&layout, 320, 535, &lx, &ly) == 1);
	assert(lx == 532 && ly == 300);

	/* Slot 3 */
	assert(RAPortrait_MapScreenToLogical(&layout, 380, 535, &lx, &ly) == 1);
	assert(lx == 532 && ly == 348);

	/* Top scroll (Right arrow >: advances) */
	assert(RAPortrait_MapScreenToLogical(&layout, 440, 530, &lx, &ly) == 1);
	assert(lx == 548 && ly == 384);

	/* Bottom scroll (Left arrow <: rewinds) */
	assert(RAPortrait_MapScreenToLogical(&layout, 440, 555, &lx, &ly) == 1);
	assert(lx == 516 && ly == 384);

	/* 7. Cameo Strip 1 (Units, y=576..623) */
	/* Slot 0 */
	assert(RAPortrait_MapScreenToLogical(&layout, 180, 590, &lx, &ly) == 1);
	assert(lx == 602 && ly == 204);

	/* Slot 3 */
	assert(RAPortrait_MapScreenToLogical(&layout, 380, 590, &lx, &ly) == 1);
	assert(lx == 602 && ly == 348);

	/* Top scroll (Right arrow >: advances) */
	assert(RAPortrait_MapScreenToLogical(&layout, 440, 585, &lx, &ly) == 1);
	assert(lx == 618 && ly == 384);

	/* Bottom scroll (Left arrow <: rewinds) */
	assert(RAPortrait_MapScreenToLogical(&layout, 440, 610, &lx, &ly) == 1);
	assert(lx == 586 && ly == 384);
}

static void test_portrait_cameo_swipe(void)
{
	struct RAPortraitLayout layout = RAPortrait_ComputeLayout(480, 640);

	/* Buildings row swipe */
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 535, 30) == RA_PORTRAIT_SWIPE_BUILDINGS_UP);
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 535, -30) == RA_PORTRAIT_SWIPE_BUILDINGS_DOWN);

	/* Units row swipe */
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 590, 30) == RA_PORTRAIT_SWIPE_UNITS_UP);
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 590, -30) == RA_PORTRAIT_SWIPE_UNITS_DOWN);

	/* Insufficient delta */
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 535, 10) == RA_PORTRAIT_SWIPE_NONE);
	assert(RAPortrait_DetectCameoSwipe(&layout, 250, 590, -8) == RA_PORTRAIT_SWIPE_NONE);

	/* Outside cameo rows */
	assert(RAPortrait_DetectCameoSwipe(&layout, 200, 200, 50) == RA_PORTRAIT_SWIPE_NONE);
}

static void test_mobile_touch_hud_portrait(void)
{
	MobileTouchHUD hud;
	MobileTouchHud_Init(&hud);
	assert(hud.is_portrait == 0);

	MobileTouchHud_SetPortrait(&hud, 1);
	assert(hud.is_portrait == 1);

	hud.deck_y = 441;

	int x, y, w, h;
	assert(MobileTouchHud_GetButtonRect(&hud, HUD_BTN_TOGGLE, &x, &y, &w, &h) == 1);
	assert(x == 156 && y == 448 && w == 26 && h == 28);

	assert(MobileTouchHud_GetButtonRect(&hud, HUD_BTN_FORCE_ATTACK, &x, &y, &w, &h) == 1);
	assert(x == 186 && y == 448 && w == 36 && h == 28);

	assert(MobileTouchHud_GetButtonRect(&hud, HUD_BTN_GROUP_1, &x, &y, &w, &h) == 1);
	assert(x == 226 && y == 448 && w == 36 && h == 28);

	assert(MobileTouchHud_GetButtonRect(&hud, HUD_BTN_STOP, &x, &y, &w, &h) == 1);
	assert(x == 386 && y == 448 && w == 36 && h == 28);

	assert(MobileTouchHud_GetButtonRect(&hud, HUD_BTN_SCATTER, &x, &y, &w, &h) == 1);
	assert(x == 426 && y == 448 && w == 36 && h == 28);

	/* Hit testing */
	assert(MobileTouchHud_HitTest(&hud, 195, 458) == HUD_BTN_FORCE_ATTACK);
	assert(MobileTouchHud_HitTest(&hud, 235, 458) == HUD_BTN_GROUP_1);
	assert(MobileTouchHud_HitTest(&hud, 395, 458) == HUD_BTN_STOP);
	assert(MobileTouchHud_HitTest(&hud, 435, 458) == HUD_BTN_SCATTER);
	assert(MobileTouchHud_HitTest(&hud, 50, 458) == HUD_BTN_NONE);
}

int main(void)
{
	test_portrait_activation();
	test_portrait_subrects();
	test_portrait_coordinate_mapping();
	test_portrait_cameo_swipe();
	test_mobile_touch_hud_portrait();
	printf("portrait_layout_test passed\n");
	return 0;
}
