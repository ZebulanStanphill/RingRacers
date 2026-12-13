// [ZE]: Shared file digests for add-on verification and loading.
#ifndef RR_MD5_CACHE_H
#define RR_MD5_CACHE_H

#ifdef __cplusplus
extern "C" {
#endif

#ifdef NOMD5
static inline void M_FlushMD5Cache(void) {}
#else
enum { MD5_FILE_OK, MD5_FILE_OPEN_ERROR, MD5_FILE_READ_ERROR };
int M_GetFileMD5(const char *filename, void *digest);
void M_FlushMD5Cache(void);

// Discard the in-memory cache. NULL restores the default, "" disables persistence.
void M_SetMD5CachePath(const char *path);
#endif

#ifdef __cplusplus
}
#endif
#endif
