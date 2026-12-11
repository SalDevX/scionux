/* sxn-media's parts: the daemon (mpris.c) and the popup (popup.c), and the
 * requests between them and the command line. */

/* What the daemon takes: lines "action<TAB>key" appended to the root's
 * _SXN_MEDIA_REQUEST, which it reads and deletes (mpris.c lists the
 * actions); key is a player's, or empty for the active one. */
#define REQUEST_ATOM "_SXN_MEDIA_REQUEST"
#define STATE_ATOM   "_SXN_MEDIA"
#define OWNER_PREFIX "_SXN_MEDIA"   /* the daemon holds _SXN_MEDIA_S<screen> */

int daemonmain(void);
int popupmain(int demo, int x);

