/* ui_mp3.h -- v2.18: MP3 player screen (scr_mp3). */
#ifndef UI_MP3_H
#define UI_MP3_H

#include <sys/types.h>   /* pid_t (test seam below) */

void build_mp3(void);

/* Enter the MP3 screen: rescan /usr/create_by_E/music/ and show
 * it. Called by the audio screen's MP3播放 button. */
void mp3_enter(void);

/* v2.21: stop manual playback (the --play-mp3 child started from
 * the MP3 screen) if any, and reset the progress UI to idle.
 * launch_nes() calls this unconditionally before starting a
 * game: the manual child holds the exclusive ALSA device, so
 * leaving it running meant music kept playing over the game
 * (game_audio=游戏声音) or two players at once (game_audio=音乐,
 * shuffle child on top). Playback is NOT resumed after the
 * game. No-op when nothing is playing. */
void mp3_stop_playback(void);

/* Host-test seams: adopt an already-forked pid as the manual
 * player child (so test_nes_launch can prove launch_nes stops
 * it), and read back the playing flag. Not used on the board. */
void mp3_test_adopt_child(pid_t pid);
int mp3_test_playing(void);

#endif /* UI_MP3_H */
