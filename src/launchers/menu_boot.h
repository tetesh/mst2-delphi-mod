#ifndef MST2_MENU_BOOT_H
#define MST2_MENU_BOOT_H

/* Finish or recover a previously approved local settings transaction before
 * the launcher reads any geometry-dependent asset. */
int mst2_menu_boot(const char *profile, const char *launcher, char **argv);

#endif
