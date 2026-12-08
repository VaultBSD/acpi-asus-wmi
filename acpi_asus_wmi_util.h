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

#ifndef _ACPI_ASUS_WMI_UTIL_H_
#define	_ACPI_ASUS_WMI_UTIL_H_

#ifdef _KERNEL
#include <sys/param.h>
#include <sys/types.h>
#include <sys/errno.h>
#include <sys/systm.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#endif

#define	ASUS_FAN_CURVE_POINTS		8
#define	ASUS_FAN_CURVE_BUF_LEN		16
#define	ASUS_FAN_CURVE_PROFILES		3
#define	ASUS_FAN_CURVE_MAX_TEMP		120U
#define	ASUS_FAN_CURVE_MAX_PWM		100U
#define	ASUS_KBD_MAX_LEVEL		3U
#define	ASUS_RSOC_MIN			40
#define	ASUS_RSOC_MAX			100

static inline bool
asus_rsoc_valid(int rsoc)
{

	return (rsoc >= ASUS_RSOC_MIN && rsoc <= ASUS_RSOC_MAX);
}

/*
 * ASUS WMI DEVS returns 1 on success; any other value (including 0) indicates
 * the firmware rejected the request.
 */
static inline bool
asus_devs_retval_ok(uint32_t retval)
{

	return (retval == 1U);
}

/*
 * Vendor-neutral thermal/platform policy.  The numeric values are the ones
 * understood by the ASUS WMI THROTTLE_THERMAL_POLICY device (DEVS), and
 * they are deliberately kept independent from any sysctl or devctl glue so
 * that a generic platform_profile backend can reuse them unchanged.
 */
enum asus_thermal_policy {
	ASUS_TTP_BALANCED = 0,
	ASUS_TTP_PERFORMANCE = 1,		/* ASUS "overboost" / turbo */
	ASUS_TTP_LOW_POWER = 2,			/* ASUS "silent" */
	ASUS_TTP_COUNT
};

/* Bitmask of policies known to the driver, bit N == policy N. */
#define	ASUS_TTP_ALL_CHOICES		((1U << ASUS_TTP_COUNT) - 1U)

/* Size of the "notify=0xNN" devctl payload and of the choices string. */
#define	ASUS_TTP_NOTIFY_LEN		24
#define	ASUS_TTP_CHOICES_LEN		(2 * ASUS_TTP_COUNT + 1)

static inline bool
asus_ttp_valid(uint32_t policy, uint32_t choices)
{

	return (policy < ASUS_TTP_COUNT && (choices & (1U << policy)) != 0);
}

/*
 * Next supported policy after @cur (wrapping around); @cur if @choices has
 * no other member.
 */
static inline uint32_t
asus_ttp_next(uint32_t cur, uint32_t choices)
{
	uint32_t i, cand;

	for (i = 1; i <= ASUS_TTP_COUNT; i++) {
		cand = (cur + i) % ASUS_TTP_COUNT;
		if (asus_ttp_valid(cand, choices))
			return (cand);
	}
	return (cur);
}

/* Render the devctl(4) data string: "notify=0xNN". */
static inline void
asus_ttp_format_notify(char *buf, size_t buflen, uint32_t policy)
{

	snprintf(buf, buflen, "notify=0x%02x", (unsigned int)(policy & 0xffU));
}

/* Render the choices bitmask as a space separated list: "0 1 2". */
static inline void
asus_ttp_format_choices(char *buf, size_t buflen, uint32_t choices)
{
	size_t len = 0;
	uint32_t i;

	if (buflen == 0)
		return;
	buf[0] = '\0';
	for (i = 0; i < ASUS_TTP_COUNT; i++) {
		if ((choices & (1U << i)) == 0)
			continue;
		if (len + 2 + (len != 0 ? 1 : 0) > buflen)
			break;
		len += (size_t)snprintf(buf + len, buflen - len, "%s%u",
		    len != 0 ? " " : "", (unsigned int)i);
	}
}

static const uint32_t asus_kbd_backlight_levels[] = { 0, 33, 66, 100 };

static inline uint32_t
asus_kbd_level_to_pct(uint32_t level)
{

	return (asus_kbd_backlight_levels[level & 0x3U]);
}

static inline uint32_t
asus_kbd_pct_to_level(uint32_t pct)
{
	size_t i;
	size_t count = sizeof(asus_kbd_backlight_levels) /
	    sizeof(asus_kbd_backlight_levels[0]);

	for (i = 0; i < count; i++) {
		if (pct < asus_kbd_backlight_levels[i])
			break;
	}
	if (i == 0)
		return (0);
	return ((uint32_t)(i - 1));
}

static inline uint32_t
asus_kbd_level_to_devstate(uint32_t bkl_pct)
{
	uint32_t val;

	val = asus_kbd_pct_to_level(bkl_pct);
	if (val != 0)
		val |= 0x80U;
	return (val);
}

static inline int
asus_parse_u8_bounded(const char **pp, uint32_t max_val, uint8_t *out)
{
	const char *p = *pp;
	uint32_t val = 0;

	if (*p < '0' || *p > '9')
		return (EINVAL);

	while (*p >= '0' && *p <= '9') {
		val = val * 10U + (uint32_t)(*p - '0');
		if (val > max_val)
			return (EINVAL);
		p++;
	}

	*out = (uint8_t)val;
	*pp = p;
	return (0);
}

static inline int
asus_fan_curve_parse(const char *str, uint8_t *temp_out, uint8_t *pwm_out)
{
	const char *p = str;
	uint8_t t, w;
	int i, error;

	if (str == NULL || temp_out == NULL || pwm_out == NULL)
		return (EINVAL);

	for (i = 0; i < ASUS_FAN_CURVE_POINTS; i++) {
		while (*p == ' ' || *p == '\t')
			p++;
		error = asus_parse_u8_bounded(&p, ASUS_FAN_CURVE_MAX_TEMP, &t);
		if (error != 0 || *p != ':')
			return (EINVAL);
		p++;
		error = asus_parse_u8_bounded(&p, ASUS_FAN_CURVE_MAX_PWM, &w);
		if (error != 0)
			return (EINVAL);
		if (i > 0 && (t < temp_out[i - 1] || w < pwm_out[i - 1]))
			return (EINVAL);
		temp_out[i] = t;
		pwm_out[i] = w;
		while (*p == ' ' || *p == '\t')
			p++;
		if (i < ASUS_FAN_CURVE_POINTS - 1) {
			if (*p != ',')
				return (EINVAL);
			p++;
		}
	}
	while (*p == ' ' || *p == '\t' || *p == '\n')
		p++;
	if (*p != '\0')
		return (EINVAL);
	return (0);
}

static inline void
asus_fan_curve_pack(const uint8_t *temp, const uint8_t *pwm,
    uint32_t *a1, uint32_t *a2, uint32_t *a3, uint32_t *a4)
{

	*a1 = (uint32_t)temp[0] | ((uint32_t)temp[1] << 8) |
	    ((uint32_t)temp[2] << 16) | ((uint32_t)temp[3] << 24);
	*a2 = (uint32_t)temp[4] | ((uint32_t)temp[5] << 8) |
	    ((uint32_t)temp[6] << 16) | ((uint32_t)temp[7] << 24);
	*a3 = (uint32_t)pwm[0] | ((uint32_t)pwm[1] << 8) |
	    ((uint32_t)pwm[2] << 16) | ((uint32_t)pwm[3] << 24);
	*a4 = (uint32_t)pwm[4] | ((uint32_t)pwm[5] << 8) |
	    ((uint32_t)pwm[6] << 16) | ((uint32_t)pwm[7] << 24);
}

static inline void
asus_fan_curve_unpack(uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
    uint8_t *temp, uint8_t *pwm)
{

	temp[0] = (uint8_t)(a1 & 0xFFU);
	temp[1] = (uint8_t)((a1 >> 8) & 0xFFU);
	temp[2] = (uint8_t)((a1 >> 16) & 0xFFU);
	temp[3] = (uint8_t)((a1 >> 24) & 0xFFU);
	temp[4] = (uint8_t)(a2 & 0xFFU);
	temp[5] = (uint8_t)((a2 >> 8) & 0xFFU);
	temp[6] = (uint8_t)((a2 >> 16) & 0xFFU);
	temp[7] = (uint8_t)((a2 >> 24) & 0xFFU);
	pwm[0] = (uint8_t)(a3 & 0xFFU);
	pwm[1] = (uint8_t)((a3 >> 8) & 0xFFU);
	pwm[2] = (uint8_t)((a3 >> 16) & 0xFFU);
	pwm[3] = (uint8_t)((a3 >> 24) & 0xFFU);
	pwm[4] = (uint8_t)(a4 & 0xFFU);
	pwm[5] = (uint8_t)((a4 >> 8) & 0xFFU);
	pwm[6] = (uint8_t)((a4 >> 16) & 0xFFU);
	pwm[7] = (uint8_t)((a4 >> 24) & 0xFFU);
}

#endif	/* !_ACPI_ASUS_WMI_UTIL_H_ */
