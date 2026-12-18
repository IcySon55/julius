#ifndef WINDOW_FILE_DIALOG_H
#define WINDOW_FILE_DIALOG_H

typedef enum {
    FILE_DIALOG_SAVE = 0,
    FILE_DIALOG_LOAD = 1,
    FILE_DIALOG_DELETE = 2
} file_dialog_type;

typedef enum {
    FILE_TYPE_SAVED_GAME = 0,
    FILE_TYPE_SCENARIO = 1
} file_type;

void window_file_dialog_show(file_type type, file_dialog_type dialog_type);

#ifdef __3DS__
// Push the real WINDOW_FILE_DIALOG in bottom-screen mode: the window stack
// knows a modal dialog is open (so the city pauses), while the 3DS bottom
// screen owns the dialog's appearance, list, and touch. Pair with
// window_file_dialog_close_bottom() when the bottom-screen dialog closes.
void window_file_dialog_show_bottom(void);
void window_file_dialog_close_bottom(void);
#endif

#endif // WINDOW_FILE_DIALOG_H
