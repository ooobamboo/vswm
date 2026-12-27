/* keybind.c: keyboard/mouse grabs, key state tracking and bind dispatch. */
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>

#include "config.h"
#include "imove.h"
#include "keybind.h"
#include "main.h"
#include "util.h"
#include "vswm.h"

unsigned int
vswm_clean_mask(const struct vswm *wm, unsigned int m)
{
	return m & ~(LockMask | wm->numlockmask);
}

void
vswm_fill_lock_mods(const struct vswm *wm, unsigned int mods[4])
{
	mods[0] = 0;
	mods[1] = LockMask;
	mods[2] = wm->numlockmask;
	mods[3] = wm->numlockmask | LockMask;
}

void
vswm_spawn(struct vswm *wm, const union arg *a)
{
	if (a->v && a->v[0]) {
		vswm_spawn_prog(wm, a->v);
	}
}

void
vswm_quit(struct vswm *wm, const union arg *a)
{
	(void)a;
	wm->running = false;
}

void
vswm_grab_binds(struct vswm *wm)
{
	unsigned int mods[4];
	size_t i, j;
	KeyCode code;
	bool deferbtn = vswm_im_active(wm) || wm->mouse.active
		|| wm->mouse.client;

	if (deferbtn) {
		/* Ungrabbing an active cfg.mouse_move passive grab makes the
		 * X server synthesize ButtonRelease and end the drag. */
		wm->button_grabs_dirty = true;
	}

	vswm_fill_lock_mods(wm, mods);
	if (!deferbtn) {
		/* Always keep the emergency reload combo grab in place, even
		 * if a broken config dropped all keybinds. A user bind on the
		 * same combo wins because keypress() checks keys first. */
		XUngrabKey(wm->dpy, AnyKey, AnyModifier, wm->root);
		for (j = 0; j < sizeof mods / sizeof mods[0]; j++) {
			XGrabKey(wm->dpy,
				XKeysymToKeycode(wm->dpy, XK_Escape),
				(Mod4Mask | ShiftMask) | mods[j], wm->root,
				True, GrabModeAsync, GrabModeAsync);
		}
		for (i = 0; i < wm->nkeys; i++) {
			code = XKeysymToKeycode(wm->dpy, wm->keys[i].ks);
			if (code) {
				for (j = 0; j < sizeof mods / sizeof mods[0];
						j++) {
					XGrabKey(wm->dpy, code,
						wm->keys[i].mod | mods[j],
						wm->root, True,
						GrabModeAsync, GrabModeAsync);
				}
			}
		}
	}

	if (deferbtn) {
		return;
	}
	wm->button_grabs_dirty = false;

	XUngrabButton(wm->dpy, AnyButton, AnyModifier, wm->root);
	for (j = 0; j < sizeof mods / sizeof mods[0]; j++) {
		if (wm->cfg.mouse_float) {
			XGrabButton(wm->dpy, wm->cfg.mouse_float,
				wm->cfg.modkey | mods[j], wm->root, True,
				ButtonPressMask, GrabModeAsync,
				GrabModeAsync, None, None);
		}
		if (wm->cfg.mouse_move) {
			XGrabButton(wm->dpy, wm->cfg.mouse_move,
				wm->cfg.modkey | mods[j], wm->root, True,
				PointerMotionMask | ButtonReleaseMask
				| ButtonPressMask,
				GrabModeAsync, GrabModeAsync, None,
				wm->movecursor);
		}
		if (wm->cfg.mouse_resize) {
			XGrabButton(wm->dpy, wm->cfg.mouse_resize,
				wm->cfg.modkey | mods[j], wm->root, True,
				PointerMotionMask | ButtonReleaseMask
				| ButtonPressMask,
				GrabModeAsync, GrabModeAsync, None,
				wm->resizecursor);
		}
		for (i = 0; i < wm->nbuttonbinds; i++) {
			XGrabButton(wm->dpy,
				wm->buttonbinds[i].button,
				wm->buttonbinds[i].mod | mods[j],
				wm->root, True, ButtonPressMask,
				GrabModeAsync, GrabModeAsync, None, None);
		}
	}
}

void
vswm_grab_binds_sync(struct vswm *wm)
{
	if (wm->button_grabs_dirty) {
		vswm_grab_binds(wm);
	}
}

void
vswm_update_numlock_mask(struct vswm *wm)
{
	XModifierKeymap *modmap;
	KeyCode nl;
	int k, j;

	wm->numlockmask = 0;
	if (!(modmap = XGetModifierMapping(wm->dpy))) {
		return;
	}
	nl = XKeysymToKeycode(wm->dpy, XK_Num_Lock);
	if (nl) {
		for (k = 0; k < 8; k++) {
			for (j = 0; j < modmap->max_keypermod; j++) {
				if (modmap->modifiermap[
						modmap->max_keypermod * k + j]
						== nl) {
					wm->numlockmask
						= (unsigned)(1 << k);
				}
			}
		}
	}
	XFreeModifiermap(modmap);
}

void
vswm_mapping_notify(struct vswm *wm, XEvent *e)
{
	XRefreshKeyboardMapping(&e->xmapping);
	vswm_update_numlock_mask(wm);
	vswm_grab_binds(wm);
}

void
vswm_key_release(struct vswm *wm, XEvent *e)
{
	XEvent next;
	unsigned int keycode = e->xkey.keycode;

	if (keycode >= sizeof wm->keydown / sizeof wm->keydown[0]) {
		return;
	}
	/* When detectable autorepeat is unavailable, the server emits a fake
	 * KeyRelease immediately before the repeated KeyPress with the same
	 * time. */
	if (wm->autorep || !XEventsQueued(wm->dpy, QueuedAfterReading)) {
		wm->keydown[keycode] = false;
		return;
	}
	XPeekEvent(wm->dpy, &next);
	if (next.type == KeyPress && next.xkey.time == e->xkey.time
			&& next.xkey.keycode == keycode) {
		return;
	}
	wm->keydown[keycode] = false;
}

void
vswm_key_press(struct vswm *wm, XEvent *e)
{
	unsigned int keycode = e->xkey.keycode;
	unsigned int mask = vswm_clean_mask(wm, e->xkey.state);
	KeySym keysym = XkbKeycodeToKeysym(wm->dpy, (KeyCode)keycode, 0, 0);
	bool repeated = keycode < sizeof wm->keydown / sizeof wm->keydown[0]
		? wm->keydown[keycode] : false;
	size_t i;

	wm->lastinput = e->xkey.time;
	if (keycode < sizeof wm->keydown / sizeof wm->keydown[0]) {
		wm->keydown[keycode] = true;
	}
	for (i = 0; i < wm->nkeys; i++) {
		if (wm->keys[i].ks != keysym
				|| vswm_clean_mask(wm, wm->keys[i].mod)
				!= mask) {
			continue;
		}
		if (repeated && wm->keys[i].norepeat) {
			continue;
		}
		wm->keys[i].func(wm, &wm->keys[i].arg);
		vswm_dump_state(wm);
		return;
	}
	/* Emergency fallback: Mod4+Shift+Escape always reloads the config
	 * file, even if a broken config removed every keybind. */
	if (keysym == XK_Escape && mask == (Mod4Mask | ShiftMask)
			&& !repeated) {
		vswm_config_reload(wm);
		vswm_dump_state(wm);
	}
}
