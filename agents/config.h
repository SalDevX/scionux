/* devos-agents: Omarchy's agents panel (shell/plugins/agents). */

static const char *font      = "JetBrainsMono Nerd Font"; /* the bar's, as Omarchy's panels use */
static const int width       = 380;   /* Style.space(380), the card's whole width */
static const int maxheight   = 860;   /* Style.space(860) */
static const int barheight   = 26;    /* dwm's barheight: the panel drops from below it */
static const int bargap      = 4;     /* between the bar and the card */
static const int edge        = 8;     /* how close the card comes to the screen's sides */
static const int phrasems    = 2800;  /* how long each of the hero's phrases shows */
static const int tooltipms   = 400;   /* hover before a tooltip shows */
static const int tickms      = 30000; /* "resets in" is redrawn this often while open */

/* The coding agent each subscription opens (Panel.qml's harnesses), for the
 * collectors this session has. */
/* The providers that sign in with an API key saved in OpenCode, and open
 * there (Panel.qml's keyProviders). */
static const char *keyproviders[] = { "fireworks", "openrouter", "deepseek", "minimax", "synthetic", "zai" };

static const char *harnesses[][2] = {
	{ "claude", "claude" }, { "codex", "codex" }, { "opencode", "opencode" }, { "grok", "grok" },
};

/* Make something cool: Omarchy's starters (omarchy-agent-make), asked of the
 * default agent through devos-agent make <what>, whose prompt names the skill
 * that says how it's done here (agents/skills/devos-make-*). DevOS has no
 * shell plugins, so the plugin tile makes a bar plugin. */
static const struct { const char *glyph, *label, *make; } starters[] = {
	{ "\U000f03d8", "Theme",      "theme" },
	{ "\U000f0431", "Bar module", "bar" },
	{ "\U000f08c6", "App",        "app" },
	{ "\U000f02b4", "Game",       "game" },
};
