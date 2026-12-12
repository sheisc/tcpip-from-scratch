// SPDX-License-Identifier: GPL-2.0-only
#include "tcp_message.h"

#include <string.h>

void tcp_sender_message_init( tcp_sender_message* m )
{
    memset( m, 0, sizeof *m );
    bytes_init( &m->payload );
}

void tcp_sender_message_free( tcp_sender_message* m )
{
    bytes_free( &m->payload );
}

void tcp_sender_message_copy( tcp_sender_message* dst, const tcp_sender_message* src )
{
    dst->seqno = src->seqno;
    dst->SYN = src->SYN;
    dst->FIN = src->FIN;
    dst->RST = src->RST;
    dst->opt_mss = src->opt_mss;
    dst->opt_has_wscale = src->opt_has_wscale;
    dst->opt_wscale = src->opt_wscale;
    bytes_copy( &dst->payload, &src->payload );
}

void tcp_message_init( tcp_message* m )
{
    tcp_sender_message_init( &m->sender );
    memset( &m->receiver, 0, sizeof m->receiver );
}

void tcp_message_free( tcp_message* m )
{
    tcp_sender_message_free( &m->sender );
}

tcp_config tcp_config_default( void )
{
    return (tcp_config){
        .rt_timeout = TCP_TIMEOUT_DFLT,
        .recv_capacity = TCP_DEFAULT_CAPACITY,
        .send_capacity = TCP_DEFAULT_CAPACITY,
        .isn = 137,
    };
}
