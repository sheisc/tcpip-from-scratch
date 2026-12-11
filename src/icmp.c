// SPDX-License-Identifier: GPL-2.0-only
#include "icmp.h"
#include "wire.h"

/* The ICMP checksum covers the whole ICMP message. */
static bool checksum_ok( const bytes* msg )
{
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, msg->data, msg->len );
    return checksum_value( &c ) == 0;
}

static void set_checksum( bytes* msg )
{
    msg->data[2] = msg->data[3] = 0;
    inet_checksum c = checksum_make( 0 );
    checksum_add( &c, msg->data, msg->len );
    const uint16_t sum = checksum_value( &c );
    msg->data[2] = (uint8_t)( sum >> 8 );
    msg->data[3] = (uint8_t)sum;
}

static void finish_ip( ipv4_datagram* d, uint32_t src, uint32_t dst )
{
    d->header = ipv4_header_default();
    d->header.proto = IPV4_PROTO_ICMP;
    d->header.ttl = 64;
    d->header.src = src;
    d->header.dst = dst;
    d->header.len = (uint16_t)( IPV4_HEADER_LENGTH + d->payload.len );
    ipv4_compute_checksum( &d->header );
}

bool icmp_make_echo_reply( const ipv4_datagram* request, ipv4_datagram* reply )
{
    const bytes* p = &request->payload;
    if ( request->header.proto != IPV4_PROTO_ICMP || p->len < ICMP_HEADER_LENGTH || p->data[0] != ICMP_ECHO_REQUEST
         || p->data[1] != 0 || !checksum_ok( p ) ) {
        return false;
    }

    /* Same message with type 0 and a new checksum: identifier, sequence and data echoed back. */
    bytes_copy( &reply->payload, p );
    reply->payload.data[0] = ICMP_ECHO_REPLY;
    set_checksum( &reply->payload );
    finish_ip( reply, request->header.dst, request->header.src );
    return true;
}

void icmp_make_echo_request( uint32_t src,
                             uint32_t dst,
                             uint16_t id,
                             uint16_t seq,
                             const void* data,
                             size_t len,
                             ipv4_datagram* d )
{
    bytes_clear( &d->payload );
    put_u8( &d->payload, ICMP_ECHO_REQUEST );
    put_u8( &d->payload, 0 );  /* code */
    put_u16( &d->payload, 0 ); /* checksum, filled in below */
    put_u16( &d->payload, id );
    put_u16( &d->payload, seq );
    bytes_append( &d->payload, data, len );
    set_checksum( &d->payload );
    finish_ip( d, src, dst );
}

bool icmp_parse_echo_reply( const ipv4_datagram* d, uint16_t* id, uint16_t* seq, const uint8_t** data, size_t* len )
{
    const bytes* p = &d->payload;
    if ( d->header.proto != IPV4_PROTO_ICMP || p->len < ICMP_HEADER_LENGTH || p->data[0] != ICMP_ECHO_REPLY
         || p->data[1] != 0 || !checksum_ok( p ) ) {
        return false;
    }
    if ( id ) {
        *id = (uint16_t)( p->data[4] << 8 | p->data[5] );
    }
    if ( seq ) {
        *seq = (uint16_t)( p->data[6] << 8 | p->data[7] );
    }
    if ( data ) {
        *data = p->data + ICMP_HEADER_LENGTH;
    }
    if ( len ) {
        *len = p->len - ICMP_HEADER_LENGTH;
    }
    return true;
}
