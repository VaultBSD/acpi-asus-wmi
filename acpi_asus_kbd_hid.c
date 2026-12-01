/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Vasyl Zaichenko
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/cdefs.h>
#include "opt_evdev.h"
#include "opt_hid.h"

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/malloc.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/sx.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/taskqueue.h>

#include <dev/backlight/backlight.h>
#include "backlight_if.h"

#ifdef EVDEV_SUPPORT
#include <dev/evdev/input.h>
#include <dev/evdev/evdev.h>
#else
#ifndef BUS_USB
#define	BUS_USB		0x03
#endif
#endif

#include <dev/hid/hid.h>
#include <dev/hid/hidbus.h>

#include "acpi_asus_wmi.h"

#define	ASUS_KBD_HID_UPAGE		0xff31
#define	ASUS_KBD_HID_USAGE		0x0076
#define	ASUS_KBD_FEATURE_REPORT_ID	0x5a
#define	ASUS_KBD_DEFAULT_REPORT_LEN	64
#define	ASUS_KBD_MAX_REPORT_LEN		64
#define	ASUS_KBD_PENDING_QSIZE		16

MALLOC_DEFINE(M_ASUS_KBD_HID, "asus_kbd_hid", "ASUS N-KEY HID keyboard");

static struct sx asus_kbd_bridge_sx;
SX_SYSINIT(asus_kbd_bridge_sx, &asus_kbd_bridge_sx, "asus_kbd_bridge");

static device_t asus_kbd_bridge_dev;
static asus_kbd_get_fn_t asus_kbd_bridge_get;
static asus_kbd_set_fn_t asus_kbd_bridge_set;

void
asus_kbd_hid_register(device_t dev, asus_kbd_get_fn_t get_fn,
    asus_kbd_set_fn_t set_fn)
{

	sx_xlock(&asus_kbd_bridge_sx);
	if (asus_kbd_bridge_dev == NULL) {
		asus_kbd_bridge_dev = dev;
		asus_kbd_bridge_get = get_fn;
		asus_kbd_bridge_set = set_fn;
	}
	sx_xunlock(&asus_kbd_bridge_sx);
}

void
asus_kbd_hid_unregister(device_t dev)
{

	sx_xlock(&asus_kbd_bridge_sx);
	if (asus_kbd_bridge_dev == dev) {
		asus_kbd_bridge_dev = NULL;
		asus_kbd_bridge_get = NULL;
		asus_kbd_bridge_set = NULL;
	}
	sx_xunlock(&asus_kbd_bridge_sx);
}

int
asus_kbd_hid_get_brightness(uint32_t *level)
{
	int error = ENODEV;

	if (level == NULL)
		return (EINVAL);
	*level = 0;

	sx_xlock(&asus_kbd_bridge_sx);
	if (asus_kbd_bridge_dev != NULL && asus_kbd_bridge_get != NULL)
		error = asus_kbd_bridge_get(asus_kbd_bridge_dev, level);
	sx_xunlock(&asus_kbd_bridge_sx);

	return (error);
}

int
asus_kbd_hid_set_brightness(uint32_t level)
{
	int error = ENODEV;

	if (level > 3)
		return (EINVAL);

	sx_xlock(&asus_kbd_bridge_sx);
	if (asus_kbd_bridge_dev != NULL && asus_kbd_bridge_set != NULL)
		error = asus_kbd_bridge_set(asus_kbd_bridge_dev, level);
	sx_xunlock(&asus_kbd_bridge_sx);

	return (error);
}

struct asus_kbd_hid_softc {
	device_t		dev;
	struct sx		sx;
	struct sysctl_ctx_list	sysctl_ctx;
	struct mtx		q_mtx;
	struct task		key_task;
	uint8_t			pending_keys[ASUS_KBD_PENDING_QSIZE];
	uint8_t			q_head;
	uint8_t			q_tail;
	bool			detaching;
	hid_size_t		feat_len;
	uint8_t			*feat_buf;
	uint32_t		brightness;	/* 0..3 */
	struct cdev		*backlight;
#ifdef EVDEV_SUPPORT
	struct evdev_dev	*evdev;
#endif
};

static const struct hid_device_id asus_kbd_hid_devs[] = {
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x19b6) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1866) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1869) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1854) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x18c6) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x193b) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1a30) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1abe) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1b4c) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1b6e) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x1837) },
	{ HID_TLC(ASUS_KBD_HID_UPAGE, ASUS_KBD_HID_USAGE),
	  HID_BVP(BUS_USB, 0x0b05, 0x8588) },
};

#ifdef EVDEV_SUPPORT
static const struct {
	uint8_t		code;
	uint16_t	key;
} asus_kbd_evdev_map[] = {
	{ 0x10, KEY_BRIGHTNESSDOWN },	/* Fn+F7 screen brightness down */
	{ 0x20, KEY_BRIGHTNESSUP },	/* Fn+F8 screen brightness up */
	{ 0x35, KEY_DISPLAY_OFF },	/* Screen off / display toggle */
	{ 0x38, KEY_PROG3 },		/* Armoury Crate / ROG key */
	{ 0x4b, KEY_F14 },		/* Arrows / PgUp-PgDn toggle */
	{ 0x4e, KEY_FN_ESC },		/* Fn-lock toggle */
	{ 0x5c, KEY_PROG3 },		/* Fn+Space Power4Gear */
	{ 0x5f, KEY_PROG2 },		/* Programmable key */
	{ 0x61, KEY_SWITCHVIDEOMODE },	/* Fn+F9 display output switch */
	{ 0x6a, KEY_F13 },		/* Screenpad toggle */
	{ 0x6b, KEY_TOUCHPAD_TOGGLE },	/* Fn+F10 touchpad toggle */
	{ 0x6c, KEY_SLEEP },		/* Fn+F11 sleep */
	{ 0x7c, KEY_MICMUTE },		/* Mic mute */
	{ 0x7e, KEY_EMOJI_PICKER },	/* Emoji picker */
	{ 0x82, KEY_CAMERA },		/* Camera toggle */
	{ 0x85, KEY_CAMERA },		/* Camera toggle (alt) */
	{ 0x86, KEY_PROG1 },		/* MyASUS key */
	{ 0x88, KEY_RFKILL },		/* Airplane mode / RF kill */
	{ 0x8b, KEY_PROG1 },		/* ProArt Creator Hub key */
	{ 0x92, KEY_CALC },		/* Fn+Enter calculator */
	{ 0x99, KEY_PROG4 },		/* Fan / Performance profile (alt) */
	{ 0xa5, KEY_F15 },		/* ROG Ally left back */
	{ 0xa6, KEY_F16 },		/* ROG Ally QAM */
	{ 0xa7, KEY_F17 },		/* ROG Ally ROG long-press */
	{ 0xa8, KEY_F18 },		/* ROG Ally ROG long-press-release */
	{ 0xae, KEY_FN_F5 },		/* Fn+F5 fan / performance profile */
	{ 0xb2, KEY_PROG2 },		/* Fn+Left previous Aura mode */
	{ 0xb3, KEY_PROG4 },		/* Fn+Right next Aura mode */
	{ 0xb5, KEY_CALC },		/* Calculator */
	{ 0xba, KEY_PROG2 },		/* Fn+C ASUS Splendid */
	{ 0xc4, KEY_KBDILLUMUP },	/* Fn+F3 keyboard backlight up */
	{ 0xc5, KEY_KBDILLUMDOWN },	/* Fn+F2 keyboard backlight down */
	{ 0xc7, KEY_KBDILLUMTOGGLE },	/* Keyboard backlight toggle */
};
#endif

static int
asus_kbd_send_feature(struct asus_kbd_hid_softc *sc, const uint8_t *payload,
    size_t payload_len)
{

	sx_assert(&sc->sx, SA_XLOCKED);

	if (payload_len > sc->feat_len)
		return (EINVAL);

	memset(sc->feat_buf, 0, sc->feat_len);
	memcpy(sc->feat_buf, payload, payload_len);

	return (hid_set_report(sc->dev, sc->feat_buf, sc->feat_len,
	    HID_FEATURE_REPORT, ASUS_KBD_FEATURE_REPORT_ID));
}

static int
asus_kbd_hw_init(struct asus_kbd_hid_softc *sc)
{
	static const uint8_t init_cmd[] = {
		ASUS_KBD_FEATURE_REPORT_ID,
		'A', 'S', 'U', 'S', ' ', 'T', 'e', 'c', 'h', '.', 'I', 'n', 'c', '.', 0x00
	};
	static const uint8_t oobe_cmd[] = {
		ASUS_KBD_FEATURE_REPORT_ID, 0x05, 0x20, 0x31, 0x00, 0x1a
	};
	int error;

	sx_assert(&sc->sx, SA_XLOCKED);

	error = asus_kbd_send_feature(sc, init_cmd, sizeof(init_cmd));
	if (error != 0)
		return (error);

	/* Best-effort OOBE / function unlock; ignore if model ignores it. */
	(void)asus_kbd_send_feature(sc, oobe_cmd, sizeof(oobe_cmd));
	return (0);
}

static int
asus_kbd_hw_set_brightness(struct asus_kbd_hid_softc *sc, uint32_t level)
{
	uint8_t cmd[5];
	int error;

	sx_assert(&sc->sx, SA_XLOCKED);

	if (level > 3)
		return (EINVAL);

	cmd[0] = ASUS_KBD_FEATURE_REPORT_ID;
	cmd[1] = 0xba;
	cmd[2] = 0xc5;
	cmd[3] = 0xc4;
	cmd[4] = (uint8_t)level;

	error = asus_kbd_send_feature(sc, cmd, sizeof(cmd));
	if (error == 0)
		sc->brightness = level;
	return (error);
}

static int
asus_kbd_bridge_get_cb(device_t dev, uint32_t *level)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);

	sx_xlock(&sc->sx);
	*level = sc->brightness;
	sx_xunlock(&sc->sx);
	return (0);
}

static int
asus_kbd_bridge_set_cb(device_t dev, uint32_t level)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);
	int error;

	sx_xlock(&sc->sx);
	error = asus_kbd_hw_set_brightness(sc, level);
	sx_xunlock(&sc->sx);
	return (error);
}

static void
asus_kbd_key_task(void *context, int pending __unused)
{
	struct asus_kbd_hid_softc *sc = context;
	uint8_t code;
	uint32_t next;

	for (;;) {
		mtx_lock(&sc->q_mtx);
		if (sc->detaching || sc->q_head == sc->q_tail) {
			mtx_unlock(&sc->q_mtx);
			break;
		}
		code = sc->pending_keys[sc->q_head];
		sc->q_head = (sc->q_head + 1) % ASUS_KBD_PENDING_QSIZE;
		mtx_unlock(&sc->q_mtx);

		if (!asus_wmi_get_handle_keys())
			continue;

		if (code == 0xc4 || code == 0xc5) {
			sx_xlock(&sc->sx);
			next = sc->brightness;
			if (code == 0xc4 && next < 3)
				next++;
			else if (code == 0xc5 && next > 0)
				next--;
			(void)asus_kbd_hw_set_brightness(sc, next);
			sx_xunlock(&sc->sx);
		} else if (code == 0xae) {
			(void)asus_wmi_cycle_throttle_policy();
		}
	}
}

static void
asus_kbd_hid_intr(void *context, void *data, hid_size_t len)
{
	struct asus_kbd_hid_softc *sc = context;
	const uint8_t *buf = data;
	uint8_t code;
	uint8_t next_tail;

	if (len < 2 || buf == NULL)
		return;
	if (buf[0] != ASUS_KBD_FEATURE_REPORT_ID)
		return;

	code = buf[1];
	if (code == 0x00)
		return;

#ifdef EVDEV_SUPPORT
	if (sc->evdev != NULL) {
		for (int i = 0; i < (int)nitems(asus_kbd_evdev_map); i++) {
			if (asus_kbd_evdev_map[i].code == code) {
				evdev_push_key(sc->evdev,
				    asus_kbd_evdev_map[i].key, 1);
				evdev_sync(sc->evdev);
				evdev_push_key(sc->evdev,
				    asus_kbd_evdev_map[i].key, 0);
				evdev_sync(sc->evdev);
				break;
			}
		}
	}
#endif

	if (code == 0xc4 || code == 0xc5 || code == 0xae) {
		mtx_lock(&sc->q_mtx);
		if (!sc->detaching) {
			next_tail = (sc->q_tail + 1) % ASUS_KBD_PENDING_QSIZE;
			if (next_tail != sc->q_head) {
				sc->pending_keys[sc->q_tail] = code;
				sc->q_tail = next_tail;
				taskqueue_enqueue(taskqueue_thread,
				    &sc->key_task);
			}
		}
		mtx_unlock(&sc->q_mtx);
	}
}

static int
asus_kbd_hid_sysctl(SYSCTL_HANDLER_ARGS)
{
	struct asus_kbd_hid_softc *sc = oidp->oid_arg1;
	int arg;
	int error;

	sx_xlock(&sc->sx);
	arg = (int)sc->brightness;
	sx_xunlock(&sc->sx);

	/* No lock across the user copy, which may fault and sleep. */
	error = sysctl_handle_int(oidp, &arg, 0, req);
	if (error != 0 || req->newptr == NULL)
		return (error);
	if (arg < 0 || arg > 3)
		return (EINVAL);

	sx_xlock(&sc->sx);
	error = asus_kbd_hw_set_brightness(sc, (uint32_t)arg);
	sx_xunlock(&sc->sx);

	return (error);
}

static int
asus_kbd_backlight_update_status(device_t dev, struct backlight_props *props)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);
	uint32_t level;
	int error;

	level = asus_kbd_pct_to_level(props->brightness);
	sx_xlock(&sc->sx);
	error = asus_kbd_hw_set_brightness(sc, level);
	sx_xunlock(&sc->sx);

	return (error);
}

static int
asus_kbd_backlight_get_status(device_t dev, struct backlight_props *props)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);

	sx_xlock(&sc->sx);
	props->brightness = asus_kbd_backlight_levels[sc->brightness & 0x3];
	sx_xunlock(&sc->sx);

	props->nlevels = nitems(asus_kbd_backlight_levels);
	memcpy(props->levels, asus_kbd_backlight_levels,
	    sizeof(asus_kbd_backlight_levels));

	return (0);
}

static int
asus_kbd_backlight_get_info(device_t dev, struct backlight_info *info)
{

	info->type = BACKLIGHT_TYPE_KEYBOARD;
	strlcpy(info->name, "ASUS N-KEY Keyboard", BACKLIGHTMAXNAMELENGTH);
	return (0);
}

static int
asus_kbd_hid_probe(device_t dev)
{
	int error;

	error = HIDBUS_LOOKUP_DRIVER_INFO(dev, asus_kbd_hid_devs);
	if (error != 0)
		return (error);

	hidbus_set_desc(dev, "ASUS N-KEY Keyboard Backlight");
	return (BUS_PROBE_DEFAULT);
}

static int
asus_kbd_hid_attach(device_t dev)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);
	void *d_ptr = NULL;
	hid_size_t d_len = 0;
	int rsz;
	int error;

	sc->dev = dev;
	/*
	 * Private sysctl context: the device one is only freed after the
	 * softc, so a handler could race with detach.  Freed in detach
	 * before any lock is destroyed (this also drains running handlers).
	 */
	sysctl_ctx_init(&sc->sysctl_ctx);
	sx_init(&sc->sx, "asus_kbd_hid");
	mtx_init(&sc->q_mtx, "asus_kbd_q", NULL, MTX_DEF);
	TASK_INIT(&sc->key_task, 0, asus_kbd_key_task, sc);

	error = hid_get_report_descr(dev, &d_ptr, &d_len);
	if (error != 0) {
		device_printf(dev, "Failed to get report descriptor: %d\n",
		    error);
		goto fail_locks;
	}

	rsz = hid_report_size(d_ptr, d_len, hid_feature,
	    ASUS_KBD_FEATURE_REPORT_ID);
	if (rsz >= 16 && rsz <= ASUS_KBD_MAX_REPORT_LEN)
		sc->feat_len = (hid_size_t)rsz;
	else
		sc->feat_len = ASUS_KBD_DEFAULT_REPORT_LEN;

	sc->feat_buf = malloc(sc->feat_len, M_ASUS_KBD_HID, M_WAITOK | M_ZERO);

	sx_xlock(&sc->sx);
	error = asus_kbd_hw_init(sc);
	if (error != 0) {
		sx_xunlock(&sc->sx);
		device_printf(dev, "HID keyboard init failed: %d\n", error);
		goto fail_mem;
	}
	sc->brightness = 1;
	error = asus_kbd_hw_set_brightness(sc, sc->brightness);
	if (error != 0)
		device_printf(dev, "Initial backlight set failed: %d\n", error);
	sx_xunlock(&sc->sx);

	SYSCTL_ADD_PROC(&sc->sysctl_ctx,
	    SYSCTL_CHILDREN(device_get_sysctl_tree(dev)), OID_AUTO,
	    "kbd_backlight", CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_MPSAFE,
	    sc, 0, asus_kbd_hid_sysctl, "I",
	    "Keyboard backlight brightness control (0-3)");

	sc->backlight = backlight_register("asus_kbd", dev);
	if (sc->backlight == NULL) {
		device_printf(dev, "Failed to register backlight device\n");
		error = ENXIO;
		goto fail_mem;
	}

#ifdef EVDEV_SUPPORT
	{
		const struct hid_device_info *hw = hid_get_device_info(dev);
		sc->evdev = evdev_alloc();
	evdev_set_name(sc->evdev, device_get_desc(dev));
	evdev_set_phys(sc->evdev, device_get_nameunit(dev));
	if (hw != NULL)
		evdev_set_id(sc->evdev, hw->idBus, hw->idVendor,
		    hw->idProduct, hw->idVersion);
	else
		evdev_set_id(sc->evdev, BUS_USB, 0x0b05, 0x19b6, 1);
	evdev_support_event(sc->evdev, EV_SYN);
	evdev_support_event(sc->evdev, EV_KEY);
	for (int i = 0; i < (int)nitems(asus_kbd_evdev_map); i++)
		evdev_support_key(sc->evdev, asus_kbd_evdev_map[i].key);
	error = evdev_register(sc->evdev);
	if (error != 0) {
		device_printf(dev, "Failed to register evdev: %d\n", error);
		goto fail_evdev;
	}
	}
#endif

	asus_kbd_hid_register(dev, asus_kbd_bridge_get_cb,
	    asus_kbd_bridge_set_cb);

	hidbus_set_intr(dev, asus_kbd_hid_intr, sc);
	error = hid_intr_start(dev);
	if (error != 0)
		device_printf(dev, "hid_intr_start failed (non-fatal): %d\n",
		    error);

	return (0);

#ifdef EVDEV_SUPPORT
fail_evdev:
	evdev_free(sc->evdev);
	sc->evdev = NULL;
	if (sc->backlight != NULL) {
		backlight_destroy(sc->backlight);
		sc->backlight = NULL;
	}
#endif
fail_mem:
	free(sc->feat_buf, M_ASUS_KBD_HID);
	sc->feat_buf = NULL;
fail_locks:
	(void)sysctl_ctx_free(&sc->sysctl_ctx);
	mtx_destroy(&sc->q_mtx);
	sx_destroy(&sc->sx);
	return (error);
}

static int
asus_kbd_hid_detach(device_t dev)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);

	/* Drain sysctl handlers first; EBUSY leaves the device intact. */
	if (sysctl_ctx_free(&sc->sysctl_ctx) != 0)
		return (EBUSY);

	asus_kbd_hid_unregister(dev);

	mtx_lock(&sc->q_mtx);
	sc->detaching = true;
	mtx_unlock(&sc->q_mtx);

	(void)hid_intr_stop(dev);
	hidbus_set_intr(dev, NULL, NULL);
	taskqueue_drain(taskqueue_thread, &sc->key_task);

	if (sc->backlight != NULL) {
		backlight_destroy(sc->backlight);
		sc->backlight = NULL;
	}
#ifdef EVDEV_SUPPORT
	if (sc->evdev != NULL) {
		evdev_free(sc->evdev);
		sc->evdev = NULL;
	}
#endif
	if (sc->feat_buf != NULL) {
		free(sc->feat_buf, M_ASUS_KBD_HID);
		sc->feat_buf = NULL;
	}

	mtx_destroy(&sc->q_mtx);
	sx_destroy(&sc->sx);
	return (0);
}

static int
asus_kbd_hid_suspend(device_t dev)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);
	uint32_t saved;

	sx_xlock(&sc->sx);
	saved = sc->brightness;
	(void)asus_kbd_hw_set_brightness(sc, 0);
	sc->brightness = saved;
	sx_xunlock(&sc->sx);

	return (0);
}

static int
asus_kbd_hid_resume(device_t dev)
{
	struct asus_kbd_hid_softc *sc = device_get_softc(dev);

	sx_xlock(&sc->sx);
	if (asus_kbd_hw_init(sc) == 0)
		(void)asus_kbd_hw_set_brightness(sc, sc->brightness);
	sx_xunlock(&sc->sx);

	return (0);
}

static device_method_t asus_kbd_hid_methods[] = {
	DEVMETHOD(device_probe,		asus_kbd_hid_probe),
	DEVMETHOD(device_attach,	asus_kbd_hid_attach),
	DEVMETHOD(device_detach,	asus_kbd_hid_detach),
	DEVMETHOD(device_suspend,	asus_kbd_hid_suspend),
	DEVMETHOD(device_resume,	asus_kbd_hid_resume),

	DEVMETHOD(backlight_update_status, asus_kbd_backlight_update_status),
	DEVMETHOD(backlight_get_status,	asus_kbd_backlight_get_status),
	DEVMETHOD(backlight_get_info,	asus_kbd_backlight_get_info),

	DEVMETHOD_END
};

static driver_t asus_kbd_hid_driver = {
	.name = "asus_kbd_hid",
	.methods = asus_kbd_hid_methods,
	.size = sizeof(struct asus_kbd_hid_softc),
};

DRIVER_MODULE(asus_kbd_hid, hidbus, asus_kbd_hid_driver, NULL, NULL);
MODULE_DEPEND(asus_kbd_hid, hid, 1, 1, 1);
MODULE_DEPEND(asus_kbd_hid, hidbus, 1, 1, 1);
MODULE_DEPEND(asus_kbd_hid, backlight, 1, 1, 1);
#ifdef EVDEV_SUPPORT
MODULE_DEPEND(asus_kbd_hid, evdev, 1, 1, 1);
#endif
MODULE_VERSION(asus_kbd_hid, 1);
HID_PNP_INFO(asus_kbd_hid_devs);
