/* ui_rec.h -- v2.18: microphone recorder screen (scr_rec). */
#ifndef UI_REC_H
#define UI_REC_H

void build_rec(void);

/* Enter the recorder screen: refresh the recording list from
 * /usr/create_by_E/recoder/ and show it. Called by the audio
 * screen's 咪头测试 button. */
void rec_enter(void);

#endif /* UI_REC_H */
