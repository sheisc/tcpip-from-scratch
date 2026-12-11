// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_segment.h"
#include "wire.h"

enum
{
    FLAG_FIN = 0x01,
    FLAG_SYN = 0x02,
    FLAG_RST = 0x04,
    FLAG_ACK = 0x10,
};

bool tcp_segment_parse( tcp_segment* seg, const void* data, size_t len, uint32_t pseudo )
{
    inet_checksum c = checksum_make( pseudo );
    checksum_add( &c, data, len );
    if ( checksum_value( &c ) != 0 ) {
        return false;
    }

    parser r = parser_make( data, len );
    tcp_sender_message* s = &seg->message.sender;
    tcp_receiver_message* rx = &seg->message.receiver;

    seg->src_port = parse_u16( &r );
    seg->dst_port = parse_u16( &r );
    s->seqno = parse_u32( &r );
    rx->ackno = parse_u32( &r );
    const uint8_t data_offset = parse_u8( &r ) >> 4;
    const uint8_t flags = parse_u8( &r );
    rx->has_ackno = flags & FLAG_ACK;
    s->RST = rx->RST = flags & FLAG_RST;
    s->SYN = flags & FLAG_SYN;
    s->FIN = flags & FLAG_FIN;
    rx->window_size = parse_u16( &r );
    seg->cksum = parse_u16( &r );
    (void)parse_u16( &r ); /* urgent pointer */

    if ( r.error || data_offset < TCP_HEADER_LENGTH / 4 ) {
        return false;
    }
    parse_skip( &r, data_offset * 4 - TCP_HEADER_LENGTH ); /* options */
    if ( r.error ) {
        return false;
    }
    bytes_assign( &s->payload, r.p, r.len );
    return true;
}

void tcp_segment_serialize( const tcp_segment* seg, bytes* out )
{
    const tcp_sender_message* s = &seg->message.sender;
    const tcp_receiver_message* rx = &seg->message.receiver;

    put_u16( out, seg->src_port );
    put_u16( out, seg->dst_port );
    put_u32( out, s->seqno );
    put_u32( out, rx->has_ackno ? rx->ackno : 0 );
    put_u8( out, ( TCP_HEADER_LENGTH / 4 ) << 4 );
    put_u8( out,
            (uint8_t)( ( rx->has_ackno ? FLAG_ACK : 0 ) | ( s->RST || rx->RST ? FLAG_RST : 0 )
                       | ( s->SYN ? FLAG_SYN : 0 ) | ( s->FIN ? FLAG_FIN : 0 ) ) );
    put_u16( out, rx->window_size );
    put_u16( out, seg->cksum );
    put_u16( out, 0 ); /* urgent pointer */
    bytes_append( out, s->payload.data, s->payload.len );
}

void tcp_segment_compute_checksum( tcp_segment* seg, uint32_t pseudo )
{
    seg->cksum = 0;
    bytes b;
    bytes_init( &b );
    tcp_segment_serialize( seg, &b );
    inet_checksum c = checksum_make( pseudo );
    checksum_add( &c, b.data, b.len );
    seg->cksum = checksum_value( &c );
    bytes_free( &b );
}
