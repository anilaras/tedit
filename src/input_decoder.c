#include "tuicon/input.h"

#include <string.h>
#include <stdio.h>
#include <limits.h>

static void tuicon_input_push(TuiconInputDecoder *decoder, TuiconInputEvent event) {
    size_t index;
    if (decoder->event_length == TUICON_INPUT_EVENT_CAPACITY) return;
    index = (decoder->event_head + decoder->event_length) % TUICON_INPUT_EVENT_CAPACITY;
    decoder->events[index] = event;
    decoder->event_length++;
}

static void tuicon_input_key(TuiconInputDecoder *decoder, TuiconKey key, uint8_t byte, int control) {
    TuiconInputEvent event;
    memset(&event, 0, sizeof(event));
    event.type = TUICON_INPUT_KEY; event.key = key; event.byte = byte; event.control = control;
    if (key == TUICON_KEY_PRINTABLE || key == TUICON_KEY_PASTE) {
        event.text[0] = byte; event.text_length = 1U; event.codepoint = byte;
    }
    tuicon_input_push(decoder, event);
}

static void tuicon_input_key_with_modifiers(TuiconInputDecoder *decoder, TuiconKey key, unsigned modifiers) {
    TuiconInputEvent event;
    memset(&event, 0, sizeof(event));
    event.type = TUICON_INPUT_KEY; event.key = key; event.modifiers = modifiers;
    tuicon_input_push(decoder, event);
}

static size_t tuicon_input_encode_utf8(uint32_t value, uint8_t output[4]) {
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

static TuiconKey tuicon_input_functional_codepoint(uint32_t value) {
    switch (value) {
    case 9U: case 57346U: return TUICON_KEY_TAB;
    case 13U: case 57345U: return TUICON_KEY_ENTER;
    case 27U: case 57344U: return TUICON_KEY_ESCAPE;
    case 127U: case 57347U: return TUICON_KEY_BACKSPACE;
    case 57348U: return TUICON_KEY_INSERT;
    case 57349U: return TUICON_KEY_DELETE;
    case 57350U: return TUICON_KEY_LEFT;
    case 57351U: return TUICON_KEY_RIGHT;
    case 57352U: return TUICON_KEY_UP;
    case 57353U: return TUICON_KEY_DOWN;
    case 57354U: return TUICON_KEY_PAGE_UP;
    case 57355U: return TUICON_KEY_PAGE_DOWN;
    case 57356U: return TUICON_KEY_HOME;
    case 57357U: return TUICON_KEY_END;
    case 57364U: return TUICON_KEY_F1;
    case 57365U: return TUICON_KEY_F2;
    case 57366U: return TUICON_KEY_F3;
    case 57367U: return TUICON_KEY_F4;
    case 57368U: return TUICON_KEY_F5;
    case 57369U: return TUICON_KEY_F6;
    case 57370U: return TUICON_KEY_F7;
    case 57371U: return TUICON_KEY_F8;
    case 57372U: return TUICON_KEY_F9;
    case 57373U: return TUICON_KEY_F10;
    case 57374U: return TUICON_KEY_F11;
    case 57375U: return TUICON_KEY_F12;
    default: return TUICON_KEY_UNKNOWN;
    }
}

static void tuicon_input_codepoint(TuiconInputDecoder *decoder, uint32_t value,
                                   unsigned modifiers) {
    TuiconInputEvent event;
    TuiconKey functional = tuicon_input_functional_codepoint(value);
    memset(&event, 0, sizeof(event));
    event.type = TUICON_INPUT_KEY; event.modifiers = modifiers;
    if ((modifiers & TUICON_MODIFIER_CTRL) != 0U && value <= 0x7fU) {
        uint32_t upper = value >= (uint32_t)'a' && value <= (uint32_t)'z' ?
                         value - ((uint32_t)'a' - (uint32_t)'A') : value;
        if (upper >= (uint32_t)'@' && upper <= (uint32_t)'_') {
            event.key = TUICON_KEY_CONTROL;
            event.control = (int)(upper & 0x1fU);
            tuicon_input_push(decoder, event); return;
        }
    }
    if (functional != TUICON_KEY_UNKNOWN) {
        event.key = functional; tuicon_input_push(decoder, event); return;
    }
    event.text_length = (uint8_t)tuicon_input_encode_utf8(value, event.text);
    if (event.text_length == 0U) {
        event.key = TUICON_KEY_UNKNOWN;
    } else {
        event.key = TUICON_KEY_PRINTABLE; event.byte = event.text[0];
        event.codepoint = value;
    }
    tuicon_input_push(decoder, event);
}

static bool tuicon_input_sequence_is(const TuiconInputDecoder *decoder, const char *sequence) {
    size_t length = strlen(sequence);
    return decoder->sequence_length == length && memcmp(decoder->sequence, sequence, length) == 0;
}

static bool tuicon_input_sequence_prefix(const TuiconInputDecoder *decoder, const char *sequence) {
    size_t length = strlen(sequence);
    return decoder->sequence_length <= length && memcmp(decoder->sequence, sequence, decoder->sequence_length) == 0;
}

static void tuicon_input_mouse(TuiconInputDecoder *decoder) {
    unsigned button = 0U, x = 0U, y = 0U;
    char suffix = '\0';
    TuiconInputEvent event;
    if (sscanf((const char *)decoder->sequence, "\033[<%u;%u;%u%c", &button, &x, &y, &suffix) != 4 ||
        (suffix != 'M' && suffix != 'm') || x == 0U || y == 0U || x > 10000U || y > 10000U) {
        tuicon_input_key(decoder, TUICON_KEY_UNKNOWN, 0U, 0);
        return;
    }
    memset(&event, 0, sizeof(event));
    event.type = TUICON_INPUT_MOUSE; event.mouse_x = (int)(x - 1U); event.mouse_y = (int)(y - 1U);
    event.mouse_pressed = suffix == 'M'; event.mouse_button = (int)(button & 3U);
    event.mouse_wheel = (button & 64U) != 0U;
    event.mouse_motion = (button & 32U) != 0U;
    tuicon_input_push(decoder, event);
}

static unsigned tuicon_input_modifiers(unsigned value) {
    unsigned encoded = value > 0U ? value - 1U : 0U;
    unsigned modifiers = TUICON_MODIFIER_NONE;
    if ((encoded & 1U) != 0U) modifiers |= TUICON_MODIFIER_SHIFT;
    if ((encoded & 2U) != 0U) modifiers |= TUICON_MODIFIER_ALT;
    if ((encoded & 4U) != 0U) modifiers |= TUICON_MODIFIER_CTRL;
    return modifiers;
}

static TuiconKey tuicon_input_tilde_key(unsigned parameter) {
    switch (parameter) {
    case 2U: return TUICON_KEY_INSERT;
    case 3U: return TUICON_KEY_DELETE;
    case 5U: return TUICON_KEY_PAGE_UP;
    case 6U: return TUICON_KEY_PAGE_DOWN;
    case 11U: return TUICON_KEY_F1;
    case 12U: return TUICON_KEY_F2;
    case 13U: return TUICON_KEY_F3;
    case 14U: return TUICON_KEY_F4;
    case 15U: return TUICON_KEY_F5;
    case 17U: return TUICON_KEY_F6;
    case 18U: return TUICON_KEY_F7;
    case 19U: return TUICON_KEY_F8;
    case 20U: return TUICON_KEY_F9;
    case 21U: return TUICON_KEY_F10;
    case 23U: return TUICON_KEY_F11;
    case 24U: return TUICON_KEY_F12;
    default: return TUICON_KEY_UNKNOWN;
    }
}

static bool tuicon_input_csi_key(TuiconInputDecoder *decoder) {
    unsigned parameters[3] = { 0U, 0U, 0U };
    size_t index = 2U, parameter_count = 1U;
    uint8_t final;
    TuiconKey key = TUICON_KEY_UNKNOWN;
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
        tuicon_input_codepoint(
            decoder, parameters[0],
            parameter_count > 1U ?
            tuicon_input_modifiers(parameters[1]) : TUICON_MODIFIER_NONE);
        return true;
    }
    if (final == '~' && parameter_count == 3U &&
        parameters[0] == 27U && parameters[2] > 0U) {
        tuicon_input_codepoint(decoder, parameters[2],
                               tuicon_input_modifiers(parameters[1]));
        return true;
    }
    switch (final) {
    case 'A': key = TUICON_KEY_UP; break;
    case 'B': key = TUICON_KEY_DOWN; break;
    case 'C': key = TUICON_KEY_RIGHT; break;
    case 'D': key = TUICON_KEY_LEFT; break;
    case 'H': key = TUICON_KEY_HOME; break;
    case 'F': key = TUICON_KEY_END; break;
    case 'P': key = TUICON_KEY_F1; break;
    case 'Q': key = TUICON_KEY_F2; break;
    case 'R': key = TUICON_KEY_F3; break;
    case 'S': key = TUICON_KEY_F4; break;
    case '~': key = tuicon_input_tilde_key(parameters[0]); break;
    default: return false;
    }
    if (key == TUICON_KEY_UNKNOWN) return false;
    tuicon_input_key_with_modifiers(decoder, key,
                                    parameter_count > 1U ? tuicon_input_modifiers(parameters[1]) : TUICON_MODIFIER_NONE);
    return true;
}

static bool tuicon_input_parse_sequence(TuiconInputDecoder *decoder) {
    if (tuicon_input_csi_key(decoder)) return true;
    if (tuicon_input_sequence_is(decoder, "\033[A")) { tuicon_input_key(decoder, TUICON_KEY_UP, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[B")) { tuicon_input_key(decoder, TUICON_KEY_DOWN, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[C")) { tuicon_input_key(decoder, TUICON_KEY_RIGHT, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[D")) { tuicon_input_key(decoder, TUICON_KEY_LEFT, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[H") || tuicon_input_sequence_is(decoder, "\033OH")) { tuicon_input_key(decoder, TUICON_KEY_HOME, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[F") || tuicon_input_sequence_is(decoder, "\033OF")) { tuicon_input_key(decoder, TUICON_KEY_END, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[5~")) { tuicon_input_key(decoder, TUICON_KEY_PAGE_UP, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[6~")) { tuicon_input_key(decoder, TUICON_KEY_PAGE_DOWN, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[3~")) { tuicon_input_key(decoder, TUICON_KEY_DELETE, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[Z")) { tuicon_input_key(decoder, TUICON_KEY_SHIFT_TAB, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033OP") || tuicon_input_sequence_is(decoder, "\033[11~") || tuicon_input_sequence_is(decoder, "\033[[A")) { tuicon_input_key(decoder, TUICON_KEY_F1, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033OQ") || tuicon_input_sequence_is(decoder, "\033[12~") || tuicon_input_sequence_is(decoder, "\033[[B")) { tuicon_input_key(decoder, TUICON_KEY_F2, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033OR") || tuicon_input_sequence_is(decoder, "\033[13~") || tuicon_input_sequence_is(decoder, "\033[[C")) { tuicon_input_key(decoder, TUICON_KEY_F3, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033OS") || tuicon_input_sequence_is(decoder, "\033[14~") || tuicon_input_sequence_is(decoder, "\033[[D")) { tuicon_input_key(decoder, TUICON_KEY_F4, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[15~") || tuicon_input_sequence_is(decoder, "\033[[E")) { tuicon_input_key(decoder, TUICON_KEY_F5, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[17~")) { tuicon_input_key(decoder, TUICON_KEY_F6, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[18~")) { tuicon_input_key(decoder, TUICON_KEY_F7, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[19~")) { tuicon_input_key(decoder, TUICON_KEY_F8, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[20~")) { tuicon_input_key(decoder, TUICON_KEY_F9, 0U, 0); return true; }
    if (tuicon_input_sequence_is(decoder, "\033[200~")) { decoder->in_paste = true; return true; }
    if (decoder->sequence_length >= 6U && decoder->sequence[0] == 0x1bU && decoder->sequence[1] == '[' && decoder->sequence[2] == '<' &&
        (decoder->sequence[decoder->sequence_length - 1U] == 'M' || decoder->sequence[decoder->sequence_length - 1U] == 'm')) {
        decoder->sequence[decoder->sequence_length] = '\0'; tuicon_input_mouse(decoder); return true;
    }
    return false;
}

static bool tuicon_input_is_known_prefix(const TuiconInputDecoder *decoder) {
    static const char *const sequences[] = { "\033[A", "\033[B", "\033[C", "\033[D", "\033[H", "\033[F", "\033OH", "\033OF", "\033[3~", "\033[5~", "\033[6~", "\033[Z", "\033OP", "\033OQ", "\033OR", "\033OS", "\033[11~", "\033[12~", "\033[13~", "\033[14~", "\033[15~", "\033[17~", "\033[18~", "\033[19~", "\033[20~", "\033[[A", "\033[[B", "\033[[C", "\033[[D", "\033[[E", "\033[200~" };
    size_t index;
    if (decoder->sequence_length >= 2U && decoder->sequence[0] == 0x1bU && decoder->sequence[1] == '[') return true;
    for (index = 0U; index < sizeof(sequences) / sizeof(sequences[0]); index++) if (tuicon_input_sequence_prefix(decoder, sequences[index])) return true;
    return false;
}

static void tuicon_input_flush_sequence(TuiconInputDecoder *decoder) {
    if (decoder->sequence_length == 1U && decoder->sequence[0] == 0x1bU) tuicon_input_key(decoder, TUICON_KEY_ESCAPE, 0U, 0);
    else if (!tuicon_input_parse_sequence(decoder)) tuicon_input_key(decoder, TUICON_KEY_UNKNOWN, 0U, 0);
    decoder->sequence_length = 0U; decoder->escape_pending = false;
}

void tuicon_input_init(TuiconInputDecoder *decoder) { if (decoder != NULL) memset(decoder, 0, sizeof(*decoder)); }

void tuicon_input_feed(TuiconInputDecoder *decoder, const uint8_t *data, size_t length) {
    size_t index;
    if (decoder == NULL || data == NULL) return;
    for (index = 0U; index < length; index++) {
        uint8_t byte = data[index];
        if (decoder->in_paste) {
            static const uint8_t end[] = { 0x1bU, '[', '2', '0', '1', '~' };
            if (decoder->sequence_length < TUICON_INPUT_SEQUENCE_CAPACITY - 1U) decoder->sequence[decoder->sequence_length++] = byte;
            if (decoder->sequence_length >= sizeof(end) && memcmp(decoder->sequence + decoder->sequence_length - sizeof(end), end, sizeof(end)) == 0) {
                size_t bytes = decoder->sequence_length - sizeof(end); size_t paste_index;
                for (paste_index = 0U; paste_index < bytes; paste_index++) tuicon_input_key(decoder, TUICON_KEY_PASTE, decoder->sequence[paste_index], 0);
                decoder->sequence_length = 0U; decoder->in_paste = false;
            } else if (decoder->sequence_length == TUICON_INPUT_SEQUENCE_CAPACITY - 1U) {
                size_t paste_index;
                for (paste_index = 0U; paste_index < decoder->sequence_length; paste_index++) tuicon_input_key(decoder, TUICON_KEY_PASTE, decoder->sequence[paste_index], 0);
                decoder->sequence_length = 0U;
            }
            continue;
        }
        if (decoder->sequence_length > 0U || byte == 0x1bU) {
            if (decoder->sequence_length == TUICON_INPUT_SEQUENCE_CAPACITY - 1U) tuicon_input_flush_sequence(decoder);
            decoder->sequence[decoder->sequence_length++] = byte; decoder->escape_pending = true;
            if (tuicon_input_parse_sequence(decoder)) { decoder->sequence_length = 0U; decoder->escape_pending = false; }
            else if (!tuicon_input_is_known_prefix(decoder)) tuicon_input_flush_sequence(decoder);
            continue;
        }
        if (byte >= 0x20U && byte != 0x7fU) tuicon_input_key(decoder, TUICON_KEY_PRINTABLE, byte, 0);
        else if (byte == '\r' || byte == '\n') tuicon_input_key(decoder, TUICON_KEY_ENTER, 0U, 0);
        else if (byte == '\t') tuicon_input_key(decoder, TUICON_KEY_TAB, 0U, 0);
        else if (byte == 0x7fU) tuicon_input_key(decoder, TUICON_KEY_BACKSPACE, 0U, 0);
        else if (byte > 0U && byte < 0x20U) tuicon_input_key(decoder, TUICON_KEY_CONTROL, 0U, (int)byte);
        else tuicon_input_key(decoder, TUICON_KEY_UNKNOWN, byte, 0);
    }
}

bool tuicon_input_next(TuiconInputDecoder *decoder, TuiconInputEvent *event) {
    if (decoder == NULL || event == NULL || decoder->event_length == 0U) return false;
    *event = decoder->events[decoder->event_head]; decoder->event_head = (decoder->event_head + 1U) % TUICON_INPUT_EVENT_CAPACITY; decoder->event_length--; return true;
}

void tuicon_input_timeout(TuiconInputDecoder *decoder) { if (decoder != NULL && decoder->escape_pending) tuicon_input_flush_sequence(decoder); }
