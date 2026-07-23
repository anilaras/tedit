#ifndef TUICON_INPUT_H
#define TUICON_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum TuiconKey {
    TUICON_KEY_NONE, TUICON_KEY_PRINTABLE, TUICON_KEY_ENTER, TUICON_KEY_ESCAPE,
    TUICON_KEY_BACKSPACE, TUICON_KEY_TAB, TUICON_KEY_SHIFT_TAB, TUICON_KEY_UP,
    TUICON_KEY_DOWN, TUICON_KEY_LEFT, TUICON_KEY_RIGHT, TUICON_KEY_HOME,
    TUICON_KEY_END, TUICON_KEY_PAGE_UP, TUICON_KEY_PAGE_DOWN, TUICON_KEY_DELETE, TUICON_KEY_F1, TUICON_KEY_F2,
    TUICON_KEY_F3, TUICON_KEY_F4, TUICON_KEY_F5, TUICON_KEY_F6, TUICON_KEY_F7, TUICON_KEY_F8, TUICON_KEY_F9,
    TUICON_KEY_F10, TUICON_KEY_F11, TUICON_KEY_F12, TUICON_KEY_INSERT,
    TUICON_KEY_CONTROL, TUICON_KEY_PASTE, TUICON_KEY_UNKNOWN
} TuiconKey;

enum { TUICON_MODIFIER_NONE = 0, TUICON_MODIFIER_SHIFT = 1, TUICON_MODIFIER_ALT = 2, TUICON_MODIFIER_CTRL = 4 };

typedef enum TuiconInputType { TUICON_INPUT_KEY, TUICON_INPUT_MOUSE } TuiconInputType;
typedef struct TuiconInputEvent {
    TuiconInputType type;
    TuiconKey key;
    uint8_t byte;
    uint8_t text[4];
    uint8_t text_length;
    uint32_t codepoint;
    int control;
    unsigned modifiers;
    int mouse_x;
    int mouse_y;
    int mouse_button;
    bool mouse_pressed;
    bool mouse_wheel;
    bool mouse_motion;
} TuiconInputEvent;

enum { TUICON_INPUT_SEQUENCE_CAPACITY = 128, TUICON_INPUT_EVENT_CAPACITY = 2048 };
typedef struct TuiconInputDecoder {
    uint8_t sequence[TUICON_INPUT_SEQUENCE_CAPACITY];
    size_t sequence_length;
    TuiconInputEvent events[TUICON_INPUT_EVENT_CAPACITY];
    size_t event_head;
    size_t event_length;
    bool in_paste;
    bool escape_pending;
} TuiconInputDecoder;

void tuicon_input_init(TuiconInputDecoder *decoder);
void tuicon_input_feed(TuiconInputDecoder *decoder, const uint8_t *data, size_t length);
bool tuicon_input_next(TuiconInputDecoder *decoder, TuiconInputEvent *event);
void tuicon_input_timeout(TuiconInputDecoder *decoder);

#endif
