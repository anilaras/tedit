#include "tedit/util.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

bool tedit_size_multiply(size_t left, size_t right, size_t *result) {
    if (result == NULL || (right != 0U && left > SIZE_MAX / right)) {
        return false;
    }
    *result = left * right;
    return true;
}

size_t tedit_clamp_size(size_t value, size_t low, size_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

void tedit_error_message(char *destination, size_t capacity, const char *prefix, int error_number) {
    const char *message = strerror(error_number);
    if (destination == NULL || capacity == 0U) return;
    (void)snprintf(destination, capacity, "%s: %s", prefix, message);
}
