#ifndef AA_PERMANENT_LAUNCH_H
#define AA_PERMANENT_LAUNCH_H
typedef int (*aa_launch_pin)(const char *path,unsigned bytes,const char *sha);
/* Check before opening any optional asset. Every existing marker type and
 * every lookup error except ENOENT mean disabled. */
int aa_permanent_is_disabled(void);
/* Called before exec; own runtime is optional. Failure means launch parent.
 * pin is the same bounded SHA-256 verifier already used by the AA launcher. */
int aa_prepare_permanent(char boot[17],aa_launch_pin pin,char **environment);
#endif
