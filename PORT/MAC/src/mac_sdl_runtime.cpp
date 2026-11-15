#include "mac_sdl.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../include/mac_sdl_runtime.h"
#include "mobile_key_message.h"
#include "mobile_pan.h"
#include "mobile_touch_gesture.h"
#include "mobile_touch_hud.h"
#include "mobile_touch_art.h"
#include "ra_aspect_viewport.h"
#include "ra_portrait_layout.h"
#include <mmsystem.h>

static SDL_Window *MacWindow = 0;
static SDL_Renderer *MacRenderer = 0;
static SDL_Texture *MacTexture = 0;
static uint32_t *MacFrame = 0;
static int MacFramePixels = 0;
static int MacWidth = 0;
static int MacHeight = 0;
static int MacLastPresentWidth = 0;
static int MacLastPresentHeight = 0;
static bool MacSDLReady = false;

static void mac_present_current_texture(int width, int height);
static bool MacQuitRequested = false;
static bool MacFullscreen = false;
static bool MacInGame = false;
static SDL_threadID MacMainThread = 0;
static uint32_t MacPalette[256];
static MSG MacMessageQueue[512];
static int MacMessageHead = 0;
static int MacMessageTail = 0;
static unsigned char MacKeyState[256];
static unsigned char MacToggleState[256];
static POINT MacMousePoint = {0, 0};
static bool MacUnmodifiedKeyDispatch = false;
static int MacKeyDispatchOverride = MOBILE_KEY_MOD_NONE;

#if defined(RA_MOBILE_TOUCH)
extern bool InMovie;
extern bool Debug_Unshroud;
#else
static bool InMovie = false;
#endif

#if defined(RA_MOBILE_TOUCH)
static MobileTouchHUD MobileHud;
static MobileTouchGesture MobileTouch;
static MobilePanState MobilePan;
static bool MobileTouchCursorHidden = true;
static bool MobilePointerDragCandidate = false;
static int MobilePointerDragStartX = 0;
static int MobilePointerDragStartY = 0;
static long long CameoSwipeFinger = 0;
static int CameoSwipeStartX = 0;
static int CameoSwipeStartY = 0;
static bool CameoSwipeActive = false;
#endif

LRESULT FAR PASCAL _export Windows_Procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

static uint32_t mac_argb(unsigned char red, unsigned char green, unsigned char blue)
{
	return 0xFF000000U | ((uint32_t)red << 16) | ((uint32_t)green << 8) | (uint32_t)blue;
}

static void mac_default_palette(void)
{
	for (int index = 0; index < 256; ++index) {
		MacPalette[index] = mac_argb((unsigned char)index, (unsigned char)index, (unsigned char)index);
	}
}

static DWORD mac_now_ms(void)
{
	return (DWORD)SDL_GetTicks();
}

static bool mac_fullscreen_env_requested(void)
{
	char const *value = getenv("RA_FULLSCREEN");
	if (!value || !value[0]) {
		return false;
	}
	return strcmp(value, "0") != 0 && strcmp(value, "false") != 0 && strcmp(value, "FALSE") != 0 &&
		strcmp(value, "no") != 0 && strcmp(value, "NO") != 0;
}

static LPARAM mac_pack_xy(int x, int y)
{
	return (LPARAM)(((y & 0xFFFF) << 16) | (x & 0xFFFF));
}

static RAAspectViewport mac_window_viewport(void)
{
	int window_w = MacWidth;
	int window_h = MacHeight;
	if (MacWindow) {
		SDL_GetWindowSize(MacWindow, &window_w, &window_h);
	}
	return RA_CalculateAspectViewport(MacWidth, MacHeight, window_w, window_h);
}

static RAAspectViewport mac_renderer_viewport(int source_w, int source_h)
{
	int output_w = source_w;
	int output_h = source_h;
	if (MacRenderer) {
		SDL_GetRendererOutputSize(MacRenderer, &output_w, &output_h);
	}
	return RA_CalculateAspectViewport(source_w, source_h, output_w, output_h);
}

static bool mac_to_logical_point(int *x, int *y)
{
	if (!x || !y || !MacWindow || MacWidth <= 0 || MacHeight <= 0) {
		return false;
	}
	int window_w = MacWidth;
	int window_h = MacHeight;
	SDL_GetWindowSize(MacWindow, &window_w, &window_h);
	if (window_w <= 0 || window_h <= 0) {
		return false;
	}

	if (RAPortrait_IsActive(window_w, window_h) && MacInGame && !InMovie) {
		struct RAPortraitLayout layout = RAPortrait_ComputeLayout(window_w, window_h);
		return RAPortrait_MapScreenToLogical(&layout, *x, *y, x, y) != 0;
	}

	RAAspectViewport viewport = mac_window_viewport();
	return RA_MapViewportPoint(viewport, MacWidth, MacHeight, *x, *y, x, y) != 0;
}

static BOOL mac_queue_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	int next = (MacMessageTail + 1) % (int)(sizeof(MacMessageQueue) / sizeof(MacMessageQueue[0]));
	if (next == MacMessageHead) {
		return FALSE;
	}
	MSG *msg = &MacMessageQueue[MacMessageTail];
	memset(msg, 0, sizeof(*msg));
	msg->hwnd = hwnd;
	msg->message = message;
	msg->wParam = wparam;
	msg->lParam = lparam;
	msg->time = mac_now_ms();
	msg->pt = MacMousePoint;
	MacMessageTail = next;
	return TRUE;
}

static void mac_queue_mouse_motion(int x, int y)
{
#if defined(RA_MOBILE_TOUCH)
	MobileTouchCursorHidden = false;
#endif
	MacMousePoint.x = x;
	MacMousePoint.y = y;
	mac_queue_message((HWND)(intptr_t)1, WM_MOUSEMOVE, 0, mac_pack_xy(x, y));
}

static void mac_queue_mouse_button_with_cursor(int vk, bool down, int x, int y, bool update_cursor)
{
	MacMousePoint.x = x;
	MacMousePoint.y = y;
#if defined(RA_MOBILE_TOUCH)
	if (vk == VK_LBUTTON && down) {
		MobilePointerDragCandidate = true;
		MobilePointerDragStartX = x;
		MobilePointerDragStartY = y;
	} else if (vk != VK_LBUTTON && down) {
		MobilePointerDragCandidate = false;
	}
#endif
	if (update_cursor) {
#if defined(RA_MOBILE_TOUCH)
		MobileTouchCursorHidden = false;
#endif
	}
	MacKeyState[vk & 0xFF] = down ? 1 : 0;
	UINT message = down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
	if (vk == VK_RBUTTON) {
		message = down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
	} else if (vk == VK_MBUTTON) {
		message = down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
	}
	mac_queue_message((HWND)(intptr_t)1, message, (WPARAM)vk, mac_pack_xy(x, y));
#if defined(RA_MOBILE_TOUCH)
	if (!update_cursor && !down) {
		MobileTouchCursorHidden = true;
	}
#endif
}

static void mac_queue_mouse_button(int vk, bool down, int x, int y)
{
	mac_queue_mouse_button_with_cursor(vk, down, x, y, true);
}

static void mac_queue_key_pulse(int vk)
{
	MacKeyState[vk & 0xFF] = 1;
	mac_queue_message((HWND)(intptr_t)1, WM_KEYDOWN, (WPARAM)vk, 0);
	MacKeyState[vk & 0xFF] = 0;
	mac_queue_message((HWND)(intptr_t)1, WM_KEYUP, (WPARAM)vk, 0);
}

static void mac_queue_modified_key_pulse(int vk, LPARAM lparam)
{
	MacKeyState[vk & 0xFF] = 1;
	mac_queue_message((HWND)(intptr_t)1, WM_KEYDOWN, (WPARAM)vk, lparam);
	MacKeyState[vk & 0xFF] = 0;
	mac_queue_message((HWND)(intptr_t)1, WM_KEYUP, (WPARAM)vk, lparam);
}

static void mac_queue_unmodified_key_pulse(int vk)
{
	mac_queue_modified_key_pulse(vk, MOBILE_KEY_UNMODIFIED_LPARAM);
}

static int mac_pop_message(MSG *msg, bool remove)
{
	if (MacMessageHead == MacMessageTail) {
		return FALSE;
	}
	if (msg) {
		*msg = MacMessageQueue[MacMessageHead];
	}
	if (remove) {
		MacMessageHead = (MacMessageHead + 1) % (int)(sizeof(MacMessageQueue) / sizeof(MacMessageQueue[0]));
	}
	return TRUE;
}

static bool mac_has_pending_messages(void)
{
	return MacMessageHead != MacMessageTail;
}

#if defined(RA_MOBILE_TOUCH)
static void mobile_idle_delay(bool allow_idle_delay, bool saw_sdl_event)
{
	if (allow_idle_delay && !saw_sdl_event && !mac_has_pending_messages()) {
		SDL_Delay(1);
	}
}
#endif

static int mac_vk_from_sdl(SDL_Keycode key)
{
	if (key >= SDLK_a && key <= SDLK_z) {
		return 'A' + (int)(key - SDLK_a);
	}
	if (key >= SDLK_0 && key <= SDLK_9) {
		return '0' + (int)(key - SDLK_0);
	}
	if (key >= SDLK_F1 && key <= SDLK_F12) {
		return VK_F1 + (int)(key - SDLK_F1);
	}

	switch (key) {
		case SDLK_RETURN: return VK_RETURN;
		case SDLK_KP_ENTER: return VK_RETURN;
		case SDLK_ESCAPE: return VK_ESCAPE;
		case SDLK_SPACE: return VK_SPACE;
		case SDLK_BACKSPACE: return VK_BACK;
		case SDLK_TAB: return VK_TAB;
		case SDLK_INSERT: return VK_INSERT;
		case SDLK_DELETE: return VK_DELETE;
		case SDLK_HOME: return VK_HOME;
		case SDLK_END: return VK_END;
		case SDLK_PAGEUP: return VK_PRIOR;
		case SDLK_PAGEDOWN: return VK_NEXT;
		case SDLK_LEFT: return VK_LEFT;
		case SDLK_RIGHT: return VK_RIGHT;
		case SDLK_UP: return VK_UP;
		case SDLK_DOWN: return VK_DOWN;
		case SDLK_PAUSE: return VK_PAUSE;
		case SDLK_CAPSLOCK: return VK_CAPITAL;
		case SDLK_NUMLOCKCLEAR: return VK_NUMLOCK;
		case SDLK_KP_0: return VK_NUMPAD0;
		case SDLK_KP_1: return VK_NUMPAD1;
		case SDLK_KP_2: return VK_NUMPAD2;
		case SDLK_KP_3: return VK_NUMPAD3;
		case SDLK_KP_4: return VK_NUMPAD4;
		case SDLK_KP_5: return VK_NUMPAD5;
		case SDLK_KP_6: return VK_NUMPAD6;
		case SDLK_KP_7: return VK_NUMPAD7;
		case SDLK_KP_8: return VK_NUMPAD8;
		case SDLK_KP_9: return VK_NUMPAD9;
		case SDLK_KP_MULTIPLY: return VK_MULTIPLY;
		case SDLK_KP_PLUS: return VK_ADD;
		case SDLK_KP_MINUS: return VK_SUBTRACT;
		case SDLK_KP_PERIOD: return VK_DECIMAL;
		case SDLK_KP_DIVIDE: return VK_DIVIDE;
		case SDLK_SEMICOLON: return VK_NONE_BA;
		case SDLK_EQUALS: return VK_NONE_BB;
		case SDLK_COMMA: return VK_NONE_BC;
		case SDLK_MINUS: return VK_NONE_BD;
		case SDLK_PERIOD: return VK_NONE_BE;
		case SDLK_SLASH: return VK_NONE_BF;
		case SDLK_BACKQUOTE: return VK_NONE_C0;
		case SDLK_LEFTBRACKET: return VK_NONE_DB;
		case SDLK_BACKSLASH: return VK_NONE_DC;
		case SDLK_RIGHTBRACKET: return VK_NONE_DD;
		case SDLK_QUOTE: return VK_NONE_DE;
		case SDLK_LSHIFT:
		case SDLK_RSHIFT: return VK_SHIFT;
		case SDLK_LCTRL:
		case SDLK_RCTRL: return VK_CONTROL;
		case SDLK_LALT:
		case SDLK_RALT:
		case SDLK_LGUI:
		case SDLK_RGUI: return VK_MENU;
		default: break;
	}
	return 0;
}

static int mac_vk_from_char(char ch)
{
	if (ch >= 'a' && ch <= 'z') return 'A' + (int)(ch - 'a');
	if (ch >= 'A' && ch <= 'Z') return (int)(unsigned char)ch;
	if (ch >= '0' && ch <= '9') return (int)(unsigned char)ch;
	switch (ch) {
		case ' ': return VK_SPACE;
		case '\r':
		case '\n': return VK_RETURN;
		case '\b': return VK_BACK;
		case '\t': return VK_TAB;
		case '-':
		case '_': return VK_NONE_BD;
		case '.': return VK_NONE_BE;
		case ',': return VK_NONE_BC;
		case '/': return VK_NONE_BF;
		case ';':
		case ':': return VK_NONE_BA;
		case '=':
		case '+': return VK_NONE_BB;
		default: return 0;
	}
}

static void mac_update_modifier_state(void)
{
	SDL_Keymod mods = SDL_GetModState();
	MacKeyState[VK_SHIFT] = (mods & KMOD_SHIFT) ? 1 : 0;
	MacKeyState[VK_CONTROL] = (mods & KMOD_CTRL) ? 1 : 0;
	MacKeyState[VK_MENU] = (mods & KMOD_ALT) ? 1 : 0;
	MacToggleState[VK_CAPITAL] = (mods & KMOD_CAPS) ? 1 : 0;
	MacToggleState[VK_NUMLOCK] = (mods & KMOD_NUM) ? 1 : 0;
}

static bool mac_state_down(BYTE const *state, int key)
{
	if (state) {
		return (state[key & 0xFF] & 0x80) != 0;
	}
	return MacKeyState[key & 0xFF] != 0;
}

static bool mac_state_toggled(BYTE const *state, int key)
{
	if (state) {
		return (state[key & 0xFF] & 0x09) != 0;
	}
	return MacToggleState[key & 0xFF] != 0;
}

static int mac_write_ascii(LPWORD out, unsigned char ch)
{
	if (!out) {
		return 0;
	}
	*out = (WORD)ch;
	return 1;
}

static int mac_ascii_from_vk(UINT virt_key, BYTE const *state, LPWORD out)
{
	virt_key &= 0xFF;
	bool shift = mac_state_down(state, VK_SHIFT);
	bool caps = mac_state_toggled(state, VK_CAPITAL);

	if (virt_key >= 'A' && virt_key <= 'Z') {
		unsigned char base = (unsigned char)('a' + (virt_key - 'A'));
		if (shift ^ caps) {
			base = (unsigned char)('A' + (virt_key - 'A'));
		}
		return mac_write_ascii(out, base);
	}

	if (virt_key >= '0' && virt_key <= '9') {
		static const char shifted[] = ")!@#$%^&*(";
		unsigned char ch = shift ? (unsigned char)shifted[virt_key - '0'] : (unsigned char)virt_key;
		return mac_write_ascii(out, ch);
	}

	if (virt_key >= VK_NUMPAD0 && virt_key <= VK_NUMPAD9) {
		return mac_write_ascii(out, (unsigned char)('0' + (virt_key - VK_NUMPAD0)));
	}

	switch (virt_key) {
		case VK_SPACE: return mac_write_ascii(out, ' ');
		case VK_TAB: return mac_write_ascii(out, '\t');
		case VK_RETURN: return mac_write_ascii(out, '\r');
		case VK_BACK: return mac_write_ascii(out, '\b');
		case VK_MULTIPLY: return mac_write_ascii(out, '*');
		case VK_ADD: return mac_write_ascii(out, '+');
		case VK_SEPARATOR: return mac_write_ascii(out, ',');
		case VK_SUBTRACT: return mac_write_ascii(out, '-');
		case VK_DECIMAL: return mac_write_ascii(out, '.');
		case VK_DIVIDE: return mac_write_ascii(out, '/');
		case VK_NONE_BA: return mac_write_ascii(out, shift ? ':' : ';');
		case VK_NONE_BB: return mac_write_ascii(out, shift ? '+' : '=');
		case VK_NONE_BC: return mac_write_ascii(out, shift ? '<' : ',');
		case VK_NONE_BD: return mac_write_ascii(out, shift ? '_' : '-');
		case VK_NONE_BE: return mac_write_ascii(out, shift ? '>' : '.');
		case VK_NONE_BF: return mac_write_ascii(out, shift ? '?' : '/');
		case VK_NONE_C0: return mac_write_ascii(out, shift ? '~' : '`');
		case VK_NONE_DB: return mac_write_ascii(out, shift ? '{' : '[');
		case VK_NONE_DC: return mac_write_ascii(out, shift ? '|' : '\\');
		case VK_NONE_DD: return mac_write_ascii(out, shift ? '}' : ']');
		case VK_NONE_DE: return mac_write_ascii(out, shift ? '"' : '\'');
		default: return 0;
	}
}

static int mac_vk_from_button(unsigned char button)
{
	switch (button) {
		case SDL_BUTTON_LEFT: return VK_LBUTTON;
		case SDL_BUTTON_RIGHT: return VK_RBUTTON;
		case SDL_BUTTON_MIDDLE: return VK_MBUTTON;
		default: return 0;
	}
}

#if defined(RA_MOBILE_TOUCH)
static bool mobile_logical_point(float normalized_x, float normalized_y, int *logical_x, int *logical_y)
{
	if (!MacWindow || MacWidth <= 0 || MacHeight <= 0) {
		if (logical_x) *logical_x = 0;
		if (logical_y) *logical_y = 0;
		return false;
	}

	int window_w = MacWidth;
	int window_h = MacHeight;
	SDL_GetWindowSize(MacWindow, &window_w, &window_h);
	if (window_w <= 0 || window_h <= 0) {
		if (logical_x) *logical_x = 0;
		if (logical_y) *logical_y = 0;
		return false;
	}

	int screen_x = (int)(normalized_x * (float)window_w);
	int screen_y = (int)(normalized_y * (float)window_h);
	screen_x = RA_ClampInt(screen_x, 0, window_w - 1);
	screen_y = RA_ClampInt(screen_y, 0, window_h - 1);

	if (RAPortrait_IsActive(window_w, window_h) && MacInGame && !InMovie) {
		struct RAPortraitLayout layout = RAPortrait_ComputeLayout(window_w, window_h);
		return RAPortrait_MapScreenToLogical(&layout, screen_x, screen_y, logical_x, logical_y) != 0;
	}

	RAAspectViewport viewport = RA_CalculateAspectViewport(MacWidth, MacHeight, window_w, window_h);
	return RA_MapViewportPoint(viewport, MacWidth, MacHeight, screen_x, screen_y, logical_x, logical_y) != 0;
}

static bool mobile_canvas_point(float normalized_x, float normalized_y, int *canvas_x, int *canvas_y)
{
	if (!MacWindow || MacWidth <= 0 || MacHeight <= 0) {
		if (canvas_x) *canvas_x = 0;
		if (canvas_y) *canvas_y = 0;
		return false;
	}

	int window_w = MacWidth;
	int window_h = MacHeight;
	SDL_GetWindowSize(MacWindow, &window_w, &window_h);
	if (window_w <= 0 || window_h <= 0) {
		if (canvas_x) *canvas_x = 0;
		if (canvas_y) *canvas_y = 0;
		return false;
	}

	int screen_x = (int)(normalized_x * (float)window_w);
	int screen_y = (int)(normalized_y * (float)window_h);
	screen_x = RA_ClampInt(screen_x, 0, window_w - 1);
	screen_y = RA_ClampInt(screen_y, 0, window_h - 1);

	if (RAPortrait_IsActive(window_w, window_h)) {
		struct RAPortraitLayout layout = RAPortrait_ComputeLayout(window_w, window_h);
		int cw = (layout.rects.canvas_w > 0) ? layout.rects.canvas_w : RA_PORTRAIT_CANVAS_W;
		int ch = (layout.rects.canvas_h > 0) ? layout.rects.canvas_h : RA_PORTRAIT_CANVAS_H;
		return RA_MapViewportPoint(layout.viewport, cw, ch, screen_x, screen_y, canvas_x, canvas_y) != 0;
	}
	RAAspectViewport viewport = RA_CalculateAspectViewport(MacWidth, MacHeight, window_w, window_h);
	return RA_MapViewportPoint(viewport, MacWidth, MacHeight, screen_x, screen_y, canvas_x, canvas_y) != 0;
}

static void mobile_emit_pan_key(void *, int vk)
{
	MobileTouchGesture_NotifyPan(&MobileTouch);
	mac_queue_unmodified_key_pulse(vk);
}

static void mobile_emit_pan(float dx, float dy)
{
	int w = MacWidth;
	int h = MacHeight;
	if (MobileHud.is_portrait) {
		w = RA_PORTRAIT_CANVAS_W;
		h = RA_PORTRAIT_CANVAS_H;
	}
	MobilePan_EmitFingerDelta(&MobilePan, dx, dy, w, h, mobile_emit_pan_key, 0);
}

static void mobile_apply_hud_action(MobileTouchHudAction const *action)
{
	if (!action) return;
	switch (action->type) {
		case HUD_ACTION_FORCE_ATTACK_CHANGED:
			MacKeyState[VK_CONTROL] = MobileTouchHud_IsForceAttackActive(&MobileHud) ? 1 : 0;
			break;
		case HUD_ACTION_GROUP_SELECT:
			mac_queue_modified_key_pulse(action->vk, MOBILE_KEY_UNMODIFIED_LPARAM);
			break;
		case HUD_ACTION_GROUP_ASSIGN:
			mac_queue_modified_key_pulse(action->vk, MOBILE_KEY_FORCE_CTRL_LPARAM);
			break;
		case HUD_ACTION_GROUP_CENTER:
			mac_queue_modified_key_pulse(action->vk, MOBILE_KEY_FORCE_ALT_LPARAM);
			break;
		case HUD_ACTION_KEY_PULSE:
			mac_queue_modified_key_pulse(action->vk, MOBILE_KEY_UNMODIFIED_LPARAM);
			break;
		case HUD_ACTION_NONE:
		default:
			break;
	}
}

static void mobile_queue_touch_output(MobileTouchGestureOutput const *out)
{
	if (!out) {
		return;
	}
	for (int index = 0; index < out->count; ++index) {
		MobileTouchGestureEvent const *touch_event = &out->events[index];
		switch (touch_event->type) {
			case MOBILE_TOUCH_MOUSE_MOVE:
				mac_queue_mouse_motion(touch_event->x, touch_event->y);
				break;
			case MOBILE_TOUCH_LEFT_DOWN:
				mac_queue_mouse_button_with_cursor(VK_LBUTTON, true, touch_event->x, touch_event->y, touch_event->update_cursor != 0);
				break;
			case MOBILE_TOUCH_LEFT_UP:
				mac_queue_mouse_button_with_cursor(VK_LBUTTON, false, touch_event->x, touch_event->y, touch_event->update_cursor != 0);
				if (MobileHud.force_attack_latched) {
					MobileTouchHudAction hud_action;
					MobileTouchHud_OnAttackFired(&MobileHud, &hud_action);
					mobile_apply_hud_action(&hud_action);
				}
				break;
			case MOBILE_TOUCH_RIGHT_DOWN:
				mac_queue_mouse_button_with_cursor(VK_RBUTTON, true, touch_event->x, touch_event->y, touch_event->update_cursor != 0);
				break;
			case MOBILE_TOUCH_RIGHT_UP:
				mac_queue_mouse_button_with_cursor(VK_RBUTTON, false, touch_event->x, touch_event->y, touch_event->update_cursor != 0);
				if (MobileHud.force_attack_latched) {
					MobileTouchHudAction hud_action;
					MobileTouchHud_Cancel(&MobileHud, &hud_action);
					mobile_apply_hud_action(&hud_action);
				}
				break;
		}
	}
}

static void mobile_maybe_send_long_press(void)
{
	MobileTouchGestureOutput out;
	MobileTouchGesture_Update(&MobileTouch, mac_now_ms(), &out);
	mobile_queue_touch_output(&out);
}
#endif

static void mac_destroy_video_objects(void)
{
	if (MacTexture) {
		SDL_DestroyTexture(MacTexture);
		MacTexture = 0;
	}
	if (MacRenderer) {
		SDL_DestroyRenderer(MacRenderer);
		MacRenderer = 0;
	}
	if (MacWindow) {
		SDL_DestroyWindow(MacWindow);
		MacWindow = 0;
	}
	MacLastPresentWidth = 0;
	MacLastPresentHeight = 0;
}

bool MacSDL_SetFullscreen(bool enabled)
{
	MacFullscreen = enabled;
	if (!MacWindow) {
		return true;
	}
	if (SDL_SetWindowFullscreen(MacWindow, enabled ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
		return false;
	}
	MacFullscreen = enabled;
	return true;
}

bool MacSDL_GetFullscreen(void)
{
	return MacFullscreen;
}

bool MacSDL_SetMode(int width, int height)
{
	if (width <= 0 || height <= 0) {
		return false;
	}

	if (!MacSDLReady) {
		SDL_SetMainReady();
#if defined(RA_MOBILE_TOUCH)
		SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#else
		SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
#endif
		SDL_SetHint(SDL_HINT_RENDER_LOGICAL_SIZE_MODE, "letterbox");
#if defined(RA_IOS) || defined(RA_ANDROID)
		SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");
#endif
#if defined(RA_IOS)
		SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "1");
#endif
#if defined(RA_MOBILE_TOUCH)
		SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
		SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#endif
		if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
			return false;
		}
		MacSDLReady = true;
		MacMainThread = SDL_ThreadID();
		if (SDL_IsTextInputActive()) {
			SDL_StopTextInput();
		}
		mac_update_modifier_state();
		mac_default_palette();
#if defined(RA_MOBILE_TOUCH)
		MobileTouchGesture_Init(&MobileTouch);
		MobilePan_Init(&MobilePan);
		MobileTouchHud_Init(&MobileHud);
#endif
	}

	if (MacWindow && MacWidth == width && MacHeight == height) {
		if (mac_fullscreen_env_requested() && !MacFullscreen) {
			MacSDL_SetFullscreen(true);
		}
		return true;
	}

	mac_destroy_video_objects();
	MacWidth = width;
	MacHeight = height;

	if (mac_fullscreen_env_requested()) {
		MacFullscreen = true;
	}
	Uint32 window_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
#if defined(RA_MOBILE_TOUCH)
	window_flags |= SDL_WINDOW_BORDERLESS;
#endif
#if defined(RA_IOS)
	window_flags &= ~SDL_WINDOW_RESIZABLE;
#endif
	if (MacFullscreen) {
		window_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
	}
	int win_w = width;
	int win_h = height;
#if !defined(RA_IOS) && !defined(RA_ANDROID)
	if (RAPortrait_IsActive(0, 1)) {
		win_w = RA_PORTRAIT_CANVAS_W;
		win_h = RA_PORTRAIT_CANVAS_H;
	}
#endif
	MacWindow = SDL_CreateWindow("Command & Conquer: Red Alert", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, window_flags);
	if (!MacWindow) {
		return false;
	}

	Uint32 renderer_flags = SDL_RENDERER_SOFTWARE;
#if defined(RA_MOBILE_TOUCH)
	renderer_flags = SDL_RENDERER_ACCELERATED;
#endif
	MacRenderer = SDL_CreateRenderer(MacWindow, -1, renderer_flags);
	if (!MacRenderer) {
		mac_destroy_video_objects();
		return false;
	}

	SDL_RendererInfo renderer_info;
	if (SDL_GetRendererInfo(MacRenderer, &renderer_info) == 0) {
		SDL_Log("Red Alert renderer=%s flags=0x%08x", renderer_info.name ? renderer_info.name : "(unknown)", renderer_info.flags);
	}
	SDL_SetRenderDrawColor(MacRenderer, 0, 0, 0, 255);
	int tex_h = height < RA_PORTRAIT_MAX_BUFFER_H ? RA_PORTRAIT_MAX_BUFFER_H : height;
	MacTexture = SDL_CreateTexture(MacRenderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, tex_h);
	return MacTexture != 0;
}

void MacSDL_GetWindowSize(int *w, int *h)
{
	int width = MacWidth;
	int height = MacHeight;
	if (MacRenderer) {
		SDL_GetRendererOutputSize(MacRenderer, &width, &height);
	} else if (MacWindow) {
		SDL_GetWindowSize(MacWindow, &width, &height);
	}
	if (w) *w = width;
	if (h) *h = height;
}

void MacSDL_Shutdown(void)
{
	if (MacFrame) {
		free(MacFrame);
		MacFrame = 0;
		MacFramePixels = 0;
	}
	mac_destroy_video_objects();
	if (MacSDLReady) {
		SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_VIDEO);
		MacSDLReady = false;
		MacMainThread = 0;
	}
}

void MacSDL_SetPalette(PALETTEENTRY const *entries, int count)
{
	if (!entries) {
		return;
	}
	if (count > 256) {
		count = 256;
	}
	for (int index = 0; index < count; ++index) {
		MacPalette[index] = mac_argb(entries[index].peRed, entries[index].peGreen, entries[index].peBlue);
	}
}

static void mac_sdl_pump_events(bool allow_idle_delay)
{
	if (!MacSDLReady) {
		return;
	}
	if (MacMainThread && SDL_ThreadID() != MacMainThread) {
		return;
	}
	MacMM_PumpTimers();
	static int auto_start_checked = -1;
	if (auto_start_checked == -1) {
		char const *as_env = getenv("RA_AUTO_START_MISSION");
		auto_start_checked = (as_env && strcmp(as_env, "0") != 0 && strcmp(as_env, "false") != 0) ? 1 : 0;
	}
	if (auto_start_checked == 1) {
		static uint32_t last_action_ms = 0;
		static int step = 0;
		uint32_t now = mac_now_ms();
		if (InMovie) {
			if (now - last_action_ms > 400) {
				last_action_ms = now;
				mac_queue_key_pulse(VK_ESCAPE);
			}
		} else if (!MacInGame) {
			if (now - last_action_ms > 600) {
				last_action_ms = now;
				switch (step) {
					case 0:
					case 1:
						mac_queue_key_pulse(VK_DOWN);
						step++;
						break;
					case 2:
					case 3:
					case 4:
						mac_queue_key_pulse(VK_RETURN);
						step++;
						break;
					default:
						mac_queue_key_pulse(VK_RETURN);
						break;
				}
			}
		} else {
			static bool logged_ready = false;
			if (!logged_ready) {
				logged_ready = true;
				fprintf(stderr, "RA_PORTRAIT: IN_GAME_READY\n");
			}
#if defined(RA_MOBILE_TOUCH)
			char const *unshroud_env = getenv("RA_UNSHROUD");
			if (unshroud_env && strcmp(unshroud_env, "0") != 0) {
				Debug_Unshroud = true;
			}
#endif
			static int ingame_pulses = 0;
			if (ingame_pulses < 4 && (now - last_action_ms > 400)) {
				last_action_ms = now;
				ingame_pulses++;
				mac_queue_key_pulse(VK_RETURN);
			}
			char const *dialog_env = getenv("RA_OPEN_OPTIONS_DIALOG");
			static bool dialog_opened = false;
			if (dialog_env && strcmp(dialog_env, "0") != 0 && !dialog_opened && ingame_pulses >= 4 && (now - last_action_ms > 1200)) {
				dialog_opened = true;
				last_action_ms = now;
				mac_queue_key_pulse(VK_ESCAPE);
			}
		}
	}
#if defined(RA_MOBILE_TOUCH)
	mobile_maybe_send_long_press();
	if (!InMovie && !MacSDL_IsTextInputActive()) {
		MobileTouchHudAction hud_action;
		MobileTouchHud_Update(&MobileHud, mac_now_ms(), &hud_action);
		mobile_apply_hud_action(&hud_action);
	}
#endif
	SDL_Event event;
	bool saw_sdl_event = false;
	while (SDL_PollEvent(&event)) {
		saw_sdl_event = true;
		switch (event.type) {
			case SDL_QUIT:
				MacQuitRequested = true;
				mac_queue_message((HWND)(intptr_t)1, WM_DESTROY, 0, 0);
				break;

			case SDL_WINDOWEVENT:
				if (event.window.event == SDL_WINDOWEVENT_RESIZED ||
				    event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
				    event.window.event == SDL_WINDOWEVENT_EXPOSED) {
					if (MacRenderer && MacTexture && MacFrame && MacLastPresentWidth > 0 && MacLastPresentHeight > 0) {
						mac_present_current_texture(MacLastPresentWidth, MacLastPresentHeight);
					}
				}
				break;

			case SDL_MOUSEMOTION: {
				int x = event.motion.x;
				int y = event.motion.y;
				mac_to_logical_point(&x, &y);
				mac_queue_mouse_motion(x, y);
				break;
			}

			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP: {
				int vk = mac_vk_from_button(event.button.button);
				if (!vk) {
					break;
				}
				int x = event.button.x;
				int y = event.button.y;
				mac_to_logical_point(&x, &y);
				mac_queue_mouse_button(vk, event.type == SDL_MOUSEBUTTONDOWN, x, y);
				break;
			}

			case SDL_MOUSEWHEEL: {
				int dy = event.wheel.y;
				int dx = event.wheel.x;
				if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
					dy = -dy;
					dx = -dx;
				}
				if (dy > 0) {
					for (int i = 0; i < dy; ++i) {
						mac_queue_unmodified_key_pulse(VK_UP);
					}
				} else if (dy < 0) {
					for (int i = 0; i < -dy; ++i) {
						mac_queue_unmodified_key_pulse(VK_DOWN);
					}
				}
				if (dx > 0) {
					for (int i = 0; i < dx; ++i) {
						mac_queue_unmodified_key_pulse(VK_RIGHT);
					}
				} else if (dx < 0) {
					for (int i = 0; i < -dx; ++i) {
						mac_queue_unmodified_key_pulse(VK_LEFT);
					}
				}
				break;
			}

#if defined(RA_MOBILE_TOUCH)
			case SDL_FINGERDOWN: {
				int x = 0;
				int y = 0;
				if (!mobile_logical_point(event.tfinger.x, event.tfinger.y, &x, &y)) {
					break;
				}
				int cx = x, cy = y;
				mobile_canvas_point(event.tfinger.x, event.tfinger.y, &cx, &cy);
				if (MobileHud.is_portrait) {
					int win_w = MacWidth, win_h = MacHeight;
					if (MacWindow) SDL_GetWindowSize(MacWindow, &win_w, &win_h);
					struct RAPortraitLayout layout = RAPortrait_ComputeLayout(win_w, win_h);
					MobileHud.deck_y = layout.rects.deck_dst.y;
				}
				int hud_x = MobileHud.is_portrait ? cx : x;
				int hud_y = MobileHud.is_portrait ? cy : y;
				if (!InMovie && !MacSDL_IsTextInputActive() && MacSDL_IsInGame() && MobileTouchHud_HitTest(&MobileHud, hud_x, hud_y) != HUD_BTN_NONE) {
					MobileTouchHudAction hud_action;
					MobileTouchHud_FingerDown(&MobileHud, (long long)event.tfinger.fingerId, hud_x, hud_y, mac_now_ms(), &hud_action);
					mobile_apply_hud_action(&hud_action);
					break;
				}
				if (MobileHud.is_portrait && MacSDL_IsInGame() && !InMovie) {
					int win_w = MacWidth, win_h = MacHeight;
					if (MacWindow) SDL_GetWindowSize(MacWindow, &win_w, &win_h);
					struct RAPortraitLayout layout = RAPortrait_ComputeLayout(win_w, win_h);
					if (RAPortrait_RectContains(&layout.rects.strip_dst[0], cx, cy) ||
					    RAPortrait_RectContains(&layout.rects.strip_dst[1], cx, cy)) {
						CameoSwipeFinger = (long long)event.tfinger.fingerId;
						CameoSwipeStartX = (int)(event.tfinger.x * (float)win_w);
						CameoSwipeStartY = (int)(event.tfinger.y * (float)win_h);
						CameoSwipeActive = true;
					}
				}
				MobileTouchGestureOutput out;
				MobileTouchGesture_Begin(&MobileTouch, (long long)event.tfinger.fingerId, x, y, mac_now_ms(), &out);
				if (MobileTouch.secondary_active && MobileTouch.secondary_finger == (long long)event.tfinger.fingerId) {
					MobilePan_Reset(&MobilePan);
				}
				mobile_queue_touch_output(&out);
				break;
			}

			case SDL_FINGERMOTION: {
				int x = 0;
				int y = 0;
				mobile_logical_point(event.tfinger.x, event.tfinger.y, &x, &y);
				int cx = x, cy = y;
				mobile_canvas_point(event.tfinger.x, event.tfinger.y, &cx, &cy);
				int hud_x = MobileHud.is_portrait ? cx : x;
				int hud_y = MobileHud.is_portrait ? cy : y;
				if (MobileTouchHud_IsFingerActive(&MobileHud, (long long)event.tfinger.fingerId)) {
					MobileTouchHud_FingerMove(&MobileHud, (long long)event.tfinger.fingerId, hud_x, hud_y);
					break;
				}
				if (CameoSwipeActive && CameoSwipeFinger == (long long)event.tfinger.fingerId) {
					int win_w = MacWidth, win_h = MacHeight;
					if (MacWindow) SDL_GetWindowSize(MacWindow, &win_w, &win_h);
					struct RAPortraitLayout layout = RAPortrait_ComputeLayout(win_w, win_h);
					int sx = (int)(event.tfinger.x * (float)win_w);
					enum RAPortraitSwipeResult swipe = RAPortrait_DetectCameoSwipe(&layout, CameoSwipeStartX, CameoSwipeStartY, sx - CameoSwipeStartX);
					if (swipe != RA_PORTRAIT_SWIPE_NONE) {
						int btn_x = 0, btn_y = 0;
						switch (swipe) {
							case RA_PORTRAIT_SWIPE_BUILDINGS_UP:   btn_x = 516; btn_y = 384; break;
							case RA_PORTRAIT_SWIPE_BUILDINGS_DOWN: btn_x = 548; btn_y = 384; break;
							case RA_PORTRAIT_SWIPE_UNITS_UP:       btn_x = 586; btn_y = 384; break;
							case RA_PORTRAIT_SWIPE_UNITS_DOWN:     btn_x = 618; btn_y = 384; break;
							default: break;
						}
						if (btn_x) {
							mac_queue_mouse_button(VK_LBUTTON, true, btn_x, btn_y);
							mac_queue_mouse_button(VK_LBUTTON, false, btn_x, btn_y);
						}
						CameoSwipeStartX = sx;
						MobileTouchGesture_Init(&MobileTouch);
						break;
					}
				}
				if (MobileTouchGesture_IsPanFinger(&MobileTouch, (long long)event.tfinger.fingerId)) {
					MobileTouchGesture_NotifyPanMotion(&MobileTouch, (long long)event.tfinger.fingerId, x, y);
					mobile_emit_pan(event.tfinger.dx, event.tfinger.dy);
					break;
				}
				MobileTouchGestureOutput out;
				MobileTouchGesture_Move(&MobileTouch, (long long)event.tfinger.fingerId, x, y, &out);
				mobile_queue_touch_output(&out);
				break;
			}

			case SDL_FINGERUP: {
				int x = 0;
				int y = 0;
				mobile_logical_point(event.tfinger.x, event.tfinger.y, &x, &y);
				int cx = x, cy = y;
				mobile_canvas_point(event.tfinger.x, event.tfinger.y, &cx, &cy);
				int hud_x = MobileHud.is_portrait ? cx : x;
				int hud_y = MobileHud.is_portrait ? cy : y;
				if (MobileTouchHud_IsFingerActive(&MobileHud, (long long)event.tfinger.fingerId)) {
					MobileTouchHudAction hud_action;
					MobileTouchHud_FingerUp(&MobileHud, (long long)event.tfinger.fingerId, hud_x, hud_y, mac_now_ms(), &hud_action);
					mobile_apply_hud_action(&hud_action);
					break;
				}
				if (CameoSwipeFinger == (long long)event.tfinger.fingerId) {
					CameoSwipeActive = false;
					CameoSwipeFinger = 0;
				}
				if (InMovie && MobileTouchGesture_IsTapEnd(&MobileTouch, (long long)event.tfinger.fingerId, x, y)) {
					MobileTouchGesture_Init(&MobileTouch);
					mac_queue_key_pulse(VK_ESCAPE);
					break;
				}
				MobileTouchGestureOutput out;
				MobileTouchGesture_End(&MobileTouch, (long long)event.tfinger.fingerId, x, y, &out);
				mobile_queue_touch_output(&out);
				break;
			}

			case SDL_MULTIGESTURE:
				if (MobileTouch.secondary_active) {
					MobileTouchGesture_NotifyPan(&MobileTouch);
					MobilePan_IgnoreMultiGestureCenter(&MobilePan, event.mgesture.x, event.mgesture.y, MacWidth, MacHeight, mobile_emit_pan_key, 0);
				}
				break;
#endif

			case SDL_KEYDOWN:
			case SDL_KEYUP: {
				if (event.type == SDL_KEYDOWN && !event.key.repeat &&
						(event.key.keysym.sym == SDLK_RETURN || event.key.keysym.sym == SDLK_KP_ENTER) &&
						(event.key.keysym.mod & (KMOD_GUI | KMOD_ALT))) {
					MacSDL_SetFullscreen(!MacFullscreen);
					break;
				}
				int vk = mac_vk_from_sdl(event.key.keysym.sym);
				if (!vk) {
					break;
				}
				MacKeyState[vk & 0xFF] = (event.type == SDL_KEYDOWN) ? 1 : 0;
				mac_update_modifier_state();
				mac_queue_message((HWND)(intptr_t)1, event.type == SDL_KEYDOWN ? WM_KEYDOWN : WM_KEYUP, (WPARAM)vk, 0);
				break;
			}

			default:
				break;
		}
	}
#if defined(RA_MOBILE_TOUCH)
	mobile_idle_delay(allow_idle_delay, saw_sdl_event);
#endif
}

void MacSDL_PumpEvents(void)
{
	mac_sdl_pump_events(true);
}

bool MacSDL_QuitRequested(void)
{
	return MacQuitRequested;
}

bool MacSDL_TouchCursorHidden(void)
{
#if defined(RA_MOBILE_TOUCH)
	return MobileTouchCursorHidden;
#else
	return false;
#endif
}

int MacSDL_ConsumeMobilePointerDrag(int *x, int *y)
{
#if defined(RA_MOBILE_TOUCH)
	if (!MobilePointerDragCandidate) {
		return 0;
	}
	MobilePointerDragCandidate = false;
	if (x) {
		*x = MobilePointerDragStartX;
	}
	if (y) {
		*y = MobilePointerDragStartY;
	}
	return 1;
#else
	(void)x;
	(void)y;
	return 0;
#endif
}

static bool MacTextInputActive = false;

void MacSDL_StartTextInput(void)
{
	MacTextInputActive = true;
	if (MacSDLReady) {
		SDL_StartTextInput();
	}
}

void MacSDL_StopTextInput(void)
{
	MacTextInputActive = false;
	if (MacSDLReady) {
		SDL_StopTextInput();
	}
}

bool MacSDL_IsTextInputActive(void)
{
	return MacTextInputActive;
}

void MacSDL_SetTextInputRect(int x, int y, int w, int h)
{
	if (MacSDLReady) {
		SDL_Rect rect;
		rect.x = x;
		rect.y = y;
		rect.w = w;
		rect.h = h;
		SDL_SetTextInputRect(&rect);
	}
}

void MacSDL_SetInGame(bool in_game)
{
	if (MacInGame != in_game) {
		MacInGame = in_game;
#if defined(RA_MOBILE_TOUCH)
		if (!in_game) {
			MobileTouchHud_Init(&MobileHud);
		}
#endif
	}
}

bool MacSDL_IsInGame(void)
{
	return MacInGame;
}

#if defined(RA_MOBILE_TOUCH)
static void mobile_render_touch_hud(SDL_Renderer *renderer, RAAspectViewport viewport, int logical_w, int logical_h)
{
	if (!renderer || logical_w <= 0 || logical_h <= 0 || viewport.w <= 0 || viewport.h <= 0) {
		return;
	}

	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

	int scale = viewport.h / logical_h;
	if (scale < 1) scale = 1;

	if (!MobileHud.collapsed) {
		SDL_Rect dock;
		dock.x = viewport.x + (2 * viewport.w) / logical_w;
		dock.y = viewport.y + (20 * viewport.h) / logical_h;
		dock.w = (32 * viewport.w) / logical_w;
		dock.h = (220 * viewport.h) / logical_h;
		MobileArt_DrawDockChassis(renderer, dock, scale);

		/* Panel seams / divider grooves between functional sections */
		int div_x1 = dock.x + 3;
		int div_x2 = dock.x + dock.w - 4;
		int div1_y = viewport.y + (43 * viewport.h) / logical_h;
		int div2_y = viewport.y + (73 * viewport.h) / logical_h;
		int div3_y = viewport.y + (185 * viewport.h) / logical_h;
		MobileArt_DrawDividerGroove(renderer, div_x1, div_x2, div1_y);
		MobileArt_DrawDividerGroove(renderer, div_x1, div_x2, div2_y);
		MobileArt_DrawDividerGroove(renderer, div_x1, div_x2, div3_y);
	}

	for (int id = 0; id < HUD_BTN_COUNT; ++id) {
		int bx, by, bw, bh;
		if (!MobileTouchHud_GetButtonRect(&MobileHud, id, &bx, &by, &bw, &bh)) {
			continue;
		}

		SDL_Rect rect;
		rect.x = viewport.x + (bx * viewport.w) / logical_w;
		rect.y = viewport.y + (by * viewport.h) / logical_h;
		rect.w = (bw * viewport.w) / logical_w;
		rect.h = (bh * viewport.h) / logical_h;

		int is_active = (MobileHud.active_button == id);
		int is_pressed = (MobileHud.active_button == id && MobileHud.finger_inside);
		int is_force_attack_active = (id == HUD_BTN_FORCE_ATTACK && MobileTouchHud_IsForceAttackActive(&MobileHud));

		/* Draw the authentic Westwood brushed metal beveled button base */
		MobileArt_DrawButtonPlate(renderer, rect, is_pressed, is_force_attack_active, scale);

		/* Draw specific retro icons and typography */
		if (id == HUD_BTN_TOGGLE) {
			MobileArt_DrawWestwoodArrow(renderer, rect, MobileHud.collapsed, is_pressed, scale);
		} else if (id == HUD_BTN_FORCE_ATTACK) {
			MobileArt_DrawForceAttackReticle(renderer, rect, is_force_attack_active, is_pressed, scale);
		} else if (id >= HUD_BTN_GROUP_1 && id <= HUD_BTN_GROUP_4) {
			int group_idx = id - HUD_BTN_GROUP_1;
			int digit = group_idx + 1;
			int assigned = MobileHud.group_assigned[group_idx];
			int group_selected = (MobileHud.last_tapped_group == group_idx);
			MobileArt_DrawSquadDigit(renderer, rect, digit, assigned, group_selected, is_pressed, scale);
		} else if (id == HUD_BTN_STOP) {
			MobileArt_DrawTacticalLetter(renderer, rect, 'S', is_active, is_pressed, scale);
		} else if (id == HUD_BTN_SCATTER) {
			MobileArt_DrawTacticalLetter(renderer, rect, 'X', is_active, is_pressed, scale);
		}
	}
}
#endif

static inline SDL_Rect mac_canvas_to_render_rect(RAAspectViewport vp, struct RAPortraitRect cr, int canvas_w = RA_PORTRAIT_CANVAS_W, int canvas_h = RA_PORTRAIT_CANVAS_H)
{
	SDL_Rect dst;
	int cw = (canvas_w > 0) ? canvas_w : RA_PORTRAIT_CANVAS_W;
	int ch = (canvas_h > 0) ? canvas_h : RA_PORTRAIT_CANVAS_H;
	dst.x = vp.x + (int)(((long long)cr.x * vp.w) / cw);
	dst.y = vp.y + (int)(((long long)cr.y * vp.h) / ch);
	dst.w = (int)(((long long)cr.w * vp.w) / cw);
	dst.h = (int)(((long long)cr.h * vp.h) / ch);
	if (dst.w < 1) dst.w = 1;
	if (dst.h < 1) dst.h = 1;
	return dst;
}

static inline SDL_Rect mac_engine_to_src_rect(struct RAPortraitRect er)
{
	SDL_Rect src;
	src.x = er.x;
	src.y = er.y;
	src.w = er.w;
	src.h = er.h;
	return src;
}

static void mac_render_portrait_composite(SDL_Renderer *renderer, SDL_Texture *texture, int output_w, int output_h)
{
	if (!renderer || !texture || output_w <= 0 || output_h <= 0) {
		return;
	}

	struct RAPortraitLayout layout = RAPortrait_ComputeLayout(output_w, output_h);
	RAAspectViewport vp = layout.viewport;
	struct RAPortraitSubRects const *r = &layout.rects;

	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
	SDL_RenderClear(renderer);

	int cw = (r->canvas_w > 0) ? r->canvas_w : RA_PORTRAIT_CANVAS_W;
	int ch = (r->canvas_h > 0) ? r->canvas_h : RA_PORTRAIT_CANVAS_H;
	int scale = vp.w / cw;
	if (scale < 1) scale = 1;

#if defined(RA_MOBILE_TOUCH)
	MobileHud.deck_y = r->deck_dst.y;
#endif

	/* 1. Top bar */
	SDL_Rect s_opt = mac_engine_to_src_rect(r->top_options_src);
	SDL_Rect d_opt = mac_canvas_to_render_rect(vp, r->top_options_dst, cw, ch);
	SDL_RenderCopy(renderer, texture, &s_opt, &d_opt);

	SDL_Rect s_tim = mac_engine_to_src_rect(r->top_timer_src);
	SDL_Rect d_tim = mac_canvas_to_render_rect(vp, r->top_timer_dst, cw, ch);
	SDL_RenderCopy(renderer, texture, &s_tim, &d_tim);

	SDL_Rect s_crd = mac_engine_to_src_rect(r->top_credits_src);
	SDL_Rect d_crd = mac_canvas_to_render_rect(vp, r->top_credits_dst, cw, ch);
	SDL_RenderCopy(renderer, texture, &s_crd, &d_crd);

	/* 2. Main tactical battlefield */
	SDL_Rect s_tac = mac_engine_to_src_rect(r->tactical_src);
	SDL_Rect d_tac = mac_canvas_to_render_rect(vp, r->tactical_dst, cw, ch);
	/* 3. Bottom control deck background */
	SDL_Rect d_deck = mac_canvas_to_render_rect(vp, r->deck_dst, cw, ch);

	SDL_RenderCopy(renderer, texture, &s_tac, &d_tac);
	MobileArt_DrawDockChassis(renderer, d_deck, scale);

	/* 3A. MobileTouchHUD horizontal bar on right side */
	SDL_Rect d_hud = mac_canvas_to_render_rect(vp, r->hud_bar_dst, cw, ch);
#if defined(RA_MOBILE_TOUCH)
	if (!MobileHud.collapsed) {
		MobileArt_DrawDockChassis(renderer, d_hud, scale);
	}
	for (int id = 0; id < HUD_BTN_COUNT; ++id) {
		int bx, by, bw, bh;
		if (!MobileTouchHud_GetButtonRectPortrait(&MobileHud, id, &bx, &by, &bw, &bh)) {
			continue;
		}
		struct RAPortraitRect br = { bx, by, bw, bh };
		SDL_Rect rect = mac_canvas_to_render_rect(vp, br, cw, ch);
		int is_active = (MobileHud.active_button == id);
		int is_pressed = (MobileHud.active_button == id && MobileHud.finger_inside);
		int is_force_attack_active = (id == HUD_BTN_FORCE_ATTACK && MobileTouchHud_IsForceAttackActive(&MobileHud));

		MobileArt_DrawButtonPlate(renderer, rect, is_pressed, is_force_attack_active, scale);

		if (id == HUD_BTN_TOGGLE) {
			MobileArt_DrawWestwoodArrow(renderer, rect, MobileHud.collapsed, is_pressed, scale);
		} else if (id == HUD_BTN_FORCE_ATTACK) {
			MobileArt_DrawForceAttackReticle(renderer, rect, is_force_attack_active, is_pressed, scale);
		} else if (id >= HUD_BTN_GROUP_1 && id <= HUD_BTN_GROUP_4) {
			int group_idx = id - HUD_BTN_GROUP_1;
			int digit = group_idx + 1;
			int assigned = MobileHud.group_assigned[group_idx];
			int group_selected = (MobileHud.last_tapped_group == group_idx);
			MobileArt_DrawSquadDigit(renderer, rect, digit, assigned, group_selected, is_pressed, scale);
		} else if (id == HUD_BTN_STOP) {
			MobileArt_DrawTacticalLetter(renderer, rect, 'S', is_active, is_pressed, scale);
		} else if (id == HUD_BTN_SCATTER) {
			MobileArt_DrawTacticalLetter(renderer, rect, 'X', is_active, is_pressed, scale);
		}
	}
#endif

	/* 3B. Pure Radar (minimap without outer frame) */
	SDL_Rect d_rad = mac_canvas_to_render_rect(vp, r->radar_dst, cw, ch);
	SDL_Rect rad_frame = { d_rad.x - 2, d_rad.y - 2, d_rad.w + 4, d_rad.h + 4 };
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &rad_frame);
	SDL_Rect s_rad = mac_engine_to_src_rect(r->radar_src);
	SDL_RenderCopy(renderer, texture, &s_rad, &d_rad);
	int rivet_sz = (scale >= 3) ? 3 : 2;
	MobileArt_DrawRivet(renderer, d_rad.x - 1, d_rad.y - 1, rivet_sz);
	MobileArt_DrawRivet(renderer, d_rad.x + d_rad.w + 1, d_rad.y - 1, rivet_sz);
	MobileArt_DrawRivet(renderer, d_rad.x - 1, d_rad.y + d_rad.h + 1, rivet_sz);
	MobileArt_DrawRivet(renderer, d_rad.x + d_rad.w + 1, d_rad.y + d_rad.h + 1, rivet_sz);

	/* 3C. Power Bar (next to pure radar & action buttons) */
	SDL_Rect d_pwr = mac_canvas_to_render_rect(vp, r->power_dst, cw, ch);
	SDL_Rect pwr_frame = { d_pwr.x - 1, d_pwr.y - 1, d_pwr.w + 2, d_pwr.h + 2 };
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &pwr_frame);
	SDL_Rect s_pwr = mac_engine_to_src_rect(r->power_src);
	SDL_RenderCopy(renderer, texture, &s_pwr, &d_pwr);

	/* 3D. Action buttons horizontal plate directly below pure radar: [Repair | Sell | Zoom] */
	SDL_Rect d_rep = mac_canvas_to_render_rect(vp, r->action_dst[1], cw, ch);
	SDL_Rect d_sel = mac_canvas_to_render_rect(vp, r->action_dst[0], cw, ch);
	SDL_Rect d_zoo = mac_canvas_to_render_rect(vp, r->action_dst[2], cw, ch);

	SDL_Rect bar_frame = { d_rep.x - 1, d_rep.y - 1, (d_zoo.x + d_zoo.w) - d_rep.x + 2, d_rep.h + 2 };
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &bar_frame);

	for (int act = 0; act < 3; ++act) {
		SDL_Rect d_act = mac_canvas_to_render_rect(vp, r->action_dst[act], cw, ch);
		SDL_Rect s_act = mac_engine_to_src_rect(r->action_src[act]);
		SDL_RenderCopy(renderer, texture, &s_act, &d_act);
	}

	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawLine(renderer, d_sel.x, d_sel.y, d_sel.x, d_sel.y + d_sel.h - 1);
	SDL_RenderDrawLine(renderer, d_zoo.x, d_zoo.y, d_zoo.x, d_zoo.y + d_zoo.h - 1);

	MobileArt_DrawRivet(renderer, bar_frame.x, bar_frame.y + bar_frame.h / 2, rivet_sz);
	MobileArt_DrawRivet(renderer, bar_frame.x + bar_frame.w, bar_frame.y + bar_frame.h / 2, rivet_sz);

	/* 3E. Row 0: Buildings Strip */
	SDL_Rect d_strip0 = mac_canvas_to_render_rect(vp, r->strip_dst[0], cw, ch);
	SDL_SetRenderDrawColor(renderer, 18, 22, 26, 255);
	SDL_RenderFillRect(renderer, &d_strip0);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_strip0);
	for (int i = 0; i < 4; ++i) {
		SDL_Rect d_slot = mac_canvas_to_render_rect(vp, r->cameo_dst[0][i], cw, ch);
		SDL_Rect s_slot = mac_engine_to_src_rect(r->cameo_src[0][i]);
		MobileArt_DrawCameoSlot(renderer, d_slot, scale);
		SDL_RenderCopy(renderer, texture, &s_slot, &d_slot);
		MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
		SDL_RenderDrawRect(renderer, &d_slot);
	}
	/* Stacked scroll buttons at right: Top (Right >: 90 deg) and Bottom (Left <: 270 deg) */
	SDL_Rect d_scrtop0 = mac_canvas_to_render_rect(vp, r->scroll_dst[0][0], cw, ch);
	SDL_Rect s_scrtop0 = mac_engine_to_src_rect(r->scroll_src[0][0]);
	SDL_RenderCopyEx(renderer, texture, &s_scrtop0, &d_scrtop0, 90.0, NULL, SDL_FLIP_NONE);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_scrtop0);

	SDL_Rect d_scrbtm0 = mac_canvas_to_render_rect(vp, r->scroll_dst[0][1], cw, ch);
	SDL_Rect s_scrbtm0 = mac_engine_to_src_rect(r->scroll_src[0][1]);
	SDL_RenderCopyEx(renderer, texture, &s_scrbtm0, &d_scrbtm0, 270.0, NULL, SDL_FLIP_NONE);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_scrbtm0);

	/* 3F. Row 1: Units Strip */
	SDL_Rect d_strip1 = mac_canvas_to_render_rect(vp, r->strip_dst[1], cw, ch);
	SDL_SetRenderDrawColor(renderer, 18, 22, 26, 255);
	SDL_RenderFillRect(renderer, &d_strip1);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_strip1);
	for (int i = 0; i < 4; ++i) {
		SDL_Rect d_slot = mac_canvas_to_render_rect(vp, r->cameo_dst[1][i], cw, ch);
		SDL_Rect s_slot = mac_engine_to_src_rect(r->cameo_src[1][i]);
		MobileArt_DrawCameoSlot(renderer, d_slot, scale);
		SDL_RenderCopy(renderer, texture, &s_slot, &d_slot);
		MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
		SDL_RenderDrawRect(renderer, &d_slot);
	}
	/* Stacked scroll buttons at right: Top (Right >: 90 deg) and Bottom (Left <: 270 deg) */
	SDL_Rect d_scrtop1 = mac_canvas_to_render_rect(vp, r->scroll_dst[1][0], cw, ch);
	SDL_Rect s_scrtop1 = mac_engine_to_src_rect(r->scroll_src[1][0]);
	SDL_RenderCopyEx(renderer, texture, &s_scrtop1, &d_scrtop1, 90.0, NULL, SDL_FLIP_NONE);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_scrtop1);

	SDL_Rect d_scrbtm1 = mac_canvas_to_render_rect(vp, r->scroll_dst[1][1], cw, ch);
	SDL_Rect s_scrbtm1 = mac_engine_to_src_rect(r->scroll_src[1][1]);
	SDL_RenderCopyEx(renderer, texture, &s_scrbtm1, &d_scrbtm1, 270.0, NULL, SDL_FLIP_NONE);
	MobileArt_SetColor(renderer, RA_STEEL_OUTLINE);
	SDL_RenderDrawRect(renderer, &d_scrbtm1);

	/* Divider grooves */
	if (r->top_bar_dst.y > 0) {
		MobileArt_DrawDividerGroove(renderer, vp.x, vp.x + vp.w, d_opt.y);
	}
	MobileArt_DrawDividerGroove(renderer, vp.x, vp.x + vp.w, d_tac.y);
	MobileArt_DrawDividerGroove(renderer, vp.x, vp.x + vp.w, d_deck.y);
}

static void mac_present_current_texture(int width, int height)
{
	if (!MacRenderer || !MacTexture || width <= 0 || height <= 0) {
		return;
	}

	int output_w = width;
	int output_h = height;
	SDL_GetRendererOutputSize(MacRenderer, &output_w, &output_h);
	SDL_RenderSetViewport(MacRenderer, NULL);

	bool is_portrait = (RAPortrait_IsActive(output_w, output_h) != 0);
#if defined(RA_MOBILE_TOUCH)
	MobileTouchHud_SetPortrait(&MobileHud, is_portrait ? 1 : 0);
#endif

	if (is_portrait && MacInGame && !InMovie) {
		mac_render_portrait_composite(MacRenderer, MacTexture, output_w, output_h);
		SDL_RenderPresent(MacRenderer);
		return;
	}

	int landscape_w = (width > 0 && width < RA_ENGINE_CANVAS_W) ? width : RA_ENGINE_CANVAS_W;
	int landscape_h = (height > 0 && height < RA_ENGINE_CANVAS_H) ? height : RA_ENGINE_CANVAS_H;
	RAAspectViewport viewport = mac_renderer_viewport(landscape_w, landscape_h);
	SDL_Rect destination;
	destination.x = viewport.x;
	destination.y = viewport.y;
	destination.w = viewport.w;
	destination.h = viewport.h;
	if (destination.w <= 0 || destination.h <= 0) {
		return;
	}
	SDL_Rect src_landscape = {0, 0, landscape_w, landscape_h};
	SDL_SetRenderDrawColor(MacRenderer, 0, 0, 0, 255);
	SDL_RenderClear(MacRenderer);
	SDL_RenderCopy(MacRenderer, MacTexture, &src_landscape, &destination);
#if defined(RA_MOBILE_TOUCH)
	if (!InMovie && !MacSDL_IsTextInputActive() && MacSDL_IsInGame()) {
		mobile_render_touch_hud(MacRenderer, viewport, landscape_w, landscape_h);
	}
#endif
	SDL_RenderPresent(MacRenderer);
}

void MacSDL_Present8(unsigned char const *pixels, int width, int height, int pitch)
{
	if (!pixels || width <= 0 || height <= 0) {
		return;
	}
	if (MacMainThread && SDL_ThreadID() != MacMainThread) {
		return;
	}

	mac_sdl_pump_events(false);
	if (!MacRenderer || !MacTexture) {
		return;
	}

	int needed = width * height;
	if (needed > MacFramePixels) {
		uint32_t *new_frame = (uint32_t *)realloc(MacFrame, (size_t)needed * sizeof(uint32_t));
		if (!new_frame) {
			return;
		}
		MacFrame = new_frame;
		MacFramePixels = needed;
	}

	for (int y = 0; y < height; ++y) {
		unsigned char const *src = pixels + (y * pitch);
		uint32_t *dst = MacFrame + (y * width);
		for (int x = 0; x < width; ++x) {
			dst[x] = MacPalette[src[x]];
		}
	}

	SDL_Rect update_rect = {0, 0, width, height};
	SDL_UpdateTexture(MacTexture, &update_rect, MacFrame, width * (int)sizeof(uint32_t));
	MacLastPresentWidth = width;
	MacLastPresentHeight = height;
	mac_present_current_texture(width, height);
}

extern "C" BOOL MacWin_PeekMessage(MSG *msg, HWND, UINT, UINT, UINT remove)
{
	mac_sdl_pump_events(true);
	return mac_pop_message(msg, (remove & PM_REMOVE) != 0);
}

extern "C" BOOL MacWin_GetMessage(MSG *msg, HWND, UINT, UINT)
{
	mac_sdl_pump_events(true);
	if (!mac_pop_message(msg, true)) {
		return FALSE;
	}
	return msg && msg->message == WM_QUIT ? FALSE : TRUE;
}

extern "C" BOOL MacWin_TranslateMessage(MSG const *)
{
	return TRUE;
}

extern "C" LRESULT MacWin_DispatchMessage(MSG const *msg)
{
	if (!msg) {
		return 0;
	}
	int previous = MacKeyDispatchOverride;
	MacKeyDispatchOverride = MobileKeyMessage_GetModifierOverride(msg->message, msg->lParam);
	MacUnmodifiedKeyDispatch = (MacKeyDispatchOverride == MOBILE_KEY_MOD_UNMODIFIED);
	LRESULT result = Windows_Procedure(msg->hwnd, msg->message, msg->wParam, msg->lParam);
	MacKeyDispatchOverride = previous;
	MacUnmodifiedKeyDispatch = (previous == MOBILE_KEY_MOD_UNMODIFIED);
	return result;
}

extern "C" BOOL MacWin_PostMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
	return mac_queue_message(hwnd, message, wparam, lparam);
}

extern "C" void MacWin_PostQuitMessage(int code)
{
	mac_queue_message((HWND)(intptr_t)1, WM_QUIT, (WPARAM)code, 0);
}

extern "C" short MacWin_GetAsyncKeyState(int key)
{
	key &= 0xFF;
	short state = MacKeyState[key] ? (short)0x8000 : 0;
	return MobileKeyMessage_FilterKeyState(MacKeyDispatchOverride, key, state);
}

extern "C" short MacWin_GetKeyState(int key)
{
	key &= 0xFF;
	short state = MacKeyState[key] ? (short)0x8000 : 0;
	if (MacToggleState[key]) {
		state |= (short)0x0009;
	}
	return MobileKeyMessage_FilterKeyState(MacKeyDispatchOverride, key, state);
}

extern "C" int MacWin_ToAscii(UINT virt_key, UINT, BYTE const *key_state, LPWORD trans_key, UINT)
{
	if (mac_state_down(key_state, VK_CONTROL) || mac_state_down(key_state, VK_MENU)) {
		return 0;
	}
	return mac_ascii_from_vk(virt_key, key_state, trans_key);
}

extern "C" BOOL MacWin_GetCursorPos(LPPOINT point)
{
	if (point) {
		*point = MacMousePoint;
	}
	return TRUE;
}
