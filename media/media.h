/* devos-media's parts: the daemon (mpris.c) and the popup (popup.c), and the
 * requests between them and the command line. */

/* What the daemon takes: lines "action<TAB>key" appended to the root's
 * _DEVOS_MEDIA_REQUEST, which it reads and deletes (mpris.c lists the
 * actions); key is a player's, or empty for the one Omarchy's rules pick. */
#define REQUEST_ATOM "_DEVOS_MEDIA_REQUEST"
#define STATE_ATOM   "_DEVOS_MEDIA"
#define OWNER_PREFIX "_DEVOS_MEDIA"   /* the daemon holds _DEVOS_MEDIA_S<screen> */

int daemonmain(void);
int popupmain(int demo, int x);

