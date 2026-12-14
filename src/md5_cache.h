// [ZE]: Shared file digests for add-on verification and loading.
#ifndef RR_MD5_CACHE_H
#define RR_MD5_CACHE_H

#ifdef __cplusplus
extern "C" {
#endif

#define MD5_CACHE_FLAG_VERIFIED_PK3 1u

#ifdef NOMD5
static inline int M_IsPK3LayoutVerified(const char *filename) { (void)filename; return 0; }
static inline void M_MarkPK3LayoutVerified(const char *filename) { (void)filename; }
static inline void M_FlushMD5Cache(void) {}
#else
enum { MD5_FILE_OK, MD5_FILE_OPEN_ERROR, MD5_FILE_READ_ERROR };
int M_GetFileMD5(const char *filename, void *digest);
int M_IsPK3LayoutVerified(const char *filename);
void M_MarkPK3LayoutVerified(const char *filename);
void M_FlushMD5Cache(void);

// Discard the in-memory cache. NULL restores the default, "" disables persistence.
void M_SetMD5CachePath(const char *path);
#endif

#ifdef __cplusplus
}
#endif
#endif
