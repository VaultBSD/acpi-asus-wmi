# Sanitizer (KASAN / KMSAN) testing on real hardware

Notes for humans and agents who need to run `tests/test_module.sh` on the
instrumented `GENERIC-KASAN` / `GENERIC-KMSAN` kernels of the test laptop
(ASUS ROG Flow X13 GV301QE, FreeBSD 15.1-RELEASE, ZFS root). Everything here
was learned the hard way; read it before burning a reboot.

## TL;DR

| Kernel | Works over ssh | Panics on its own? | What to do |
|---|---|---|---|
| `GENERIC-KASAN` | yes (Wi-Fi works) | no | Run the suite by hand over ssh. |
| `GENERIC-KMSAN` | **no** (Wi-Fi is disabled on that boot) | **yes, unrelated to this module** | Run unattended with `tests/san_boot_test.rc`, with `debug.kmsan.panic_on_violation=0`. |

## The KMSAN panic (and why it is not this module)

With `debug.kmsan.panic_on_violation=1` (the default on that kernel) the KMSAN
kernel eventually panics with:

```
panic: MSAN: Uninitialized UMA memory in g_disk_start, offset 280/4096, addr 0xfffffe0135ead118, from zio_data_alloc+0xd8
KDB: enter: panic
```

* The stack is the ZFS write path: `zio_data_alloc()` (UMA buffer that was never
  initialised) handed to GEOM `g_disk_start()`. Neither `acpi_asus_wmi` nor
  `asus_kbd_hid` appears in it. It is a base-kernel ZFS/GEOM report; any disk
  write on the ZFS root can trip it, so it appears at arbitrary points of a
  run (mid-test, during the log `sync`, or at reboot).
* A second, older base-kernel report exists for `net80211`/`iwlwifi`; that is why
  `/etc/rc.conf` on the device does not load Wi-Fi on the KMSAN boot (and why
  there is no network there).
* On panic the kernel sits at `ddb>` (`debugger_on_panic=1`) and **nothing
  returns the machine to the default kernel until a human types `reset` or
  power-cycles it**. There is no hardware watchdog to rescue it (`amdsbwd`
  reports "watchdog hardware is disabled" by the firmware), and a userland
  failsafe `reboot` cannot run once the kernel is stopped.

### How to bypass it

Make KMSAN *report* instead of *panic*, and do not drop into the debugger.
Both are writable at runtime on the KMSAN kernel:

```sh
sysctl debug.kmsan.panic_on_violation=0   # print the report, keep running
sysctl debug.debugger_on_panic=0          # if something else panics: reboot, do not stop at ddb>
```

Do it as early in boot as possible (the rc script below runs `BEFORE: LOGIN`,
`REQUIRE: FILESYSTEMS`). Then **attribute reports to the module yourself**:
a report is ours only if its stack contains `acpi_asus_wmi` or `asus_kbd_hid`
frames. Reports from `zio_*`, `g_disk_*`, `net80211`, `iwlwifi` are the base
kernel. The test suite already greps the new dmesg lines for
`KASAN|KMSAN|WITNESS|panic|...`; the unattended harness additionally keeps the
whole trace in a log. Count real findings with e.g.:

```sh
grep -c 'MSAN:' /var/tmp/asus-san-GENERIC-KMSAN.log      # then read each stack
```

(`debug.kasan.panic_on_violation` is a read-only *loader tunable*; the sysctl
write fails harmlessly. KASAN does not have the ZFS problem, so leave it at 1
and treat any KASAN line as a real finding.)

## Building the instrumented module

Build in a **separate copy of the tree** against the sanitizer kernel objdir,
otherwise you clobber the normal build:

```sh
rm -rf ~/acpi-KMSAN && mkdir ~/acpi-KMSAN && cp -R ~/acpi-asus-wmi/. ~/acpi-KMSAN/
cd ~/acpi-KMSAN
rm -f *.o *.ko .depend* machine x86 i386 export_syms opt_*.h *_if.h
make KERNBUILDDIR=/usr/obj/usr/src/amd64.amd64/sys/GENERIC-KMSAN   # or ...-KASAN
nm acpi_asus_wmi.ko | grep -cE '__asan_|__msan_'                     # must be > 0
```

`make clean` in the normal tree removes the `machine`/`x86` symlinks that the
analyzer and later builds need; run a plain `make` again afterwards.

## Booting a sanitizer kernel one-shot

```sh
sudo nextboot -k kernel.KASAN     # or kernel.KMSAN
sudo shutdown -r now
```

`nextboot` is one-shot: any reboot or panic-reboot returns to `GENERIC`.

### KASAN (interactive)

```sh
cd ~/acpi-KASAN
sudo MODULE_PATH=./acpi_asus_wmi.ko sh tests/test_module.sh
```

Run it detached (`nohup ... &` writing to a log) if your ssh session might
drop.

### KMSAN (unattended, no network)

1. Copy `tests/san_boot_test.rc` to `/usr/local/etc/rc.d/asus_san_test` (mode 755).
2. Put the directory holding the instrumented module (the `acpi-KMSAN` copy) in the flag file and arm the one-shot boot:
   ```sh
   echo /home/<user>/acpi-KMSAN | sudo tee /var/tmp/asus-san-run
   sudo nextboot -k kernel.KMSAN && sudo shutdown -r now
   ```
3. The script disables the KMSAN panic, runs the suite with `sh -x`, appends every
   line (timestamped) to `/var/tmp/asus-san-<kern.ident>.log` and `sync`s after each
   line, then reboots into the default kernel. A 45 minute failsafe reboot is
   armed in userland.
4. After the device is back on `GENERIC`, read `/var/tmp/asus-san-GENERIC-KMSAN.log`
   (summary line `=== Summary: N passed, M failed ===` and `TEST_EXIT=`).
5. Remove the rc script and logs: `sudo rm /usr/local/etc/rc.d/asus_san_test /var/tmp/asus-san-*`.

The per-line `sync` is deliberate: a hard hang leaves the log truncated at the
exact test that was running.

If the device does not come back within ~10 minutes it is stuck at `ddb>` or
hung: ask the human to type `reset` / power-cycle, then continue from the log.

## Other pitfalls that cost time

* **devd lags** several seconds behind the kernel after bursts of newbus events
  (module reloads). The devd checks in `tests/test_module.sh` therefore poll the
  captured stream (`wait_for_line`) and wait a few seconds before connecting `nc`.
  Fixed `sleep 1` windows produce false failures.
* The device's login shell is **zsh**: `=` in unquoted ssh arguments is glob-expanded.
  Quote remote commands or `scp` a script.
* Under `sudo`, `$HOME` is `/root`. Use absolute paths in scripts run via `sudo`,
  otherwise `kldload` fails and the module is left unloaded.
* `/dev/devd.seqpacket.pipe` is not readable with `nc`; use `nc -U /var/run/devd.pipe`.
* Firmware `DSTS` for the thermal policy is presence-only; the active policy
  cannot be read back, so tests verify the software state, the DEVS result and
  the devd events, not hardware readback.
* The laptop has no S3 (`hw.acpi.supported_sleep_state: S4 S5`); exercise the
  resume path with `devctl suspend acpi_asus_wmi0; devctl resume acpi_asus_wmi0`.
  Do not trigger the companion `asus_s0ix` `mode=2` path without the owner's
  consent: it performs a real s2idle and may not wake.
