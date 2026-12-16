#include "tedit/input.h"

#include <string.h>
#include <time.h>
#include <limits.h>

static void tedit_input_push(TeditInputDecoder *decoder, TeditInputEvent event) {
    size_t index;
    if (decoder->event_length == TEDIT_INPUT_EVENT_CAPACITY) return;
    index = (decoder->event_head + decoder->event_length) % TEDIT_INPUT_EVENT_CAPACITY;
    decoder->events[index] = event;
    decoder->event_length++;
}

static void tedit_input_key(TeditInputDecoder *decoder, TeditKey key, uint8_t byte, int control) {
    TeditInputEvent event;
    memset(&event, 0, sizeof(event));
    event.type = TEDIT_INPUT_KEY; event.key = key; event.byte = byte; event.control = control;
    if (key == TEDIT_KEY_PRINTABLE || key == TEDIT_KEY_PASTE) {
        event.text[0] = byte; event.text_length = 1U; event.codepoint = byte;
    }
    tedit_input_push(decoder, event);
}

static void tedit_input_key_with_modifiers(TeditInputDecoder *decoder, TeditKey key, unsigned modifiers) {
    TeditInputEvent event;
    memset(&event, 0, sizeof(event));
    event.type = TEDIT_INPUT_KEY; event.key = key; event.modifiers = modifiers;
    tedit_input_push(decoder, event);
}

static size_t tedit_input_encode_utf8(uint32_t value, uint8_t output[4]) {
    if (value > 0x10ffffU || (value >= 0xd800U && value <= 0xdfffU)) return 0U;
    if (value <= 0x7fU) {
        output[0] = (uint8_t)value; return 1U;
    }
    if (value <= 0x7ffU) {
        output[0] = (uint8_t)(0xc0U | (value >> 6U));
        output[1] = (uint8_t)(0x80U | (value & 0x3fU)); return 2U;
    }
    if (value <= 0xffffU) {
        output[0] = (uint8_t)(0xe0U | (value >> 12U));
        output[1] = (uint8_t)(0x80U | ((value >> 6U) & 0x3fU));
        output[2] = (uint8_t)(0x80U | (value & 0x3fU)); return 3U;
    }
    output[0] = (uint8_t)(0xf0U | (value >> 18U));
    output[1] = (uint8_t)(0x80U | ((value >> 12U) & 0x3fU));
    output[2] = (uint8_t)(0x80U | ((value >> 6U) & 0x3fU));
    output[3] = (uint8_t)(0x80U | (value & 0x3fU)); return 4U;
}

static TeditKey tedit_input_functional_codepoint(uint32_t value) {
    switch (value) {
    case 9U: case 57346U: return TEDIT_KEY_TAB;
    case 13U: case 57345U: return TEDIT_KEY_ENTER;
    case 27U: case 57344U: return TEDIT_KEY_ESCAPE;
    case 127U: case 57347U: return TEDIT_KEY_BACKSPACE;
    case 57348U: return TEDIT_KEY_INSERT;
    case 57349U: return TEDIT_KEY_DELETE;
    case 57350U: return TEDIT_KEY_LEFT;
    case 57351U: return TEDIT_KEY_RIGHT;
    case 57352U: return TEDIT_KEY_UP;
    case 57353U: return TEDIT_KEY_DOWN;
    case 57354U: return TEDIT_KEY_PAGE_UP;
    case 57355U: return TEDIT_KEY_PAGE_DOWN;
    case 57356U: return TEDIT_KEY_HOME;
    case 57357U: return TEDIT_KEY_END;
    case 57364U: return TEDIT_KEY_F1;
    case 57365U: return TEDIT_KEY_F2;
    case 57366U: return TEDIT_KEY_F3;
    case 57367U: return TEDIT_KEY_F4;
    case 57368U: return TEDIT_KEY_F5;
    case 57369U: return TEDIT_KEY_F6;
    case 57370U: return TEDIT_KEY_F7;
    case 57371U: return TEDIT_KEY_F8;
    case 57372U: return TEDIT_KEY_F9;
    case 57373U: return TEDIT_KEY_F10;
    case 57374U: return TEDIT_KEY_F11;
    case 57375U: return TEDIT_KEY_F12;
    default: return TEDIT_KEY_UNKNOWN;
    }
}

static void tedit_input_codepoint(TeditInputDecoder *decoder, uint32_t value,
                                   unsigned modifiers) {
    TeditInputEvent event;
    TeditKey functional = tedit_input_functional_codepoint(value);
    memset(&event, 0, sizeof(event));
    event.type = TEDIT_INPUT_KEY; event.modifiers = modifiers;
    if ((modifiers & TEDIT_MODIFIER_CTRL) != 0U && value <= 0x7fU) {
        uint32_t upper = value >= (uint32_t)'a' && value <= (uint32_t)'z' ?
                         value - ((uint32_t)'a' - (uint32_t)'A') : value;
        if (upper >= (uint32_t)'@' && upper <= (uint32_t)'_') {
            event.key = TEDIT_KEY_CONTROL;
            event.control = (int)(upper & 0x1fU);
            tedit_input_push(decoder, event); return;
        }
    }
    if (functional != TEDIT_KEY_UNKNOWN) {
        event.key = functional; tedit_input_push(decoder, event); return;
    }
    event.text_length = (uint8_t)tedit_input_encode_utf8(value, event.text);
    if (event.text_length == 0U) {
        event.key = TEDIT_KEY_UNKNOWN;
    } else {
        event.key = TEDIT_KEY_PRINTABLE; event.byte = event.text[0];
        event.codepoint = value;
    }
    tedit_input_push(decoder, event);
}

static bool tedit_input_sequence_is(const TeditInputDecoder *decoder, const char *sequence) {
    size_t length = strlen(sequence);
    return decoder->sequence_length == length && memcmp(decoder->sequence, sequence, length) == 0;
}

/* Parses a decimal field without overflow; values above limit are rejected. */
static bool tedit_input_parse_number(const uint8_t *data, size_t end, size_t *index,
                                      unsigned limit, unsigned *value) {
    unsigned result = 0U;
    size_t start = *index;
    while (*index < end && data[*index] >= '0' && data[*index] <= '9') {
        unsigned digit = (unsigned)(data[*index] - '0');
        if (result > (limit - digit) / 10U) return false;
        result = result * 10U + digit;
        (*index)++;
    }
    if (*index == start) return false;
    *value = result;
    return true;
}

static void tedit_input_mouse(TeditInputDecoder *decoder) {
    enum { TEDIT_INPUT_MOUSE_LIMIT = 10000 };
    const uint8_t *sequence = decoder->sequence;
    size_t end = decoder->sequence_length - 1U, index = 3U;
    unsigned button = 0U, x = 0U, y = 0U;
    uint8_t suffix = sequence[end];
    TeditInputEvent event;
    if (decoder->sequence_length < 7U || (suffix != 'M' && suffix != 'm') ||
        !tedit_input_parse_number(sequence, end, &index, TEDIT_INPUT_MOUSE_LIMIT, &button) ||
        sequence[index++] != ';' ||
        !tedit_input_parse_number(sequence, end, &index, TEDIT_INPUT_MOUSE_LIMIT, &x) ||
        sequence[index++] != ';' ||
        !tedit_input_parse_number(sequence, end, &index, TEDIT_INPUT_MOUSE_LIMIT, &y) ||
        index != end || x == 0U || y == 0U) {
        tedit_input_key(decoder, TEDIT_KEY_UNKNOWN, 0U, 0);
        return;
    }
    /*
     * Motion with button code 3 means no button is held (any-motion tracking,
     * which Windows pseudoconsoles enable for every mouse-input client).  TEDIT
     * only uses button-held drags, so hover is dropped rather than reported as
     * a pressed drag.
     */
    if ((button & 32U) != 0U && (button & 64U) == 0U && (button & 3U) == 3U) return;
    memset(&event, 0, sizeof(event));
    event.type = TEDIT_INPUT_MOUSE; event.mouse_x = (int)(x - 1U); event.mouse_y = (int)(y - 1U);
    event.mouse_pressed = suffix == 'M'; event.mouse_button = (int)(button & 3U);
    event.mouse_wheel = (button & 64U) != 0U;
    event.mouse_motion = (button & 32U) != 0U;
    tedit_input_push(decoder, event);
}

static unsigned tedit_input_modifiers(unsigned value) {
    unsigned encoded = value > 0U ? value - 1U : 0U;
    unsigned modifiers = TEDIT_MODIFIER_NONE;
    if ((encoded & 1U) != 0U) modifiers |= TEDIT_MODIFIER_SHIFT;
    if ((encoded & 2U) != 0U) modifiers |= TEDIT_MODIFIER_ALT;
    if ((encoded & 4U) != 0U) modifiers |= TEDIT_MODIFIER_CTRL;
    return modifiers;
}

static TeditKey tedit_input_tilde_key(unsigned parameter) {
    switch (parameter) {
    case 2U: return TEDIT_KEY_INSERT;
    case 3U: return TEDIT_KEY_DELETE;
    case 5U: return TEDIT_KEY_PAGE_UP;
    case 6U: return TEDIT_KEY_PAGE_DOWN;
    case 11U: return TEDIT_KEY_F1;
    case 12U: return TEDIT_KEY_F2;
    case 13U: return TEDIT_KEY_F3;
    case 14U: return TEDIT_KEY_F4;
    case 15U: return TEDIT_KEY_F5;
    case 17U: return TEDIT_KEY_F6;
    case 18U: return TEDIT_KEY_F7;
    case 19U: return TEDIT_KEY_F8;
    case 20U: return TEDIT_KEY_F9;
    case 21U: return TEDIT_KEY_F10;
    case 23U: return TEDIT_KEY_F11;
    case 24U: return TEDIT_KEY_F12;
    default: return TEDIT_KEY_UNKNOWN;
    }
}

static bool tedit_input_csi_key(TeditInputDecoder *decoder) {
    unsigned parameters[3] = { 0U, 0U, 0U };
    size_t index = 2U, parameter_count = 1U;
    uint8_t final;
    TeditKey key = TEDIT_KEY_UNKNOWN;
    if (decoder == NULL || decoder->sequence_length < 4U || decoder->sequence[0] != 0x1bU ||
        decoder->sequence[1] != '[') return false;
    final = decoder->sequence[decoder->sequence_length - 1U];
    if (final < 0x40U || final > 0x7eU) return false;
    while (index + 1U < decoder->sequence_length) {
        uint8_t byte = decoder->sequence[index++];
        if (byte >= '0' && byte <= '9') {
            if (parameters[parameter_count - 1U] > (UINT_MAX - (unsigned)(byte - '0')) / 10U) return false;
            parameters[parameter_count - 1U] = parameters[parameter_count - 1U] * 10U + (unsigned)(byte - '0');
        } else if (byte == ';' &&
                   parameter_count < sizeof(parameters) / sizeof(parameters[0])) {
            parameter_count++;
        }
        else return false;
    }
    if (final == 'u' && parameter_count <= 2U && parameters[0] > 0U) {
        tedit_input_codepoint(
            decoder, parameters[0],
            parameter_count > 1U ?
            tedit_input_modifiers(parameters[1]) : TEDIT_MODIFIER_NONE);
        return true;
    }
    if (final == '~' && parameter_count == 3U &&
        parameters[0] == 27U && parameters[2] > 0U) {
        tedit_input_codepoint(decoder, parameters[2],
                               tedit_input_modifiers(parameters[1]));
        return true;
    }
    switch (final) {
    case 'A': key = TEDIT_KEY_UP; break;
    case 'B': key = TEDIT_KEY_DOWN; break;
    case 'C': key = TEDIT_KEY_RIGHT; break;
    case 'D': key = TEDIT_KEY_LEFT; break;
    case 'H': key = TEDIT_KEY_HOME; break;
    case 'F': key = TEDIT_KEY_END; break;
    case 'P': key = TEDIT_KEY_F1; break;
    case 'Q': key = TEDIT_KEY_F2; break;
    case 'R': key = TEDIT_KEY_F3; break;
    case 'S': key = TEDIT_KEY_F4; break;
    case '~': key = tedit_input_tilde_key(parameters[0]); break;
    default: return false;
    }
    if (key == TEDIT_KEY_UNKNOWN) return false;
    tedit_input_key_with_modifiers(decoder, key,
                                    parameter_count > 1U ? tedit_input_modifiers(parameters[1]) : TEDIT_MODIFIER_NONE);
    return true;
}

static bool tedit_input_parse_sequence(TeditInputDecoder *decoder) {
    if (tedit_input_csi_key(decoder)) return true;
    if (tedit_input_sequence_is(decoder, "\033[A")) { tedit_input_key(decoder, TEDIT_KEY_UP, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[B")) { tedit_input_key(decoder, TEDIT_KEY_DOWN, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[C")) { tedit_input_key(decoder, TEDIT_KEY_RIGHT, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[D")) { tedit_input_key(decoder, TEDIT_KEY_LEFT, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[H") || tedit_input_sequence_is(decoder, "\033OH")) { tedit_input_key(decoder, TEDIT_KEY_HOME, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[F") || tedit_input_sequence_is(decoder, "\033OF")) { tedit_input_key(decoder, TEDIT_KEY_END, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[5~")) { tedit_input_key(decoder, TEDIT_KEY_PAGE_UP, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[6~")) { tedit_input_key(decoder, TEDIT_KEY_PAGE_DOWN, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[3~")) { tedit_input_key(decoder, TEDIT_KEY_DELETE, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[Z")) { tedit_input_key(decoder, TEDIT_KEY_SHIFT_TAB, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033OP") || tedit_input_sequence_is(decoder, "\033[11~") || tedit_input_sequence_is(decoder, "\033[[A")) { tedit_input_key(decoder, TEDIT_KEY_F1, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033OQ") || tedit_input_sequence_is(decoder, "\033[12~") || tedit_input_sequence_is(decoder, "\033[[B")) { tedit_input_key(decoder, TEDIT_KEY_F2, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033OR") || tedit_input_sequence_is(decoder, "\033[13~") || tedit_input_sequence_is(decoder, "\033[[C")) { tedit_input_key(decoder, TEDIT_KEY_F3, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033OS") || tedit_input_sequence_is(decoder, "\033[14~") || tedit_input_sequence_is(decoder, "\033[[D")) { tedit_input_key(decoder, TEDIT_KEY_F4, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[15~") || tedit_input_sequence_is(decoder, "\033[[E")) { tedit_input_key(decoder, TEDIT_KEY_F5, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[17~")) { tedit_input_key(decoder, TEDIT_KEY_F6, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[18~")) { tedit_input_key(decoder, TEDIT_KEY_F7, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[19~")) { tedit_input_key(decoder, TEDIT_KEY_F8, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[20~")) { tedit_input_key(decoder, TEDIT_KEY_F9, 0U, 0); return true; }
    if (tedit_input_sequence_is(decoder, "\033[200~")) { decoder->in_paste = true; return true; }
    if (decoder->sequence_length >= 6U && decoder->sequence[0] == 0x1bU && decoder->sequence[1] == '[' && decoder->sequence[2] == '<' &&
        (decoder->sequence[decoder->sequence_length - 1U] == 'M' || decoder->sequence[decoder->sequence_length - 1U] == 'm')) {
        tedit_input_mouse(decoder); return true;
    }
    return false;
}

static uint64_t tedit_input_now_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_sec < 0 || now.tv_nsec < 0) return 0U;
    return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

static void tedit_input_reset_sequence(TeditInputDecoder *decoder) {
    decoder->sequence_length = 0U; decoder->sequence_overflow = false; decoder->escape_pending = false;
}

/* Emits at most one event for the pending sequence and clears it. */
static void tedit_input_flush_sequence(TeditInputDecoder *decoder) {
    if (decoder->sequence_length == 1U && decoder->sequence[0] == 0x1bU) {
        tedit_input_key(decoder, TEDIT_KEY_ESCAPE, 0U, 0);
    } else if (decoder->sequence_overflow || !tedit_input_parse_sequence(decoder)) {
        tedit_input_key(decoder, TEDIT_KEY_UNKNOWN, 0U, 0);
    }
    tedit_input_reset_sequence(decoder);
}

/*
 * Events that bytes already held by the decoder may still produce. Every
 * newly decoded byte adds at most one event beyond that, so a byte needs room
 * for carry + 1 events and tedit_input_room() can promise free - carry bytes.
 */
static size_t tedit_input_carry(const TeditInputDecoder *decoder) {
    if (decoder->in_paste) return decoder->sequence_length;
    return decoder->sequence_length > 0U ? 1U : 0U;
}

static size_t tedit_input_free(const TeditInputDecoder *decoder) {
    return TEDIT_INPUT_EVENT_CAPACITY - decoder->event_length;
}

size_t tedit_input_room(const TeditInputDecoder *decoder) {
    size_t free_events, carry;
    if (decoder == NULL) return 0U;
    free_events = tedit_input_free(decoder); carry = tedit_input_carry(decoder);
    return free_events > carry ? free_events - carry : 0U;
}

/* Only a partial end marker is held back, so a marker split by any read boundary still matches. */
static void tedit_input_paste_byte(TeditInputDecoder *decoder, uint8_t byte) {
    static const uint8_t end[] = { 0x1bU, '[', '2', '0', '1', '~' };
    decoder->sequence[decoder->sequence_length++] = byte;
    while (decoder->sequence_length > 0U && memcmp(decoder->sequence, end, decoder->sequence_length) != 0) {
        tedit_input_key(decoder, TEDIT_KEY_PASTE, decoder->sequence[0], 0);
        decoder->sequence_length--;
        memmove(decoder->sequence, decoder->sequence + 1U, decoder->sequence_length);
    }
    if (decoder->sequence_length == sizeof(end)) {
        decoder->sequence_length = 0U; decoder->in_paste = false;
    }
}

static void tedit_input_append(TeditInputDecoder *decoder, uint8_t byte) {
    if (decoder->sequence_length < TEDIT_INPUT_SEQUENCE_CAPACITY) decoder->sequence[decoder->sequence_length++] = byte;
    else decoder->sequence_overflow = true;
}

/*
 * Extends a pending escape sequence. CSI and SS3 sequences always end at
 * their final byte (0x40-0x7e), so unknown keys and terminal replies are
 * discarded as one unknown event without eating later input. Returns false
 * when the byte aborted the sequence and must be decoded on its own.
 */
static bool tedit_input_sequence_byte(TeditInputDecoder *decoder, uint8_t byte) {
    uint8_t introducer;
    if (decoder->sequence_length == 1U) {
        if (byte == '[' || byte == 'O') { tedit_input_append(decoder, byte); return true; }
        if (byte == 0x1bU) { tedit_input_flush_sequence(decoder); return false; }
        tedit_input_append(decoder, byte); tedit_input_flush_sequence(decoder);
        return true;
    }
    introducer = decoder->sequence[1];
    if (byte >= 0x40U && byte <= 0x7eU) {
        /* Linux console F1-F5 are ESC [ [ A-E: the second '[' is a prefix, not a final byte. */
        if (introducer == '[' && byte == '[' && decoder->sequence_length == 2U) {
            tedit_input_append(decoder, byte); return true;
        }
        tedit_input_append(decoder, byte);
        if (decoder->sequence_overflow || !tedit_input_parse_sequence(decoder)) {
            tedit_input_key(decoder, TEDIT_KEY_UNKNOWN, 0U, 0);
        }
        tedit_input_reset_sequence(decoder);
        return true;
    }
    if (byte >= 0x20U && byte <= 0x3fU &&
        !(decoder->sequence_length == 3U && decoder->sequence[2] == '[')) {
        tedit_input_append(decoder, byte); return true;
    }
    tedit_input_key(decoder, TEDIT_KEY_UNKNOWN, 0U, 0);
    tedit_input_reset_sequence(decoder);
    return false;
}

void tedit_input_init(TeditInputDecoder *decoder) { if (decoder != NULL) memset(decoder, 0, sizeof(*decoder)); }

size_t tedit_input_feed(TeditInputDecoder *decoder, const uint8_t *data, size_t length) {
    size_t index;
    if (decoder == NULL || data == NULL) return 0U;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (tedit_input_free(decoder) < tedit_input_carry(decoder) + 1U) break;
        if (decoder->in_paste) { tedit_input_paste_byte(decoder, byte); continue; }
        if (decoder->sequence_length > 0U) {
            if (tedit_input_sequence_byte(decoder, byte)) {
                if (decoder->escape_pending) decoder->pending_since_ms = tedit_input_now_ms();
                continue;
            }
        }
        if (byte == 0x1bU) {
            decoder->sequence[0] = byte; decoder->sequence_length = 1U; decoder->sequence_overflow = false;
            decoder->escape_pending = true; decoder->pending_since_ms = tedit_input_now_ms();
        } else if (byte >= 0x20U && byte != 0x7fU) tedit_input_key(decoder, TEDIT_KEY_PRINTABLE, byte, 0);
        else if (byte == '\r' || byte == '\n') tedit_input_key(decoder, TEDIT_KEY_ENTER, 0U, 0);
        else if (byte == '\t') tedit_input_key(decoder, TEDIT_KEY_TAB, 0U, 0);
        else if (byte == 0x7fU) tedit_input_key(decoder, TEDIT_KEY_BACKSPACE, 0U, 0);
        else if (byte > 0U && byte < 0x20U) tedit_input_key(decoder, TEDIT_KEY_CONTROL, 0U, (int)byte);
        else tedit_input_key(decoder, TEDIT_KEY_UNKNOWN, byte, 0);
    }
    return index;
}

bool tedit_input_next(TeditInputDecoder *decoder, TeditInputEvent *event) {
    if (decoder == NULL || event == NULL || decoder->event_length == 0U) return false;
    *event = decoder->events[decoder->event_head]; decoder->event_head = (decoder->event_head + 1U) % TEDIT_INPUT_EVENT_CAPACITY; decoder->event_length--; return true;
}

void tedit_input_timeout(TeditInputDecoder *decoder) {
    if (decoder != NULL && decoder->escape_pending && tedit_input_free(decoder) > 0U) {
        tedit_input_flush_sequence(decoder);
    }
}

void tedit_input_expire(TeditInputDecoder *decoder, unsigned timeout_ms) {
    uint64_t now;
    if (decoder == NULL || !decoder->escape_pending) return;
    now = tedit_input_now_ms();
    if (timeout_ms == 0U || (now >= decoder->pending_since_ms && now - decoder->pending_since_ms >= timeout_ms)) {
        tedit_input_timeout(decoder);
    }
}
