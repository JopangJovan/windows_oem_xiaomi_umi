// POSIX call the delegate uses that Windows lacks.
#pragma once
#include <stdlib.h>
static inline int setenv(const char* name, const char* value, int) { return _putenv_s(name, value); }
