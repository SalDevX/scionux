/* The tray under Wayland: a StatusNotifierItem watcher and host on the
 * session bus (sni.c). XEmbed, the X tray, has no Wayland form; apps there
 * (and most on X too) offer StatusNotifierItems instead. */

/* Owns org.kde.StatusNotifierWatcher and shows the items registered with
 * it, their icons px square; changed runs when one comes, goes or changes.
 * Needs GLib's main loop. */
void sni_start(int px, void (*changed)(void));

/* The items to show (not Passive), and the i-th one's icon (NULL if none
 * was found). */
int sni_count(void);
cairo_surface_t *sni_icon(int i);

/* A button on the i-th item, as X numbers them (1 to 3, 4 to 7 the wheel),
 * at x, y on the screen: Activate, SecondaryActivate, the menu (the item's
 * dbusmenu, shown through `devos-ui menu`) or ContextMenu, Scroll. */
void sni_click(int i, int button, int x, int y);
