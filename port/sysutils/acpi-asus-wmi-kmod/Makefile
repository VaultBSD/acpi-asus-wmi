PORTNAME=	acpi-asus-wmi-kmod
DISTVERSIONPREFIX=	v
DISTVERSION=	0.1.0
CATEGORIES=	sysutils

MAINTAINER=	skynet.vasyl@gmail.com
COMMENT=	Modernized ASUS WMI and N-KEY HID keyboard backlight kernel module
WWW=		https://github.com/skynet-core/acpi-asus-wmi

LICENSE=	BSD2CLAUSE

ONLY_FOR_ARCHS=	amd64 i386
ONLY_FOR_ARCHS_REASON=	ASUS ACPI-WMI BIOS interface is x86-specific

USES=		kmod

USE_GITHUB=	yes
GH_ACCOUNT=	skynet-core
GH_PROJECT=	acpi-asus-wmi

PLIST_FILES=	${KMODDIR}/acpi_asus_wmi.ko
SUB_FILES=	pkg-message
SUB_LIST+=	KMODDIR=${KMODDIR}

.include <bsd.port.mk>
