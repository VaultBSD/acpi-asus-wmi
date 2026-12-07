# acpi-asus-wmi (FreeBSD stable/15)

Modernized FreeBSD `acpi_asus_wmi` kernel module providing working keyboard backlight LED control, fan monitoring and custom fan curves, thermal policies, battery charge threshold, PPT power limits, tablet-mode reporting, and GPU controls for modern ASUS ROG/TUF laptops across FreeBSD `releng/15.1`, `releng/15.2`, and `stable/15`.

## Key Fixes & Features

- **5-DWORD `WMNB` ACPI-WMI ABI Fix**: Passes a 20-byte parameter buffer (`IIA0`–`IIA4`), fixing `AE_AML_BUFFER_LIMIT` on modern ASUS DSDTs (such as ROG Flow X13 `GV301QE`).
- **Keyboard LED Brightness Control**:
  - Supports both legacy WMI (`0x00050021`) and modern USB N-KEY HID (`0x0b05:0x19b6` and sibling ROG/TUF PIDs via bundled `asus_kbd_hid` child driver on `hidbus`, TLC `0xff31:0x0076`, Report ID `0x5a`).
  - Exposes `dev.acpi_asus_wmi.0.kbd_backlight` (`0..3`), `dev.asus_kbd_hid.0.kbd_backlight` (`0..3`), and `/dev/backlight/asus_kbd*` (`backlight(8)`).
- **Fan Monitoring & Custom Fan Curves**:
  - `dev.acpi_asus_wmi.0.cpu_fan_rpm`, `gpu_fan_rpm`, `mid_fan_rpm`
  - `dev.acpi_asus_wmi.0.cpu_temp`, `gpu_temp`
  - `dev.acpi_asus_wmi.0.fan_curve.{cpu,gpu,mid}` (8 `temp:pwm` pairs), `*_default`, `*_enable`
- **Thermal, Power & Hardware Controls**:
  - `throttle_thermal_policy` (`0` = default/balanced, `1` = overboost/turbo, `2` = silent)
  - `charge_control_end_threshold` (`40..100`%)
  - `ppt_pl1_spl`, `ppt_pl2_sppt`, `ppt_edc`, `ppt_tdc`
  - `tablet_mode` + `SW_TABLET_MODE` evdev switch
  - `boot_sound`, `nv_whisper_mode`, `ac_status`, `dgpu_disable`, `egpu_connected`, `egpu_enable`
- **Safe Detach & Sanitizer Clean**:
  - Fixes `ACPI_WMI_REMOVE_EVENT_HANDLER(sc->wmi_dev, ...)` use-after-free in `acpi_asus_wmi_detach()`.
  - Tested on FreeBSD 15.1 `GENERIC`, `GENERIC-KASAN`, and `GENERIC-KMSAN`.

## Building & Installing

Build and load directly from source:

```sh
make
sudo kldload ./acpi_asus_wmi.ko
```

> **FreeBSD port / package:** the port (`sysutils/acpi-asus-wmi-kmod`) now lives in the [VaultBSD/ports](https://github.com/VaultBSD/ports) tree (`<category>/<portname>`). It is built with poudriere and published to the VaultBSD pkg repository; see https://ports.vaultbsd.org/README.md for how to use it. FreeBSD `USES=kmod` binds binary packages to `OSVERSION` (`.1501000` for `15.1-RELEASE`, `.1502000` for `15.2-RELEASE`); on `releng/15.2` or `stable/15` use a matching package or build the module from source as above.

To load `/boot/modules/acpi_asus_wmi.ko` at boot instead of the base kernel's `/boot/kernel/acpi_asus_wmi.ko`, add it to `kld_list` in `/etc/rc.conf`:

```sh
sudo sysrc kld_list+="/boot/modules/acpi_asus_wmi.ko"
```

Alternatively, configure `/boot/loader.conf`:

```ini
acpi_asus_wmi_load="YES"
acpi_asus_wmi_name="/boot/modules/acpi_asus_wmi.ko"
```

If the base kernel module is already loaded, replace it in the live session:

```sh
sudo kldunload acpi_asus_wmi
sudo kldload /boot/modules/acpi_asus_wmi.ko
```

## User-Space Configuration (Command Line)

The driver is configured at runtime via FreeBSD `sysctl(8)` OIDs under `dev.acpi_asus_wmi.0.*` (and `dev.asus_kbd_hid.0.*` for N-KEY USB HID models), plus FreeBSD's `backlight(8)` interface under `/dev/backlight/`.

### Discovering Available Controls

Only controls supported by your laptop's ACPI DSDT / EC firmware are created at attach time. List all available OIDs, descriptions, and current values:

```sh
sysctl -d dev.acpi_asus_wmi.0
sysctl dev.acpi_asus_wmi.0
```

On N-KEY USB HID models (`0x0b05:0x19b6` and siblings), also inspect the HID keyboard child:

```sh
sysctl dev.asus_kbd_hid.0
```

### Keyboard Backlight (`sysctl` & `backlight(8)`)

#### Via `sysctl(8)`

Adjust brightness between `0` (off) and `3` (maximum):

```sh
# Read current brightness (0..3)
sysctl -n dev.acpi_asus_wmi.0.kbd_backlight

# Set brightness to medium (0=off, 1=low, 2=medium, 3=high)
sudo sysctl dev.acpi_asus_wmi.0.kbd_backlight=2
```

On USB N-KEY HID models, `dev.acpi_asus_wmi.0.kbd_backlight` and `dev.asus_kbd_hid.0.kbd_backlight` mirror each other.

#### Via `backlight(8)`

The driver registers a kernel `backlight(9)` device at `/dev/backlight/asus_kbd<N>` (USB HID models) or `/dev/backlight/acpi_asus_wmi<N>` (legacy WMI models), where `<N>` matches the global `backlight` unit index (for example `asus_kbd1` when a GPU panel registers `backlight0`).

Levels are mapped to hardware steps `0..3` using percentages `{0, 33, 66, 100}`:

```sh
# Find your keyboard backlight device
ls -l /dev/backlight/

# Show info, query brightness, and adjust via percentage
KBD_BL=$(ls /dev/backlight/asus_kbd* 2>/dev/null | head -n 1)
backlight -f "$KBD_BL" -i
backlight -f "$KBD_BL"
backlight -f "$KBD_BL" 66
backlight -f "$KBD_BL" incr 33
backlight -f "$KBD_BL" decr 33
```

#### Non-Root Access to `/dev/backlight/*`

On FreeBSD, `/dev/backlight/backlight*` defaults to `crw-rw---- root video`. Add your user to the `video` group for passwordless non-root access to `backlight(8)` and `backlight(9)`:

```sh
sudo pw groupmod video -m "$USER"
```

If your system overrides device permissions, add a `devfs` rule in `/etc/devfs.rules`:

```ini
[localrules=10]
add path 'backlight/*' mode 0660 group video
```

Enable the ruleset and reload `devfs`:

```sh
sudo sysrc devfs_system_ruleset="localrules"
sudo service devfs restart
```

### Thermal Profiles & Hardware Sensors

Read live EC temperatures, fan speeds, AC status, and lid/tablet orientation:

```sh
sysctl \
  dev.acpi_asus_wmi.0.cpu_temp \
  dev.acpi_asus_wmi.0.gpu_temp \
  dev.acpi_asus_wmi.0.cpu_fan_rpm \
  dev.acpi_asus_wmi.0.gpu_fan_rpm \
  dev.acpi_asus_wmi.0.ac_status \
  dev.acpi_asus_wmi.0.tablet_mode
```

Switch the firmware thermal policy (`0` = Default/Balanced, `1` = Overboost/Turbo, `2` = Silent):

```sh
sudo sysctl dev.acpi_asus_wmi.0.throttle_thermal_policy=2
```

> **Note:** Changing `throttle_thermal_policy` resets active custom fan curves (`fan_curve.*_enable=0`) so EC automatic fan control matches the newly selected thermal profile. Re-apply custom fan curves afterward if desired.

The accepted values are advertised read-only in `throttle_thermal_policy_choices` (e.g. `0 1 2`). Anything else (for example `=99`) fails with `EINVAL` and the hardware is left untouched. The firmware only reports presence of the policy device (not the active policy), so reads return the last value written by software.

The software-requested policy is saved by the driver and re-applied in `DEVICE_RESUME` (ASUS firmware commonly falls back to balanced across suspend); enabled custom fan curves are rewritten afterwards.

#### `devd(8)` event on every policy change

The driver emits a `devctl(4)` notification whenever the policy changes (Fn+F5 / ROG hotkey with `handle_keys=1`, a successful `sysctl` write, or restore on resume), so userland power daemons stay in sync without polling:

```text
!system=ACPI subsystem=ASUS-WMI type=THERMAL_POLICY notify=0x01
```

`notify` is the new policy: `0x00` balanced, `0x01` performance/overboost, `0x02` silent. Rejected writes emit nothing. Watch it with:

```sh
nc -U /var/run/devd.pipe
```

A sample rule lives in [`devd/asus_wmi.conf`](devd/asus_wmi.conf) (copy to `/usr/local/etc/devd/`), and the interface is documented in [`acpi_asus_wmi.4`](acpi_asus_wmi.4).

> **Note:** The driver deliberately does not touch `hw.acpi.cpu.cx_lowest`; idle states and platform thermal policy are independent and policy decisions belong in userland. `performance_degraded` / `performance_inhibited` sysctls are **not** exported because no ASUS WMI `DSTS` device exposes thermal-throttling or turbo-inhibit state (nothing is fabricated; consumers must treat absence as "no information").

### Custom Fan Curves

If supported by firmware, `dev.acpi_asus_wmi.0.fan_curve.{cpu,gpu,mid}` nodes are created automatically.

1. Inspect the factory default curve for the active thermal profile:

   ```sh
   sysctl -n dev.acpi_asus_wmi.0.fan_curve.cpu_default
   sysctl -n dev.acpi_asus_wmi.0.fan_curve.gpu_default
   ```

2. Format and validation rules:
   - Exactly **8 comma-separated `temp:pwm` pairs** (e.g. `30:0,45:10,55:25,65:40,75:60,85:80,95:95,100:100`).
   - Temperature values: `0..120` °C; PWM duty cycle values: `0..100` %.
   - Both temperatures and PWM percentages must be **monotonically non-decreasing** (`t[i] >= t[i-1]` and `pwm[i] >= pwm[i-1]`). Invalid input fails with `EINVAL` and preserves the previous curve.

3. Apply a custom curve (writing to `fan_curve.<fan>` immediately programs the EC and sets `*_enable=1`):

   ```sh
   sudo sysctl 'dev.acpi_asus_wmi.0.fan_curve.cpu=30:0,45:10,55:25,65:40,75:60,85:80,95:95,100:100'
   sudo sysctl 'dev.acpi_asus_wmi.0.fan_curve.gpu=30:0,45:10,55:25,65:40,75:60,85:80,95:95,100:100'
   ```

4. Disable a custom curve and restore that fan to EC automatic control (other enabled custom fan curves are preserved):

   ```sh
   sudo sysctl dev.acpi_asus_wmi.0.fan_curve.cpu_enable=0
   ```

### Battery Charge Limit, PPT Power Limits & GPU Controls

```sh
# Cap battery charge at 80% to preserve battery health (valid: 40..100)
sudo sysctl dev.acpi_asus_wmi.0.charge_control_end_threshold=80

# AMD PPT sustained / short-boost wattage and current limits (model-dependent)
sudo sysctl dev.acpi_asus_wmi.0.ppt_pl1_spl=35
sudo sysctl dev.acpi_asus_wmi.0.ppt_pl2_sppt=45
sudo sysctl dev.acpi_asus_wmi.0.ppt_edc=90
sudo sysctl dev.acpi_asus_wmi.0.ppt_tdc=60

# GPU & display controls (model-dependent)
sudo sysctl dev.acpi_asus_wmi.0.nv_whisper_mode=1
sudo sysctl dev.acpi_asus_wmi.0.dgpu_disable=0
sudo sysctl dev.acpi_asus_wmi.0.boot_sound=0
```

> **Note:** ASUS WMI write-only controls (`throttle_thermal_policy`, `charge_control_end_threshold`, `nv_whisper_mode`, `ppt_*`, `nv_dynamic_boost`, `nv_temp_target`) do not support firmware readback in DSDT; reading those sysctls returns the last value written by the driver (`-1` for `ppt_*`, `nv_dynamic_boost`, and `nv_temp_target` until first set, `100` for `charge_control_end_threshold`, `0` for `throttle_thermal_policy` / `nv_whisper_mode`). Once explicitly set, both `throttle_thermal_policy` and `charge_control_end_threshold` are restored automatically on ACPI resume.

### Hardware Hotkey Handling (`handle_keys`)

By default (`dev.acpi_asus_wmi.0.handle_keys=1`), the kernel module reacts to Fn hotkeys automatically (adjusting keyboard brightness on `0xc4`/`0xc5`, cycling `throttle_thermal_policy` on `Fn+F5` / `0xae`, toggling the touchpad on `0x6b`, and cycling TUF RGB mode on `0xb3`) while still forwarding key events to `evdev(4)` and `devd(8)`.

To let a desktop environment, Wayland compositor, or custom daemon handle those hotkeys without the kernel acting on them simultaneously, set:

```sh
sudo sysctl dev.acpi_asus_wmi.0.handle_keys=0
```

### Persisting Settings Across Reboots

Add desired defaults to `/etc/sysctl.conf`:

```ini
# /etc/sysctl.conf
dev.acpi_asus_wmi.0.charge_control_end_threshold=80
dev.acpi_asus_wmi.0.throttle_thermal_policy=2
dev.acpi_asus_wmi.0.boot_sound=0
dev.acpi_asus_wmi.0.kbd_backlight=1
```

When `/boot/modules/acpi_asus_wmi.ko` is listed in `kld_list` in `/etc/rc.conf`, FreeBSD's `/etc/rc.d/sysctl_lastload` automatically applies these settings after the module attaches during boot.

### Sysctl Reference (`dev.acpi_asus_wmi.0.*`)

| OID | Access | Range / Format | Description |
|---|---|---|---|
| `handle_keys` | RW | `0..1` | `1` = kernel handles Fn hotkeys directly, `0` = user-space handles |
| `kbd_backlight` | RW | `0..3` | Keyboard LED brightness (`0` off .. `3` max; WMI or N-KEY HID bridge) |
| `throttle_thermal_policy` | RW | `0..2` | `0` = balanced, `1` = overboost/turbo, `2` = silent (emits a `devd` `THERMAL_POLICY` event, restored on resume) |
| `throttle_thermal_policy_choices` | R | string | Space separated list of policies known to the driver (the firmware cannot be queried for a subset), e.g. `0 1 2` |
| `charge_control_end_threshold` | RW | `40..100` | Battery charge end threshold (%, restored on resume once set) |
| `cpu_fan_rpm` / `gpu_fan_rpm` / `mid_fan_rpm` | R | `int` | Live fan speed in RPM |
| `cpu_temp` / `gpu_temp` | R | `int` | Live EC temperature in °C |
| `fan_curve.{cpu,gpu,mid}` | RW | 8 × `temp:pwm` | Custom fan curve (`0..120` °C, `0..100` %, non-decreasing) |
| `fan_curve.{cpu,gpu,mid}_default` | R | 8 × `temp:pwm` | Factory default curve for the active thermal policy |
| `fan_curve.{cpu,gpu,mid}_enable` | RW | `0..1` | `0` = EC auto fan curve, `1` = custom fan curve active |
| `ppt_pl1_spl` / `ppt_pl2_sppt` | RW | `5..150` | CPU sustained (SPL) / short boost (SPPT) power limit in W |
| `ppt_edc` / `ppt_tdc` | RW | `10..250` | AMD electrical / thermal design current limit in A |
| `nv_whisper_mode` | RW | `0..1` | NVIDIA WhisperMode (`0` off, `1` on) |
| `nv_dynamic_boost` / `nv_temp_target` | RW | `0..50` / `75..87` | NVIDIA Dynamic Boost (W) / thermal target (°C) |
| `dgpu_disable` / `gpu_mux_mode` | RW | `0..1` | Discrete GPU disable (`1` disabled) / MUX (`0` dGPU, `1` Optimus) |
| `egpu_connected` / `egpu_status` / `egpu_enable` | R / RW | `0..1` | ROG XG Mobile connection, readiness, and enable state |
| `tablet_mode` | R | `0..3` | `0` laptop, `1` tablet, `2` tent, `3` stand |
| `ac_status` | R | `0..2` | `0` battery, `1` AC barrel, `2` USB Type-C |
| `panel_od` / `mini_led_mode` / `boot_sound` | RW | `0..1` / `0..2` / `0..1` | Panel overdrive, mini-LED mode, ROG boot chime |
| `wlan` / `bluetooth` / `touchpad` / `touchpad_led` | RW | `0..1` | Radio / touchpad device toggles |

## Using the Driver in User-Space Software

User-space tools, status bars, fan daemons, and desktop compositors can integrate with `acpi_asus_wmi` through four standard FreeBSD interfaces:

1. **`sysctlbyname(3)`** — reading telemetry and writing configuration from C, Rust, Go, or Python.
2. **`backlight(9)` ioctls** (`/dev/backlight/asus_kbd*`) — unprivileged keyboard brightness control (for users in `video`).
3. **`evdev(4)`** — key and `SW_TABLET_MODE` switch events for Wayland/X11 compositors and hotkey daemons.
4. **`devd(8)`** — root-level system hooks on ACPI hardware notifications.

### 1. Reading & Writing via `sysctlbyname(3)`

#### C Example (`sysctlbyname(3)`)

```c
#include <sys/types.h>
#include <sys/sysctl.h>
#include <err.h>
#include <stdio.h>
#include <string.h>

int
main(void)
{
	int rpm = 0, profile = 2;
	size_t len = sizeof(rpm);

	/* Read integer telemetry */
	if (sysctlbyname("dev.acpi_asus_wmi.0.cpu_fan_rpm", &rpm, &len,
	    NULL, 0) != 0)
		err(1, "sysctlbyname cpu_fan_rpm");
	printf("CPU fan: %d RPM\n", rpm);

	/* Write thermal policy (requires root privileges) */
	if (sysctlbyname("dev.acpi_asus_wmi.0.throttle_thermal_policy",
	    NULL, NULL, &profile, sizeof(profile)) != 0)
		err(1, "sysctlbyname throttle_thermal_policy");

	/* Read a custom fan curve string */
	char curve[128] = {0};
	len = sizeof(curve);
	if (sysctlbyname("dev.acpi_asus_wmi.0.fan_curve.cpu", curve, &len,
	    NULL, 0) == 0)
		printf("CPU curve: %s\n", curve);

	return (0);
}
```

Compile on FreeBSD with `cc -Wall -Wextra -o asus_ctl asus_ctl.c`.

#### Python 3 Example (`ctypes` zero-dependency helper)

Ideal for status-bar modules (such as Waybar or Polybar) or monitoring scripts:

```python
#!/usr/bin/env python3
import ctypes
import ctypes.util
import json
import os

libc = ctypes.CDLL(ctypes.util.find_library("c"), use_errno=True)
libc.sysctlbyname.argtypes = [
    ctypes.c_char_p,
    ctypes.c_void_p,
    ctypes.POINTER(ctypes.c_size_t),
    ctypes.c_void_p,
    ctypes.c_size_t,
]
libc.sysctlbyname.restype = ctypes.c_int


def sysctl_get_int(name: str) -> int:
    val = ctypes.c_int()
    size = ctypes.c_size_t(ctypes.sizeof(val))
    rc = libc.sysctlbyname(name.encode(), ctypes.byref(val), ctypes.byref(size), None, 0)
    if rc != 0:
        errno = ctypes.get_errno()
        raise OSError(errno, os.strerror(errno), name)
    return val.value


def sysctl_set_int(name: str, value: int) -> None:
    val = ctypes.c_int(value)
    rc = libc.sysctlbyname(name.encode(), None, None, ctypes.byref(val), ctypes.sizeof(val))
    if rc != 0:
        errno = ctypes.get_errno()
        raise OSError(errno, os.strerror(errno), name)


if __name__ == "__main__":
    data = {
        "cpu_temp": sysctl_get_int("dev.acpi_asus_wmi.0.cpu_temp"),
        "cpu_fan_rpm": sysctl_get_int("dev.acpi_asus_wmi.0.cpu_fan_rpm"),
        "profile": sysctl_get_int("dev.acpi_asus_wmi.0.throttle_thermal_policy"),
    }
    print(json.dumps(data))
```

### 2. Controlling Keyboard Backlight via `backlight(9)` ioctls

Applications running as a member of the `video` group can query and change keyboard brightness without root using `<sys/backlight.h>` on `/dev/backlight/asus_kbd*`:

```c
#include <sys/backlight.h>
#include <sys/ioctl.h>
#include <err.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int
main(void)
{
	struct backlight_info info;
	struct backlight_props props;
	int fd;

	fd = open("/dev/backlight/asus_kbd1", O_RDWR);
	if (fd < 0)
		err(1, "open /dev/backlight/asus_kbd1");

	if (ioctl(fd, BACKLIGHTGETINFO, &info) != 0)
		err(1, "BACKLIGHTGETINFO");
	if (ioctl(fd, BACKLIGHTGETSTATUS, &props) != 0)
		err(1, "BACKLIGHTGETSTATUS");

	printf("Device: %s (type=%d), brightness=%u%%\n",
	    info.name, info.type, props.brightness);

	/* Supported levels: 0, 33, 66, 100 */
	props.brightness = 66;
	if (ioctl(fd, BACKLIGHTUPDATESTATUS, &props) != 0)
		err(1, "BACKLIGHTUPDATESTATUS");

	close(fd);
	return (0);
}
```

### 3. Handling Hotkeys & Tablet Mode via `evdev(4)`

When built with `EVDEV_SUPPORT=1` (the default), the module registers two input devices:

- **`ASUS WMI device`** (`acpi_asus_wmi0`): WMI hotkeys plus `EV_SW` / `SW_TABLET_MODE` switch reporting on 2-in-1 ROG Flow laptops.
- **`ASUS N-KEY Keyboard Backlight`** (`asus_kbd_hid0`): USB HID Fn hotkeys.

Key/switch events exposed to Wayland, X11, and `libinput`:

| Firmware Code | `evdev` Event | Key / Action |
|---|---|---|
| `0x10` / `0x20` | `KEY_BRIGHTNESSDOWN` / `KEY_BRIGHTNESSUP` | Screen brightness down / up (`Fn+F7` / `Fn+F8`) |
| `0x35` / `0x61` | `KEY_DISPLAY_OFF` / `KEY_SWITCHVIDEOMODE` | Screen off / display output switch (`Fn+F9`) |
| `0xc4` / `0xc5` / `0xc7` | `KEY_KBDILLUMUP` / `KEY_KBDILLUMDOWN` / `KEY_KBDILLUMTOGGLE` | Keyboard backlight up / down / toggle |
| `0xae` | `KEY_FN_F5` | Fan / thermal performance profile (`Fn+F5`) |
| `0x38` | `KEY_PROG3` (`XF86Launch3`) | ROG / Armoury Crate key |
| `0xb3` | `KEY_PROG4` (`XF86Launch4`) | Aura lighting mode key |
| `0x6b` / `0x6c` | `KEY_TOUCHPAD_TOGGLE` / `KEY_SLEEP` | Touchpad toggle / sleep |
| `0x7c` / `0x82` / `0x88` | `KEY_MICMUTE` / `KEY_CAMERA` / `KEY_RFKILL` | Mic mute / camera / radio toggle |
| `0xbd` / `0xfa` | `KEY_PROG2` + `SW_TABLET_MODE` (`EV_SW`) | Lid flip / 360° convertible tablet-mode transition |

#### Hotkey Behavior on ROG Laptops (e.g. ROG Flow X13 + KDE Plasma)

- **`Fn+F2` / `Fn+F3`** (`0xc5` / `0xc4`): Handled in-kernel when `handle_keys=1` to step keyboard LED brightness (`0..3`), while also emitting `KEY_KBDILLUMDOWN` / `KEY_KBDILLUMUP`.
- **`Fn+F4`** (`0xb3`): Emits `KEY_PROG4` (`XF86Launch4`). There is no in-kernel RGB effect on single-color models such as the GV301QE; bindable as `Launch (4)` in KDE **System Settings → Keyboard → Shortcuts**.
- **`Fn+F5`** (`0xae`): Handled in-kernel when `handle_keys=1` to cycle `dev.acpi_asus_wmi.0.throttle_thermal_policy` (`0` Balanced → `1` Overboost/Turbo → `2` Silent → `0`) and also emits `KEY_FN_F5`. Pair with a `devd(8)` hook or desktop shortcut if you want an OSD notification.
- **`Fn+F6`** (Screenshot / Snipping): Sent by ASUS N-KEY firmware as standard `Meta+Shift+S` on `hkbd0` (not a `0xff31` vendor HID report). In KDE Plasma, Spectacle defaults to `Print` / `Meta+Shift+Print`; bind `Meta+Shift+S` to **Spectacle → Capture Rectangular Region** in KDE Shortcuts to enable it.
- **`Fn+F7` / `Fn+F8`** (`0x10` / `0x20`): Emit `KEY_BRIGHTNESSDOWN` / `KEY_BRIGHTNESSUP`, handled natively by KDE PowerDevil and Wayland compositors via `/dev/backlight/backlight0` (e.g. `amdgpu_bl0`).
- **ROG button** (`0x38`): Emits `KEY_PROG3` (`XF86Launch3`); bindable as `Launch (3)` in KDE **System Settings → Keyboard → Shortcuts** (e.g. to open a profile switcher, terminal, or system monitor).
- **Dedicated Volume & Mic Mute buttons**: Volume Down / Up arrive via standard `hcons0` Consumer Control, and Mic Mute (`0x7c`) emits `KEY_MICMUTE` — both work out of the box in KDE.

Inspect live events from user space:

```sh
sudo libinput debug-events
```

Example compositor integration (e.g. Hyprland when `dev.acpi_asus_wmi.0.handle_keys=0`):

```ini
bindel = , XF86KbdBrightnessUp,   exec, backlight -f /dev/backlight/asus_kbd1 incr 33
bindel = , XF86KbdBrightnessDown, exec, backlight -f /dev/backlight/asus_kbd1 decr 33
bind   = , XF86Launch3,           exec, notify-send "ROG Key" "Profile: $(sysctl -n dev.acpi_asus_wmi.0.throttle_thermal_policy)"
```

### 4. Reacting to Firmware Events via `devd(8)`

`acpi_asus_wmi` emits ACPI user notifications under `system "ACPI"`, `subsystem "ASUS"` with `notify` set to the hex event code. Create `/usr/local/etc/devd/asus-wmi.conf`:

```text
# Cycle custom desktop alert when Fn+F5 (0xae) switches thermal policy
notify 10 {
	match "system"		"ACPI";
	match "subsystem"	"ASUS";
	match "notify"		"0xae";
	action "logger -t asus-wmi 'Thermal profile changed to '$(sysctl -n dev.acpi_asus_wmi.0.throttle_thermal_policy)";
};

# Disable touchpad automatically when folded into tablet/tent/stand mode (0xbd / 0xfa)
notify 10 {
	match "system"		"ACPI";
	match "subsystem"	"ASUS";
	match "notify"		"(0xbd|0xfa)";
	action "mode=$(sysctl -n dev.acpi_asus_wmi.0.tablet_mode); sysctl dev.acpi_asus_wmi.0.touchpad=$((mode == 0 ? 1 : 0))";
};
```

Thermal policy changes additionally arrive as a dedicated event carrying the new policy (emitted after every successful write, including a write of the current value; events from concurrent changers may be delivered in a different order than the hardware applied them, so treat the latest `notify=` as a hint and re-read the sysctl if exact state matters) (see [`devd/asus_wmi.conf`](devd/asus_wmi.conf)):

```text
notify 100 {
	match "system"		"ACPI";
	match "subsystem"	"ASUS-WMI";
	match "type"		"THERMAL_POLICY";
	action "logger -t asus-wmi 'thermal policy $notify'";
};
```

Reload `devd(8)`:

```sh
sudo service devd restart
```

## Documentation & Tests

- DSDT findings: [`docs/dsdt-gv301qe.md`](docs/dsdt-gv301qe.md)
- Automated verification script: [`tests/test_module.sh`](tests/test_module.sh)
- Running it on the KASAN/KMSAN kernels (including how to bypass the base-kernel KMSAN ZFS panic): [`docs/sanitizer-testing.md`](docs/sanitizer-testing.md), unattended harness [`tests/san_boot_test.rc`](tests/san_boot_test.rc)

### Verified Kernels (ASUS ROG Flow X13 GV301QE, FreeBSD 15.1-RELEASE-p7)

| Kernel | `acpi_asus_wmi.ko` | Result | Notes |
|---|---|---|---|
| `GENERIC` | Installed `/boot/modules/acpi_asus_wmi.ko` | **59/59 PASS** (count is hardware dependent) | Branch build; includes thermal-policy, devd event, resume and reload-leak tests |
| `GENERIC-KASAN` | Instrumented (`__asan_`) | **59/59 PASS** | `debug.kasan.panic_on_violation=1`, `WITNESS` + `INVARIANTS` clean |
| `GENERIC-KMSAN` | Instrumented (`__msan_`) | **59/59 PASS** | No MSan report attributable to the module, `WITNESS` + `INVARIANTS` clean. Run with `debug.kmsan.panic_on_violation=0` because the base kernel's ZFS/GEOM path (`zio_data_alloc` -> `g_disk_start`) and `net80211`/`iwlwifi` trigger MSan reports of their own (booted with `if_iwlwifi` blocklisted) |

## CI

- **CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml))**:
  - `lint-and-unit-tests`: runs `shellcheck` on `tests/test_module.sh` and compiles/runs [`tests/unit_tests.c`](tests/unit_tests.c) under AddressSanitizer + UndefinedBehaviorSanitizer.
  - `freebsd-build`: spins up a FreeBSD 15.1 QEMU VM (`vmactions/freebsd-vm`), builds with `-Werror` (`releng/15.1` with `EVDEV_SUPPORT=1` and `WITHOUT_EVDEV=1`, `releng/15.2` with `SYSDIR` and `EVDEV_SUPPORT=1`/`WITHOUT_EVDEV=1`, and `stable/15` kernel headers) and runs a 3× `kldload`/`kldunload` smoke test.

## Releasing & Publishing FreeBSD Ports

- **Port origin(s) in `VaultBSD/ports`:** `sysutils/acpi-asus-wmi-kmod`
- **Published target coverage (`poudriere/pkglist`):** `releng-15.1`, `releng-15.2`, `stable-15` (`!current-16` in `poudriere/pkglist`)

This repository contains only source code and release tags (`vX.Y.Z`). Port definitions (`Makefile`, `distinfo`, `pkg-plist`) live in [`VaultBSD/ports`](https://github.com/VaultBSD/ports), and [`VaultBSD/ports-publisher`](https://github.com/VaultBSD/ports-publisher) builds the overlay packages with `poudriere` on the FreeBSD builder (`[self-hosted, freebsd, poudriere]`), signs the `pkg` catalogue with **ML-DSA-87**, and publishes atomically to Cloudflare R2 (`https://ports.vaultbsd.org/`).

### One-Time Builder Prerequisites

1. `VaultBSD/ports-publisher` (`main` branch) must have secrets `PKG_SIGNING_KEY`, `R2_ACCESS_KEY_ID`, `R2_SECRET_ACCESS_KEY`, `PORTS_REPO_TOKEN` (`Contents: Read-only` on `VaultBSD/ports`) and repository variables `CLOUDFLARE_ACCOUNT_ID` and `R2_BUCKET`.
2. Bootstrap the `poudriere` jails and base ports trees once on the FreeBSD builder (idempotent; first run builds world from `src.git` per target):

   ```sh
   gh workflow run setup-builder.yml -R VaultBSD/ports-publisher --ref main -f ports_ref=main
   ```

### End-to-End Release Flow (Source Update -> Published Package)

1. **Merge source changes and push a release tag in this repository**

   ```sh
   git tag v0.1.1
   git push origin v0.1.1
   ```

2. **Bump the port and regenerate `distinfo` in `VaultBSD/ports`**

   Trigger the manual `bump.yml` workflow (runs on the FreeBSD builder because `make makesum` needs `/usr/ports`, then opens a PR in `VaultBSD/ports`):

   ```sh
   gh workflow run bump.yml -R VaultBSD/ports \
     -f origin=sysutils/acpi-asus-wmi-kmod \
     -f tag=v0.1.1
   ```

   Or run locally on a FreeBSD host inside a checkout of `VaultBSD/ports`:

   ```sh
   sh scripts/bump-port.sh sysutils/acpi-asus-wmi-kmod v0.1.1
   ```

3. **Review and merge the PR in `VaultBSD/ports`**

   Confirm `Check ports tree` (`check.yml`) passes on the PR, review the `Makefile`/`distinfo`/`pkg-plist` diff, and merge into `main`.

4. **Build, sign, and publish with `VaultBSD/ports-publisher` (`publish.yml`)**

   Always run `publish.yml` against `VaultBSD/ports-publisher` `main` (all builds run on `[self-hosted, freebsd, poudriere]`):

   - **Dry run (build and ML-DSA-87 sign without uploading to R2):**

     ```sh
     gh workflow run publish.yml -R VaultBSD/ports-publisher --ref main \
       -f target=releng-15.1 \
       -f ports_ref=main \
       -f publish=false
     ```

   - **Real publish to `https://ports.vaultbsd.org/` (all enabled targets, or replace `all` with `releng-15.1`):**

     ```sh
     gh workflow run publish.yml -R VaultBSD/ports-publisher --ref main \
       -f target=all \
       -f ports_ref=main \
       -f publish=true \
       -f refresh_jails=false \
       -f allow_partial=false
     ```

   - **Monitor the workflow run from the CLI:**

     ```sh
     gh run list -R VaultBSD/ports-publisher -w publish.yml -L 5
     gh run watch -R VaultBSD/ports-publisher
     ```

   **`publish.yml` inputs:**

   | Input | Default | Purpose |
   | --- | --- | --- |
   | `target` | `all` | Target to build (`all`, `releng-15.1`, `releng-15.2`, `stable-15`, `current-16`) |
   | `ports_ref` | `main` | Branch, tag, or commit SHA in `VaultBSD/ports` to check out |
   | `publish` | `true` | Upload to R2 (`false` performs a build-and-sign dry run only) |
   | `refresh_jails` | `false` | Update base ports trees and rebuild poudriere jails from `src.git` before building (slow) |
   | `allow_partial` | `false` | Continue publishing even if some listed origins fail or are missing (prunes them from R2) |

   Per target, `scripts/build-target.sh` mounts `VaultBSD/ports` as `-O vaultbsd-overlay`, runs `poudriere bulk`, keeps only VaultBSD `.pkg` files, and signs with `pkg repo ... mldsa:<PKG_SIGNING_KEY>`. When `publish=true`, `scripts/publish-r2.sh` validates the `$PKGSIGN:mldsa$` signature headers, syncs `All/*.pkg` first, uploads the signed catalogue with `meta.conf` last, and prunes stale `.pkg` files.

5. **Verify on a FreeBSD host**

   ```sh
   pkg update && pkg upgrade
   ```

### Adding & Publishing a New Port

1. Tag the new source repository release (e.g. `v0.1.0`).
2. Add `<category>/<port>/` (`Makefile` using `USE_GITHUB=yes`, `GH_ACCOUNT=VaultBSD`, `GH_TAGNAME=v${DISTVERSION}`, `pkg-descr`, `pkg-plist`, and `distinfo` generated on FreeBSD with `sh scripts/bump-port.sh --resum <category>/<port>`).
3. Register `<category>/<port>` (optionally `@flavor` and `!target,...` exclusions) in `poudriere/pkglist` inside `VaultBSD/ports`.
4. Run `sh scripts/check-tree.sh` and push your branch as a PR in `VaultBSD/ports`.
5. Run a **dry-run build** pointing at your PR branch (`ports_ref=<pr-branch>`) before merging:

   ```sh
   gh workflow run publish.yml -R VaultBSD/ports-publisher --ref main \
     -f target=releng-15.1 \
     -f ports_ref=<pr-branch> \
     -f publish=false
   ```

6. Once the dry run passes, merge the PR into `VaultBSD/ports` `main` and publish to R2:

   ```sh
   gh workflow run publish.yml -R VaultBSD/ports-publisher --ref main \
     -f target=all \
     -f ports_ref=main \
     -f publish=true
   ```
