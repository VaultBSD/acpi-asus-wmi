/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Userspace ASan/UBSan unit tests for acpi_asus_wmi pure logic helpers.
 */

#ifdef NDEBUG
#error "unit tests rely on assert(); do not build with -DNDEBUG"
#endif

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "acpi_asus_wmi_util.h"

static void
test_backlight_conversions(void)
{
	assert(asus_kbd_level_to_pct(0) == 0);
	assert(asus_kbd_level_to_pct(1) == 33);
	assert(asus_kbd_level_to_pct(2) == 66);
	assert(asus_kbd_level_to_pct(3) == 100);
	assert(asus_kbd_level_to_pct(4) == 0);

	assert(asus_kbd_pct_to_level(0) == 0);
	assert(asus_kbd_pct_to_level(1) == 0);
	assert(asus_kbd_pct_to_level(32) == 0);
	assert(asus_kbd_pct_to_level(33) == 1);
	assert(asus_kbd_pct_to_level(50) == 1);
	assert(asus_kbd_pct_to_level(66) == 2);
	assert(asus_kbd_pct_to_level(99) == 2);
	assert(asus_kbd_pct_to_level(100) == 3);
	assert(asus_kbd_pct_to_level(255) == 3);

	assert(asus_kbd_level_to_devstate(0) == 0x00);
	assert(asus_kbd_level_to_devstate(33) == 0x81);
	assert(asus_kbd_level_to_devstate(66) == 0x82);
	assert(asus_kbd_level_to_devstate(100) == 0x83);
}

static void
test_fan_curve_valid(void)
{
	uint8_t temp[ASUS_FAN_CURVE_POINTS];
	uint8_t pwm[ASUS_FAN_CURVE_POINTS];
	uint8_t utemp[ASUS_FAN_CURVE_POINTS];
	uint8_t upwm[ASUS_FAN_CURVE_POINTS];
	uint32_t a1 = 0, a2 = 0, a3 = 0, a4 = 0;

	/* GV301QE profile 0 factory CPU curve */
	assert(asus_fan_curve_parse("53:8,58:17,62:26,65:32,68:46,73:76,73:76,73:76",
	    temp, pwm) == 0);
	assert(temp[0] == 53 && pwm[0] == 8);
	assert(temp[5] == 73 && pwm[5] == 76);
	assert(temp[7] == 73 && pwm[7] == 76);

	/* Boundary values 0:0 .. 120:100 with whitespace */
	assert(asus_fan_curve_parse(" 0:0, 30:10, 45:25, 60:40, 75:60, 90:80, 105:95, 120:100\n",
	    temp, pwm) == 0);
	assert(temp[0] == 0 && pwm[0] == 0);
	assert(temp[7] == 120 && pwm[7] == 100);

	/* Pack & unpack round-trip */
	asus_fan_curve_pack(temp, pwm, &a1, &a2, &a3, &a4);
	assert(a1 == (0U | (30U << 8) | (45U << 16) | (60U << 24)));
	assert(a2 == (75U | (90U << 8) | (105U << 16) | (120U << 24)));
	assert(a3 == (0U | (10U << 8) | (25U << 16) | (40U << 24)));
	assert(a4 == (60U | (80U << 8) | (95U << 16) | (100U << 24)));

	asus_fan_curve_unpack(a1, a2, a3, a4, utemp, upwm);
	assert(memcmp(temp, utemp, sizeof(temp)) == 0);
	assert(memcmp(pwm, upwm, sizeof(pwm)) == 0);
}

static void
test_fan_curve_invalid(void)
{
	uint8_t temp[ASUS_FAN_CURVE_POINTS];
	uint8_t pwm[ASUS_FAN_CURVE_POINTS];

	assert(asus_fan_curve_parse(NULL, temp, pwm) == EINVAL);
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,100:70",
	    NULL, pwm) == EINVAL);
	assert(asus_fan_curve_parse("", temp, pwm) == EINVAL);
	assert(asus_fan_curve_parse("30:0,40:10", temp, pwm) == EINVAL);
	/* 9 points */
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,100:70,110:80",
	    temp, pwm) == EINVAL);
	/* Trailing garbage */
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,100:70 extra",
	    temp, pwm) == EINVAL);
	/* Negative / non-digit */
	assert(asus_fan_curve_parse("-1:0,40:10,50:20,60:30,70:40,80:50,90:60,100:70",
	    temp, pwm) == EINVAL);
	assert(asus_fan_curve_parse("30:0,40:abc,50:20,60:30,70:40,80:50,90:60,100:70",
	    temp, pwm) == EINVAL);
	/* Out of bounds */
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,121:70",
	    temp, pwm) == EINVAL);
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,100:101",
	    temp, pwm) == EINVAL);
	/* Integer overflow attempt */
	assert(asus_fan_curve_parse("30:0,40:10,50:20,60:30,70:40,80:50,90:60,99999999999999999999:100",
	    temp, pwm) == EINVAL);
	/* Non-monotonic temperature */
	assert(asus_fan_curve_parse("50:10,40:20,55:30,60:40,70:50,80:60,90:70,100:80",
	    temp, pwm) == EINVAL);
	/* Non-monotonic PWM */
	assert(asus_fan_curve_parse("30:20,40:10,50:30,60:40,70:50,80:60,90:70,100:80",
	    temp, pwm) == EINVAL);
}

static void
test_thermal_policy(void)
{
	char buf[ASUS_TTP_NOTIFY_LEN];
	char choices[ASUS_TTP_CHOICES_LEN];
	uint32_t all = ASUS_TTP_ALL_CHOICES;

	/* Policy enum is the ASUS wire format and must not drift. */
	assert(ASUS_TTP_BALANCED == 0);
	assert(ASUS_TTP_PERFORMANCE == 1);
	assert(ASUS_TTP_LOW_POWER == 2);
	assert(all == 0x7U);

	/* Validation against the supported-choices bitmask. */
	assert(asus_ttp_valid(0, all));
	assert(asus_ttp_valid(1, all));
	assert(asus_ttp_valid(2, all));
	assert(!asus_ttp_valid(3, all));
	assert(!asus_ttp_valid(99, all));
	assert(!asus_ttp_valid(0xffffffffU, all));
	assert(!asus_ttp_valid(1, 0x5U));
	assert(asus_ttp_valid(2, 0x5U));
	assert(!asus_ttp_valid(0, 0));

	/* Cycling skips unsupported policies and wraps around. */
	assert(asus_ttp_next(0, all) == 1);
	assert(asus_ttp_next(1, all) == 2);
	assert(asus_ttp_next(2, all) == 0);
	assert(asus_ttp_next(0, 0x5U) == 2);
	assert(asus_ttp_next(2, 0x5U) == 0);
	assert(asus_ttp_next(1, 0x5U) == 2);
	assert(asus_ttp_next(1, 0x2U) == 1);
	assert(asus_ttp_next(0, 0) == 0);

	/* devctl payload: "notify=0xNN". */
	asus_ttp_format_notify(buf, sizeof(buf), 0);
	assert(strcmp(buf, "notify=0x00") == 0);
	asus_ttp_format_notify(buf, sizeof(buf), 1);
	assert(strcmp(buf, "notify=0x01") == 0);
	asus_ttp_format_notify(buf, sizeof(buf), 2);
	assert(strcmp(buf, "notify=0x02") == 0);
	asus_ttp_format_notify(buf, sizeof(buf), 0x1ffU);
	assert(strcmp(buf, "notify=0xff") == 0);
	/* Truncation must stay NUL terminated. */
	asus_ttp_format_notify(buf, 8, 2);
	assert(strlen(buf) == 7);

	/* Choices string. */
	asus_ttp_format_choices(choices, sizeof(choices), all);
	assert(strcmp(choices, "0 1 2") == 0);
	asus_ttp_format_choices(choices, sizeof(choices), 0x5U);
	assert(strcmp(choices, "0 2") == 0);
	asus_ttp_format_choices(choices, sizeof(choices), 0x2U);
	assert(strcmp(choices, "1") == 0);
	asus_ttp_format_choices(choices, sizeof(choices), 0);
	assert(strcmp(choices, "") == 0);
	asus_ttp_format_choices(choices, 4, all);
	assert(strcmp(choices, "0 1") == 0);
	asus_ttp_format_choices(choices, 1, all);
	assert(strcmp(choices, "") == 0);
	asus_ttp_format_choices(choices, 0, all);
}

static void
test_rsoc(void)
{
	assert(ASUS_RSOC_MIN == 40);
	assert(ASUS_RSOC_MAX == 100);

	assert(!asus_rsoc_valid(INT_MIN));
	assert(!asus_rsoc_valid(-1));
	assert(!asus_rsoc_valid(0));
	assert(!asus_rsoc_valid(39));
	assert(asus_rsoc_valid(40));
	assert(asus_rsoc_valid(60));
	assert(asus_rsoc_valid(80));
	assert(asus_rsoc_valid(100));
	assert(!asus_rsoc_valid(101));
	assert(!asus_rsoc_valid(INT_MAX));

	/* DEVS retval acceptance: only 1 indicates firmware acceptance. */
	assert(asus_devs_retval_ok(1U));
	assert(!asus_devs_retval_ok(0U));
	assert(!asus_devs_retval_ok(2U));
	assert(!asus_devs_retval_ok(0xfffffffeU));
	assert(!asus_devs_retval_ok(0xffffffffU));
}

int
main(void)
{
	test_backlight_conversions();
	test_thermal_policy();
	test_rsoc();
	test_fan_curve_valid();
	test_fan_curve_invalid();
	printf("All unit tests passed!\n");
	return (0);
}
