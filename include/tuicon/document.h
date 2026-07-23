#ifndef TUICON_DOCUMENT_H
#define TUICON_DOCUMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TUICON_DOCUMENT_DEFAULT_MAX_BYTES = 512U * 1024U * 1024U,
    TUICON_DOCUMENT_DEFAULT_UNDO_BYTES = 64U * 1024U * 1024U
};

typedef enum TuiconDocumentSource {
    TUICON_DOCUMENT_ORIGINAL,
    TUICON_DOCUMENT_ADDED
} TuiconDocumentSource;

typedef struct TuiconDocumentPiece {
    TuiconDocumentSource source;
    size_t offset;
    size_t length;
    size_t newline_count;
} TuiconDocumentPiece;

typedef struct TuiconDocumentEdit {
    size_t offset;
    uint8_t *before;
    size_t before_length;
    uint8_t *after;
    size_t after_length;
    uint64_t state_before;
    uint64_t state_after;
} TuiconDocumentEdit;

typedef struct TuiconDocument {
    uint8_t *original;
    size_t original_length;
    uint8_t *added;
    size_t added_length;
    size_t added_capacity;
    TuiconDocumentPiece *pieces;
    size_t piece_count;
    size_t piece_capacity;
    size_t length;
    size_t newline_count;
    TuiconDocumentEdit *history;
    size_t history_count;
    size_t history_index;
    size_t history_capacity;
    size_t history_bytes;
    size_t max_bytes;
    size_t undo_limit;
    uint64_t current_state;
    uint64_t clean_state;
    uint64_t next_state;
    bool undo_truncated;
} TuiconDocument;

void tuicon_document_init(TuiconDocument *document, size_t max_bytes, size_t undo_limit);
void tuicon_document_destroy(TuiconDocument *document);
bool tuicon_document_set(TuiconDocument *document, const uint8_t *data, size_t length);
bool tuicon_document_replace(TuiconDocument *document, size_t offset, size_t remove_length,
                             const uint8_t *data, size_t data_length);
bool tuicon_document_insert(TuiconDocument *document, size_t offset,
                            const uint8_t *data, size_t length);
bool tuicon_document_delete(TuiconDocument *document, size_t offset, size_t length);
bool tuicon_document_undo(TuiconDocument *document);
bool tuicon_document_redo(TuiconDocument *document);
bool tuicon_document_can_undo(const TuiconDocument *document);
bool tuicon_document_can_redo(const TuiconDocument *document);
bool tuicon_document_is_dirty(const TuiconDocument *document);
void tuicon_document_mark_clean(TuiconDocument *document);
void tuicon_document_mark_dirty(TuiconDocument *document);
size_t tuicon_document_length(const TuiconDocument *document);
size_t tuicon_document_line_count(const TuiconDocument *document);
size_t tuicon_document_copy(const TuiconDocument *document, size_t offset,
                            uint8_t *destination, size_t length);
bool tuicon_document_byte_at(const TuiconDocument *document, size_t offset, uint8_t *value);
size_t tuicon_document_line_start(const TuiconDocument *document, size_t line);
size_t tuicon_document_line_end(const TuiconDocument *document, size_t line);
void tuicon_document_offset_position(const TuiconDocument *document, size_t offset,
                                     size_t *line, size_t *column);

#endif
