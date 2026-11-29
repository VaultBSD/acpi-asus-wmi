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

#ifndef _ACPI_ASUS_WMI_H_
#define	_ACPI_ASUS_WMI_H_

#include <sys/types.h>
#include <sys/bus.h>

#define	ACPI_ASUS_WMI_MGMT_GUID		"97845ED0-4E6D-11DE-8A39-0800200C9A66"
#define	ACPI_ASUS_WMI_EVENT_GUID	"0B3CBB35-E3C2-45ED-91C2-4C5A6D195D1C"
#define	ACPI_EEEPC_WMI_EVENT_GUID	"ABBC0F72-8EA1-11D1-00A0-C90629100000"

/* WMI Methods (ASCII four-character codes) */
#define	ASUS_WMI_METHODID_SPEC		0x43455053	/* "SPEC" */
#define	ASUS_WMI_METHODID_SFUN		0x4E554653	/* "SFUN" */
#define	ASUS_WMI_METHODID_DSTS		0x53544344	/* "DCTS" */
#define	ASUS_WMI_METHODID_DSTS2		0x53545344	/* "DSTS" */
#define	ASUS_WMI_METHODID_DEVS		0x53564544	/* "DEVS" */
#define	ASUS_WMI_METHODID_INIT		0x54494E49	/* "INIT" */
#define	ASUS_WMI_METHODID_HKEY		0x59454B48	/* "HKEY" */

#define	ASUS_WMI_UNSUPPORTED_METHOD	0xFFFFFFFEU

/* Wireless */
#define	ASUS_WMI_DEVID_HW_SWITCH	0x00010001
#define	ASUS_WMI_DEVID_WIRELESS_LED	0x00010002
#define	ASUS_WMI_DEVID_CWAP		0x00010003
#define	ASUS_WMI_DEVID_WLAN		0x00010011
#define	ASUS_WMI_DEVID_BLUETOOTH	0x00010013
#define	ASUS_WMI_DEVID_GPS		0x00010015
#define	ASUS_WMI_DEVID_WIMAX		0x00010017
#define	ASUS_WMI_DEVID_WWAN3G		0x00010019
#define	ASUS_WMI_DEVID_UWB		0x00010021

/* LEDs */
#define	ASUS_WMI_DEVID_LED1		0x00020011
#define	ASUS_WMI_DEVID_LED2		0x00020012
#define	ASUS_WMI_DEVID_LED3		0x00020013
#define	ASUS_WMI_DEVID_LED4		0x00020014
#define	ASUS_WMI_DEVID_LED5		0x00020015
#define	ASUS_WMI_DEVID_LED6		0x00020016

/* Backlight and Brightness */
#define	ASUS_WMI_DEVID_BACKLIGHT	0x00050011
#define	ASUS_WMI_DEVID_BRIGHTNESS	0x00050012
#define	ASUS_WMI_DEVID_PANEL_OD		0x00050019
#define	ASUS_WMI_DEVID_MINI_LED_MODE	0x0005001E
#define	ASUS_WMI_DEVID_KBD_BACKLIGHT	0x00050021
#define	ASUS_WMI_DEVID_LIGHT_SENSOR	0x00050022

/* Misc / Tablet / Camera / Cardreader */
#define	ASUS_WMI_DEVID_CAMERA		0x00060013
#define	ASUS_WMI_DEVID_LID_FLIP_ROG	0x00060077
#define	ASUS_WMI_DEVID_CARDREADER	0x00080013

/* GPU / MUX / eGPU */
#define	ASUS_WMI_DEVID_GPU_MUX		0x00090016
#define	ASUS_WMI_DEVID_EGPU_CONNECTED	0x00090018
#define	ASUS_WMI_DEVID_EGPU		0x00090019
#define	ASUS_WMI_DEVID_DGPU		0x00090020
#define	ASUS_WMI_DEVID_EGPU_ALT		0x00090017

/* Touchpad / RGB */
#define	ASUS_WMI_DEVID_TOUCHPAD		0x00100011
#define	ASUS_WMI_DEVID_TOUCHPAD_LED	0x00100012
#define	ASUS_WMI_DEVID_TUF_RGB_MODE	0x00100056

/* Thermal / Fans / Fan Curves */
#define	ASUS_WMI_DEVID_THERMAL_CTRL	0x00110011
#define	ASUS_WMI_DEVID_FAN_CTRL		0x00110012
#define	ASUS_WMI_DEVID_CPU_FAN_CTRL	0x00110013
#define	ASUS_WMI_DEVID_GPU_FAN_CTRL	0x00110014
#define	ASUS_WMI_DEVID_MID_FAN_CTRL	0x00110031
#define	ASUS_WMI_DEVID_CPU_FAN_CURVE	0x00110024
#define	ASUS_WMI_DEVID_GPU_FAN_CURVE	0x00110025
#define	ASUS_WMI_DEVID_MID_FAN_CURVE	0x00110032

/* Power / Battery / Sensors / Platform Policy */
#define	ASUS_WMI_DEVID_PROCESSOR_STATE	0x00120012
#define	ASUS_WMI_DEVID_RSOC		0x00120057
#define	ASUS_WMI_DEVID_AC_STATUS	0x00120061
#define	ASUS_WMI_DEVID_THROTTLE_THERMAL_POLICY	0x00120075
#define	ASUS_WMI_DEVID_WHISPER_MODE	0x0012007A
#define	ASUS_WMI_DEVID_CPU_TEMP		0x00120094
#define	ASUS_WMI_DEVID_GPU_TEMP		0x00120097
#define	ASUS_WMI_DEVID_PPT_PL2_SPPT	0x001200A0
#define	ASUS_WMI_DEVID_PPT_EDC		0x001200A1
#define	ASUS_WMI_DEVID_PPT_TDC		0x001200A2
#define	ASUS_WMI_DEVID_PPT_PL1_SPL	0x001200A3
#define	ASUS_WMI_DEVID_NV_DYN_BOOST	0x001200C0
#define	ASUS_WMI_DEVID_NV_THERM_TARGET	0x001200C2
#define	ASUS_WMI_DEVID_BOOT_SOUND	0x00130022

/* DSTS masks */
#define	ASUS_WMI_DSTS_STATUS_BIT	0x00000001
#define	ASUS_WMI_DSTS_UNKNOWN_BIT	0x00000002
#define	ASUS_WMI_DSTS_PRESENCE_BIT	0x00010000
#define	ASUS_WMI_DSTS_USER_BIT		0x00020000
#define	ASUS_WMI_DSTS_BIOS_BIT		0x00040000
#define	ASUS_WMI_DSTS_BRIGHTNESS_MASK	0x000000FF
#define	ASUS_WMI_DSTS_MAX_BRIGTH_MASK	0x0000FF00

/* Events */
#define	ASUS_WMI_EVENT_QUEUE_SIZE	0x10
#define	ASUS_WMI_EVENT_QUEUE_END	0x1
#define	ASUS_WMI_EVENT_MASK		0xFFFF
#define	ASUS_WMI_EVENT_VALUE_ATK	0xFF

/* Shared pure-logic helpers & fan curve geometry */
#include "acpi_asus_wmi_util.h"

/* Shared keyboard backlight & hotkey bridge (acpi_asus_wmi <-> asus_kbd_hid) */
typedef int (*asus_kbd_get_fn_t)(device_t dev, uint32_t *level);
typedef int (*asus_kbd_set_fn_t)(device_t dev, uint32_t level);

void	asus_kbd_hid_register(device_t dev, asus_kbd_get_fn_t get_fn,
	    asus_kbd_set_fn_t set_fn);
void	asus_kbd_hid_unregister(device_t dev);
int	asus_kbd_hid_get_brightness(uint32_t *level);
int	asus_kbd_hid_set_brightness(uint32_t level);
int	asus_wmi_cycle_throttle_policy(void);
int	asus_wmi_get_handle_keys(void);

#endif	/* !_ACPI_ASUS_WMI_H_ */
