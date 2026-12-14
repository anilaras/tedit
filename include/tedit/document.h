#ifndef TEDIT_DOCUMENT_H
#define TEDIT_DOCUMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TEDIT_DOCUMENT_DEFAULT_MAX_BYTES = 512U * 1024U * 1024U,
    TEDIT_DOCUMENT_DEFAULT_UNDO_BYTES = 64U * 1024U * 1024U,
    TEDIT_DOCUMENT_PIECE_BYTES = 16U * 1024U
};

typedef enum TeditDocumentSource {
    TEDIT_DOCUMENT_ORIGINAL,
    TEDIT_DOCUMENT_ADDED
} TeditDocumentSource;

typedef struct TeditDocumentPiece {
    TeditDocumentSource source;
    size_t offset;
    size_t length;
    size_t newline_count;
    /* Index maintained by every edit: where the piece starts in the document
     * and how many line breaks end before it.  Pieces are at most
     * TEDIT_DOCUMENT_PIECE_BYTES long, so a lookup is a binary search plus a
     * bounded scan. */
    size_t logical_offset;
    size_t lines_before;
} TeditDocumentPiece;

typedef struct TeditDocumentEdit {
    size_t offset;
    uint8_t *before;
    size_t before_length;
    uint8_t *after;
    size_t after_length;
    uint64_t state_before;
    uint64_t state_after;
} TeditDocumentEdit;

typedef struct TeditDocument {
    uint8_t *original;
    size_t original_length;
    uint8_t *added;
    size_t added_length;
    size_t added_capacity;
    TeditDocumentPiece *pieces;
    size_t piece_count;
    size_t piece_capacity;
    size_t length;
    size_t newline_count;
    TeditDocumentEdit *history;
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
    /* Lowest offset changed since a consumer last reset it to SIZE_MAX.  The
     * syntax cache uses it to keep the lexer state of unchanged lines. */
    size_t edit_low;
} TeditDocument;

void tedit_document_init(TeditDocument *document, size_t max_bytes, size_t undo_limit);
void tedit_document_destroy(TeditDocument *document);
bool tedit_document_set(TeditDocument *document, const uint8_t *data, size_t length);
bool tedit_document_replace(TeditDocument *document, size_t offset, size_t remove_length,
                             const uint8_t *data, size_t data_length);
bool tedit_document_insert(TeditDocument *document, size_t offset,
                            const uint8_t *data, size_t length);
bool tedit_document_delete(TeditDocument *document, size_t offset, size_t length);
bool tedit_document_undo(TeditDocument *document);
bool tedit_document_redo(TeditDocument *document);
bool tedit_document_can_undo(const TeditDocument *document);
bool tedit_document_can_redo(const TeditDocument *document);
bool tedit_document_is_dirty(const TeditDocument *document);
void tedit_document_mark_clean(TeditDocument *document);
void tedit_document_mark_dirty(TeditDocument *document);
size_t tedit_document_length(const TeditDocument *document);
size_t tedit_document_line_count(const TeditDocument *document);
size_t tedit_document_copy(const TeditDocument *document, size_t offset,
                            uint8_t *destination, size_t length);
bool tedit_document_byte_at(const TeditDocument *document, size_t offset, uint8_t *value);
size_t tedit_document_line_start(const TeditDocument *document, size_t line);
size_t tedit_document_line_end(const TeditDocument *document, size_t line);
void tedit_document_offset_position(const TeditDocument *document, size_t offset,
                                     size_t *line, size_t *column);

#endif
