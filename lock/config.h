/* devos-lock: the lock screen */

/* The text. */
static const char *placeholder = "Enter Password";
static const char *checking    = "Checking…";
static const char *failedfmt   = "Authentication failed (%d)";

static const char *font = "JetBrainsMono Nerd Font";

/* The sizes, with the field's text at DV_HEADING, 16px. */
static const int fieldwidth  = 381;
static const int fieldheight = 67;
static const int outline     = 3;   /* the field's border */
static const int padding     = 18;  /* between the border and the text */
static const int radius      = 10;  /* picom's corner-radius */
static const int textsize    = 18;  /* heading * 1.125: the placeholder and messages */
static const int dotsize     = 21;  /* heading * 1.33: the password's dots */
static const int dotspacing  = 3;   /* heading * 0.19 */
static const int noticegap   = 18;  /* from the field down to a PAM message */
static const int noticesize  = 16;  /* heading */

/* The field's background is the theme's background at this opacity. */
static const double fieldalpha = 0.8;
/* The placeholder is the text colour at this opacity. */
static const double placeholderalpha = 0.66;

/* The wallpaper behind is blurred: it is shrunk by this much, softened, and
 * stretched back: a heavy blur, cheaply. */
static const int blurshrink = 16;
static const int blurpasses = 3;

/* A head shaking no after a wrong password: offsets in pixels and how long
 * each swing takes, 250 ms in all. */
static const int shakex[]  = { -14, 12, -8, 4, 0 };
static const int shakems[] = {  45, 65, 55, 45, 40 };

/* The PAM service that checks the password. system-auth is what i3lock's
 * and the other lockers' services include, and it is always there: a
 * service that's missing would leave no way to unlock. */
static const char *pamservice = "system-auth";
