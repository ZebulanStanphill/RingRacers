// Shared by the engine and the UWP launcher, which builds without the game headers.
#ifndef SRB2_UWP_BACKGROUND_MUSIC_H
#define SRB2_UWP_BACKGROUND_MUSIC_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
	UWP_BGM_FULL = 0,
	UWP_BGM_LOW = 1,
	UWP_BGM_MUTED = 2
} uwp_bgm_level_t;

int I_UWPStartBackgroundMusicMonitor(int *initial_level);
void I_UWPStopBackgroundMusicMonitor(void);
int I_UWPGetBackgroundMusicLevel(void);

#ifdef __cplusplus
}
#endif

#endif
