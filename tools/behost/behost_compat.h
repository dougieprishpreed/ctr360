/* Forced first include (-include) of the byte-order test host (tools/behost):
 * the console's game:\ paths become files under BEHOST_ROOT. */
#ifndef CTR_BEHOST_COMPAT_H
#define CTR_BEHOST_COMPAT_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>

static inline const char *Behost_Path(const char *path, char *out, size_t size)
{
	const char *root = getenv("BEHOST_ROOT");
	const char *rest = path;
	size_t n;
	if (root == NULL)
		root = ".";
	if (!strncmp(path, "game:", 5) || !strncmp(path, "cache:", 6) || !strncmp(path, "hdd1:", 5) || !strncmp(path, "usb0:", 5))
	{
		rest = strchr(path, ':') + 1;
		while (*rest == '\\' || *rest == '/')
			rest++;
		snprintf(out, size, "%s/%s", root, rest);
	}
	else
		snprintf(out, size, "%s", path);
	for (n = 0; out[n]; n++)
		if (out[n] == '\\')
			out[n] = '/';
	return out;
}
static inline FILE *Behost_fopen(const char *p, const char *m) { char b[1024]; return fopen(Behost_Path(p, b, sizeof b), m); }
static inline int Behost_remove(const char *p) { char b[1024]; return remove(Behost_Path(p, b, sizeof b)); }
static inline int Behost_rename(const char *a, const char *z) { char b[1024], c[1024]; return rename(Behost_Path(a, b, sizeof b), Behost_Path(z, c, sizeof c)); }
static inline int Behost_mkdir(const char *p, mode_t m) { char b[1024]; return mkdir(Behost_Path(p, b, sizeof b), m); }
static inline int Behost_stat(const char *p, struct stat *s) { char b[1024]; return stat(Behost_Path(p, b, sizeof b), s); }
static inline DIR *Behost_opendir(const char *p) { char b[1024]; return opendir(Behost_Path(p, b, sizeof b)); }
static inline int Behost_access(const char *p, int m) { char b[1024]; return access(Behost_Path(p, b, sizeof b), m); }
#define fopen(p, m) Behost_fopen(p, m)
#define remove(p) Behost_remove(p)
#define rename(a, z) Behost_rename(a, z)
#define mkdir(p, m) Behost_mkdir(p, m)
#define stat(p, s) Behost_stat(p, s)
#define opendir(p) Behost_opendir(p)
#define access(p, m) Behost_access(p, m)
#endif
