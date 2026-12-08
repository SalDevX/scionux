/* The panel's NetworkManager backend: not written yet (phase 2, step 3).
 * Until it is, only --demo runs. */
#include <stddef.h>

#include "net.h"

static int nstart(void) { return 0; }
static void nopen(void) { }
static void nconnect(const char *s, const char *i, const char *p) { }
static void nstr(const char *s) { }
static void nint(int on) { }

const Backend nm = { nstart, nopen, nconnect, nstr, nstr, nint, nstr, nstr };
