#ifndef AA_PERMANENT_BOOT_IDENTITY_H
#define AA_PERMANENT_BOOT_IDENTITY_H

/* One receipt shared by the independent own Most/AndroidAuto launchers.
 * It is an epoch identifier, not a secret or replacement for TX admission. */
int aa_permanent_boot_identity(char hex[17]);

#endif
