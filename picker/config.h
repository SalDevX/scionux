/* devos-picker: Omarchy's image picker (shell/plugins/image-picker), the
 * carousel its theme and background menus open. Sizes are ImagePicker.qml's. */

static const char *font      = "JetBrainsMono Nerd Font";

static const int expandedw   = 768;  /* the image picked, in the middle */
static const int expandedh   = 475;
static const int slicew      = 108;  /* the others, as slanted slices */
static const int sliceh      = 432;
static const int slicegap    = -30;  /* they overlap */
static const int skew        = 28;   /* how far a slice leans */
static const int maxradius   = 16;   /* slices drawn each side, at most */
static const int top         = 30;   /* above the carousel */

static const int labelgap    = 16;   /* the name under it (--labels) */
static const int labelsize   = 24;   /* Style.font.display, DemiBold */
static const int filtergap   = 8;    /* what's typed, under that (--filter) */
static const int filtersize  = 14;   /* Style.font.title */

static const double dimalpha        = 0.42; /* over the slices */
static const double unselectedalpha = 0.28; /* their border, in the foreground */
static const double outlinealpha    = 0.7;  /* behind the labels' letters */
static const double filteralpha     = 0.85;

/* Scrubbing: the pointer across the carousel walks through the images. */
static const int scrubedge   = 40;
static const int scrubmin    = 32;
static const int scrubmax    = 96;
static const int scrubslack  = 6;
static const int pointergate = 8;
