#define _GNU_SOURCE
/* The living wallpaper: a picture whose pattern lights up, drawn by the GPU.
 *
 * A wallpaper lives when ~/.config/scionux/live/<its name without the
 * extension>/ holds its layers, each in the wallpaper's shape:
 *   light.png   red: lines, green: petals, blue: flowers (how much each pixel
 *               lights when its turn comes)
 *   place.png   red: the place along its stream of light (0: in none), green:
 *               its flower's own number, blue: how near it is
 *   colour.png  the light's colour (any size), at 1/1.3
 *   keep.png    red: where nothing moves or rains, green: the number of the
 *               other flower its petal belongs to
 * Streams of light run through the petals, now and then a flower wakes, a slow
 * wave comes through the lines from afar, and the rain falls in depth: behind
 * what is nearer than it.
 *
 * Only what is in view is drawn and handed to the compositor. */
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <cairo.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "scionux.h"
#include "live.h"

enum { Picture, Light, Place, Colour, Keep, Glyphs, Cells, NTEX };
static const char *const names[NTEX] = { "picture", "light", "place", "colour", "keep", "glyphs", "cells" };

static EGLDisplay display = EGL_NO_DISPLAY;
static EGLContext context = EGL_NO_CONTEXT;
static EGLSurface surface = EGL_NO_SURFACE;
static EGLConfig config;
static PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swapdamage;
static GLuint program, tex[NTEX], quads, target, targettex;
static int piw, pih, across, cellsw, cellsh, offscreen, fresh;

static const char vertex[] =
	"#version 300 es\n"
	"in vec2 at; out vec2 px; uniform vec2 screen;\n"
	"void main() { px = at; gl_Position = vec4(at.x / screen.x * 2. - 1., 1. - at.y / screen.y * 2., 0., 1.); }\n";

static const char fragment[] =
	"#version 300 es\n"
	"precision highp float; precision highp int;\n"
	"in vec2 px; out vec4 result;\n"
	"uniform sampler2D picture, light, place, colour, keep, glyphs, cells;\n"
	"uniform vec2 middle, size; uniform float k, t, bar; uniform ivec2 cell; uniform int across;\n"
	"uniform vec3 hue0, hue1;\n"
	"void main() {\n"
	"	vec2 uv = (px - middle) / k / size + .5;\n"
	"	vec3 lin = pow(texture(picture, uv).bgr, vec3(2.2));\n"
	"	vec3 L = texture(light, uv).bgr, soft = textureLod(light, uv, 3.5).bgr;\n"
	"	vec3 P = texture(place, uv).bgr, C = texture(colour, uv).bgr * 1.3;\n"
	"	vec3 K = texture(keep, uv).bgr;\n"
	"	float still = 1. - K.r;\n"
	/* the streams of light */
	"	float run = fract(P.r + t / 13.), on = step(.002, P.r);\n"
	"	float stream = on * pow(run, 3.6) * (1. - smoothstep(.985, 1., run)), head = on * clamp((run - .93) * 18., 0., 1.);\n"
	/* a flower wakes in a second and falls asleep in four */
	"	vec2 u = fract(vec2(P.g, K.g) + t / 120.);\n"
	"	vec2 up = smoothstep(vec2(0.), vec2(.009), u) * (1. - smoothstep(vec2(.009), vec2(.042), u));\n"
	"	float awake = max(up.x, up.y);\n"
	/* the wave, from afar */
	"	float wave = pow(.5 + .5 * cos(6.2832 * (P.b * 1.5 - t / 12.)), 10.);\n"
	"	vec3 white = vec3(.16, .13, .20);\n"
	"	vec3 add = C * (L.g * (stream * .75 + head * .9) + L.r * wave * .8 + soft.g * stream * .22)\n"
	"		+ (C + white * .5) * (L.g * head * .5 + L.b * awake * 1.15 + soft.b * awake * .25);\n"
	"	float dim = px.y < bar ? .45 : 1.;\n"
	"	lin = 1. - (1. - lin) * exp(-2.3 * add * still * dim);\n"
	/* the rain */
	"	ivec2 c = ivec2(px) / cell, in_ = ivec2(px) - c * cell;\n"
	"	vec4 r = texelFetch(cells, c, 0);\n"
	"	if (r.g > 0.) {\n"
	"		int g = int(r.r * 255. + .5);\n"
	"		vec4 a = texelFetch(glyphs, ivec2(g % across, g / across) * cell + in_, 0);\n"
	"		bool first = r.g > .999 && px.y >= bar;\n"
	"		float seen = still * mix(.10, 1., smoothstep(-.03, .05, r.a - P.b)) * (px.y < bar ? .22 : 1.);\n"
	"		vec3 h = r.b > .5 ? hue1 : hue0;\n"
	"		h = first ? mix(h, vec3(1.), .8) : h;\n"
	"		lin *= 1. - a.g * .75 * r.g * seen;\n"
	"		lin = mix(lin, h, a.r * (first ? 1. : r.g) * seen);\n"
	"	}\n"
	"	result = vec4(pow(lin, vec3(1. / 2.2)), 1.);\n"
	"}\n";

int
livefolder(const char *wallpaper, char *dir, size_t len)
{
	const char *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME"), *name = strrchr(wallpaper, '/'), *dot;
	char base[PATH_MAX], file[PATH_MAX];
	int n;

	name = name ? name + 1 : wallpaper;
	dot = strrchr(name, '.');
	n = dot && dot > name ? (int)(dot - name) : (int)strlen(name);
	if (cfg && *cfg)
		snprintf(base, sizeof base, "%.1500s", cfg);
	else
		snprintf(base, sizeof base, "%.1500s/.config", home ? home : "");
	if (!n || n > 255 || snprintf(dir, len, "%.1600s/scionux/live/%.*s", base, n, name) >= (int)len)
		return 0;
	snprintf(file, sizeof file, "%.2000s/light.png", dir);
	return !access(file, R_OK);
}

static GLuint
shader(GLenum kind, const char *text)
{
	GLuint s = glCreateShader(kind);
	GLint ok;
	char log[1024];

	glShaderSource(s, 1, &text, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		glGetShaderInfoLog(s, sizeof log, NULL, log);
		fprintf(stderr, "sxn-rain: %s\n", log);
	}
	return s;
}

static int
setup(void)
{
	GLint ok;

	program = glCreateProgram();
	glAttachShader(program, shader(GL_VERTEX_SHADER, vertex));
	glAttachShader(program, shader(GL_FRAGMENT_SHADER, fragment));
	glBindAttribLocation(program, 0, "at");
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok)
		return 0;
	glUseProgram(program);
	glGenTextures(NTEX, tex);
	for (int i = 0; i < NTEX; i++)
		glUniform1i(glGetUniformLocation(program, names[i]), i);
	glGenBuffers(1, &quads);
	glBindBuffer(GL_ARRAY_BUFFER, quads);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	return 1;
}

unsigned long
liveopen(void *dpy)
{
	const EGLint want[] = { EGL_SURFACE_TYPE, dpy ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLConfig all[64];
	EGLint n = 0, visual = 0, alpha;
	const char *has;

	offscreen = !dpy;
	display = dpy ? eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, dpy, NULL)
		: eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
	if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API)
	    || !eglChooseConfig(display, want, all, 64, &n) || !n)
		return 0;
	config = all[0];
	for (int i = 0; i < n; i++)   /* an opaque one */
		if (eglGetConfigAttrib(display, all[i], EGL_ALPHA_SIZE, &alpha) && !alpha) {
			config = all[i];
			break;
		}
	eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visual);
	context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
	if (context == EGL_NO_CONTEXT)
		return 0;
	has = eglQueryString(display, EGL_EXTENSIONS);
	if (has && strstr(has, "EGL_KHR_swap_buffers_with_damage"))
		swapdamage = (PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC)eglGetProcAddress("eglSwapBuffersWithDamageKHR");
	return dpy ? (unsigned long)visual : 1;
}

int
livewindow(unsigned long win, int w, int h)
{
	if (offscreen) {
		if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context) || !setup())
			return 0;
		glGenFramebuffers(1, &target);
		glBindFramebuffer(GL_FRAMEBUFFER, target);
		glGenTextures(1, &targettex);
		glBindTexture(GL_TEXTURE_2D, targettex);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, targettex, 0);
		return 1;
	}
	surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType)win, NULL);
	if (surface == EGL_NO_SURFACE || !eglMakeCurrent(display, surface, surface, context))
		return 0;
	eglSwapInterval(display, 0);   /* the beat is our own */
	return setup();
}

/* A picture as a texture; its bytes are blue, green, red. */
static int
load(int i, const char *path, int smooth, int *w, int *h)
{
	cairo_surface_t *s = dv_image(path, INT_MAX, INT_MAX);
	int pw, ph;

	if (!s)
		return 0;
	pw = cairo_image_surface_get_width(s), ph = cairo_image_surface_get_height(s);
	if (cairo_image_surface_get_stride(s) != pw * 4 || (cairo_image_surface_get_format(s) != CAIRO_FORMAT_RGB24
	    && cairo_image_surface_get_format(s) != CAIRO_FORMAT_ARGB32)) {
		cairo_surface_destroy(s);
		return 0;
	}
	cairo_surface_flush(s);
	glActiveTexture(GL_TEXTURE0 + i);
	glBindTexture(GL_TEXTURE_2D, tex[i]);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pw, ph, 0, GL_RGBA, GL_UNSIGNED_BYTE, cairo_image_surface_get_data(s));
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth > 1 ? GL_LINEAR_MIPMAP_LINEAR
		: smooth ? GL_LINEAR : GL_NEAREST);
	if (smooth > 1)
		glGenerateMipmap(GL_TEXTURE_2D);
	if (w)
		*w = pw, *h = ph;
	cairo_surface_destroy(s);
	return 1;
}

int
liveload(const char *wallpaper, const char *dir)
{
	/* mipmaps for the light's glow, and for screens smaller than the picture */
	static const int smooth[] = { 2, 2, 0, 1, 0 };
	char path[PATH_MAX];

	if (!load(Picture, wallpaper, smooth[Picture], &piw, &pih))
		return 0;
	for (int i = Light; i <= Keep; i++) {
		snprintf(path, sizeof path, "%.3000s/%s.png", dir, names[i]);
		if (!load(i, path, smooth[i], NULL, NULL))
			return 0;
	}
	fresh = 0;
	return 1;
}

static void
plain(int i)
{
	glActiveTexture(GL_TEXTURE0 + i);
	glBindTexture(GL_TEXTURE_2D, tex[i]);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

/* The rain's glyphs (red: the glyph, green: its dark edge), across in a row,
 * and its two colours. */
void
liveglyphs(const unsigned char *pixels, int w, int h, int n, double hues[2][3])
{
	static const char *const at[] = { "hue0", "hue1" };

	plain(Glyphs);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	across = n;
	for (int i = 0; i < 2; i++)
		glUniform3f(glGetUniformLocation(program, at[i]), dv_tolinear(hues[i][0]), dv_tolinear(hues[i][1]),
			dv_tolinear(hues[i][2]));
}

#define AT(name) glGetUniformLocation(program, name)

void
livedraw(const Scene *s, double t)
{
	static float *points;
	static EGLint *rects;
	static int room;
	Area all = { 0, 0, s->w, s->h };
	const Area *seen = s->seen;
	int n = s->nseen, m = 0;

	/* every buffer the window has is drawn whole once: what a window
	 * uncovers is then at worst a moment old */
	if (fresh < 4)
		seen = &all, n = 1, fresh++;
	if (n * 12 > room) {
		room = n * 12;
		points = realloc(points, room * sizeof *points);
		rects = realloc(rects, room * sizeof *rects);
		if (!points || !rects)
			exit(1);
	}
	for (int i = 0; i < n; i++) {
		float x0 = seen[i].x, y0 = seen[i].y, x1 = x0 + seen[i].w, y1 = y0 + seen[i].h;
		const float q[12] = { x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1 };

		memcpy(points + m, q, sizeof q);
		m += 12;
		rects[i * 4] = seen[i].x, rects[i * 4 + 1] = s->h - seen[i].y - seen[i].h;
		rects[i * 4 + 2] = seen[i].w, rects[i * 4 + 3] = seen[i].h;
	}
	glBufferData(GL_ARRAY_BUFFER, m * sizeof *points, points, GL_STREAM_DRAW);
	plain(Cells);
	if (cellsw != s->cols || cellsh != s->rows)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cellsw = s->cols, cellsh = s->rows, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, s->cells);
	else
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s->cols, s->rows, GL_RGBA, GL_UNSIGNED_BYTE, s->cells);
	glViewport(0, 0, s->w, s->h);
	glUniform2f(AT("screen"), s->w, s->h);
	glUniform2f(AT("size"), piw, pih);
	glUniform2i(AT("cell"), s->cw, s->ch);
	glUniform1i(AT("across"), across);
	glUniform1f(AT("t"), fmod(t, 13 * 120));   /* every loop whole there */
	glUniform1f(AT("bar"), s->barh);
	glEnable(GL_SCISSOR_TEST);
	for (int i = 0; i < s->nmonitors; i++) {
		const Area *a = &s->monitors[i];

		glScissor(a->x, s->h - a->y - a->h, a->w, a->h);
		glUniform2f(AT("middle"), a->x + a->w / 2.0, a->y + a->h / 2.0);
		glUniform1f(AT("k"), fmax((double)a->w / piw, (double)a->h / pih));   /* filling it */
		glDrawArrays(GL_TRIANGLES, 0, m / 2);
	}
	if (offscreen)
		glFinish();
	else if (swapdamage && n <= 256)
		swapdamage(display, surface, rects, n);
	else
		eglSwapBuffers(display, surface);
}

void
liveread(unsigned char *rgba, int w, int h)
{
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

/* Gives back the pictures' memory; liveopen starts again. */
void
liveclose(void)
{
	if (display == EGL_NO_DISPLAY)
		return;
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (surface != EGL_NO_SURFACE)
		eglDestroySurface(display, surface);
	if (context != EGL_NO_CONTEXT)
		eglDestroyContext(display, context);
	eglTerminate(display);
	display = EGL_NO_DISPLAY, context = EGL_NO_CONTEXT, surface = EGL_NO_SURFACE;
	cellsw = cellsh = 0;
}
