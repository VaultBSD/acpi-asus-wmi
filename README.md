# acpi-asus-wmi (FreeBSD stable/15)

Modernized FreeBSD `acpi_asus_wmi` kernel module and port (`sysutils/acpi-asus-wmi-kmod`) providing working keyboard backlight LED control, fan monitoring and custom fan curves, thermal policies, battery charge threshold, PPT power limits, tablet-mode reporting, and GPU controls for modern ASUS ROG/TUF laptops on FreeBSD `stable/15`.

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

```sh
make
sudo kldload ./acpi_asus_wmi.ko
```

Or via the FreeBSD port in [`port/sysutils/acpi-asus-wmi-kmod`](port/sysutils/acpi-asus-wmi-kmod):

```sh
cd port/sysutils/acpi-asus-wmi-kmod
sudo make install clean
```

To ensure `/boot/modules/acpi_asus_wmi.ko` is loaded instead of `/boot/kernel/acpi_asus_wmi.ko`, add `/boot/modules/acpi_asus_wmi.ko` to `kld_list` in `/etc/rc.conf` (or set `acpi_asus_wmi_load="YES"` and `acpi_asus_wmi_name="/boot/modules/acpi_asus_wmi.ko"` in `/boot/loader.conf`).

## Documentation & Tests

- DSDT findings: [`docs/dsdt-gv301qe.md`](docs/dsdt-gv301qe.md)
- Automated verification script: [`tests/test_module.sh`](tests/test_module.sh)

### Verified Kernels (ASUS ROG Flow X13 GV301QE, FreeBSD 15.1-RELEASE-p7)

| Kernel | `acpi_asus_wmi.ko` | Result | Notes |
|---|---|---|---|
| `GENERIC` | Port `/boot/modules/acpi_asus_wmi.ko` | **43/43 PASS** | Auto-loaded via `kld_list`, SDDM -> Hyprland autologin verified |
| `GENERIC-KASAN` | Instrumented (`__asan_`) | **43/43 PASS** | `debug.kasan.panic_on_violation=1`, `WITNESS` + `INVARIANTS` clean |
| `GENERIC-KMSAN` | Instrumented (`__msan_`) | **43/43 PASS** | `debug.kmsan.panic_on_violation=1`, `WITNESS` + `INVARIANTS` clean (booted with `if_iwlwifi` blocklisted due to base `net80211`/`iwlwifi` MSan panic) |

## CI & Semantic Releases

- **CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml))**:
  - `lint-and-unit-tests`: runs `shellcheck` on `tests/test_module.sh` and compiles/runs [`tests/unit_tests.c`](tests/unit_tests.c) under AddressSanitizer + UndefinedBehaviorSanitizer.
  - `freebsd-build-and-port`: spins up a FreeBSD 15.1 QEMU VM (`vmactions/freebsd-vm`), builds with `-Werror` (`EVDEV_SUPPORT=1`, `WITHOUT_EVDEV=1`, and `stable/15` kernel headers), runs a 3× `kldload`/`kldunload` smoke test, runs `portlint -C`, and builds/verifies the `.pkg` with `stage check-plist stage-qa package`.
- **Semantic Release ([`.github/workflows/release.yml`](.github/workflows/release.yml))**:
  - Triggered on every push / merged PR to `main` using [Conventional Commits](https://www.conventionalcommits.org/):
    - `feat!:` or `BREAKING CHANGE:` -> **major** bump
    - `feat:` -> **minor** bump
    - `fix:` / `perf:` / `refactor:` / `revert:` -> **patch** bump
  - Tags `vX.Y.Z`, generates the authentic port `distinfo` and `.pkg` inside FreeBSD 15.1, updates `port/sysutils/acpi-asus-wmi-kmod/{Makefile,distinfo}` on `main`, and publishes the GitHub Release with `.pkg` and `SHA256SUMS` attachments.
