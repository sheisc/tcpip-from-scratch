/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* Name and port lookup (getaddrinfo). Results are in host byte order. */

#include <stdbool.h>
#include <stdint.h>

/* host: name or dotted quad ("0" means 0.0.0.0). service: port number or name like "http".
 * Either output pointer may be NULL. Returns false (and prints why) on failure. */
bool resolve_address( const char* host, const char* service, uint32_t* ip, uint16_t* port );

/* Parse "a.b.c.d:port". Returns false on failure. */
bool parse_ip_port( const char* str, uint32_t* ip, uint16_t* port );
