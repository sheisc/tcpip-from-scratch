// SPDX-License-Identifier: GPL-2.0-only
#include "address.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>

bool resolve_address( const char* host, const char* service, uint32_t* ip, uint16_t* port )
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_flags = AI_NUMERICSERV };
    struct addrinfo* res = NULL;

    /* allow service names like "http" as well as numbers */
    if ( service && ( service[0] < '0' || service[0] > '9' ) ) {
        hints.ai_flags = 0;
    }
    const int err = getaddrinfo( host, service, &hints, &res );
    if ( err != 0 || !res ) {
        fprintf( stderr, "getaddrinfo(%s, %s): %s\n", host, service ? service : "", gai_strerror( err ) );
        return false;
    }
    const struct sockaddr_in* sin = (const struct sockaddr_in*)res->ai_addr;
    if ( ip ) {
        *ip = ntohl( sin->sin_addr.s_addr );
    }
    if ( port ) {
        *port = ntohs( sin->sin_port );
    }
    freeaddrinfo( res );
    return true;
}

bool parse_ip_port( const char* str, uint32_t* ip, uint16_t* port )
{
    char host[256];
    const char* colon = strrchr( str, ':' );
    if ( !colon || (size_t)( colon - str ) >= sizeof host ) {
        fprintf( stderr, "could not parse IP:port from \"%s\"\n", str );
        return false;
    }
    memcpy( host, str, (size_t)( colon - str ) );
    host[colon - str] = '\0';
    return resolve_address( host, colon + 1, ip, port );
}
