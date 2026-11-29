# DSDT Analysis: ASUS ROG Flow X13 (GV301QE, BIOS 418)

Dumped via `acpidump -s -o dsdt.dat && iasl -d dsdt.dat` on FreeBSD 15.1-RELEASE-p7.

## 1. Root Causes of Stock `acpi_asus_wmi.ko` Failure

1. **`WMNB` 5-DWORD Input Buffer Requirement (`AE_AML_BUFFER_LIMIT`)**:
   In `\_SB.ATKD.WMNB(Arg0, Arg1, Arg2)` (`DSDT` lines 6797-6803):
   ```asl
   CreateDWordField (Arg2, Zero, IIA0)
   CreateDWordField (Arg2, 0x04, IIA1)
   CreateDWordField (Arg2, 0x08, IIA2)
   CreateDWordField (Arg2, 0x0C, IIA3)
   CreateDWordField (Arg2, 0x10, IIA4)
   ```
   Stock FreeBSD `acpi_asus_wmi.c` passes `UINT32 params[3]` (12 bytes), causing ACPICA to abort every `WMNB` evaluation with `AE_AML_BUFFER_LIMIT` when creating `IIA3` and `IIA4`.

2. **Buffer Return Values (`ACPI_TYPE_BUFFER`)**:
   `DSTS(0x00110024, p)` and `DSTS(0x00110025, p)` return 16-byte buffers from `EC0.GDFC()` (`REBC(0x21, 0x10)`). Stock `acpi_asus_wmi.c` discards non-integer return objects.

3. **Detach Use-After-Free**:
   Stock `acpi_asus_wmi_detach()` calls `ACPI_WMI_REMOVE_EVENT_HANDLER(dev, sc->notify_guid)` instead of `sc->wmi_dev`, leaving the notify callback registered on `acpi_wmi1` after `acpi_asus_wmi0` detaches.

4. **Keyboard Backlight Routed Over USB HID (`0x0b05:0x19b6`)**:
   In `WMNB`:
   - `DSTS(0x00050021)` returns `0xFFFFFFFE` (`ASUS_WMI_UNSUPPORTED_METHOD`).
   - `DEVS(0x00050021)` calls `EC0.SLKB`, which only assigns a local variable (`Local0`).
   Instead, the N-KEY USB keyboard (`usbhid0`, VID `0x0b05`, PID `0x19b6`, TLC usage page `0xff31`, usage `0x0076`, Report ID `0x5A`) handles backlight control via 64-byte HID Feature reports:
   - Handshake: `0x5a, "ASUS Tech.Inc.\0"`
   - Unlock/OOBE disable: `0x5a, 0x05, 0x20, 0x31, 0x00, 0x1a`
   - Brightness (`0..3`): `0x5a, 0xba, 0xc5, 0xc4, level`

## 2. Verified `WMNB` Device IDs in GV301QE DSDT

Method IDs: `INIT` (`0x54494E49`), `SPEC` (`0x43455053`), `SFUN` (`0x4E554653`), `DSTS` (`0x53545344`, note `DCTS` `0x53544344` is unsupported), `DEVS` (`0x53564544`).

| DEVID | Feature | DSTS Return | DEVS Args |
|---|---|---|---|
| `0x00110013` | CPU fan RPM | `0x00010000 + RTAH(0)/100` | Legacy RW |
| `0x00110014` | GPU fan RPM | `0x00010000 + RTAH(1)/100` | Legacy RW |
| `0x00110024` | CPU fan curve | 16B `Buffer` (`GDFC(0x80 + arg1)`) | `arg1..arg4` -> `SUFC(..., 0x40)` |
| `0x00110025` | GPU fan curve | 16B `Buffer` (`GDFC(0x84 + arg1)`) | `arg1..arg4` -> `SUFC(..., 0x44)` |
| `0x00120075` | Throttle Thermal Policy | `0x00010003` (presence) | `0`=Balanced, `1`=Turbo/Overboost, `2`=Silent |
| `0x00120094` | EC CPU temperature | `0x00010000 \| ECPU` | RO |
| `0x00120097` | EC GPU temperature | `0x00010000 \| ETS0` | RO |
| `0x00120057` | Battery charge limit (RSOC) | `0x00090000 \| flags` | `40..100` -> `EC0.SRSC` |
| `0x00120061` | AC adapter status | `0x00010000`..`0x00010002` | RO |
| `0x001200A3` | CPU PPT PL1/SPL (W) | `0x00010000` (presence) | Watts -> `EC0.WEBC(0x29)` |
| `0x001200A0` | CPU PPT PL2/SPPT (W) | `0x00010000` (presence) | Watts -> `EC0.WEBC(0x28)` |
| `0x001200A1` | AMD EDC (A) | `0x00010000` (presence) | Amps -> `EC0.EDCV` |
| `0x001200A2` | AMD TDC (A) | `0x00010000` (presence) | Amps -> `EC0.TDCV` |
| `0x0012007A` | NVIDIA WhisperMode | `0x00010000` (presence) | `0` / `1` |
| `0x00060077` | Lid flip / Tablet mode | `0x00010000`..`0x00010003` | RO (`0`=laptop,`1`=tablet,`2`=tent,`3`=stand) |
| `0x00090017` | XG Mobile eGPU connected | `0x00010000` / `0x00010001` | RO |
| `0x00090019` | XG Mobile eGPU enable | `0x00010000` / `0x00010001` | `0` / `1` |
| `0x00090020` | dGPU disable (Eco mode) | `0x00010000` / `0x00010001` | `0` / `1` |
| `0x00130022` | Boot chime sound | `0x00010000` / `0x00010001` | `0` / `1` |
