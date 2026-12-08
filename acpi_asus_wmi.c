/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2012 Alexander Motin <mav@FreeBSD.org>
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
#include "opt_acpi.h"
#include "opt_evdev.h"
#include <sys/param.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/proc.h>
#include <sys/kernel.h>
#include <sys/bus.h>
#include <sys/sbuf.h>
#include <sys/module.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include <contrib/dev/acpica/include/acpi.h>
#include <contrib/dev/acpica/include/accommon.h>
#include <dev/acpica/acpivar.h>
#include "acpi_wmi_if.h"

#include <dev/backlight/backlight.h>
#include "backlight_if.h"

#ifdef EVDEV_SUPPORT
#include <dev/evdev/input.h>
#include <dev/evdev/evdev.h>
#define	NO_KEY	KEY_RESERVED
#endif

#include "acpi_asus_wmi.h"

#define	_COMPONENT	ACPI_OEM
ACPI_MODULE_NAME("ASUS-WMI")

enum asus_sysctl_kind {
	ASUS_SYSCTL_BOOL = 0,		/* DSTS STATUS_BIT / UNKNOWN_BIT */
	ASUS_SYSCTL_INT_MASK_FF,	/* DSTS raw byte (val & 0xff) */
	ASUS_SYSCTL_TEMP_LEGACY,	/* DSTS deci-Kelvin -> C */
	ASUS_SYSCTL_FAN_LEGACY,		/* DSTS 0..3 */
	ASUS_SYSCTL_FAN_RPM,		/* DSTS 0x00010000 + rpm/100 */
	ASUS_SYSCTL_TEMP_C,		/* DSTS 0x00010000 | temp_c */
	ASUS_SYSCTL_KBD_BKL_WMI,	/* WMI 0x00050021 */
	ASUS_SYSCTL_KBD_BKL_HID,	/* USB HID 0x5a bridge */
	ASUS_SYSCTL_TTP,		/* 0..2 cached */
	ASUS_SYSCTL_RSOC,		/* 40..100 cached */
	ASUS_SYSCTL_PPT,		/* power/current limit cached */
	ASUS_SYSCTL_WHISPER,		/* 0..1 cached */
	ASUS_SYSCTL_LID_FLIP_ROG,	/* 0..3 from DSTS */
	ASUS_SYSCTL_AC_STATUS,		/* 0..2 from DSTS */
	ASUS_SYSCTL_RAW_01,		/* DSTS bit 0 (0/1) */
};

struct asus_fan_curve {
	bool		present;
	bool		enabled;
	uint8_t		temp[ASUS_FAN_CURVE_POINTS];
	uint8_t		pwm[ASUS_FAN_CURVE_POINTS];
	uint8_t		def_temp[ASUS_FAN_CURVE_PROFILES][ASUS_FAN_CURVE_POINTS];
	uint8_t		def_pwm[ASUS_FAN_CURVE_PROFILES][ASUS_FAN_CURVE_POINTS];
};

enum asus_fan_id {
	ASUS_FAN_CPU = 0,
	ASUS_FAN_GPU = 1,
	ASUS_FAN_MID = 2,
	ASUS_FAN_COUNT
};

struct acpi_asus_wmi_softc {
	device_t		dev;
	device_t		wmi_dev;
	const char		*notify_guid;
	struct sysctl_ctx_list	*sysctl_ctx;
	struct sysctl_ctx_list	sysctl_ctx_store;
	struct sysctl_oid	*sysctl_tree;
	int			dsts_id;
	int			handle_keys;
	bool			event_queue;
	bool			kbd_bkl_hid;
	bool			has_tablet_mode;
	struct cdev		*kbd_bkl;
	uint32_t		kbd_bkl_level;
	uint32_t		tuf_rgb_mode;
	uint32_t		ttp_mode;	/* last policy requested by sw */
	uint32_t		ttp_choices;	/* policies the firmware accepts */
	bool			ttp_present;	/* THROTTLE_THERMAL_POLICY probed */
	bool			ttp_valid;	/* ttp_mode was explicitly set */
	char			ttp_choices_str[ASUS_TTP_CHOICES_LEN];
	int			rsoc;
	bool			rsoc_present;	/* RSOC charge limit probed */
	bool			rsoc_valid;	/* rsoc was explicitly set */
	int			whisper_mode;
	int			ppt_pl1_spl;
	int			ppt_pl2_sppt;
	int			ppt_edc;
	int			ppt_tdc;
	int			nv_dyn_boost;
	int			nv_therm_target;
	struct asus_fan_curve	fan_curves[ASUS_FAN_COUNT];
#ifdef EVDEV_SUPPORT
	struct evdev_dev	*evdev;
#endif
};

static const struct {
	const char		*name;
	uint32_t		dev_id;
	const char		*description;
	bool			rdonly;
	enum asus_sysctl_kind	kind;
	int			min_val;
	int			max_val;
} acpi_asus_wmi_sysctls[] = {
	{
		.name		= "hw_switch",
		.dev_id		= ASUS_WMI_DEVID_HW_SWITCH,
		.description	= "hw_switch",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "wireless_led",
		.dev_id		= ASUS_WMI_DEVID_WIRELESS_LED,
		.description	= "Wireless LED control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "cwap",
		.dev_id		= ASUS_WMI_DEVID_CWAP,
		.description	= "Alt+F2 function",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "wlan",
		.dev_id		= ASUS_WMI_DEVID_WLAN,
		.description	= "WLAN power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "bluetooth",
		.dev_id		= ASUS_WMI_DEVID_BLUETOOTH,
		.description	= "Bluetooth power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "gps",
		.dev_id		= ASUS_WMI_DEVID_GPS,
		.description	= "GPS power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "wimax",
		.dev_id		= ASUS_WMI_DEVID_WIMAX,
		.description	= "WiMAX power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "wwan3g",
		.dev_id		= ASUS_WMI_DEVID_WWAN3G,
		.description	= "WWAN-3G power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "uwb",
		.dev_id		= ASUS_WMI_DEVID_UWB,
		.description	= "UWB power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led1",
		.dev_id		= ASUS_WMI_DEVID_LED1,
		.description	= "LED1 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led2",
		.dev_id		= ASUS_WMI_DEVID_LED2,
		.description	= "LED2 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led3",
		.dev_id		= ASUS_WMI_DEVID_LED3,
		.description	= "LED3 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led4",
		.dev_id		= ASUS_WMI_DEVID_LED4,
		.description	= "LED4 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led5",
		.dev_id		= ASUS_WMI_DEVID_LED5,
		.description	= "LED5 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "led6",
		.dev_id		= ASUS_WMI_DEVID_LED6,
		.description	= "LED6 control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "backlight",
		.dev_id		= ASUS_WMI_DEVID_BACKLIGHT,
		.description	= "LCD backlight on/off control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "brightness",
		.dev_id		= ASUS_WMI_DEVID_BRIGHTNESS,
		.description	= "LCD backlight brightness control",
		.kind		= ASUS_SYSCTL_INT_MASK_FF,
	},
	{
		.name		= "panel_od",
		.dev_id		= ASUS_WMI_DEVID_PANEL_OD,
		.description	= "Panel overdrive (0 - off, 1 - on)",
		.kind		= ASUS_SYSCTL_RAW_01,
		.min_val	= 0,
		.max_val	= 1,
	},
	{
		.name		= "mini_led_mode",
		.dev_id		= ASUS_WMI_DEVID_MINI_LED_MODE,
		.description	= "Mini-LED backlight mode",
		.kind		= ASUS_SYSCTL_INT_MASK_FF,
		.min_val	= 0,
		.max_val	= 2,
	},
	{
		.name		= "kbd_backlight",
		.dev_id		= ASUS_WMI_DEVID_KBD_BACKLIGHT,
		.description	= "Keyboard backlight brightness control (0-3)",
		.kind		= ASUS_SYSCTL_KBD_BKL_WMI,
		.min_val	= 0,
		.max_val	= 3,
	},
	{
		.name		= "light_sensor",
		.dev_id		= ASUS_WMI_DEVID_LIGHT_SENSOR,
		.description	= "Ambient light sensor",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "camera",
		.dev_id		= ASUS_WMI_DEVID_CAMERA,
		.description	= "Camera power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "tablet_mode",
		.dev_id		= ASUS_WMI_DEVID_LID_FLIP_ROG,
		.description	= "Lid flip / tablet mode (0 - laptop, 1 - tablet, 2 - tent, 3 - stand)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_LID_FLIP_ROG,
	},
	{
		.name		= "cardreader",
		.dev_id		= ASUS_WMI_DEVID_CARDREADER,
		.description	= "Cardreader power control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "gpu_mux_mode",
		.dev_id		= ASUS_WMI_DEVID_GPU_MUX,
		.description	= "GPU MUX mode (0 - dGPU, 1 - Optimus)",
		.kind		= ASUS_SYSCTL_RAW_01,
		.min_val	= 0,
		.max_val	= 1,
	},
	{
		.name		= "egpu_connected",
		.dev_id		= ASUS_WMI_DEVID_EGPU_ALT,
		.description	= "XG Mobile eGPU connection status",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_RAW_01,
	},
	{
		.name		= "egpu_status",
		.dev_id		= ASUS_WMI_DEVID_EGPU_CONNECTED,
		.description	= "XG Mobile eGPU ready status",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_RAW_01,
	},
	{
		.name		= "egpu_enable",
		.dev_id		= ASUS_WMI_DEVID_EGPU,
		.description	= "XG Mobile eGPU enable (0 - off, 1 - on)",
		.kind		= ASUS_SYSCTL_RAW_01,
		.min_val	= 0,
		.max_val	= 1,
	},
	{
		.name		= "dgpu_disable",
		.dev_id		= ASUS_WMI_DEVID_DGPU,
		.description	= "Disable discrete GPU (0 - enabled, 1 - disabled)",
		.kind		= ASUS_SYSCTL_RAW_01,
		.min_val	= 0,
		.max_val	= 1,
	},
	{
		.name		= "touchpad",
		.dev_id		= ASUS_WMI_DEVID_TOUCHPAD,
		.description	= "Touchpad control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "touchpad_led",
		.dev_id		= ASUS_WMI_DEVID_TOUCHPAD_LED,
		.description	= "Touchpad LED control",
		.kind		= ASUS_SYSCTL_BOOL,
	},
	{
		.name		= "themperature",
		.dev_id		= ASUS_WMI_DEVID_THERMAL_CTRL,
		.description	= "Temperature (C)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_TEMP_LEGACY,
	},
	{
		.name		= "fan_speed",
		.dev_id		= ASUS_WMI_DEVID_FAN_CTRL,
		.description	= "Fan speed (0-3)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_FAN_LEGACY,
	},
	{
		.name		= "cpu_fan_rpm",
		.dev_id		= ASUS_WMI_DEVID_CPU_FAN_CTRL,
		.description	= "CPU fan speed (RPM)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_FAN_RPM,
	},
	{
		.name		= "gpu_fan_rpm",
		.dev_id		= ASUS_WMI_DEVID_GPU_FAN_CTRL,
		.description	= "GPU fan speed (RPM)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_FAN_RPM,
	},
	{
		.name		= "mid_fan_rpm",
		.dev_id		= ASUS_WMI_DEVID_MID_FAN_CTRL,
		.description	= "Middle fan speed (RPM)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_FAN_RPM,
	},
	{
		.name		= "cpu_temp",
		.dev_id		= ASUS_WMI_DEVID_CPU_TEMP,
		.description	= "EC CPU temperature (C)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_TEMP_C,
	},
	{
		.name		= "gpu_temp",
		.dev_id		= ASUS_WMI_DEVID_GPU_TEMP,
		.description	= "EC GPU temperature (C)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_TEMP_C,
	},
	{
		.name		= "processor_state",
		.dev_id		= ASUS_WMI_DEVID_PROCESSOR_STATE,
		.description	= "Processor state",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_FAN_LEGACY,
	},
	{
		.name		= "charge_control_end_threshold",
		.dev_id		= ASUS_WMI_DEVID_RSOC,
		.description	= "Battery charge end threshold (40-100%)",
		.kind		= ASUS_SYSCTL_RSOC,
		.min_val	= ASUS_RSOC_MIN,
		.max_val	= ASUS_RSOC_MAX,
	},
	{
		.name		= "ac_status",
		.dev_id		= ASUS_WMI_DEVID_AC_STATUS,
		.description	= "AC adapter status (0 - battery, 1 - AC, 2 - Type-C)",
		.rdonly		= true,
		.kind		= ASUS_SYSCTL_AC_STATUS,
	},
	{
		.name		= "throttle_thermal_policy",
		.dev_id		= ASUS_WMI_DEVID_THROTTLE_THERMAL_POLICY,
		.description	= "Throttle Thermal Policy (0 - default, 1 - overboost, 2 - silent)",
		.kind		= ASUS_SYSCTL_TTP,
		.min_val	= 0,
		.max_val	= 2,
	},
	{
		.name		= "nv_whisper_mode",
		.dev_id		= ASUS_WMI_DEVID_WHISPER_MODE,
		.description	= "NVIDIA WhisperMode (0 - off, 1 - on)",
		.kind		= ASUS_SYSCTL_WHISPER,
		.min_val	= 0,
		.max_val	= 1,
	},
	{
		.name		= "ppt_pl1_spl",
		.dev_id		= ASUS_WMI_DEVID_PPT_PL1_SPL,
		.description	= "CPU sustained power limit PPT PL1/SPL (W)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 5,
		.max_val	= 150,
	},
	{
		.name		= "ppt_pl2_sppt",
		.dev_id		= ASUS_WMI_DEVID_PPT_PL2_SPPT,
		.description	= "CPU short boost power limit PPT PL2/SPPT (W)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 5,
		.max_val	= 150,
	},
	{
		.name		= "ppt_edc",
		.dev_id		= ASUS_WMI_DEVID_PPT_EDC,
		.description	= "AMD electrical design current limit EDC (A)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 10,
		.max_val	= 250,
	},
	{
		.name		= "ppt_tdc",
		.dev_id		= ASUS_WMI_DEVID_PPT_TDC,
		.description	= "AMD thermal design current limit TDC (A)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 10,
		.max_val	= 250,
	},
	{
		.name		= "nv_dynamic_boost",
		.dev_id		= ASUS_WMI_DEVID_NV_DYN_BOOST,
		.description	= "NVIDIA Dynamic Boost limit (W)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 0,
		.max_val	= 50,
	},
	{
		.name		= "nv_temp_target",
		.dev_id		= ASUS_WMI_DEVID_NV_THERM_TARGET,
		.description	= "NVIDIA thermal target (C)",
		.kind		= ASUS_SYSCTL_PPT,
		.min_val	= 75,
		.max_val	= 87,
	},
	{
		.name		= "boot_sound",
		.dev_id		= ASUS_WMI_DEVID_BOOT_SOUND,
		.description	= "ROG boot chime sound (0 - off, 1 - on)",
		.kind		= ASUS_SYSCTL_RAW_01,
		.min_val	= 0,
		.max_val	= 1,
	},
};

#ifdef EVDEV_SUPPORT
static const struct {
	UINT32		notify;
	uint16_t	key;
} acpi_asus_wmi_evdev_map[] = {
	{ 0x20, KEY_BRIGHTNESSDOWN },
	{ 0x2f, KEY_BRIGHTNESSUP },
	{ 0x30, KEY_VOLUMEUP },
	{ 0x31, KEY_VOLUMEDOWN },
	{ 0x32, KEY_MUTE },
	{ 0x35, KEY_SCREENLOCK },
	{ 0x38, KEY_PROG3 },		/* Armoury Crate */
	{ 0x40, KEY_PREVIOUSSONG },
	{ 0x41, KEY_NEXTSONG },
	{ 0x43, KEY_STOPCD },		/* Stop/Eject */
	{ 0x45, KEY_PLAYPAUSE },
	{ 0x4f, KEY_LEFTMETA },		/* Fn-locked "Windows" Key */
	{ 0x4c, KEY_MEDIA },		/* WMP Key */
	{ 0x50, KEY_EMAIL },
	{ 0x51, KEY_WWW },
	{ 0x55, KEY_CALC },
	{ 0x57, NO_KEY },		/* Battery mode */
	{ 0x58, NO_KEY },		/* AC mode */
	{ 0x5C, KEY_F15 },		/* Power Gear key */
	{ 0x5D, KEY_WLAN },		/* Wireless console Toggle */
	{ 0x5E, KEY_WLAN },		/* Wireless console Enable */
	{ 0x5F, KEY_WLAN },		/* Wireless console Disable */
	{ 0x60, KEY_TOUCHPAD_ON },
	{ 0x61, KEY_SWITCHVIDEOMODE },	/* SDSP LCD only */
	{ 0x62, KEY_SWITCHVIDEOMODE },	/* SDSP CRT only */
	{ 0x63, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT */
	{ 0x64, KEY_SWITCHVIDEOMODE },	/* SDSP TV */
	{ 0x65, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + TV */
	{ 0x66, KEY_SWITCHVIDEOMODE },	/* SDSP CRT + TV */
	{ 0x67, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT + TV */
	{ 0x6B, KEY_TOUCHPAD_TOGGLE },
	{ 0x6E, NO_KEY },		/* Low Battery notification */
	{ 0x71, KEY_F13 },		/* General-purpose button */
	{ 0x79, NO_KEY },		/* Charger type detection */
	{ 0x7a, KEY_ALS_TOGGLE },	/* Ambient Light Sensor Toggle */
	{ 0x7c, KEY_MICMUTE },
	{ 0x7D, KEY_BLUETOOTH },	/* Bluetooth Enable */
	{ 0x7E, KEY_BLUETOOTH },	/* Bluetooth Disable */
	{ 0x82, KEY_CAMERA },
	{ 0x86, KEY_PROG1 },		/* MyASUS Key */
	{ 0x88, KEY_RFKILL },		/* Radio Toggle Key */
	{ 0x8A, KEY_PROG1 },		/* Color enhancement mode */
	{ 0x8C, KEY_SWITCHVIDEOMODE },	/* SDSP DVI only */
	{ 0x8D, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + DVI */
	{ 0x8E, KEY_SWITCHVIDEOMODE },	/* SDSP CRT + DVI */
	{ 0x8F, KEY_SWITCHVIDEOMODE },	/* SDSP TV + DVI */
	{ 0x90, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT + DVI */
	{ 0x91, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + TV + DVI */
	{ 0x92, KEY_SWITCHVIDEOMODE },	/* SDSP CRT + TV + DVI */
	{ 0x93, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT + TV + DVI */
	{ 0x95, KEY_MEDIA },
	{ 0x99, KEY_PHONE },		/* Conflicts with fan mode switch */
	{ 0xA0, KEY_SWITCHVIDEOMODE },	/* SDSP HDMI only */
	{ 0xA1, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + HDMI */
	{ 0xA2, KEY_SWITCHVIDEOMODE },	/* SDSP CRT + HDMI */
	{ 0xA3, KEY_SWITCHVIDEOMODE },	/* SDSP TV + HDMI */
	{ 0xA4, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT + HDMI */
	{ 0xA5, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + TV + HDMI */
	{ 0xA6, KEY_SWITCHVIDEOMODE },	/* SDSP CRT + TV + HDMI */
	{ 0xA7, KEY_SWITCHVIDEOMODE },	/* SDSP LCD + CRT + TV + HDMI */
	{ 0xAE, KEY_FN_F5 },		/* Fn+F5 fan mode on 2020+ */
	{ 0xB3, KEY_PROG4 },		/* AURA */
	{ 0xB5, KEY_CALC },
	{ 0xC4, KEY_KBDILLUMUP },
	{ 0xC5, KEY_KBDILLUMDOWN },
	{ 0xC6, NO_KEY },		/* Ambient Light Sensor notification */
	{ 0xFA, KEY_PROG2 },		/* Lid flip action */
	{ 0xBD, KEY_PROG2 },		/* Lid flip action on ROG Flow */
};
#endif

ACPI_SERIAL_DECL(asus_wmi, "ASUS WMI device");

static struct acpi_asus_wmi_softc *asus_wmi_singleton;

static void	acpi_asus_wmi_identify(driver_t *driver, device_t parent);
static int	acpi_asus_wmi_probe(device_t dev);
static int	acpi_asus_wmi_attach(device_t dev);
static int	acpi_asus_wmi_detach(device_t dev);
static int	acpi_asus_wmi_suspend(device_t dev);
static int	acpi_asus_wmi_resume(device_t dev);

static int	acpi_asus_wmi_sysctl(SYSCTL_HANDLER_ARGS);
static int	acpi_asus_wmi_kbd_bkl_hid_sysctl(SYSCTL_HANDLER_ARGS);
static int	acpi_asus_wmi_fan_curve_sysctl(SYSCTL_HANDLER_ARGS);
static int	acpi_asus_wmi_fan_curve_def_sysctl(SYSCTL_HANDLER_ARGS);
static int	acpi_asus_wmi_fan_curve_en_sysctl(SYSCTL_HANDLER_ARGS);
static int	acpi_asus_wmi_sysctl_set(struct acpi_asus_wmi_softc *sc,
		    int idx, int arg, bool *ttp_changed);
static int	acpi_asus_wmi_sysctl_get(struct acpi_asus_wmi_softc *sc,
		    int idx, int *outval);
static int	acpi_asus_wmi_evaluate_method5(device_t wmi_dev, int method,
		    UINT32 arg0, UINT32 arg1, UINT32 arg2, UINT32 arg3,
		    UINT32 arg4, UINT32 *retval);
static int	acpi_asus_wmi_evaluate_method(device_t wmi_dev, int method,
		    UINT32 arg0, UINT32 arg1, UINT32 arg2, UINT32 *retval);
static int	acpi_asus_wmi_evaluate_method_buf(device_t wmi_dev, int method,
		    UINT32 arg0, UINT32 arg1, uint8_t *buf, size_t buflen,
		    size_t *outlen);
static int	acpi_wpi_asus_get_devstate(struct acpi_asus_wmi_softc *sc,
		    UINT32 dev_id, UINT32 *retval);
static int	acpi_wpi_asus_set_devstate(struct acpi_asus_wmi_softc *sc,
		    UINT32 dev_id, UINT32 ctrl_param, UINT32 *retval);
static int	acpi_asus_wmi_get_event_code(device_t wmi_dev, UINT32 notify,
		    int *code);
static void	acpi_asus_wmi_notify(ACPI_HANDLE h, UINT32 notify,
		    void *context);
static int	acpi_asus_wmi_backlight_update_status(device_t dev,
		    struct backlight_props *props);
static int	acpi_asus_wmi_backlight_get_status(device_t dev,
		    struct backlight_props *props);
static int	acpi_asus_wmi_backlight_get_info(device_t dev,
		    struct backlight_info *info);

static device_method_t acpi_asus_wmi_methods[] = {
	/* Device interface */
	DEVMETHOD(device_identify,	acpi_asus_wmi_identify),
	DEVMETHOD(device_probe,		acpi_asus_wmi_probe),
	DEVMETHOD(device_attach,	acpi_asus_wmi_attach),
	DEVMETHOD(device_detach,	acpi_asus_wmi_detach),
	DEVMETHOD(device_suspend,	acpi_asus_wmi_suspend),
	DEVMETHOD(device_resume,	acpi_asus_wmi_resume),

	/* Backlight interface */
	DEVMETHOD(backlight_update_status, acpi_asus_wmi_backlight_update_status),
	DEVMETHOD(backlight_get_status,	acpi_asus_wmi_backlight_get_status),
	DEVMETHOD(backlight_get_info,	acpi_asus_wmi_backlight_get_info),

	DEVMETHOD_END
};

static driver_t acpi_asus_wmi_driver = {
	"acpi_asus_wmi",
	acpi_asus_wmi_methods,
	sizeof(struct acpi_asus_wmi_softc),
};

DRIVER_MODULE(acpi_asus_wmi, acpi_wmi, acpi_asus_wmi_driver, NULL, NULL);
MODULE_DEPEND(acpi_asus_wmi, acpi_wmi, 1, 1, 1);
MODULE_DEPEND(acpi_asus_wmi, acpi, 1, 1, 1);
MODULE_DEPEND(acpi_asus_wmi, backlight, 1, 1, 1);
#ifdef EVDEV_SUPPORT
MODULE_DEPEND(acpi_asus_wmi, evdev, 1, 1, 1);
#endif
MODULE_VERSION(acpi_asus_wmi, 1);

static __inline void
acpi_asus_wmi_free_buffer(ACPI_BUFFER *buf)
{

	if (buf != NULL && buf->Pointer != NULL) {
		AcpiOsFree(buf->Pointer);
		buf->Pointer = NULL;
	}
}

static inline uint32_t
devstate_to_kbd_bkl_level(UINT32 val)
{

	return (asus_kbd_level_to_pct(val));
}

static inline UINT32
kbd_bkl_level_to_devstate(uint32_t bkl)
{

	return (asus_kbd_level_to_devstate(bkl));
}

static uint32_t
asus_fan_dev_id(enum asus_fan_id fan)
{

	switch (fan) {
	case ASUS_FAN_CPU:
		return (ASUS_WMI_DEVID_CPU_FAN_CURVE);
	case ASUS_FAN_GPU:
		return (ASUS_WMI_DEVID_GPU_FAN_CURVE);
	case ASUS_FAN_MID:
		return (ASUS_WMI_DEVID_MID_FAN_CURVE);
	default:
		return (0);
	}
}

static int
asus_fan_curve_write_hw(struct acpi_asus_wmi_softc *sc, enum asus_fan_id fan)
{
	struct asus_fan_curve *fc;
	uint32_t dev_id;
	UINT32 a1, a2, a3, a4;

	ACPI_SERIAL_ASSERT(asus_wmi);

	if (fan >= ASUS_FAN_COUNT)
		return (EINVAL);
	fc = &sc->fan_curves[fan];
	if (!fc->present)
		return (ENODEV);
	dev_id = asus_fan_dev_id(fan);

	asus_fan_curve_pack(fc->temp, fc->pwm, &a1, &a2, &a3, &a4);

	return (acpi_asus_wmi_evaluate_method5(sc->wmi_dev,
	    ASUS_WMI_METHODID_DEVS, dev_id, a1, a2, a3, a4, NULL));
}

/*
 * Thermal policy backend.  Everything below is independent from the sysctl,
 * hotkey and devctl glue so that it can later be registered as a backend of
 * a generic platform_profile framework with a minimal diff.
 *
 * asus_wmi_policy_set() must be called with the ACPI serial lock held and
 * never emits notifications itself; callers emit them via
 * asus_wmi_policy_notify() after dropping the lock.
 */
static int
asus_wmi_policy_set(struct acpi_asus_wmi_softc *sc, uint32_t policy)
{
	UINT32 ret = 0;
	int error;

	ACPI_SERIAL_ASSERT(asus_wmi);

	if (!sc->ttp_present)
		return (ENXIO);
	if (!asus_ttp_valid(policy, sc->ttp_choices))
		return (EINVAL);
	error = acpi_wpi_asus_set_devstate(sc,
	    ASUS_WMI_DEVID_THROTTLE_THERMAL_POLICY, policy, &ret);
	if (error != 0)
		return (error);
	if (!asus_devs_retval_ok(ret)) {
		device_printf(sc->dev,
		    "firmware rejected thermal policy %u (retval %#x)\n",
		    policy, ret);
		return (EIO);
	}
	sc->ttp_mode = policy;
	sc->ttp_valid = true;
	return (0);
}

/* Tell devd(8) (and thus userland power daemons) about a policy change. */
static void
asus_wmi_policy_notify(uint32_t policy)
{
	char buf[ASUS_TTP_NOTIFY_LEN];

	/* devctl_notify() allocates M_NOWAIT; no locks may be held anyway. */
	asus_ttp_format_notify(buf, sizeof(buf), policy);
	devctl_notify("ACPI", "ASUS-WMI", "THERMAL_POLICY", buf);
}

static int
asus_wmi_rsoc_set(struct acpi_asus_wmi_softc *sc, int rsoc)
{
	UINT32 ret = 0;
	int error;

	ACPI_SERIAL_ASSERT(asus_wmi);

	if (!sc->rsoc_present)
		return (ENXIO);
	if (!asus_rsoc_valid(rsoc))
		return (EINVAL);
	error = acpi_wpi_asus_set_devstate(sc, ASUS_WMI_DEVID_RSOC,
	    (UINT32)rsoc, &ret);
	if (error != 0)
		return (error);
	if (!asus_devs_retval_ok(ret)) {
		device_printf(sc->dev,
		    "firmware rejected charge threshold %d (retval %#x)\n",
		    rsoc, ret);
		return (EIO);
	}
	sc->rsoc = rsoc;
	sc->rsoc_valid = true;
	return (0);
}

static int
asus_fan_curve_set_ttp(struct acpi_asus_wmi_softc *sc, uint32_t mode)
{
	int error;

	ACPI_SERIAL_ASSERT(asus_wmi);

	error = asus_wmi_policy_set(sc, mode);
	if (error != 0)
		return (error);
	/* The EC reverts to its factory fan curves on a policy change. */
	for (int f = 0; f < ASUS_FAN_COUNT; f++)
		sc->fan_curves[f].enabled = false;
	return (0);
}

/* Advance to the next supported policy.  Returns the new one in *newp. */
static int
asus_wmi_policy_cycle(struct acpi_asus_wmi_softc *sc, uint32_t *newp)
{
	uint32_t next;
	int error;

	ACPI_SERIAL_ASSERT(asus_wmi);

	next = asus_ttp_next(sc->ttp_mode, sc->ttp_choices);
	error = asus_fan_curve_set_ttp(sc, next);
	if (error == 0)
		*newp = next;
	return (error);
}

static void
asus_fan_curve_probe(struct acpi_asus_wmi_softc *sc, enum asus_fan_id fan,
    const char *prefix, struct sysctl_oid *tree)
{
	struct asus_fan_curve *fc;
	uint8_t buf[ASUS_FAN_CURVE_BUF_LEN];
	uint32_t dev_id;
	size_t outlen;
	char name_def[24];
	char name_en[24];
	int error;

	fc = &sc->fan_curves[fan];
	memset(fc, 0, sizeof(*fc));
	dev_id = asus_fan_dev_id(fan);

	for (uint32_t p = 0; p < ASUS_FAN_CURVE_PROFILES; p++) {
		memset(buf, 0, sizeof(buf));
		outlen = 0;
		error = acpi_asus_wmi_evaluate_method_buf(sc->wmi_dev,
		    sc->dsts_id, dev_id, p, buf, sizeof(buf), &outlen);
		if (error != 0 || outlen < ASUS_FAN_CURVE_BUF_LEN) {
			if (p == 0)
				return;
			/* Fall back to profile 0 if firmware lacks others. */
			memcpy(fc->def_temp[p], fc->def_temp[0],
			    ASUS_FAN_CURVE_POINTS);
			memcpy(fc->def_pwm[p], fc->def_pwm[0],
			    ASUS_FAN_CURVE_POINTS);
			continue;
		}
		for (int i = 0; i < ASUS_FAN_CURVE_POINTS; i++) {
			fc->def_temp[p][i] = buf[i];
			fc->def_pwm[p][i] = buf[ASUS_FAN_CURVE_POINTS + i];
		}
	}

	fc->present = true;
	fc->enabled = false;
	memcpy(fc->temp, fc->def_temp[0], ASUS_FAN_CURVE_POINTS);
	memcpy(fc->pwm, fc->def_pwm[0], ASUS_FAN_CURVE_POINTS);

	snprintf(name_def, sizeof(name_def), "%s_default", prefix);
	snprintf(name_en, sizeof(name_en), "%s_enable", prefix);

	SYSCTL_ADD_PROC(sc->sysctl_ctx, SYSCTL_CHILDREN(tree), OID_AUTO,
	    prefix, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_MPSAFE,
	    sc, (int)fan, acpi_asus_wmi_fan_curve_sysctl, "A",
	    "Custom fan curve (8 t:pwm pairs, e.g. 30:0,45:20,...)");
	SYSCTL_ADD_PROC(sc->sysctl_ctx, SYSCTL_CHILDREN(tree), OID_AUTO,
	    name_def, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_MPSAFE,
	    sc, (int)fan, acpi_asus_wmi_fan_curve_def_sysctl, "A",
	    "Factory default fan curve for current thermal profile");
	SYSCTL_ADD_PROC(sc->sysctl_ctx, SYSCTL_CHILDREN(tree), OID_AUTO,
	    name_en, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_MPSAFE,
	    sc, (int)fan, acpi_asus_wmi_fan_curve_en_sysctl, "I",
	    "Enable custom fan curve (0 - EC auto, 1 - custom)");
}

static void
acpi_asus_wmi_identify(driver_t *driver, device_t parent)
{

	/* Don't do anything if driver is disabled. */
	if (acpi_disabled("asus_wmi"))
		return;

	/* Add only a single device instance. */
	if (device_find_child(parent, "acpi_asus_wmi", DEVICE_UNIT_ANY) != NULL)
		return;

	/* Check management GUID to see whether system is compatible. */
	if (!ACPI_WMI_PROVIDES_GUID_STRING(parent, ACPI_ASUS_WMI_MGMT_GUID))
		return;

	if (BUS_ADD_CHILD(parent, 0, "acpi_asus_wmi", DEVICE_UNIT_ANY) == NULL)
		device_printf(parent, "add acpi_asus_wmi child failed\n");
}

static int
acpi_asus_wmi_probe(device_t dev)
{

	if (!ACPI_WMI_PROVIDES_GUID_STRING(device_get_parent(dev),
	    ACPI_ASUS_WMI_MGMT_GUID))
		return (EINVAL);
	device_set_desc(dev, "ASUS WMI device");
	return (0);
}

static int
acpi_asus_wmi_attach(device_t dev)
{
	struct acpi_asus_wmi_softc *sc;
	struct sysctl_oid *fc_tree;
	UINT32 val;
	int i, code;
	const char *notify_guid;
	bool have_kbd_bkl_wmi = false;
	bool any_fan_curve = false;

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);

	sc = device_get_softc(dev);
	sc->dev = dev;
	sc->wmi_dev = device_get_parent(dev);
	/*
	 * Use a private sysctl context rather than the device one: the device
	 * context is only torn down after the softc has been released, which
	 * would let a sysctl handler race with detach.  Detach frees this
	 * context first (draining in-flight handlers).
	 */
	sysctl_ctx_init(&sc->sysctl_ctx_store);
	sc->sysctl_ctx = &sc->sysctl_ctx_store;
	sc->handle_keys = 1;
	sc->rsoc = 100;
	sc->ppt_pl1_spl = -1;
	sc->ppt_pl2_sppt = -1;
	sc->ppt_edc = -1;
	sc->ppt_tdc = -1;
	sc->nv_dyn_boost = -1;
	sc->nv_therm_target = -1;

	/* Check management GUID. */
	if (!ACPI_WMI_PROVIDES_GUID_STRING(sc->wmi_dev,
	    ACPI_ASUS_WMI_MGMT_GUID)) {
		device_printf(dev,
		    "WMI device does not provide the ASUS management GUID\n");
		return (EINVAL);
	}

	/* Find proper DSTS method (DCTS vs DSTS). */
	sc->dsts_id = ASUS_WMI_METHODID_DSTS;
next:
	for (i = 0; i < (int)nitems(acpi_asus_wmi_sysctls); ++i) {
		val = 0;
		if (acpi_wpi_asus_get_devstate(sc,
		    acpi_asus_wmi_sysctls[i].dev_id, &val) != 0)
			continue;
		break;
	}
	if (i == (int)nitems(acpi_asus_wmi_sysctls)) {
		if (sc->dsts_id == ASUS_WMI_METHODID_DSTS) {
			sc->dsts_id = ASUS_WMI_METHODID_DSTS2;
			goto next;
		}
		device_printf(dev, "Can not detect DSTS method ID\n");
		return (EINVAL);
	}

	/*
	 * Find the proper notify GUID.  The event handler itself is installed
	 * last, once the softc, sysctls and evdev are fully initialised.
	 */
	if (ACPI_WMI_PROVIDES_GUID_STRING(sc->wmi_dev,
	    ACPI_ASUS_WMI_EVENT_GUID))
		notify_guid = ACPI_ASUS_WMI_EVENT_GUID;
	else if (ACPI_WMI_PROVIDES_GUID_STRING(sc->wmi_dev,
	    ACPI_EEEPC_WMI_EVENT_GUID))
		notify_guid = ACPI_EEEPC_WMI_EVENT_GUID;
	else
		notify_guid = NULL;

	/* Initialize WMI firmware interface. */
	val = 0;
	if (acpi_asus_wmi_evaluate_method(sc->wmi_dev,
	    ASUS_WMI_METHODID_INIT, 0, 0, 0, &val) == 0 && bootverbose)
		device_printf(dev, "Initialization: %#x\n", val);
	val = 0;
	if (acpi_asus_wmi_evaluate_method(sc->wmi_dev,
	    ASUS_WMI_METHODID_SPEC, 0, 0x9, 0, &val) == 0 && bootverbose)
		device_printf(dev, "WMI BIOS version: %d.%d\n",
		    val >> 16, val & 0xFF);
	val = 0;
	if (acpi_asus_wmi_evaluate_method(sc->wmi_dev,
	    ASUS_WMI_METHODID_SFUN, 0, 0, 0, &val) == 0 && bootverbose)
		device_printf(dev, "SFUN value: %#x\n", val);

	ACPI_SERIAL_BEGIN(asus_wmi);

	asus_wmi_singleton = sc;

	sc->sysctl_tree = device_get_sysctl_tree(dev);
	SYSCTL_ADD_INT(sc->sysctl_ctx,
	    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO,
	    "handle_keys", CTLFLAG_RW, &sc->handle_keys,
	    0, "Handle hardware keys inside the driver");

	for (i = 0; i < (int)nitems(acpi_asus_wmi_sysctls); ++i) {
		uint32_t dev_id = acpi_asus_wmi_sysctls[i].dev_id;

		val = 0;
		if (acpi_wpi_asus_get_devstate(sc, dev_id, &val) != 0)
			continue;

		switch (acpi_asus_wmi_sysctls[i].kind) {
		case ASUS_SYSCTL_TEMP_LEGACY:
		case ASUS_SYSCTL_FAN_LEGACY:
		case ASUS_SYSCTL_INT_MASK_FF:
			if (val == 0)
				continue;
			break;
		case ASUS_SYSCTL_KBD_BKL_WMI:
			if ((val & ASUS_WMI_DSTS_PRESENCE_BIT) == 0)
				continue;
			sc->kbd_bkl_level = devstate_to_kbd_bkl_level(val);
			have_kbd_bkl_wmi = true;
			break;
		case ASUS_SYSCTL_LID_FLIP_ROG:
			if ((val & ASUS_WMI_DSTS_PRESENCE_BIT) == 0)
				continue;
			sc->has_tablet_mode = true;
			break;
		default:
			if ((val & ASUS_WMI_DSTS_PRESENCE_BIT) == 0)
				continue;
			break;
		}

		if (acpi_asus_wmi_sysctls[i].kind == ASUS_SYSCTL_TTP) {
			/*
			 * The firmware offers no capability query for the
			 * thermal policy (DSTS only reports presence), so the
			 * choices are the policies this driver knows about.
			 * A policy the firmware rejects is reported as EIO
			 * by asus_wmi_policy_set() (DEVS must return 1).
			 */
			sc->ttp_present = true;
			sc->ttp_choices = ASUS_TTP_ALL_CHOICES;
			asus_ttp_format_choices(sc->ttp_choices_str,
			    sizeof(sc->ttp_choices_str), sc->ttp_choices);
			SYSCTL_ADD_STRING(sc->sysctl_ctx,
			    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO,
			    "throttle_thermal_policy_choices", CTLFLAG_RD,
			    sc->ttp_choices_str, 0,
			    "Supported throttle thermal policies "
			    "(0 - balanced, 1 - performance, 2 - low-power)");
		} else if (acpi_asus_wmi_sysctls[i].kind == ASUS_SYSCTL_RSOC) {
			sc->rsoc_present = true;
		}

		if (acpi_asus_wmi_sysctls[i].rdonly) {
			SYSCTL_ADD_PROC(sc->sysctl_ctx,
			    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO,
			    acpi_asus_wmi_sysctls[i].name,
			    CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_MPSAFE,
			    sc, i, acpi_asus_wmi_sysctl, "I",
			    acpi_asus_wmi_sysctls[i].description);
		} else {
			SYSCTL_ADD_PROC(sc->sysctl_ctx,
			    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO,
			    acpi_asus_wmi_sysctls[i].name,
			    CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_MPSAFE,
			    sc, i, acpi_asus_wmi_sysctl, "I",
			    acpi_asus_wmi_sysctls[i].description);
		}
	}

	/*
	 * If firmware does not expose kbd backlight over WMI (0x00050021),
	 * expose dev.acpi_asus_wmi.0.kbd_backlight bridged to the N-KEY USB
	 * HID keyboard driver (asus_kbd_hid).
	 */
	if (!have_kbd_bkl_wmi) {
		sc->kbd_bkl_hid = true;
		SYSCTL_ADD_PROC(sc->sysctl_ctx,
		    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO,
		    "kbd_backlight",
		    CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_MPSAFE,
		    sc, 0, acpi_asus_wmi_kbd_bkl_hid_sysctl, "I",
		    "Keyboard backlight brightness control via HID (0-3)");
	}

	/* Probe custom fan curves under dev.acpi_asus_wmi.0.fan_curve.* */
	fc_tree = SYSCTL_ADD_NODE(sc->sysctl_ctx,
	    SYSCTL_CHILDREN(sc->sysctl_tree), OID_AUTO, "fan_curve",
	    CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "Custom fan curve controls");
	if (fc_tree != NULL) {
		asus_fan_curve_probe(sc, ASUS_FAN_CPU, "cpu", fc_tree);
		asus_fan_curve_probe(sc, ASUS_FAN_GPU, "gpu", fc_tree);
		asus_fan_curve_probe(sc, ASUS_FAN_MID, "mid", fc_tree);
		for (int f = 0; f < ASUS_FAN_COUNT; f++) {
			if (sc->fan_curves[f].present)
				any_fan_curve = true;
		}
		if (!any_fan_curve && bootverbose)
			device_printf(dev, "Custom fan curves not supported\n");
	}

	ACPI_SERIAL_END(asus_wmi);

	/* Detect and flush event queue. */
	if (sc->dsts_id == ASUS_WMI_METHODID_DSTS2) {
		for (i = 0; i <= ASUS_WMI_EVENT_QUEUE_SIZE; i++) {
			code = 0;
			if (acpi_asus_wmi_get_event_code(sc->wmi_dev,
			    ASUS_WMI_EVENT_VALUE_ATK, &code) != 0) {
				device_printf(dev,
				    "Can not flush event queue\n");
				break;
			}
			if (code == ASUS_WMI_EVENT_QUEUE_END ||
			    code == ASUS_WMI_EVENT_MASK) {
				sc->event_queue = true;
				break;
			}
		}
	}

#ifdef EVDEV_SUPPORT
	if (notify_guid != NULL) {
		sc->evdev = evdev_alloc();
		evdev_set_name(sc->evdev, device_get_desc(dev));
		evdev_set_phys(sc->evdev, device_get_nameunit(dev));
		evdev_set_id(sc->evdev, BUS_HOST, 0, 0, 1);
		evdev_support_event(sc->evdev, EV_SYN);
		evdev_support_event(sc->evdev, EV_KEY);
		for (i = 0; i < (int)nitems(acpi_asus_wmi_evdev_map); i++) {
			if (acpi_asus_wmi_evdev_map[i].key != NO_KEY)
				evdev_support_key(sc->evdev,
				    acpi_asus_wmi_evdev_map[i].key);
		}
		if (sc->has_tablet_mode) {
			evdev_support_event(sc->evdev, EV_SW);
			evdev_support_sw(sc->evdev, SW_TABLET_MODE);
		}

		if (evdev_register(sc->evdev) != 0) {
			device_printf(dev, "Can not register evdev\n");
			acpi_asus_wmi_detach(dev);
			return (ENXIO);
		}
	}
#endif

	if (have_kbd_bkl_wmi) {
		sc->kbd_bkl = backlight_register("acpi_asus_wmi", dev);
		if (sc->kbd_bkl == NULL) {
			device_printf(dev, "Can not register backlight\n");
			acpi_asus_wmi_detach(dev);
			return (ENXIO);
		}
	}

	/* Everything the notify handler touches is ready; go live. */
	if (notify_guid != NULL) {
		if (ACPI_SUCCESS(ACPI_WMI_INSTALL_EVENT_HANDLER(sc->wmi_dev,
		    notify_guid, acpi_asus_wmi_notify, dev)))
			sc->notify_guid = notify_guid;
	}
	if (sc->notify_guid == NULL)
		device_printf(dev, "Could not install event handler!\n");

	return (0);
}

static int
acpi_asus_wmi_detach(device_t dev)
{
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);

	/*
	 * Remove all OIDs and wait for in-flight handlers to finish before
	 * anything is torn down.  Fails (EBUSY) only if an OID is still in
	 * use, in which case the device stays fully functional.
	 */
	if (sysctl_ctx_free(&sc->sysctl_ctx_store) != 0) {
		device_printf(dev, "sysctl context is busy\n");
		return (EBUSY);
	}

	/* Stop sources of events: no new notify callbacks after this. */
	if (sc->notify_guid != NULL) {
		ACPI_WMI_REMOVE_EVENT_HANDLER(sc->wmi_dev, sc->notify_guid);
		sc->notify_guid = NULL;
	}

	/*
	 * Unpublish the singleton so that the HID bridge can not reach this
	 * softc any more.  Everything that dereferences it does so under the
	 * same lock, hence no user remains once this returns.
	 */
	ACPI_SERIAL_BEGIN(asus_wmi);
	if (asus_wmi_singleton == sc)
		asus_wmi_singleton = NULL;
	ACPI_SERIAL_END(asus_wmi);

	if (sc->kbd_bkl != NULL) {
		backlight_destroy(sc->kbd_bkl);
		sc->kbd_bkl = NULL;
	}
#ifdef EVDEV_SUPPORT
	if (sc->evdev != NULL) {
		evdev_free(sc->evdev);
		sc->evdev = NULL;
	}
#endif

	return (0);
}

static int
acpi_asus_wmi_suspend(device_t dev)
{
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);

	if (sc->kbd_bkl != NULL) {
		ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);
		ACPI_SERIAL_BEGIN(asus_wmi);
		acpi_wpi_asus_set_devstate(sc,
		    ASUS_WMI_DEVID_KBD_BACKLIGHT, 0, NULL);
		ACPI_SERIAL_END(asus_wmi);
	}

	return (0);
}

static int
acpi_asus_wmi_resume(device_t dev)
{
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);
	UINT32 val;
	uint32_t policy = 0;
	bool reapplied = false;
	int error;

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);

	ACPI_SERIAL_BEGIN(asus_wmi);
	if (sc->kbd_bkl != NULL)
		acpi_wpi_asus_set_devstate(sc, ASUS_WMI_DEVID_KBD_BACKLIGHT,
		    kbd_bkl_level_to_devstate(sc->kbd_bkl_level), NULL);

	/*
	 * ASUS firmware commonly falls back to the balanced policy across
	 * suspend.  Re-apply what software last requested (if anything), then
	 * restore any custom fan curves, which the policy write resets.
	 * The DSTS method only reports presence of the policy device, not
	 * the active policy, so the best verification available is the DEVS
	 * return value plus a DSTS presence check.
	 */
	if (sc->ttp_present && sc->ttp_valid) {
		policy = sc->ttp_mode;
		error = asus_wmi_policy_set(sc, policy);
		if (error == 0) {
			reapplied = true;
			val = 0;
			if (acpi_wpi_asus_get_devstate(sc,
			    ASUS_WMI_DEVID_THROTTLE_THERMAL_POLICY,
			    &val) != 0 ||
			    (val & ASUS_WMI_DSTS_PRESENCE_BIT) == 0)
				device_printf(dev, "thermal policy device "
				    "not responding after resume\n");
		} else
			device_printf(dev,
			    "failed to restore thermal policy %u: %d\n",
			    policy, error);
	}
	/*
	 * Custom fan curves are lost with the EC state as well, whether or
	 * not software ever chose a policy; write them back and stop
	 * claiming a curve the hardware no longer has.
	 */
	for (int f = 0; f < ASUS_FAN_COUNT; f++) {
		if (sc->fan_curves[f].enabled &&
		    asus_fan_curve_write_hw(sc, f) != 0)
			sc->fan_curves[f].enabled = false;
	}
	/*
	 * ASUS EC resets the volatile battery charge end threshold across
	 * suspend/power transitions on models without NVRAM retention;
	 * re-apply what software explicitly configured.
	 */
	if (sc->rsoc_present && sc->rsoc_valid) {
		error = asus_wmi_rsoc_set(sc, sc->rsoc);
		if (error != 0)
			device_printf(dev,
			    "failed to restore charge threshold %d: %d\n",
			    sc->rsoc, error);
	}
	ACPI_SERIAL_END(asus_wmi);

	/* Let userland resynchronise with the (restored) policy. */
	if (reapplied)
		asus_wmi_policy_notify(policy);

	return (0);
}

static int
acpi_asus_wmi_sysctl(SYSCTL_HANDLER_ARGS)
{
	struct acpi_asus_wmi_softc *sc;
	uint32_t policy = 0;
	bool ttp_changed = false;
	int arg;
	int error;
	int idx;

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);

	sc = (struct acpi_asus_wmi_softc *)oidp->oid_arg1;
	idx = oidp->oid_arg2;
	arg = 0;

	/*
	 * Do not hold the ACPI serial lock across sysctl_handle_int(): it
	 * copies to/from user memory, which may fault and sleep.
	 */
	ACPI_SERIAL_BEGIN(asus_wmi);
	error = acpi_asus_wmi_sysctl_get(sc, idx, &arg);
	ACPI_SERIAL_END(asus_wmi);
	if (error == 0)
		error = sysctl_handle_int(oidp, &arg, 0, req);
	if (error == 0 && req->newptr != NULL) {
		ACPI_SERIAL_BEGIN(asus_wmi);
		error = acpi_asus_wmi_sysctl_set(sc, idx, arg, &ttp_changed);
		if (ttp_changed)
			policy = sc->ttp_mode;
		ACPI_SERIAL_END(asus_wmi);
		/* Notify only once all locks have been dropped. */
		if (error == 0 && ttp_changed)
			asus_wmi_policy_notify(policy);
	}

	return (error);
}

static int
acpi_asus_wmi_kbd_bkl_hid_sysctl(SYSCTL_HANDLER_ARGS)
{
	uint32_t level = 0;
	int arg = 0;
	int error;

	error = asus_kbd_hid_get_brightness(&level);
	if (error != 0)
		return (error);
	arg = (int)level;
	error = sysctl_handle_int(oidp, &arg, 0, req);
	if (error == 0 && req->newptr != NULL) {
		if (arg < 0 || arg > 3)
			return (EINVAL);
		error = asus_kbd_hid_set_brightness((uint32_t)arg);
	}
	return (error);
}

static void
format_fan_curve(char *buf, size_t buflen, const uint8_t *temp,
    const uint8_t *pwm)
{
	struct sbuf sb;

	sbuf_new(&sb, buf, buflen, SBUF_FIXEDLEN);
	for (int i = 0; i < ASUS_FAN_CURVE_POINTS; i++) {
		sbuf_printf(&sb, "%s%u:%u", i == 0 ? "" : ",",
		    temp[i], pwm[i]);
	}
	sbuf_finish(&sb);
	sbuf_delete(&sb);
}

static int
acpi_asus_wmi_fan_curve_sysctl(SYSCTL_HANDLER_ARGS)
{
	struct acpi_asus_wmi_softc *sc = (struct acpi_asus_wmi_softc *)oidp->oid_arg1;
	enum asus_fan_id fan = (enum asus_fan_id)oidp->oid_arg2;
	struct asus_fan_curve *fc;
	uint8_t new_temp[ASUS_FAN_CURVE_POINTS];
	uint8_t new_pwm[ASUS_FAN_CURVE_POINTS];
	uint8_t old_temp[ASUS_FAN_CURVE_POINTS];
	uint8_t old_pwm[ASUS_FAN_CURVE_POINTS];
	char buf[128];
	int error;

	if (fan >= ASUS_FAN_COUNT)
		return (EINVAL);

	memset(buf, 0, sizeof(buf));
	memset(new_temp, 0, sizeof(new_temp));
	memset(new_pwm, 0, sizeof(new_pwm));

	ACPI_SERIAL_BEGIN(asus_wmi);
	fc = &sc->fan_curves[fan];
	if (!fc->present) {
		ACPI_SERIAL_END(asus_wmi);
		return (ENODEV);
	}
	format_fan_curve(buf, sizeof(buf), fc->temp, fc->pwm);
	ACPI_SERIAL_END(asus_wmi);

	/* User copy happens without the ACPI serial lock held. */
	error = sysctl_handle_string(oidp, buf, sizeof(buf), req);
	if (error != 0 || req->newptr == NULL)
		return (error);

	error = asus_fan_curve_parse(buf, new_temp, new_pwm);
	if (error != 0)
		return (error);

	ACPI_SERIAL_BEGIN(asus_wmi);
	memcpy(old_temp, fc->temp, sizeof(old_temp));
	memcpy(old_pwm, fc->pwm, sizeof(old_pwm));
	memcpy(fc->temp, new_temp, sizeof(new_temp));
	memcpy(fc->pwm, new_pwm, sizeof(new_pwm));
	error = asus_fan_curve_write_hw(sc, fan);
	if (error == 0) {
		fc->enabled = true;
	} else {
		memcpy(fc->temp, old_temp, sizeof(old_temp));
		memcpy(fc->pwm, old_pwm, sizeof(old_pwm));
	}
	ACPI_SERIAL_END(asus_wmi);

	return (error);
}

static int
acpi_asus_wmi_fan_curve_def_sysctl(SYSCTL_HANDLER_ARGS)
{
	struct acpi_asus_wmi_softc *sc = (struct acpi_asus_wmi_softc *)oidp->oid_arg1;
	enum asus_fan_id fan = (enum asus_fan_id)oidp->oid_arg2;
	struct asus_fan_curve *fc;
	uint32_t prof;
	char buf[128];
	int error;

	if (fan >= ASUS_FAN_COUNT)
		return (EINVAL);

	memset(buf, 0, sizeof(buf));

	ACPI_SERIAL_BEGIN(asus_wmi);
	fc = &sc->fan_curves[fan];
	if (!fc->present) {
		ACPI_SERIAL_END(asus_wmi);
		return (ENODEV);
	}
	prof = sc->ttp_mode < ASUS_FAN_CURVE_PROFILES ? sc->ttp_mode : 0;
	format_fan_curve(buf, sizeof(buf), fc->def_temp[prof],
	    fc->def_pwm[prof]);
	ACPI_SERIAL_END(asus_wmi);

	error = sysctl_handle_string(oidp, buf, sizeof(buf), req);
	return (error);
}

static int
acpi_asus_wmi_fan_curve_en_sysctl(SYSCTL_HANDLER_ARGS)
{
	struct acpi_asus_wmi_softc *sc = (struct acpi_asus_wmi_softc *)oidp->oid_arg1;
	enum asus_fan_id fan = (enum asus_fan_id)oidp->oid_arg2;
	struct asus_fan_curve *fc;
	uint32_t notify_policy = 0;
	bool notify = false;
	bool was_valid;
	int val;
	int error;

	if (fan >= ASUS_FAN_COUNT)
		return (EINVAL);

	ACPI_SERIAL_BEGIN(asus_wmi);
	fc = &sc->fan_curves[fan];
	if (!fc->present) {
		ACPI_SERIAL_END(asus_wmi);
		return (ENODEV);
	}
	val = fc->enabled ? 1 : 0;
	was_valid = sc->ttp_valid;
	ACPI_SERIAL_END(asus_wmi);

	/* User copy happens without the ACPI serial lock held. */
	error = sysctl_handle_int(oidp, &val, 0, req);
	if (error != 0 || req->newptr == NULL)
		return (error);
	if (val != 0 && val != 1)
		return (EINVAL);

	ACPI_SERIAL_BEGIN(asus_wmi);
	if (val == 1) {
		error = asus_fan_curve_write_hw(sc, fan);
		if (error == 0)
			fc->enabled = true;
	} else {
		bool keep_other[ASUS_FAN_COUNT];
		uint32_t prof;


		for (int f = 0; f < ASUS_FAN_COUNT; f++)
			keep_other[f] = (f != (int)fan) &&
			    sc->fan_curves[f].enabled;

		/*
		 * Re-applying the thermal policy returns EC fan control to
		 * factory automatic curves.  If no policy was ever set, this
		 * writes the balanced one, which may differ from what the
		 * firmware booted with; that is a real policy change and is
		 * announced after the lock is dropped.  A genuine re-apply of
		 * a policy software already requested is not announced.
		 */
		error = asus_fan_curve_set_ttp(sc, sc->ttp_mode);
		if (error == 0) {
			if (!was_valid) {
				notify = true;
				notify_policy = sc->ttp_mode;
			}
			prof = sc->ttp_mode < ASUS_FAN_CURVE_PROFILES ?
			    sc->ttp_mode : 0;
			memcpy(fc->temp, fc->def_temp[prof],
			    ASUS_FAN_CURVE_POINTS);
			memcpy(fc->pwm, fc->def_pwm[prof],
			    ASUS_FAN_CURVE_POINTS);
			for (int f = 0; f < ASUS_FAN_COUNT; f++) {
				if (keep_other[f] &&
				    asus_fan_curve_write_hw(sc, f) == 0)
					sc->fan_curves[f].enabled = true;
			}
		}
	}
	ACPI_SERIAL_END(asus_wmi);

	if (notify)
		asus_wmi_policy_notify(notify_policy);

	return (error);
}

static int
acpi_asus_wmi_sysctl_get(struct acpi_asus_wmi_softc *sc, int idx, int *outval)
{
	uint32_t dev_id = acpi_asus_wmi_sysctls[idx].dev_id;
	UINT32 val = 0;
	int error;

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);
	ACPI_SERIAL_ASSERT(asus_wmi);

	switch (acpi_asus_wmi_sysctls[idx].kind) {
	case ASUS_SYSCTL_TTP:
		*outval = (int)sc->ttp_mode;
		return (0);
	case ASUS_SYSCTL_RSOC:
		*outval = sc->rsoc;
		return (0);
	case ASUS_SYSCTL_WHISPER:
		*outval = sc->whisper_mode;
		return (0);
	case ASUS_SYSCTL_PPT:
		switch (dev_id) {
		case ASUS_WMI_DEVID_PPT_PL1_SPL:
			*outval = sc->ppt_pl1_spl;
			return (0);
		case ASUS_WMI_DEVID_PPT_PL2_SPPT:
			*outval = sc->ppt_pl2_sppt;
			return (0);
		case ASUS_WMI_DEVID_PPT_EDC:
			*outval = sc->ppt_edc;
			return (0);
		case ASUS_WMI_DEVID_PPT_TDC:
			*outval = sc->ppt_tdc;
			return (0);
		case ASUS_WMI_DEVID_NV_DYN_BOOST:
			*outval = sc->nv_dyn_boost;
			return (0);
		case ASUS_WMI_DEVID_NV_THERM_TARGET:
			*outval = sc->nv_therm_target;
			return (0);
		default:
			return (ENODEV);
		}
	default:
		break;
	}

	error = acpi_wpi_asus_get_devstate(sc, dev_id, &val);
	if (error != 0)
		return (error);

	switch (acpi_asus_wmi_sysctls[idx].kind) {
	case ASUS_SYSCTL_TEMP_LEGACY:
		*outval = (int)((val - 2731 + 5) / 10);
		break;
	case ASUS_SYSCTL_FAN_LEGACY:
		*outval = (int)val;
		break;
	case ASUS_SYSCTL_FAN_RPM:
		*outval = (int)((val & 0xFFFFU) * 100U);
		break;
	case ASUS_SYSCTL_TEMP_C:
		*outval = (int)(val & 0xFFFFU);
		break;
	case ASUS_SYSCTL_INT_MASK_FF:
		*outval = (int)(val & ASUS_WMI_DSTS_BRIGHTNESS_MASK);
		break;
	case ASUS_SYSCTL_KBD_BKL_WMI:
		*outval = (int)(val & 0x3U);
		break;
	case ASUS_SYSCTL_LID_FLIP_ROG:
	case ASUS_SYSCTL_AC_STATUS:
		*outval = (int)(val & 0x3U);
		break;
	case ASUS_SYSCTL_RAW_01:
		*outval = (int)(val & 0x1U);
		break;
	case ASUS_SYSCTL_BOOL:
	default:
		if (val & ASUS_WMI_DSTS_UNKNOWN_BIT)
			*outval = -1;
		else
			*outval = !!(val & ASUS_WMI_DSTS_STATUS_BIT);
		break;
	}

	return (0);
}

static int
acpi_asus_wmi_sysctl_set(struct acpi_asus_wmi_softc *sc, int idx, int arg,
    bool *ttp_changed)
{
	uint32_t dev_id = acpi_asus_wmi_sysctls[idx].dev_id;
	int min_v = acpi_asus_wmi_sysctls[idx].min_val;
	int max_v = acpi_asus_wmi_sysctls[idx].max_val;
	int error;

	ACPI_FUNCTION_TRACE((char *)(uintptr_t)__func__);
	ACPI_SERIAL_ASSERT(asus_wmi);

	switch (acpi_asus_wmi_sysctls[idx].kind) {
	case ASUS_SYSCTL_KBD_BKL_WMI:
		if (arg < 0 || arg > 3)
			return (EINVAL);
		sc->kbd_bkl_level = asus_kbd_level_to_pct((uint32_t)arg);
		if (arg != 0)
			arg |= 0x80;
		return (acpi_wpi_asus_set_devstate(sc, dev_id, (UINT32)arg,
		    NULL));
	case ASUS_SYSCTL_TTP:
		/* Validated against the driver-known choices before any write. */
		if (arg < min_v || arg > max_v)
			return (EINVAL);
		error = asus_fan_curve_set_ttp(sc, (uint32_t)arg);
		if (error == 0)
			*ttp_changed = true;
		return (error);
	case ASUS_SYSCTL_RSOC:
		return (asus_wmi_rsoc_set(sc, arg));
	case ASUS_SYSCTL_WHISPER:
		if (arg < min_v || arg > max_v)
			return (EINVAL);
		error = acpi_wpi_asus_set_devstate(sc, dev_id, (UINT32)arg,
		    NULL);
		if (error == 0)
			sc->whisper_mode = arg;
		return (error);
	case ASUS_SYSCTL_PPT:
		if (arg < min_v || arg > max_v)
			return (EINVAL);
		error = acpi_wpi_asus_set_devstate(sc, dev_id, (UINT32)arg,
		    NULL);
		if (error != 0)
			return (error);
		switch (dev_id) {
		case ASUS_WMI_DEVID_PPT_PL1_SPL:
			sc->ppt_pl1_spl = arg;
			break;
		case ASUS_WMI_DEVID_PPT_PL2_SPPT:
			sc->ppt_pl2_sppt = arg;
			break;
		case ASUS_WMI_DEVID_PPT_EDC:
			sc->ppt_edc = arg;
			break;
		case ASUS_WMI_DEVID_PPT_TDC:
			sc->ppt_tdc = arg;
			break;
		case ASUS_WMI_DEVID_NV_DYN_BOOST:
			sc->nv_dyn_boost = arg;
			break;
		case ASUS_WMI_DEVID_NV_THERM_TARGET:
			sc->nv_therm_target = arg;
			break;
		}
		return (0);
	case ASUS_SYSCTL_RAW_01:
	case ASUS_SYSCTL_INT_MASK_FF:
		if (max_v > min_v && (arg < min_v || arg > max_v))
			return (EINVAL);
		return (acpi_wpi_asus_set_devstate(sc, dev_id, (UINT32)arg,
		    NULL));
	default:
		return (acpi_wpi_asus_set_devstate(sc, dev_id, (UINT32)arg,
		    NULL));
	}
}

static int
acpi_asus_wmi_get_event_code(device_t wmi_dev, UINT32 notify, int *code)
{
	ACPI_BUFFER response = { ACPI_ALLOCATE_BUFFER, NULL };
	ACPI_OBJECT *obj;
	int error = 0;

	*code = 0;
	if (ACPI_FAILURE(ACPI_WMI_GET_EVENT_DATA(wmi_dev, notify, &response))) {
		acpi_asus_wmi_free_buffer(&response);
		return (EIO);
	}
	obj = (ACPI_OBJECT *)response.Pointer;
	if (obj != NULL && obj->Type == ACPI_TYPE_INTEGER)
		*code = (int)(obj->Integer.Value & ASUS_WMI_EVENT_MASK);
	else
		error = EINVAL;
	acpi_asus_wmi_free_buffer(&response);
	return (error);
}

#ifdef EVDEV_SUPPORT
static void
acpi_asus_wmi_push_evdev_event(struct acpi_asus_wmi_softc *sc, UINT32 notify)
{
	UINT32 val;
	int i;
	uint16_t key;

	if (sc->evdev == NULL)
		return;

	if ((notify == 0xBD || notify == 0xFA) && sc->has_tablet_mode) {
		val = 0;
		ACPI_SERIAL_BEGIN(asus_wmi);
		if (acpi_wpi_asus_get_devstate(sc, ASUS_WMI_DEVID_LID_FLIP_ROG,
		    &val) == 0) {
			evdev_push_sw(sc->evdev, SW_TABLET_MODE,
			    (val & 0x3) != 0 ? 1 : 0);
			evdev_sync(sc->evdev);
		}
		ACPI_SERIAL_END(asus_wmi);
	}

	for (i = 0; i < (int)nitems(acpi_asus_wmi_evdev_map); i++) {
		if (acpi_asus_wmi_evdev_map[i].notify == notify &&
		    acpi_asus_wmi_evdev_map[i].key != NO_KEY) {
			key = acpi_asus_wmi_evdev_map[i].key;
			evdev_push_key(sc->evdev, key, 1);
			evdev_sync(sc->evdev);
			evdev_push_key(sc->evdev, key, 0);
			evdev_sync(sc->evdev);
			break;
		}
	}
}
#endif

static void
acpi_asus_wmi_handle_event(struct acpi_asus_wmi_softc *sc, int code)
{
	UINT32 val;
	uint32_t policy;
	int error;

	if (code != 0) {
		acpi_UserNotify("ASUS", ACPI_ROOT_OBJECT, code);
#ifdef EVDEV_SUPPORT
		acpi_asus_wmi_push_evdev_event(sc, (UINT32)code);
#endif
	}
	if (code != 0 && sc->handle_keys) {
		/* Keyboard backlight control. */
		if (code == 0xc4 || code == 0xc5) {
			if (sc->kbd_bkl_hid) {
				uint32_t lvl = 0;

				if (asus_kbd_hid_get_brightness(&lvl) == 0) {
					if (code == 0xc4 && lvl < 3)
						lvl++;
					else if (code == 0xc5 && lvl > 0)
						lvl--;
					asus_kbd_hid_set_brightness(lvl);
				}
			} else {
				val = 0;
				ACPI_SERIAL_BEGIN(asus_wmi);
				if (acpi_wpi_asus_get_devstate(sc,
				    ASUS_WMI_DEVID_KBD_BACKLIGHT, &val) == 0) {
					val &= 0x3;
					if (code == 0xc4) {
						if (val < 0x3)
							val++;
					} else if (val > 0)
						val--;
					if (val != 0)
						val |= 0x80;
					acpi_wpi_asus_set_devstate(sc,
					    ASUS_WMI_DEVID_KBD_BACKLIGHT, val,
					    NULL);
					sc->kbd_bkl_level =
					    devstate_to_kbd_bkl_level(val);
				}
				ACPI_SERIAL_END(asus_wmi);
			}
		}
		/* Touchpad control. */
		if (code == 0x6b) {
			val = 0;
			ACPI_SERIAL_BEGIN(asus_wmi);
			if (acpi_wpi_asus_get_devstate(sc,
			    ASUS_WMI_DEVID_TOUCHPAD, &val) == 0) {
				val = !(val & 1);
				acpi_wpi_asus_set_devstate(sc,
				    ASUS_WMI_DEVID_TOUCHPAD, val, NULL);
			}
			ACPI_SERIAL_END(asus_wmi);
		}
		/* Throttle thermal policy control. */
		if (code == 0xae) {
			policy = 0;
			ACPI_SERIAL_BEGIN(asus_wmi);
			error = asus_wmi_policy_cycle(sc, &policy);
			ACPI_SERIAL_END(asus_wmi);
			/* Emitted without any lock held. */
			if (error == 0)
				asus_wmi_policy_notify(policy);
		}
		/* TUF laptop RGB mode control. */
		if (code == 0xb3) {
			const uint32_t cmd = 0xb4;	/* Save to BIOS */
			const uint32_t r = 0xff, g = 0xff, b = 0xff;
			const uint32_t speed = 0xeb;	/* Medium */

			ACPI_SERIAL_BEGIN(asus_wmi);
			if (sc->tuf_rgb_mode < 2)
				sc->tuf_rgb_mode++;
			else if (sc->tuf_rgb_mode == 2)
				sc->tuf_rgb_mode = 10;
			else
				sc->tuf_rgb_mode = 0;
			acpi_asus_wmi_evaluate_method(sc->wmi_dev,
			    ASUS_WMI_METHODID_DEVS,
			    ASUS_WMI_DEVID_TUF_RGB_MODE,
			    cmd | (sc->tuf_rgb_mode << 8) | (r << 16) |
			    (g << 24),
			    b | (speed << 8), NULL);
			ACPI_SERIAL_END(asus_wmi);
		}
	}
}

static void
acpi_asus_wmi_notify(ACPI_HANDLE h, UINT32 notify, void *context)
{
	device_t dev = context;
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);
	int code = 0, i = 1;

	ACPI_FUNCTION_TRACE_U32((char *)(uintptr_t)__func__, notify);

	if (sc->event_queue)
		i += ASUS_WMI_EVENT_QUEUE_SIZE;
	do {
		if (acpi_asus_wmi_get_event_code(sc->wmi_dev, notify, &code)
		    != 0) {
			device_printf(dev, "Failed to get event code\n");
			return;
		}
		if (code == ASUS_WMI_EVENT_QUEUE_END ||
		    code == ASUS_WMI_EVENT_MASK)
			return;
		acpi_asus_wmi_handle_event(sc, code);
		if (notify != ASUS_WMI_EVENT_VALUE_ATK)
			return;
	} while (--i != 0);
	if (sc->event_queue)
		device_printf(dev, "Can not read event queue, "
		    "last code: 0x%x\n", code);
}

static int
acpi_asus_wmi_evaluate_method5(device_t wmi_dev, int method,
    UINT32 arg0, UINT32 arg1, UINT32 arg2, UINT32 arg3, UINT32 arg4,
    UINT32 *retval)
{
	UINT32 params[5] = { arg0, arg1, arg2, arg3, arg4 };
	UINT32 result;
	ACPI_OBJECT *obj;
	ACPI_BUFFER in = { sizeof(params), params };
	ACPI_BUFFER out = { ACPI_ALLOCATE_BUFFER, NULL };

	if (retval != NULL)
		*retval = 0;

	if (ACPI_FAILURE(ACPI_WMI_EVALUATE_CALL(wmi_dev,
	    ACPI_ASUS_WMI_MGMT_GUID, 1, method, &in, &out))) {
		acpi_asus_wmi_free_buffer(&out);
		return (EINVAL);
	}
	obj = out.Pointer;
	if (obj != NULL && obj->Type == ACPI_TYPE_INTEGER)
		result = (UINT32)obj->Integer.Value;
	else
		result = 0;
	acpi_asus_wmi_free_buffer(&out);
	if (retval != NULL)
		*retval = result;
	return (result == ASUS_WMI_UNSUPPORTED_METHOD ? ENODEV : 0);
}

static int
acpi_asus_wmi_evaluate_method(device_t wmi_dev, int method,
    UINT32 arg0, UINT32 arg1, UINT32 arg2, UINT32 *retval)
{

	return (acpi_asus_wmi_evaluate_method5(wmi_dev, method,
	    arg0, arg1, arg2, 0, 0, retval));
}

static int
acpi_asus_wmi_evaluate_method_buf(device_t wmi_dev, int method,
    UINT32 arg0, UINT32 arg1, uint8_t *buf, size_t buflen, size_t *outlen)
{
	UINT32 params[5] = { arg0, arg1, 0, 0, 0 };
	ACPI_OBJECT *obj;
	ACPI_BUFFER in = { sizeof(params), params };
	ACPI_BUFFER out = { ACPI_ALLOCATE_BUFFER, NULL };
	size_t copylen;
	int error = 0;

	if (outlen != NULL)
		*outlen = 0;
	if (buf != NULL && buflen > 0)
		memset(buf, 0, buflen);

	if (ACPI_FAILURE(ACPI_WMI_EVALUATE_CALL(wmi_dev,
	    ACPI_ASUS_WMI_MGMT_GUID, 1, method, &in, &out))) {
		acpi_asus_wmi_free_buffer(&out);
		return (EINVAL);
	}

	obj = out.Pointer;
	if (obj == NULL) {
		error = EIO;
	} else if (obj->Type == ACPI_TYPE_INTEGER) {
		error = ((UINT32)obj->Integer.Value == ASUS_WMI_UNSUPPORTED_METHOD) ?
		    ENODEV : EIO;
	} else if (obj->Type == ACPI_TYPE_BUFFER) {
		if (obj->Buffer.Length == 0 || obj->Buffer.Pointer == NULL) {
			error = EIO;
		} else {
			copylen = min((size_t)obj->Buffer.Length, buflen);
			if (buf != NULL && copylen > 0)
				memcpy(buf, obj->Buffer.Pointer, copylen);
			if (outlen != NULL)
				*outlen = (size_t)obj->Buffer.Length;
		}
	} else {
		error = EIO;
	}

	acpi_asus_wmi_free_buffer(&out);
	return (error);
}

static int
acpi_wpi_asus_get_devstate(struct acpi_asus_wmi_softc *sc,
    UINT32 dev_id, UINT32 *retval)
{

	return (acpi_asus_wmi_evaluate_method(sc->wmi_dev,
	    sc->dsts_id, dev_id, 0, 0, retval));
}

static int
acpi_wpi_asus_set_devstate(struct acpi_asus_wmi_softc *sc,
    UINT32 dev_id, UINT32 ctrl_param, UINT32 *retval)
{

	return (acpi_asus_wmi_evaluate_method(sc->wmi_dev,
	    ASUS_WMI_METHODID_DEVS, dev_id, ctrl_param, 0, retval));
}

static int
acpi_asus_wmi_backlight_update_status(device_t dev,
    struct backlight_props *props)
{
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);
	int error;

	ACPI_SERIAL_BEGIN(asus_wmi);
	error = acpi_wpi_asus_set_devstate(sc, ASUS_WMI_DEVID_KBD_BACKLIGHT,
	    kbd_bkl_level_to_devstate(props->brightness), NULL);
	if (error == 0)
		sc->kbd_bkl_level = props->brightness;
	ACPI_SERIAL_END(asus_wmi);

	return (error);
}

static int
acpi_asus_wmi_backlight_get_status(device_t dev, struct backlight_props *props)
{
	struct acpi_asus_wmi_softc *sc = device_get_softc(dev);

	ACPI_SERIAL_BEGIN(asus_wmi);
	props->brightness = sc->kbd_bkl_level;
	ACPI_SERIAL_END(asus_wmi);
	props->nlevels = nitems(asus_kbd_backlight_levels);
	memcpy(props->levels, asus_kbd_backlight_levels,
	    sizeof(asus_kbd_backlight_levels));

	return (0);
}

static int
acpi_asus_wmi_backlight_get_info(device_t dev, struct backlight_info *info)
{

	info->type = BACKLIGHT_TYPE_KEYBOARD;
	strlcpy(info->name, "ASUS Keyboard", BACKLIGHTMAXNAMELENGTH);

	return (0);
}

int
asus_wmi_cycle_throttle_policy(void)
{
	struct acpi_asus_wmi_softc *sc;
	uint32_t policy = 0;
	int error = ENODEV;

	ACPI_SERIAL_BEGIN(asus_wmi);
	sc = asus_wmi_singleton;
	if (sc != NULL)
		error = asus_wmi_policy_cycle(sc, &policy);
	ACPI_SERIAL_END(asus_wmi);

	/* Emitted without any lock held. */
	if (error == 0)
		asus_wmi_policy_notify(policy);

	return (error);
}

int
asus_wmi_get_handle_keys(void)
{
	struct acpi_asus_wmi_softc *sc;
	int val = 1;

	ACPI_SERIAL_BEGIN(asus_wmi);
	sc = asus_wmi_singleton;
	if (sc != NULL)
		val = sc->handle_keys;
	ACPI_SERIAL_END(asus_wmi);

	return (val);
}
