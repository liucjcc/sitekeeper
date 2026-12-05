/* Hand-written config.h for building libmodbus 3.1.10 without autotools.
 * Only define macros that are TRUE on the current platform: libmodbus uses
 * both "#ifdef" and "#if" on some of these names. */
#pragma once

#define PACKAGE "libmodbus"
#define PACKAGE_VERSION "3.1.10"

#ifndef _WIN32
# define HAVE_BYTESWAP_H 1
# define HAVE_ACCEPT4 1
# define HAVE_DECL_TIOCM_RTS 1
# define HAVE_DECL_TIOCSRS485 1
#endif
