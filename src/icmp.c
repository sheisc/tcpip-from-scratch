// SPDX-License-Identifier: GPL-2.0-only
#include "icmp.h"
#include "util.h"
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

bool icmp_parse_error( const ipv4_datagram* d, icmp_error* e )
{
    const bytes* p = &d->payload;
    if ( d->header.proto != IPV4_PROTO_ICMP || p->len < ICMP_HEADER_LENGTH + IPV4_HEADER_LENGTH + 8
         || ( p->data[0] != ICMP_TIME_EXCEEDED && p->data[0] != ICMP_DEST_UNREACHABLE ) || !checksum_ok( p ) ) {
        return false;
    }
    const uint8_t* q = p->data + ICMP_HEADER_LENGTH;
    const size_t qlen = p->len - ICMP_HEADER_LENGTH;
    const size_t ihl = (size_t)( q[0] & 0x0f ) * 4;
    if ( ( q[0] >> 4 ) != 4 || ihl < IPV4_HEADER_LENGTH || qlen < ihl + 8 ) {
        return false;
    }
    /* Parse the quoted header by hand: routers may have shortened the quoted datagram, so the
     * total-length field need not match what we have, and ipv4_datagram_parse would refuse it. */
    e->type = p->data[0];
    e->code = p->data[1];
    ipv4_header* h = &e->orig;
    h->ver = 4;
    h->hlen = (uint8_t)( ihl / 4 );
    h->tos = q[1];
    h->len = (uint16_t)( q[2] << 8 | q[3] );
    h->id = (uint16_t)( q[4] << 8 | q[5] );
    h->df = ( q[6] & 0x40 ) != 0;
    h->mf = ( q[6] & 0x20 ) != 0;
    h->offset = (uint16_t)( ( q[6] & 0x1f ) << 8 | q[7] );
    h->ttl = q[8];
    h->proto = q[9];
    h->cksum = (uint16_t)( q[10] << 8 | q[11] );
    h->src = (uint32_t)q[12] << 24 | (uint32_t)q[13] << 16 | (uint32_t)q[14] << 8 | q[15];
    h->dst = (uint32_t)q[16] << 24 | (uint32_t)q[17] << 16 | (uint32_t)q[18] << 8 | q[19];
    e->orig_data = q + ihl;
    e->orig_len = qlen - ihl;
    return true;
}

void icmp_make_error( uint32_t src, uint8_t type, uint8_t code, const ipv4_datagram* orig, ipv4_datagram* d )
{
    bytes_clear( &d->payload );
    put_u8( &d->payload, type );
    put_u8( &d->payload, code );
    put_u16( &d->payload, 0 ); /* checksum */
    put_u32( &d->payload, 0 ); /* unused */
    bytes quoted;
    bytes_init( &quoted );
    ipv4_datagram_serialize( orig, &quoted );
    const size_t n = MIN( quoted.len, (size_t)orig->header.hlen * 4 + 8 );
    bytes_append( &d->payload, quoted.data, n );
    bytes_free( &quoted );
    set_checksum( &d->payload );
    finish_ip( d, src, orig->header.src );
}
