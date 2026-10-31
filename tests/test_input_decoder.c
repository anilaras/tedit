#include "tedit/input.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

bool test_input_decoder(void);

static bool next_key(TeditInputDecoder *decoder, TeditKey key) { TeditInputEvent event; return tedit_input_next(decoder, &event) && event.type == TEDIT_INPUT_KEY && event.key == key; }
bool test_input_decoder(void) {
    TeditInputDecoder decoder; uint8_t long_input[256]; TeditInputEvent event;
    tedit_input_init(&decoder); tedit_input_feed(&decoder, (const uint8_t *)"a\033[A\033OP\033[Z", strlen("a\033[A\033OP\033[Z"));
    if (!next_key(&decoder, TEDIT_KEY_PRINTABLE) || !next_key(&decoder, TEDIT_KEY_UP) || !next_key(&decoder, TEDIT_KEY_F1) || !next_key(&decoder, TEDIT_KEY_SHIFT_TAB)) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033OQ\033OR\033OS\033[15~\033[17~\033[18~\033[19~\033[20~\033[3~", strlen("\033OQ\033OR\033OS\033[15~\033[17~\033[18~\033[19~\033[20~\033[3~"));
    if (!next_key(&decoder, TEDIT_KEY_F2) || !next_key(&decoder, TEDIT_KEY_F3) || !next_key(&decoder, TEDIT_KEY_F4) || !next_key(&decoder, TEDIT_KEY_F5) || !next_key(&decoder, TEDIT_KEY_F6) || !next_key(&decoder, TEDIT_KEY_F7) || !next_key(&decoder, TEDIT_KEY_F8) || !next_key(&decoder, TEDIT_KEY_F9) || !next_key(&decoder, TEDIT_KEY_DELETE)) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033[1;5A\033[24~", strlen("\033[1;5A\033[24~"));
    if (!tedit_input_next(&decoder, &event) || event.key != TEDIT_KEY_UP || event.modifiers != TEDIT_MODIFIER_CTRL ||
        !next_key(&decoder, TEDIT_KEY_F12)) return false;
    tedit_input_feed(
        &decoder,
        (const uint8_t *)"\033[115;6u\033[351;1u\033[27;6;83~",
        strlen("\033[115;6u\033[351;1u\033[27;6;83~"));
    if (!tedit_input_next(&decoder, &event) ||
        event.key != TEDIT_KEY_CONTROL || event.control != 19 ||
        event.modifiers != (TEDIT_MODIFIER_CTRL | TEDIT_MODIFIER_SHIFT) ||
        !tedit_input_next(&decoder, &event) ||
        event.key != TEDIT_KEY_PRINTABLE || event.codepoint != 351U ||
        event.text_length != 2U || event.text[0] != 0xc5U ||
        event.text[1] != 0x9fU ||
        !tedit_input_next(&decoder, &event) ||
        event.key != TEDIT_KEY_CONTROL || event.control != 19 ||
        event.modifiers !=
        (TEDIT_MODIFIER_CTRL | TEDIT_MODIFIER_SHIFT)) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033[", 2U);
    tedit_input_feed(&decoder, (const uint8_t *)"[B", 2U);
    if (!next_key(&decoder, TEDIT_KEY_F2)) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033[<0;4;3M", strlen("\033[<0;4;3M")); if (!tedit_input_next(&decoder, &event) || event.type != TEDIT_INPUT_MOUSE || event.mouse_x != 3 || event.mouse_y != 2) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033[<32;6;4M", strlen("\033[<32;6;4M"));
    if (!tedit_input_next(&decoder, &event) || event.type != TEDIT_INPUT_MOUSE || !event.mouse_motion || event.mouse_x != 5 || event.mouse_y != 3) return false;
    tedit_input_feed(&decoder, (const uint8_t *)"\033[20", 4U); tedit_input_feed(&decoder, (const uint8_t *)"0~x\033[201~", strlen("0~x\033[201~")); if (!tedit_input_next(&decoder, &event) || event.key != TEDIT_KEY_PASTE) return false;
    {
        static const uint8_t controls[] = { 0x08U, 0x7fU };
        tedit_input_feed(&decoder, controls, sizeof(controls));
        if (!tedit_input_next(&decoder, &event) ||
            event.key != TEDIT_KEY_CONTROL || event.control != 8 ||
            !next_key(&decoder, TEDIT_KEY_BACKSPACE)) return false;
    }
    memset(long_input, 'x', sizeof(long_input)); tedit_input_feed(&decoder, (const uint8_t *)"\033[", 2U); tedit_input_feed(&decoder, long_input, sizeof(long_input)); tedit_input_timeout(&decoder);
    while (tedit_input_next(&decoder, &event)) { }
    return true;
}
