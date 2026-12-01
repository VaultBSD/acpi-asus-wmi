#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Automated test suite for acpi_asus_wmi.ko on FreeBSD 15.1 (GENERIC, KASAN, KMSAN)

set -eu

MODULE_PATH="${MODULE_PATH:-./acpi_asus_wmi.ko}"
KLD_NAME=$(basename "$MODULE_PATH")
FAILS=0
PASSES=0

log_pass() {
	PASSES=$((PASSES + 1))
	printf "[PASS] %s\n" "$1"
}

log_fail() {
	FAILS=$((FAILS + 1))
	printf "[FAIL] %s\n" "$1" >&2
}

check_sysctl_range() {
	oid="$1"
	minv="$2"
	maxv="$3"
	val=$(sysctl -n "$oid" 2>/dev/null) || {
		log_fail "$oid unreadable"
		return 1
	}
	if [ "$val" -ge "$minv" ] && [ "$val" -le "$maxv" ] 2>/dev/null; then
		log_pass "$oid = $val (in $minv..$maxv)"
	else
		log_fail "$oid = '$val' outside $minv..$maxv"
	fi
}

# hidbus children attach asynchronously after kldload; poll for an OID.
# devd(8) can lag several seconds behind the kernel after bursts of newbus
# events (for instance a module reload), so poll the captured stream for a
# line instead of sleeping for a fixed time.
wait_for_line() {
	_f=$1
	_pat=$2
	_t=${3:-15}
	while [ "$_t" -gt 0 ]; do
		if grep -q "$_pat" "$_f"; then
			return 0
		fi
		sleep 1
		_t=$((_t - 1))
	done
	return 1
}

wait_sysctl() {
	oid="$1"
	tries=$(($2 * 10))
	while [ "$tries" -gt 0 ]; do
		if sysctl -n "$oid" >/dev/null 2>&1; then
			return 0
		fi
		sleep 0.1
		tries=$((tries - 1))
	done
	return 1
}

cleanup_module() {
	if kldstat -q -n "$KLD_NAME"; then
		kldunload "$KLD_NAME" >/dev/null 2>&1 || true
	fi
	if kldstat -q -n acpi_asus_wmi.ko; then
		kldunload acpi_asus_wmi.ko >/dev/null 2>&1 || true
	fi
}

echo "=== Kernel: $(uname -a) ==="
echo "=== Module: $MODULE_PATH ==="

DMESG_BEFORE=$(dmesg | wc -l | tr -d ' ')

cleanup_module
kldload "$MODULE_PATH"
sleep 1

if kldstat -q -n "$KLD_NAME"; then
	log_pass "kldload $MODULE_PATH"
else
	log_fail "kldload $MODULE_PATH failed"
	exit 1
fi

# Verify device attachments
if devinfo -r | grep -q "acpi_asus_wmi0"; then
	log_pass "acpi_asus_wmi0 attached"
else
	log_fail "acpi_asus_wmi0 missing from devinfo"
fi

if devinfo -r | grep -q "asus_kbd_hid0"; then
	log_pass "asus_kbd_hid0 attached"
else
	log_fail "asus_kbd_hid0 missing from devinfo"
fi

# Verify read-only sensors & status sysctls
check_sysctl_range dev.acpi_asus_wmi.0.cpu_fan_rpm 0 12000
check_sysctl_range dev.acpi_asus_wmi.0.gpu_fan_rpm 0 12000
check_sysctl_range dev.acpi_asus_wmi.0.cpu_temp 15 110
check_sysctl_range dev.acpi_asus_wmi.0.gpu_temp 15 110
check_sysctl_range dev.acpi_asus_wmi.0.tablet_mode 0 3
check_sysctl_range dev.acpi_asus_wmi.0.ac_status 0 2
check_sysctl_range dev.acpi_asus_wmi.0.dgpu_disable 0 1
check_sysctl_range dev.acpi_asus_wmi.0.egpu_connected 0 1

# Verify keyboard LED brightness control via sysctl
ORIG_KBD=$(sysctl -n dev.acpi_asus_wmi.0.kbd_backlight)
for lvl in 0 1 2 3 1; do
	sysctl "dev.acpi_asus_wmi.0.kbd_backlight=$lvl" >/dev/null
	got=$(sysctl -n dev.acpi_asus_wmi.0.kbd_backlight)
	got_hid=$(sysctl -n dev.asus_kbd_hid.0.kbd_backlight)
	if [ "$got" = "$lvl" ] && [ "$got_hid" = "$lvl" ]; then
		log_pass "kbd_backlight set=$lvl readback WMI=$got HID=$got_hid"
	else
		log_fail "kbd_backlight set=$lvl mismatch WMI=$got HID=$got_hid"
	fi
done

# Invalid kbd_backlight bounds must fail
if sysctl dev.acpi_asus_wmi.0.kbd_backlight=4 >/dev/null 2>&1; then
	log_fail "kbd_backlight=4 should fail with EINVAL"
else
	log_pass "kbd_backlight=4 rejected"
fi
if sysctl dev.acpi_asus_wmi.0.kbd_backlight=-1 >/dev/null 2>&1; then
	log_fail "kbd_backlight=-1 should fail with EINVAL"
else
	log_pass "kbd_backlight=-1 rejected"
fi

# Verify backlight(8) device
BKL_DEV=""
for d in /dev/backlight/asus_kbd*; do
	[ -e "$d" ] && BKL_DEV="$d" && break
done
if [ -n "$BKL_DEV" ]; then
	log_pass "backlight device found: $BKL_DEV"
	for pct in 0 33 66 100 33; do
		backlight -f "$BKL_DEV" "$pct" >/dev/null
		got_pct=$(backlight -f "$BKL_DEV" -q)
		if [ "$got_pct" = "$pct" ]; then
			log_pass "backlight -f $BKL_DEV $pct -> $got_pct"
		else
			log_fail "backlight -f $BKL_DEV $pct -> got $got_pct"
		fi
	done
else
	log_fail "no /dev/backlight/asus_kbd* device found"
fi
sysctl "dev.acpi_asus_wmi.0.kbd_backlight=$ORIG_KBD" >/dev/null

# Verify Throttle Thermal Policy switching (0 -> 2 -> 1 -> 0)
ORIG_TTP=$(sysctl -n dev.acpi_asus_wmi.0.throttle_thermal_policy)
for mode in 2 1 0; do
	sysctl "dev.acpi_asus_wmi.0.throttle_thermal_policy=$mode" >/dev/null
	got=$(sysctl -n dev.acpi_asus_wmi.0.throttle_thermal_policy)
	if [ "$got" = "$mode" ]; then
		log_pass "throttle_thermal_policy=$mode"
	else
		log_fail "throttle_thermal_policy=$mode got $got"
	fi
done
if sysctl dev.acpi_asus_wmi.0.throttle_thermal_policy=5 >/dev/null 2>&1; then
	log_fail "throttle_thermal_policy=5 should fail"
else
	log_pass "throttle_thermal_policy=5 rejected"
fi
sysctl "dev.acpi_asus_wmi.0.throttle_thermal_policy=$ORIG_TTP" >/dev/null

# Supported thermal policies are advertised read-only and bounds-checked
TTP="dev.acpi_asus_wmi.0.throttle_thermal_policy"
CHOICES=$(sysctl -n "${TTP}_choices" 2>/dev/null || true)
if [ "$CHOICES" = "0 1 2" ]; then
	log_pass "throttle_thermal_policy_choices = '$CHOICES'"
else
	log_fail "throttle_thermal_policy_choices unexpected: '$CHOICES'"
fi
if sysctl "${TTP}_choices=1" >/dev/null 2>&1; then
	log_fail "throttle_thermal_policy_choices must be read-only"
else
	log_pass "throttle_thermal_policy_choices is read-only"
fi

# Invalid writes must fail cleanly and leave the policy untouched
sysctl "$TTP=1" >/dev/null
for bad in 3 99 -1; do
	if sysctl "$TTP=$bad" >/dev/null 2>&1; then
		log_fail "$TTP=$bad should fail with EINVAL"
	elif [ "$(sysctl -n "$TTP")" != "1" ]; then
		log_fail "$TTP changed after rejected write of $bad"
	else
		log_pass "$TTP=$bad rejected, policy untouched"
	fi
done

# devd(8) events: one THERMAL_POLICY line per successful write, none for
# rejected writes (devd.pipe is a stream socket, devd.seqpacket.pipe is not
# readable with nc(1)).
DEVD_OUT=$(mktemp)
sleep 3
timeout 30 nc -U /var/run/devd.pipe >"$DEVD_OUT" 2>/dev/null &
NC_PID=$!
sleep 1
for v in 2 1 0; do
	sysctl "$TTP=$v" >/dev/null 2>&1 || log_fail "$TTP=$v write failed"
done
sysctl "$TTP=99" >/dev/null 2>&1 || true
wait_for_line "$DEVD_OUT" "type=THERMAL_POLICY notify=0x00$" 15 || true
sleep 1
kill "$NC_PID" 2>/dev/null || true
wait "$NC_PID" 2>/dev/null || true
for val in 02 01 00; do
	n=$(grep -c "^!system=ACPI subsystem=ASUS-WMI type=THERMAL_POLICY notify=0x$val\$" "$DEVD_OUT" || true)
	if [ "$n" = "1" ]; then
		log_pass "devd event THERMAL_POLICY notify=0x$val emitted once"
	else
		log_fail "devd event THERMAL_POLICY notify=0x$val seen $n times (expected 1)"
	fi
done
n=$(grep -c "type=THERMAL_POLICY" "$DEVD_OUT" || true)
if [ "$n" = "3" ]; then
	log_pass "exactly 3 THERMAL_POLICY events (none for the rejected write)"
else
	log_fail "expected 3 THERMAL_POLICY events, saw $n"
fi
rm -f "$DEVD_OUT"

# DEVICE_RESUME must re-apply the software-requested policy and tell devd.
# The policy is written before nc(1) connects, so the only possible source
# of a notify=0x02 line is the resume path itself.
sysctl "$TTP=2" >/dev/null 2>&1 || log_fail "$TTP=2 write failed"
DEVD_OUT=$(mktemp)
sleep 3
timeout 30 nc -U /var/run/devd.pipe >"$DEVD_OUT" 2>/dev/null &
NC_PID=$!
sleep 1
devctl suspend acpi_asus_wmi0
devctl resume acpi_asus_wmi0
wait_for_line "$DEVD_OUT" "type=THERMAL_POLICY notify=0x02$" 15 || true
sleep 1
kill "$NC_PID" 2>/dev/null || true
wait "$NC_PID" 2>/dev/null || true
if [ "$(sysctl -n "$TTP")" = "2" ]; then
	log_pass "throttle_thermal_policy reads back 2 after suspend/resume (software state)"
else
	log_fail "throttle_thermal_policy changed across suspend/resume"
fi
if grep -q "^!system=ACPI subsystem=ASUS-WMI type=THERMAL_POLICY notify=0x02\$" "$DEVD_OUT"; then
	log_pass "resume re-applied policy and emitted devd event"
else
	log_fail "no THERMAL_POLICY devd event after resume"
fi
rm -f "$DEVD_OUT"
sysctl "$TTP=$ORIG_TTP" >/dev/null

# No firmware flag for performance degraded/inhibited is known: the OIDs
# must be absent rather than fabricated.
for oid in performance_degraded performance_inhibited; do
	if sysctl -n "dev.acpi_asus_wmi.0.$oid" >/dev/null 2>&1; then
		log_fail "dev.acpi_asus_wmi.0.$oid unexpectedly present"
	else
		log_pass "dev.acpi_asus_wmi.0.$oid absent"
	fi
done

# Verify custom fan curves
CPU_DEF=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu_default)
GPU_DEF=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.gpu_default)
echo "    cpu_default = $CPU_DEF"
echo "    gpu_default = $GPU_DEF"
if echo "$CPU_DEF" | grep -Eq '^([0-9]+:[0-9]+,){7}[0-9]+:[0-9]+$'; then
	log_pass "fan_curve.cpu_default format valid"
else
	log_fail "fan_curve.cpu_default malformed: $CPU_DEF"
fi
if echo "$GPU_DEF" | grep -Eq '^([0-9]+:[0-9]+,){7}[0-9]+:[0-9]+$'; then
	log_pass "fan_curve.gpu_default format valid"
else
	log_fail "fan_curve.gpu_default malformed: $GPU_DEF"
fi

TEST_CURVE="30:0,45:15,55:30,65:45,75:60,82:75,90:90,95:100"
sysctl "dev.acpi_asus_wmi.0.fan_curve.cpu=$TEST_CURVE" >/dev/null
GOT_CURVE=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu)
GOT_EN=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu_enable)
if [ "$GOT_CURVE" = "$TEST_CURVE" ] && [ "$GOT_EN" = "1" ]; then
	log_pass "fan_curve.cpu custom write & enable=1"
else
	log_fail "fan_curve.cpu mismatch: curve=$GOT_CURVE en=$GOT_EN"
fi

sysctl "dev.acpi_asus_wmi.0.fan_curve.gpu=$TEST_CURVE" >/dev/null
GOT_GCURVE=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.gpu)
GOT_GEN=$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.gpu_enable)
if [ "$GOT_GCURVE" = "$TEST_CURVE" ] && [ "$GOT_GEN" = "1" ]; then
	log_pass "fan_curve.gpu custom write & enable=1"
else
	log_fail "fan_curve.gpu mismatch: curve=$GOT_GCURVE en=$GOT_GEN"
fi

# Invalid fan curve rejection (non-monotonic & bad format)
if sysctl "dev.acpi_asus_wmi.0.fan_curve.cpu=50:50,40:40,55:50,65:60,75:70,85:80,90:90,95:100" >/dev/null 2>&1; then
	log_fail "non-monotonic fan curve should be rejected"
else
	log_pass "non-monotonic fan curve rejected"
fi
if sysctl "dev.acpi_asus_wmi.0.fan_curve.cpu=30:0,45:10" >/dev/null 2>&1; then
	log_fail "short fan curve should be rejected"
else
	log_pass "short fan curve rejected"
fi

# Reset fan curves back to EC auto
sysctl dev.acpi_asus_wmi.0.fan_curve.cpu_enable=0 >/dev/null
sysctl dev.acpi_asus_wmi.0.fan_curve.gpu_enable=0 >/dev/null
if [ "$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu_enable)" = "0" ] && \
   [ "$(sysctl -n dev.acpi_asus_wmi.0.fan_curve.gpu_enable)" = "0" ]; then
	log_pass "fan_curve reset to EC auto"
else
	log_fail "fan_curve reset failed"
fi

# Verify battery charge limit threshold (40..100)
ORIG_RSOC=$(sysctl -n dev.acpi_asus_wmi.0.charge_control_end_threshold)
sysctl dev.acpi_asus_wmi.0.charge_control_end_threshold=80 >/dev/null
if [ "$(sysctl -n dev.acpi_asus_wmi.0.charge_control_end_threshold)" = "80" ]; then
	log_pass "charge_control_end_threshold=80"
else
	log_fail "charge_control_end_threshold=80 mismatch"
fi
if sysctl dev.acpi_asus_wmi.0.charge_control_end_threshold=10 >/dev/null 2>&1; then
	log_fail "charge_control_end_threshold=10 should fail"
else
	log_pass "charge_control_end_threshold=10 rejected"
fi
if sysctl dev.acpi_asus_wmi.0.charge_control_end_threshold=150 >/dev/null 2>&1; then
	log_fail "charge_control_end_threshold=150 should fail"
else
	log_pass "charge_control_end_threshold=150 rejected"
fi
sysctl "dev.acpi_asus_wmi.0.charge_control_end_threshold=$ORIG_RSOC" >/dev/null

# Verify PPT / Boot sound / WhisperMode read/write
if sysctl -n dev.acpi_asus_wmi.0.boot_sound >/dev/null 2>&1; then
	ORIG_BS=$(sysctl -n dev.acpi_asus_wmi.0.boot_sound)
	sysctl "dev.acpi_asus_wmi.0.boot_sound=$ORIG_BS" >/dev/null
	log_pass "boot_sound readable & writable ($ORIG_BS)"
fi

if sysctl -n dev.acpi_asus_wmi.0.ppt_pl1_spl >/dev/null 2>&1; then
	sysctl dev.acpi_asus_wmi.0.ppt_pl1_spl=35 >/dev/null
	if [ "$(sysctl -n dev.acpi_asus_wmi.0.ppt_pl1_spl)" = "35" ]; then
		log_pass "ppt_pl1_spl=35"
	else
		log_fail "ppt_pl1_spl=35 mismatch"
	fi
fi

# Concurrent sysctl stress loop (locking / WITNESS / KASAN / KMSAN)
(
	i=0
	while [ "$i" -lt 25 ]; do
		sysctl dev.acpi_asus_wmi.0 >/dev/null 2>&1 || true
		i=$((i + 1))
	done
) &
P1=$!
(
	i=0
	while [ "$i" -lt 25 ]; do
		sysctl dev.asus_kbd_hid.0 >/dev/null 2>&1 || true
		i=$((i + 1))
	done
) &
P2=$!
wait "$P1" "$P2"
log_pass "concurrent sysctl stress loop completed"

# Concurrent policy writers/readers (serialisation of DEVS/DSTS + softc)
(
	i=0
	while [ "$i" -lt 20 ]; do
		sysctl "$TTP=$((i % 3))" >/dev/null 2>&1 || true
		i=$((i + 1))
	done
) &
W1=$!
(
	i=0
	while [ "$i" -lt 20 ]; do
		sysctl "$TTP=$(((i + 1) % 3))" >/dev/null 2>&1 || true
		sysctl dev.acpi_asus_wmi.0.fan_curve.cpu_enable >/dev/null 2>&1 || true
		i=$((i + 1))
	done
) &
W2=$!
wait "$W1" "$W2"
if [ "$(sysctl -n "$TTP")" -le 2 ]; then
	log_pass "concurrent policy writers completed"
else
	log_fail "policy out of range after concurrent writers"
fi
sysctl "$TTP=$ORIG_TTP" >/dev/null

# kldunload / kldload leak & UAF cycle test (sysctl OID allocations must be
# fully released on detach)
oid_count() {
	vmstat -m | awk '$1 == "sysctloid" { print $2 }'
}
# A leak per reload would add at least 10 OIDs over the 10 cycles below, so
# the small tolerance only absorbs unrelated OIDs created by the system.
OIDS_BEFORE=$(oid_count)
# Readers/writers hammer the OIDs while the module is repeatedly unloaded:
# detach must drain in-flight handlers before the softc is released.
STOP_FILE=$(mktemp -u)
(
	while [ ! -e "$STOP_FILE" ]; do
		sysctl dev.acpi_asus_wmi.0 >/dev/null 2>&1 || true
		sysctl dev.asus_kbd_hid.0 >/dev/null 2>&1 || true
		sysctl "$TTP=1" >/dev/null 2>&1 || true
	done
) &
R1=$!
cycle=1
while [ "$cycle" -le 10 ]; do
	kldunload "$KLD_NAME"
	kldload "$MODULE_PATH"
	if ! wait_sysctl dev.acpi_asus_wmi.0.cpu_fan_rpm 5 || \
	   ! wait_sysctl dev.asus_kbd_hid.0.kbd_backlight 5; then
		log_fail "reload cycle $cycle failed"
		break
	fi
	cycle=$((cycle + 1))
done
touch "$STOP_FILE"
wait "$R1" || true
rm -f "$STOP_FILE"
if [ "$cycle" -gt 10 ]; then
	log_pass "10x kldunload/kldload cycles succeeded"
fi
OIDS_AFTER=$(oid_count)
if [ "$((OIDS_AFTER - OIDS_BEFORE))" -le 4 ]; then
	log_pass "no sysctl OID leak across reloads ($OIDS_BEFORE -> $OIDS_AFTER)"
else
	log_fail "sysctl OID leak across reloads ($OIDS_BEFORE -> $OIDS_AFTER)"
fi

# Right after a (dedicated) reload no policy was requested by software yet, so disabling a
# fan curve forces the balanced policy: that is a real hardware change and
# must be announced exactly once (a second disable is a plain re-apply).
kldunload "$KLD_NAME"
kldload "$MODULE_PATH"
wait_sysctl dev.acpi_asus_wmi.0.cpu_fan_rpm 5 || log_fail "fresh reload failed"
if sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu_enable >/dev/null 2>&1; then
	DEVD_OUT=$(mktemp)
	sleep 3
	timeout 30 nc -U /var/run/devd.pipe >"$DEVD_OUT" 2>/dev/null &
	NC_PID=$!
	sleep 1
	sysctl dev.acpi_asus_wmi.0.fan_curve.cpu_enable=0 >/dev/null 2>&1 || true
	sysctl dev.acpi_asus_wmi.0.fan_curve.cpu_enable=0 >/dev/null 2>&1 || true
	wait_for_line "$DEVD_OUT" "type=THERMAL_POLICY notify=0x00$" 15 || true
	sleep 1
	kill "$NC_PID" 2>/dev/null || true
	wait "$NC_PID" 2>/dev/null || true
	n=$(grep -c "^!system=ACPI subsystem=ASUS-WMI type=THERMAL_POLICY notify=0x00\$" "$DEVD_OUT" || true)
	if [ "$n" = "1" ]; then
		log_pass "forced policy write on fresh load announced once"
	else
		log_fail "forced policy write announced $n times (expected 1)"
	fi
	rm -f "$DEVD_OUT"
fi

sysctl "$TTP=$ORIG_TTP" >/dev/null 2>&1 || true

# Check new dmesg lines for ACPI, KASAN, KMSAN, WITNESS, panic, or LOR warnings
DMESG_AFTER=$(dmesg | wc -l | tr -d ' ')
NEW_LINES=$((DMESG_AFTER - DMESG_BEFORE))
if [ "$NEW_LINES" -gt 0 ]; then
	NEW_DMESG=$(dmesg | tail -n "$NEW_LINES")
	if echo "$NEW_DMESG" | grep -iE "ACPI Error|AE_AML|KASAN|KMSAN|lock order reversal|witness|INVARIANTS|panic|fatal trap|page fault|use-after-free"; then
		log_fail "kernel warnings/errors found in dmesg"
	else
		log_pass "no ACPI/KASAN/KMSAN/WITNESS errors in dmesg ($NEW_LINES new lines)"
	fi
else
	log_pass "no unexpected dmesg errors"
fi

echo ""
echo "=== Summary: $PASSES passed, $FAILS failed ==="
[ "$FAILS" -eq 0 ]
