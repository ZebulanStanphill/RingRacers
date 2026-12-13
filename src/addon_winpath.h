// [ZE]: Convert engine paths for wide Windows file APIs.
#ifndef RR_ADDON_WINPATH_H
#define RR_ADDON_WINPATH_H
#include "doomtype.h"

static inline int M_WidenAddonPath(const char *name, wchar_t *dest, int count)
{
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, dest, count);
#ifndef _UWP
	if (!n && GetLastError() == ERROR_NO_UNICODE_TRANSLATION)
		n = MultiByteToWideChar(CP_ACP, 0, name, -1, dest, count);
#endif
	return n;
}
#endif
