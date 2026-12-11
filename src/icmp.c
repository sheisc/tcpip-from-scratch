#include "icmp.h"
#include "wire.h"

bool icmp_make_echo_reply( const ipv4_datagram* request, ipv4_datagram* reply )
{
    const bytes* p = &request->payload;
    if ( request->header.proto != IPV4_PROTO_ICMP || p->len < 8 || p->data[0] != ICMP_ECHO_REQUEST
         || p->data[1] != 0 ) {
        return false;
    }
    inet_checksum c = checksum_make( 0 ); /* the ICMP checksum covers the whole ICMP message */
    checksum_add( &c, p->data, p->len );
    if ( checksum_value( &c ) != 0 ) {
        return false;
    }

    /* Same message with type 0, new checksum. Identifier, sequence and data are echoed back. */
    bytes_copy( &reply->payload, p );
    reply->payload.data[0] = ICMP_ECHO_REPLY;
    reply->payload.data[2] = reply->payload.data[3] = 0;
    c = checksum_make( 0 );
    checksum_add( &c, reply->payload.data, reply->payload.len );
    const uint16_t sum = checksum_value( &c );
    reply->payload.data[2] = (uint8_t)( sum >> 8 );
    reply->payload.data[3] = (uint8_t)sum;

    reply->header = ipv4_header_default();
    reply->header.proto = IPV4_PROTO_ICMP;
    reply->header.ttl = 64;
    reply->header.src = request->header.dst;
    reply->header.dst = request->header.src;
    reply->header.len = (uint16_t)( IPV4_HEADER_LENGTH + reply->payload.len );
    ipv4_compute_checksum( &reply->header );
    return true;
}
