/* A long page from pictures of a window on it as it scrolls (stitch.c). */
#include <stdint.h>

typedef struct {
	int w, h;            /* each picture's size */
	uint32_t *page;      /* what has been put together, w wide, 0x00RRGGBB */
	long rows, room;
	long blind;          /* of them, the last ones added with nothing to go by */
	uint32_t *last;      /* the picture it ends with */
	int full;            /* no more room (MAXROWS) */
} Stitch;

enum { StitchLost = -1 };

void stitchstart(Stitch *s, const uint32_t *px, int w, int h);
/* The next picture. expect is how far it should have moved, 0 when unknown.
 * Returns the rows it added, 0 when nothing moved down, StitchLost when it
 * shares nothing with the last one kept (which stays the last). */
int stitchadd(Stitch *s, const uint32_t *px, int expect);
void stitchtrim(Stitch *s);   /* takes the blind rows off */
void stitchend(Stitch *s);

int writepng(const char *path, const uint32_t *px, int w, long h);   /* 1 when written */
uint32_t *readpng(const char *path, int *w, int *h);
