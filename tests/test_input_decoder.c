#include "tedit/input.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

bool test_input_decoder(void);

static bool next_key(TeditInputDecoder *decoder, TeditKey key) { TeditInputEvent event; return tedit_input_next(decoder, &event) && event.type == TEDIT_INPUT_KEY && event.key == key; }

static size_t feed_text(TeditInputDecoder *decoder, const char *text) {
    return tedit_input_feed(decoder, (const uint8_t *)text, strlen(text));
}

static bool next_printable(TeditInputDecoder *decoder, uint8_t byte) {
    TeditInputEvent event;
    return tedit_input_next(decoder, &event) && event.type == TEDIT_INPUT_KEY &&
           event.key == TEDIT_KEY_PRINTABLE && event.byte == byte;
}

/* The bracketed-paste end marker must match wherever read boundaries split it. */
static bool test_paste_boundaries(void) {
    static TeditInputDecoder decoder;
    uint8_t data[300];
    size_t paste_bytes, chunk, length, offset, count;
    TeditInputEvent event;
    for (paste_bytes = 0U; paste_bytes <= 260U; paste_bytes += (paste_bytes < 140U ? 1U : 60U)) {
        length = 0U;
        memcpy(data, "\033[200~", 6U); length += 6U;
        memset(data + length, 'p', paste_bytes); length += paste_bytes;
        memcpy(data + length, "\033[201~q", 7U); length += 7U;
        for (chunk = 1U; chunk <= 8U; chunk += 7U) {
            tedit_input_init(&decoder);
            for (offset = 0U; offset < length; offset += chunk) {
                size_t part = length - offset < chunk ? length - offset : chunk;
                if (tedit_input_feed(&decoder, data + offset, part) != part) return false;
            }
            for (count = 0U; count < paste_bytes; count++) {
                if (!tedit_input_next(&decoder, &event) || event.key != TEDIT_KEY_PASTE || event.byte != 'p') {
                    return false;
                }
            }
            if (decoder.in_paste || !next_printable(&decoder, 'q') || tedit_input_next(&decoder, &event)) return false;
        }
    }
    /* A partial end marker inside pasted text is pasted literally. */
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[200~a\033[20b\033[201~c");
    {
        static const char expected[] = "a\033[20b";
        for (count = 0U; count < sizeof(expected) - 1U; count++) {
            if (!tedit_input_next(&decoder, &event) || event.key != TEDIT_KEY_PASTE ||
                event.byte != (uint8_t)expected[count]) return false;
        }
    }
    return next_printable(&decoder, 'c') && !decoder.in_paste;
}

/* Input larger than the event queue is never dropped; the caller re-feeds what was not consumed. */
static bool test_queue_capacity(void) {
    static TeditInputDecoder decoder;
    static uint8_t data[5000];
    size_t total, consumed = 0U, events = 0U, room;
    TeditInputEvent event;
    tedit_input_init(&decoder);
    memset(data, 't', sizeof(data));
    while (consumed < sizeof(data)) {
        size_t step = tedit_input_feed(&decoder, data + consumed, sizeof(data) - consumed);
        if (step == 0U && decoder.event_length < TEDIT_INPUT_EVENT_CAPACITY) return false;
        consumed += step;
        while (tedit_input_next(&decoder, &event)) {
            if (event.key != TEDIT_KEY_PRINTABLE) return false;
            events++;
        }
    }
    if (events != sizeof(data)) return false;
    /* Paste: 4090 bytes in a single read must all arrive. */
    tedit_input_init(&decoder);
    memcpy(data, "\033[200~", 6U); memset(data + 6U, 'p', 4090U); memcpy(data + 4096U, "\033[201~", 6U);
    total = 4102U; consumed = 0U; events = 0U;
    while (consumed < total) {
        consumed += tedit_input_feed(&decoder, data + consumed, total - consumed);
        while (tedit_input_next(&decoder, &event)) {
            if (event.key != TEDIT_KEY_PASTE) return false;
            events++;
        }
    }
    if (events != 4090U || decoder.in_paste) return false;
    /* tedit_input_room() is a guarantee even with a partial sequence or marker held back. */
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[200~xx\033[20");
    room = tedit_input_room(&decoder);
    memset(data, 0x01, sizeof(data));
    if (room == 0U || room > sizeof(data) || tedit_input_feed(&decoder, data, room) != room) return false;
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[1");
    room = tedit_input_room(&decoder);
    if (room == 0U || room > sizeof(data) || tedit_input_feed(&decoder, data, room) != room) return false;
    return tedit_input_room(&decoder) == 0U && tedit_input_feed(&decoder, data, 1U) == 0U;
}

/* Terminal replies and unknown CSI sequences end at their final byte and never eat later keys. */
static bool test_unknown_sequences(void) {
    static TeditInputDecoder decoder;
    char long_sequence[400];
    TeditInputEvent event;
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[?62c" "hi" "\033[A");
    if (!next_key(&decoder, TEDIT_KEY_UNKNOWN) || !next_printable(&decoder, 'h') ||
        !next_printable(&decoder, 'i') || !next_key(&decoder, TEDIT_KEY_UP) || decoder.sequence_length != 0U) {
        return false;
    }
    feed_text(&decoder, "\033[>1;10;0c\033[I\033[=5u\033[1;2$yz");
    if (!next_key(&decoder, TEDIT_KEY_UNKNOWN) || !next_key(&decoder, TEDIT_KEY_UNKNOWN) ||
        !next_key(&decoder, TEDIT_KEY_UNKNOWN) || !next_key(&decoder, TEDIT_KEY_UNKNOWN) ||
        !next_printable(&decoder, 'z')) return false;
    /* Overlong sequences are bounded and still end at their final byte. */
    memset(long_sequence, '1', sizeof(long_sequence));
    long_sequence[0] = '\033'; long_sequence[1] = '[';
    long_sequence[sizeof(long_sequence) - 3U] = 'c';
    long_sequence[sizeof(long_sequence) - 2U] = 'k';
    long_sequence[sizeof(long_sequence) - 1U] = '\0';
    feed_text(&decoder, long_sequence);
    if (!next_key(&decoder, TEDIT_KEY_UNKNOWN) || !next_printable(&decoder, 'k')) return false;
    /* A control byte or a new ESC aborts a sequence and is decoded on its own. */
    feed_text(&decoder, "\033[1\x01" "\033[2\033[B");
    if (!next_key(&decoder, TEDIT_KEY_UNKNOWN) || !tedit_input_next(&decoder, &event) ||
        event.key != TEDIT_KEY_CONTROL || event.control != 1 || !next_key(&decoder, TEDIT_KEY_UNKNOWN) ||
        !next_key(&decoder, TEDIT_KEY_DOWN)) return false;
    /* Linux console F-keys keep working. */
    feed_text(&decoder, "\033[[A\033[[E");
    if (!next_key(&decoder, TEDIT_KEY_F1) || !next_key(&decoder, TEDIT_KEY_F5)) return false;
    /* Two Escapes in a row are two Escape keys. */
    feed_text(&decoder, "\033\033");
    if (!next_key(&decoder, TEDIT_KEY_ESCAPE)) return false;
    tedit_input_timeout(&decoder);
    return next_key(&decoder, TEDIT_KEY_ESCAPE) && !tedit_input_next(&decoder, &event);
}

/* Mouse coordinates are parsed with overflow checks and range limits. */
static bool test_mouse_bounds(void) {
    static const char *const rejected[] = {
        "\033[<0;4294967297;5M", "\033[<0;10001;5M", "\033[<99999999999999999999;1;1M",
        "\033[<0;0;5M", "\033[<0;5;0m", "\033[<0;;5M", "\033[<0;5M", "\033[<0;1;2;3M", "\033[<;1;1M"
    };
    static TeditInputDecoder decoder;
    TeditInputEvent event;
    size_t index;
    for (index = 0U; index < sizeof(rejected) / sizeof(rejected[0]); index++) {
        tedit_input_init(&decoder);
        feed_text(&decoder, rejected[index]);
        if (!next_key(&decoder, TEDIT_KEY_UNKNOWN) || tedit_input_next(&decoder, &event)) return false;
    }
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[<64;10000;10000m");
    return tedit_input_next(&decoder, &event) && event.type == TEDIT_INPUT_MOUSE && event.mouse_wheel &&
           !event.mouse_pressed && event.mouse_x == 9999 && event.mouse_y == 9999;
}

/*
 * Any-motion tracking (mode 1003) reports movement with no button held as button
 * code 3 plus the motion bit, with an 'M' suffix.  Windows pseudoconsoles enable
 * that mode for every mouse-input client and pass the reports through in VT input
 * mode.  Hover must not reach the UI as a pressed drag, which used to activate
 * menu and settings items under the pointer.
 */
static bool test_mouse_hover(void) {
    static TeditInputDecoder decoder;
    TeditInputEvent event;
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033[<35;10;5M\033[<39;11;5M\033[<51;12;5M");
    if (tedit_input_next(&decoder, &event)) return false;
    /* A drag with a held button still arrives as pressed motion. */
    feed_text(&decoder, "\033[<0;12;6M\033[<32;13;6M\033[<0;13;6m");
    if (!tedit_input_next(&decoder, &event) || event.type != TEDIT_INPUT_MOUSE || !event.mouse_pressed ||
        event.mouse_motion || event.mouse_button != 0) return false;
    if (!tedit_input_next(&decoder, &event) || event.type != TEDIT_INPUT_MOUSE || !event.mouse_pressed ||
        !event.mouse_motion || event.mouse_x != 12 || event.mouse_y != 5) return false;
    return tedit_input_next(&decoder, &event) && event.type == TEDIT_INPUT_MOUSE && !event.mouse_pressed &&
           !tedit_input_next(&decoder, &event);
}

/* A pending Esc expires by age, independent of whether other descriptors are busy. */
static bool test_escape_expiry(void) {
    static TeditInputDecoder decoder;
    struct timespec start, now;
    tedit_input_init(&decoder);
    feed_text(&decoder, "\033");
    tedit_input_expire(&decoder, 60000U);
    if (decoder.event_length != 0U || !decoder.escape_pending) return false;
    tedit_input_expire(&decoder, 0U);
    if (!next_key(&decoder, TEDIT_KEY_ESCAPE)) return false;
    /* Bytes that extend the sequence quickly keep it intact. */
    feed_text(&decoder, "\033[");
    tedit_input_expire(&decoder, 60000U);
    feed_text(&decoder, "B");
    if (!next_key(&decoder, TEDIT_KEY_DOWN)) return false;
    feed_text(&decoder, "\033");
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) return false;
    do {
        tedit_input_expire(&decoder, 5U);
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return false;
    } while (decoder.escape_pending && now.tv_sec - start.tv_sec < 3);
    return next_key(&decoder, TEDIT_KEY_ESCAPE);
}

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
    return test_paste_boundaries() && test_queue_capacity() && test_unknown_sequences() &&
           test_mouse_bounds() && test_mouse_hover() && test_escape_expiry();
}
