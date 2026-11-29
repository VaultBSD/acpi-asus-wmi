SRCTOP?=	/usr/src
.PATH:		${.CURDIR}

KMOD=		acpi_asus_wmi
SRCS=		acpi_asus_wmi.c acpi_asus_kbd_hid.c
SRCS+=		opt_acpi.h opt_evdev.h opt_hid.h opt_kbd.h
SRCS+=		acpi_if.h acpi_wmi_if.h backlight_if.h hid_if.h
SRCS+=		bus_if.h device_if.h

CFLAGS+=	-I${.CURDIR} -I${SRCTOP}/sys/dev/acpi_support

.if !defined(KERNBUILDDIR)
opt_evdev.h:
.if defined(WITHOUT_EVDEV)
	:> ${.TARGET}
.else
	echo "#define EVDEV_SUPPORT 1" > ${.TARGET}
.endif
.endif

.include <bsd.kmod.mk>
