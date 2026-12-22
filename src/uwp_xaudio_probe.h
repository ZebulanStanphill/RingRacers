#pragma once

// Diagnostic output only. The engine still owns the mix and SDL handles capture.
extern "C" {
int I_XAOpen(void (*mix)(void*, unsigned char*, int), bool media, bool separate);
void I_XAClose(void);
unsigned long long I_XAPlayed(bool music = false);
int I_XAError(bool music = false);
}
