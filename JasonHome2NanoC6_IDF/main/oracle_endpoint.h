#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Public, product-bound signed endpoint discovery. Never handles credentials. */
bool jh2_endpoint_get(char *out,size_t capacity);
uint64_t jh2_endpoint_revision(void);
void jh2_endpoint_start(void);
