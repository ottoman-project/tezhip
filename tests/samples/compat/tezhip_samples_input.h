/* Tezhip's sample gate: input from an on-screen window (window.mm) to the runtime (runtime.cpp),
 * which hands it to the sample as messages. Plain C: window.mm sees no Windows types. */
#ifndef TEZHIP_SAMPLES_INPUT_H
#define TEZHIP_SAMPLES_INPUT_H
#ifdef __cplusplus
extern "C" {
#endif
enum { tezhip_samples_input_move, tezhip_samples_input_leave, tezhip_samples_input_button, tezhip_samples_input_wheel, tezhip_samples_input_key,
       tezhip_samples_input_character };
/* x, y in client pixels (top left the origin); button 0 left, 1 right, 2 middle; delta in
 * WHEEL_DELTA units; key a Windows virtual key; character a UTF-16 unit. */
struct TezhipSamplesInput { int kind, x, y, button, down, delta, key; unsigned character; };
/* The window's next input event, if any (1 when one was taken). */
int tezhip_samples_next_input(void *window, struct TezhipSamplesInput *input);
/* The cursor in the window's client pixels; whether the window is the key window. */
int tezhip_samples_window_cursor(void *window, int *x, int *y);
int tezhip_samples_window_key(void *window);
/* Modifiers held (1 shift, 2 control, 4 option, 8 command) and mouse buttons (1 left, 2 right, 4 middle). */
unsigned tezhip_samples_modifiers(void);
unsigned tezhip_samples_mouse_buttons(void);
#ifdef __cplusplus
}
#endif
#endif
