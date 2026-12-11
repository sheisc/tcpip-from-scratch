/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/* Router: forwards datagrams between its NetworkInterfaces using longest-prefix match. */

#include "network_interface.h"

typedef struct
{
    uint32_t prefix;
    uint8_t prefix_length;
    bool has_next_hop; /* false: network is directly attached, next hop = final destination */
    uint32_t next_hop;
    size_t interface_num;
} route;

typedef struct
{
    network_interface** interfaces; /* not owned */
    size_t n_interfaces;
    route* routes;
    size_t n_routes;
} router;

void router_init( router* r );
void router_free( router* r );

/* Returns the index of the new interface. */
size_t router_add_interface( router* r, network_interface* iface );
void router_add_route( router* r,
                       uint32_t prefix,
                       uint8_t prefix_length,
                       bool has_next_hop,
                       uint32_t next_hop,
                       size_t interface_num );

/* Route every datagram waiting on every interface. */
void router_route( router* r );
