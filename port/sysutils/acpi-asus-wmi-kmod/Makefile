PORTNAME=	acpi-asus-wmi-kmod
DISTVERSIONPREFIX=	v
DISTVERSION=	0.2.1
CATEGORIES=	sysutils

MAINTAINER=	skynet.vasyl@gmail.com
COMMENT=	Modernized ASUS WMI and N-KEY HID keyboard backlight kernel module
WWW=		https://github.com/skynet-core/acpi-asus-wmi

LICENSE=	BSD2CLAUSE

USES=		kmod
USE_GITHUB=	yes
GH_ACCOUNT=	skynet-core
GH_PROJECT=	acpi-asus-wmi

ONLY_FOR_ARCHS=	amd64 i386
ONLY_FOR_ARCHS_REASON=	ASUS ACPI-WMI BIOS interface is x86-specific

SUB_FILES=	pkg-message
SUB_LIST+=	KMODDIR=${KMODDIR}
PLIST_FILES=	${KMODDIR}/acpi_asus_wmi.ko

.include <bsd.port.mk>
