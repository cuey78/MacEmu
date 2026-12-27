/*
 *  alerts_unix.cpp - Error/warning alert fallbacks for the SDL2 (no-GTK) build
 *
 *  In the autotools build these live in Unix/main_unix.cpp behind GTK
 *  conditionals. This port disables GTK (ENABLE_GTK 0) and compiles
 *  main.cpp instead, so provide simple printf-based implementations.
 */

#include <stdio.h>
#include "sysdeps.h"
#include "main.h"
#include "user_strings.h"

void ErrorAlert(const char *text)
{
	printf(GetString(STR_SHELL_ERROR_PREFIX), text);
}

void WarningAlert(const char *text)
{
	printf(GetString(STR_SHELL_WARNING_PREFIX), text);
}