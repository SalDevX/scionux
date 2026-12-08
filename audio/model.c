/* What both backends share: Omarchy's labels and glyph kinds (Model.js). */
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "audio.h"

static int
has(const char *blob, const char *word)
{
	size_t n = strlen(word);

	for (; *blob; blob++)
		if (!strncasecmp(blob, word, n))
			return 1;
	return 0;
}

static void
cutprefix(char *s, const char *prefix)
{
	size_t n = strlen(prefix);

	if (!strncasecmp(s, prefix, n))
		memmove(s, s + n, strlen(s + n) + 1);
}

static void
cutsuffix(char *s, const char *suffix)
{
	size_t n = strlen(suffix), l = strlen(s);

	if (l > n && !strcasecmp(s + l - n, suffix))
		s[l - n] = '\0';
}

/* "Built-in Audio Analog Stereo Output" → "Analog Stereo" */
void
friendlylabel(char *label)
{
	char *p;
	size_t l;

	while (isspace((unsigned char)*label))
		memmove(label, label + 1, strlen(label));
	l = strlen(label);
	while (l && isspace((unsigned char)label[l - 1]))
		label[--l] = '\0';
	cutprefix(label, "sof-soundwire ");
	cutprefix(label, "built-in audio ");
	cutprefix(label, "builtin audio ");
	cutsuffix(label, " Output");
	cutsuffix(label, " Input");
	while ((p = strstr(label, "Microphones")))
		memmove(p + 10, p + 11, strlen(p + 11) + 1);
}

int
devkind(int sink, const char *blob)
{
	if (sink) {
		if (has(blob, "headphone") || has(blob, "headset") || has(blob, "earbud") || has(blob, "earphone") ||
		    has(blob, "airpod"))
			return DEV_HEADPHONES;
		if (has(blob, "bluetooth"))
			return DEV_BLUETOOTH;
		if (has(blob, "hdmi") || has(blob, "display"))
			return DEV_DISPLAY;
		return DEV_SPEAKER;
	}
	if (has(blob, "headset"))
		return DEV_HEADPHONES;
	if (has(blob, "bluetooth"))
		return DEV_BLUETOOTH;
	if (has(blob, "webcam") || has(blob, "camera"))
		return DEV_CAMERA;
	return DEV_MIC;
}
