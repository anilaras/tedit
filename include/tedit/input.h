#ifndef TEDIT_INPUT_H
#define TEDIT_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum TeditKey {
    TEDIT_KEY_NONE, TEDIT_KEY_PRINTABLE, TEDIT_KEY_ENTER, TEDIT_KEY_ESCAPE,
    TEDIT_KEY_BACKSPACE, TEDIT_KEY_TAB, TEDIT_KEY_SHIFT_TAB, TEDIT_KEY_UP,
    TEDIT_KEY_DOWN, TEDIT_KEY_LEFT, TEDIT_KEY_RIGHT, TEDIT_KEY_HOME,
    TEDIT_KEY_END, TEDIT_KEY_PAGE_UP, TEDIT_KEY_PAGE_DOWN, TEDIT_KEY_DELETE, TEDIT_KEY_F1, TEDIT_KEY_F2,
    TEDIT_KEY_F3, TEDIT_KEY_F4, TEDIT_KEY_F5, TEDIT_KEY_F6, TEDIT_KEY_F7, TEDIT_KEY_F8, TEDIT_KEY_F9,
    TEDIT_KEY_F10, TEDIT_KEY_F11, TEDIT_KEY_F12, TEDIT_KEY_INSERT,
    TEDIT_KEY_CONTROL, TEDIT_KEY_PASTE, TEDIT_KEY_UNKNOWN
} TeditKey;

enum { TEDIT_MODIFIER_NONE = 0, TEDIT_MODIFIER_SHIFT = 1, TEDIT_MODIFIER_ALT = 2, TEDIT_MODIFIER_CTRL = 4 };

typedef enum TeditInputType { TEDIT_INPUT_KEY, TEDIT_INPUT_MOUSE } TeditInputType;
typedef struct TeditInputEvent {
    TeditInputType type;
    TeditKey key;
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
} TeditInputEvent;

enum { TEDIT_INPUT_SEQUENCE_CAPACITY = 128, TEDIT_INPUT_EVENT_CAPACITY = 2048 };
typedef struct TeditInputDecoder {
    uint8_t sequence[TEDIT_INPUT_SEQUENCE_CAPACITY];
    size_t sequence_length;
    TeditInputEvent events[TEDIT_INPUT_EVENT_CAPACITY];
    size_t event_head;
    size_t event_length;
    bool in_paste;
    bool escape_pending;
    bool sequence_overflow;
    uint64_t pending_since_ms;
} TeditInputDecoder;

void tedit_input_init(TeditInputDecoder *decoder);
/*
 * Decodes up to length bytes and returns how many were consumed. Input is
 * never dropped: decoding stops early only when the event queue could not
 * hold the result, and the caller must feed the remaining bytes again after
 * draining events with tedit_input_next().
 */
size_t tedit_input_feed(TeditInputDecoder *decoder, const uint8_t *data, size_t length);
/* Number of bytes that tedit_input_feed() is guaranteed to consume right now. */
size_t tedit_input_room(const TeditInputDecoder *decoder);
bool tedit_input_next(TeditInputDecoder *decoder, TeditInputEvent *event);
/* Flushes a pending Esc or partial sequence immediately. */
void tedit_input_timeout(TeditInputDecoder *decoder);
/* Flushes a pending Esc or partial sequence once no byte extended it for timeout_ms. */
void tedit_input_expire(TeditInputDecoder *decoder, unsigned timeout_ms);

#endif
