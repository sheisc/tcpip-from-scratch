// SPDX-License-Identifier: GPL-2.0-only
#include "router.h"
#include "igmp.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>

void router_init( router* r )
{
    *r = (router){ 0 };
}

void router_free( router* r )
{
    free( r->interfaces );
    free( r->routes );
}

size_t router_add_interface( router* r, network_interface* iface )
{
    r->interfaces = xrealloc( r->interfaces, ( r->n_interfaces + 1 ) * sizeof *r->interfaces );
    r->interfaces[r->n_interfaces] = iface;
    return r->n_interfaces++;
}

void router_add_route( router* r,
                       uint32_t prefix,
                       uint8_t prefix_length,
                       bool has_next_hop,
                       uint32_t next_hop,
                       size_t interface_num )
{
    char prefix_str[16];
    snprintf( prefix_str, sizeof prefix_str, "%s", ip_to_string( prefix ) );
    fprintf( stderr,
             "DEBUG: adding route %s/%u => %s on interface %zu\n",
             prefix_str,
             prefix_length,
             has_next_hop ? ip_to_string( next_hop ) : "(direct)",
             interface_num );

    r->routes = xrealloc( r->routes, ( r->n_routes + 1 ) * sizeof *r->routes );
    r->routes[r->n_routes++] = (route){ prefix, prefix_length, has_next_hop, next_hop, interface_num };
}

/* The longest-prefix route matching dst, or NULL. */
static const route* match( const router* r, uint32_t dst )
{
    const route* best = NULL;
    for ( size_t i = 0; i < r->n_routes; ++i ) {
        const route* rt = &r->routes[i];
        const uint32_t mask = rt->prefix_length == 0 ? 0 : UINT32_MAX << ( 32 - rt->prefix_length );
        if ( ( dst & mask ) == ( rt->prefix & mask ) && ( !best || rt->prefix_length > best->prefix_length ) ) {
            best = rt;
        }
    }
    return best;
}

void router_route( router* r )
{
    ipv4_datagram d;
    ipv4_datagram_init( &d );

    for ( size_t i = 0; i < r->n_interfaces; ++i ) {
        while ( nic_pop_received( r->interfaces[i], &d ) ) {
            if ( d.header.ttl <= 1 ) {
                continue; /* TTL would reach zero: drop */
            }
            if ( d.header.dst == IP_LIMITED_BROADCAST || ip_is_multicast( d.header.dst ) ) {
                continue; /* broadcasts stay on their link; we don't do multicast routing */
            }
            const route* rt = match( r, d.header.dst );
            if ( !rt ) {
                continue; /* no route: drop */
            }
            --d.header.ttl;
            ipv4_compute_checksum( &d.header );
            const uint32_t next_hop = rt->has_next_hop ? rt->next_hop : d.header.dst;
            nic_send_datagram( r->interfaces[rt->interface_num], &d, next_hop );
        }
    }
    ipv4_datagram_free( &d );
}
