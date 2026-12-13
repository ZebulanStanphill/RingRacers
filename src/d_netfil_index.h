// [ZE]: Directory snapshot for one CL_CHECKFILES pass, owned by the connection thread.
#ifndef RR_D_NETFIL_INDEX_H
#define RR_D_NETFIL_INDEX_H

#include "d_netfil.h"

#ifdef __cplusplus
extern "C" {
#endif

filestatus_t CL_FindIndexedFile(char *filename, const UINT8 *wanted, UINT32 expected_size);
void CL_ResetFileCheck(void);

#ifdef __cplusplus
}
#endif
#endif
