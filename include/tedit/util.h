#ifndef TEDIT_UTIL_H
#define TEDIT_UTIL_H

#include <stdbool.h>
#include <stddef.h>

bool tedit_size_multiply(size_t left, size_t right, size_t *result);
size_t tedit_clamp_size(size_t value, size_t low, size_t high);
void tedit_error_message(char *destination, size_t capacity, const char *prefix, int error_number);

#endif
