// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_segment.h"
#include "util.h"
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
    /* options: we use MSS (kind 2) and window scale (kind 3); others (SACK, timestamps, ...)
     * are skipped */
    s->opt_mss = 0;
    s->opt_has_wscale = false;
    size_t optlen = data_offset * 4 - TCP_HEADER_LENGTH;
    if ( r.error || optlen > r.len ) {
        return false;
    }
    const uint8_t* o = r.p;
    for ( size_t i = 0; i < optlen; ) {
        const uint8_t kind = o[i];
        if ( kind == 0 ) { /* end of options */
            break;
        }
        if ( kind == 1 ) { /* no-operation (padding) */
            ++i;
            continue;
        }
        if ( i + 1 >= optlen || o[i + 1] < 2 || i + o[i + 1] > optlen ) {
            return false; /* malformed option */
        }
        if ( kind == 2 && o[i + 1] == 4 ) {
            s->opt_mss = (uint16_t)( o[i + 2] << 8 | o[i + 3] );
        } else if ( kind == 3 && o[i + 1] == 3 ) {
            s->opt_has_wscale = true;
            s->opt_wscale = MIN( o[i + 2], TCP_MAX_WSCALE ); /* RFC 7323: treat larger as 14 */
        }
        i += o[i + 1];
    }
    parse_skip( &r, optlen );
    bytes_assign( &s->payload, r.p, r.len );
    return true;
}

size_t tcp_segment_options_length( const tcp_segment* seg )
{
    const tcp_sender_message* s = &seg->message.sender;
    if ( !s->SYN ) {
        return 0; /* options are sent on SYN segments only */
    }
    return ( s->opt_mss ? 4 : 0 ) + ( s->opt_has_wscale ? 4 : 0 ); /* wscale: NOP + 3 bytes */
}

void tcp_segment_serialize( const tcp_segment* seg, bytes* out )
{
    const tcp_sender_message* s = &seg->message.sender;
    const tcp_receiver_message* rx = &seg->message.receiver;
    const size_t optlen = tcp_segment_options_length( seg );

    put_u16( out, seg->src_port );
    put_u16( out, seg->dst_port );
    put_u32( out, s->seqno );
    put_u32( out, rx->has_ackno ? rx->ackno : 0 );
    put_u8( out, (uint8_t)( ( ( TCP_HEADER_LENGTH + optlen ) / 4 ) << 4 ) );
    put_u8( out,
            (uint8_t)( ( rx->has_ackno ? FLAG_ACK : 0 ) | ( s->RST || rx->RST ? FLAG_RST : 0 )
                       | ( s->SYN ? FLAG_SYN : 0 ) | ( s->FIN ? FLAG_FIN : 0 ) ) );
    put_u16( out, (uint16_t)MIN( rx->window_size, UINT16_MAX ) ); /* already scaled by tcp_peer */
    put_u16( out, seg->cksum );
    put_u16( out, 0 ); /* urgent pointer */
    if ( optlen ) {
        if ( s->opt_mss ) {
            put_u8( out, 2 ); /* MSS */
            put_u8( out, 4 );
            put_u16( out, s->opt_mss );
        }
        if ( s->opt_has_wscale ) {
            put_u8( out, 1 ); /* NOP, so the options end on a 4-byte boundary */
            put_u8( out, 3 ); /* window scale */
            put_u8( out, 3 );
            put_u8( out, s->opt_wscale );
        }
    }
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
