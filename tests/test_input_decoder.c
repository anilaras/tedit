#include "tuicon/input.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

bool test_input_decoder(void);

static bool next_key(TuiconInputDecoder *decoder, TuiconKey key) { TuiconInputEvent event; return tuicon_input_next(decoder, &event) && event.type == TUICON_INPUT_KEY && event.key == key; }
bool test_input_decoder(void) {
    TuiconInputDecoder decoder; uint8_t long_input[256]; TuiconInputEvent event;
    tuicon_input_init(&decoder); tuicon_input_feed(&decoder, (const uint8_t *)"a\033[A\033OP\033[Z", strlen("a\033[A\033OP\033[Z"));
    if (!next_key(&decoder, TUICON_KEY_PRINTABLE) || !next_key(&decoder, TUICON_KEY_UP) || !next_key(&decoder, TUICON_KEY_F1) || !next_key(&decoder, TUICON_KEY_SHIFT_TAB)) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033OQ\033OR\033OS\033[15~\033[17~\033[18~\033[19~\033[20~\033[3~", strlen("\033OQ\033OR\033OS\033[15~\033[17~\033[18~\033[19~\033[20~\033[3~"));
    if (!next_key(&decoder, TUICON_KEY_F2) || !next_key(&decoder, TUICON_KEY_F3) || !next_key(&decoder, TUICON_KEY_F4) || !next_key(&decoder, TUICON_KEY_F5) || !next_key(&decoder, TUICON_KEY_F6) || !next_key(&decoder, TUICON_KEY_F7) || !next_key(&decoder, TUICON_KEY_F8) || !next_key(&decoder, TUICON_KEY_F9) || !next_key(&decoder, TUICON_KEY_DELETE)) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033[1;5A\033[24~", strlen("\033[1;5A\033[24~"));
    if (!tuicon_input_next(&decoder, &event) || event.key != TUICON_KEY_UP || event.modifiers != TUICON_MODIFIER_CTRL ||
        !next_key(&decoder, TUICON_KEY_F12)) return false;
    tuicon_input_feed(
        &decoder,
        (const uint8_t *)"\033[115;6u\033[351;1u\033[27;6;83~",
        strlen("\033[115;6u\033[351;1u\033[27;6;83~"));
    if (!tuicon_input_next(&decoder, &event) ||
        event.key != TUICON_KEY_CONTROL || event.control != 19 ||
        event.modifiers != (TUICON_MODIFIER_CTRL | TUICON_MODIFIER_SHIFT) ||
        !tuicon_input_next(&decoder, &event) ||
        event.key != TUICON_KEY_PRINTABLE || event.codepoint != 351U ||
        event.text_length != 2U || event.text[0] != 0xc5U ||
        event.text[1] != 0x9fU ||
        !tuicon_input_next(&decoder, &event) ||
        event.key != TUICON_KEY_CONTROL || event.control != 19 ||
        event.modifiers !=
        (TUICON_MODIFIER_CTRL | TUICON_MODIFIER_SHIFT)) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033[", 2U);
    tuicon_input_feed(&decoder, (const uint8_t *)"[B", 2U);
    if (!next_key(&decoder, TUICON_KEY_F2)) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033[<0;4;3M", strlen("\033[<0;4;3M")); if (!tuicon_input_next(&decoder, &event) || event.type != TUICON_INPUT_MOUSE || event.mouse_x != 3 || event.mouse_y != 2) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033[<32;6;4M", strlen("\033[<32;6;4M"));
    if (!tuicon_input_next(&decoder, &event) || event.type != TUICON_INPUT_MOUSE || !event.mouse_motion || event.mouse_x != 5 || event.mouse_y != 3) return false;
    tuicon_input_feed(&decoder, (const uint8_t *)"\033[20", 4U); tuicon_input_feed(&decoder, (const uint8_t *)"0~x\033[201~", strlen("0~x\033[201~")); if (!tuicon_input_next(&decoder, &event) || event.key != TUICON_KEY_PASTE) return false;
    {
        static const uint8_t controls[] = { 0x08U, 0x7fU };
        tuicon_input_feed(&decoder, controls, sizeof(controls));
        if (!tuicon_input_next(&decoder, &event) ||
            event.key != TUICON_KEY_CONTROL || event.control != 8 ||
            !next_key(&decoder, TUICON_KEY_BACKSPACE)) return false;
    }
    memset(long_input, 'x', sizeof(long_input)); tuicon_input_feed(&decoder, (const uint8_t *)"\033[", 2U); tuicon_input_feed(&decoder, long_input, sizeof(long_input)); tuicon_input_timeout(&decoder);
    while (tuicon_input_next(&decoder, &event)) { }
    return true;
}
