// SPDX-License-Identifier: GPL-2.0-only
#include "dissect.h"
#include "igmp.h"
#include "rarp.h"
#include "util.h"

#include <arpa/inet.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ small helpers */

typedef struct
{
    char* buf;
    size_t cap, len;
} sbuf;

static void put( sbuf* s, const char* fmt, ... ) __attribute__( ( format( printf, 2, 3 ) ) );
static void put( sbuf* s, const char* fmt, ... )
{
    if ( s->len >= s->cap ) {
        return;
    }
    va_list ap;
    va_start( ap, fmt );
    const int n = vsnprintf( s->buf + s->len, s->cap - s->len, fmt, ap );
    va_end( ap );
    if ( n > 0 ) {
        s->len = MIN( s->len + (size_t)n, s->cap - 1 );
    }
}

static uint16_t be16( const uint8_t* p )
{
    return (uint16_t)( p[0] << 8 | p[1] );
}

static uint32_t be32( const uint8_t* p )
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static const char* ip_str( uint32_t ip, char out[16] )
{
    snprintf( out, 16, "%u.%u.%u.%u", ip >> 24, ( ip >> 16 ) & 0xff, ( ip >> 8 ) & 0xff, ip & 0xff );
    return out;
}

static const char* mac_str( const ethernet_address* a, char out[18] )
{
    snprintf( out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a->b[0], a->b[1], a->b[2], a->b[3], a->b[4], a->b[5] );
    return out;
}

/* ------------------------------------------------------------------ dissect */

void dissect( const uint8_t* f, size_t caplen, size_t origlen, packet_info* p )
{
    memset( p, 0, sizeof *p );
    p->frame = f;
    p->caplen = caplen;
    p->origlen = origlen;
    if ( caplen < ETHERNET_HEADER_LENGTH ) {
        return;
    }
    p->has_eth = true;
    memcpy( p->eth.dst.b, f, 6 );
    memcpy( p->eth.src.b, f + 6, 6 );
    p->eth.type = be16( f + 12 );
    const uint8_t* l3 = f + ETHERNET_HEADER_LENGTH;
    const size_t l3_len = caplen - ETHERNET_HEADER_LENGTH;

    if ( ( p->eth.type == ETHERTYPE_ARP || p->eth.type == ETHERTYPE_RARP ) && l3_len >= ARP_LENGTH ) {
        p->is_arp = p->eth.type == ETHERTYPE_ARP;
        p->is_rarp = p->eth.type == ETHERTYPE_RARP;
        arp_message* a = &p->arp;
        a->hardware_type = be16( l3 );
        a->protocol_type = be16( l3 + 2 );
        a->hardware_address_size = l3[4];
        a->protocol_address_size = l3[5];
        a->opcode = be16( l3 + 6 );
        memcpy( a->sender_ethernet_address.b, l3 + 8, 6 );
        a->sender_ip_address = be32( l3 + 14 );
        memcpy( a->target_ethernet_address.b, l3 + 18, 6 );
        a->target_ip_address = be32( l3 + 24 );
        return;
    }

    if ( p->eth.type == ETHERTYPE_IPV4 && l3_len >= IPV4_HEADER_LENGTH && ( l3[0] >> 4 ) == 4 ) {
        ipv4_header* h = &p->ip;
        h->ver = 4;
        h->hlen = l3[0] & 0x0f;
        h->tos = l3[1];
        h->len = be16( l3 + 2 );
        h->id = be16( l3 + 4 );
        h->df = l3[6] & 0x40;
        h->mf = l3[6] & 0x20;
        h->offset = be16( l3 + 6 ) & 0x1fff;
        h->ttl = l3[8];
        h->proto = l3[9];
        h->cksum = be16( l3 + 10 );
        h->src = be32( l3 + 12 );
        h->dst = be32( l3 + 16 );
        const size_t hl = 4 * (size_t)h->hlen;
        if ( hl < IPV4_HEADER_LENGTH || hl > l3_len ) {
            return;
        }
        p->is_ipv4 = true;
        p->l4 = l3 + hl;
        const size_t ip_payload = h->len > hl ? h->len - hl : 0;
        p->l4_len = MIN( ip_payload, l3_len - hl );
        if ( ( h->proto == IPV4_PROTO_TCP || h->proto == IPV4_PROTO_UDP ) && h->offset == 0 && p->l4_len >= 4 ) {
            p->has_ports = true;
            p->sport = be16( p->l4 );
            p->dport = be16( p->l4 + 2 );
        }
        return;
    }

    if ( p->eth.type == 0x86dd && l3_len >= 40 && ( l3[0] >> 4 ) == 6 ) {
        p->is_ipv6 = true;
        p->ip6_next = l3[6];
        memcpy( p->ip6_src, l3 + 8, 16 );
        memcpy( p->ip6_dst, l3 + 24, 16 );
    }
}

/* ------------------------------------------------------------------ ARP / RARP */

static void print_arp( sbuf* s, const packet_info* p )
{
    const arp_message* a = &p->arp;
    char ip1[16], ip2[16], m1[18], m2[18];
    const size_t len = p->origlen - ETHERNET_HEADER_LENGTH;
    if ( a->hardware_type != ARP_TYPE_ETHERNET || a->protocol_type != ETHERTYPE_IPV4 ) {
        put( s, "unknown hardware/protocol type, length %zu", len );
        return;
    }
    switch ( a->opcode ) {
        case ARP_OPCODE_REQUEST:
            put( s,
                 "Request who-has %s tell %s",
                 ip_str( a->target_ip_address, ip1 ),
                 ip_str( a->sender_ip_address, ip2 ) );
            break;
        case ARP_OPCODE_REPLY:
            put( s,
                 "Reply %s is-at %s",
                 ip_str( a->sender_ip_address, ip1 ),
                 mac_str( &a->sender_ethernet_address, m1 ) );
            break;
        case RARP_OPCODE_REQUEST:
            put( s,
                 "Reverse Request who-is %s tell %s",
                 mac_str( &a->target_ethernet_address, m1 ),
                 mac_str( &a->sender_ethernet_address, m2 ) );
            break;
        case RARP_OPCODE_REPLY:
            put( s,
                 "Reverse Reply %s at %s",
                 mac_str( &a->target_ethernet_address, m1 ),
                 ip_str( a->target_ip_address, ip1 ) );
            break;
        default:
            put( s, "opcode %u", a->opcode );
    }
    put( s, ", length %zu", len );
}

/* ------------------------------------------------------------------ DNS */

/* Append a (possibly compressed) domain name starting at msg[*off]; advance *off past it.
 * Returns false if the name is malformed. */
static bool dns_name( sbuf* s, const uint8_t* msg, size_t len, size_t* off )
{
    size_t pos = *off;
    bool jumped = false;
    int hops = 0;
    if ( pos < len && msg[pos] == 0 ) {
        put( s, "." );
    }
    while ( pos < len ) {
        const uint8_t l = msg[pos];
        if ( l == 0 ) {
            if ( !jumped ) {
                *off = pos + 1;
            }
            return true;
        }
        if ( ( l & 0xc0 ) == 0xc0 ) {
            if ( pos + 1 >= len || ++hops > 32 ) {
                return false;
            }
            if ( !jumped ) {
                *off = pos + 2;
            }
            jumped = true;
            pos = ( (size_t)( l & 0x3f ) << 8 ) | msg[pos + 1];
            continue;
        }
        if ( l & 0xc0 || pos + 1 + l > len ) {
            return false;
        }
        put( s, "%.*s.", l, (const char*)msg + pos + 1 );
        pos += 1 + (size_t)l;
    }
    return false;
}

static const char* dns_type_name( uint16_t t )
{
    switch ( t ) {
        case 1:
            return "A";
        case 2:
            return "NS";
        case 5:
            return "CNAME";
        case 6:
            return "SOA";
        case 12:
            return "PTR";
        case 15:
            return "MX";
        case 16:
            return "TXT";
        case 28:
            return "AAAA";
        case 33:
            return "SRV";
        case 65:
            return "HTTPS";
        case 255:
            return "ANY";
        default:
            return NULL;
    }
}

static void dns_type( sbuf* s, uint16_t t )
{
    const char* n = dns_type_name( t );
    if ( n ) {
        put( s, "%s", n );
    } else {
        put( s, "Type%u", t );
    }
}

/* tcpdump's one-line DNS format:  "12129+ A? cs144.keithw.org. (34)"
 *                                 "12129 1/0/0 A 171.64.65.14 (50)"  */
static bool print_dns( sbuf* s, const uint8_t* m, size_t len )
{
    if ( len < 12 ) {
        return false;
    }
    const uint16_t id = be16( m ), flags = be16( m + 2 );
    const uint16_t qd = be16( m + 4 ), an = be16( m + 6 ), ns = be16( m + 8 ), ar = be16( m + 10 );
    const bool response = flags & 0x8000;
    size_t off = 12;

    put( s, "%u", id );
    if ( !response ) {
        if ( flags & 0x0100 ) {
            put( s, "+" ); /* recursion desired */
        }
        if ( ar ) {
            put( s, " [%uau]", ar );
        }
        if ( qd ) {
            char name_buf[256];
            sbuf name = { name_buf, sizeof name_buf, 0 };
            name_buf[0] = '\0';
            if ( !dns_name( &name, m, len, &off ) || off + 4 > len ) {
                return false;
            }
            put( s, " " );
            dns_type( s, be16( m + off ) ); /* tcpdump prints the type before the name */
            put( s, "? %s", name_buf );
        }
    } else {
        if ( flags & 0x0400 ) {
            put( s, "*" ); /* authoritative */
        }
        if ( !( flags & 0x0080 ) ) {
            put( s, "-" ); /* recursion not available */
        }
        if ( flags & 0x0200 ) {
            put( s, "|" ); /* truncated */
        }
        static const char* rcodes[] = { NULL, "FormErr", "ServFail", "NXDomain", "NotImp", "Refused" };
        const unsigned rc = flags & 0x000f;
        if ( rc ) {
            if ( rc < 6 ) {
                put( s, " %s", rcodes[rc] );
            } else {
                put( s, " Resp%u", rc );
            }
        }
        put( s, " %u/%u/%u", an, ns, ar );
        for ( uint16_t i = 0; i < qd; ++i ) { /* skip the questions */
            sbuf skip = { (char[256]){ 0 }, 256, 0 };
            if ( !dns_name( &skip, m, len, &off ) || off + 4 > len ) {
                return false;
            }
            off += 4;
        }
        for ( uint16_t i = 0; i < an; ++i ) {
            sbuf skip = { (char[256]){ 0 }, 256, 0 };
            if ( !dns_name( &skip, m, len, &off ) || off + 10 > len ) {
                return false;
            }
            const uint16_t type = be16( m + off );
            const uint16_t rdlen = be16( m + off + 8 );
            off += 10;
            if ( off + rdlen > len ) {
                return false;
            }
            put( s, i == 0 ? " " : ", " );
            dns_type( s, type );
            char ip[16];
            if ( type == 1 && rdlen == 4 ) {
                put( s, " %s", ip_str( be32( m + off ), ip ) );
            } else if ( type == 28 && rdlen == 16 ) {
                char a6[INET6_ADDRSTRLEN];
                inet_ntop( AF_INET6, m + off, a6, sizeof a6 );
                put( s, " %s", a6 );
            } else if ( type == 5 || type == 2 || type == 12 ) {
                size_t o = off;
                put( s, " " );
                dns_name( s, m, len, &o );
            } else if ( type == 15 && rdlen > 2 ) {
                size_t o = off + 2;
                put( s, " " );
                dns_name( s, m, len, &o );
                put( s, " %u", be16( m + off ) );
            }
            off += rdlen;
        }
    }
    put( s, " (%zu)", len );
    return true;
}

/* ------------------------------------------------------------------ TCP */

/* tcpdump's conversation key: the endpoint with the lower port (or, if equal, the lower
 * address) is the "forward" source; packets from the other side are "reversed". */
static tcp_conn* tcp_lookup( print_state* st, const packet_info* p, bool* rev, bool* found )
{
    *rev = p->sport > p->dport || ( p->sport == p->dport && p->ip.src > p->ip.dst );
    const uint32_t src = *rev ? p->ip.dst : p->ip.src, dst = *rev ? p->ip.src : p->ip.dst;
    const uint16_t sport = *rev ? p->dport : p->sport, dport = *rev ? p->sport : p->dport;
    const uint32_t h = ( src * 2654435761u ^ dst * 40503u ^ (uint32_t)sport << 16 ^ dport ) % TCP_SEQ_TABLE_SIZE;
    for ( uint32_t k = 0; k < TCP_SEQ_TABLE_SIZE; ++k ) {
        tcp_conn* c = &st->conns[( h + k ) % TCP_SEQ_TABLE_SIZE];
        if ( c->used && c->src_ip == src && c->dst_ip == dst && c->sport == sport && c->dport == dport ) {
            *found = true;
            return c;
        }
        if ( !c->used ) {
            *found = false;
            *c = (tcp_conn){ src, dst, sport, dport, 0, 0, true };
            return c;
        }
    }
    *found = false; /* table full: recycle the home slot */
    st->conns[h] = (tcp_conn){ src, dst, sport, dport, 0, 0, true };
    return &st->conns[h];
}

static void print_tcp_options( sbuf* s, const uint8_t* o, size_t n )
{
    put( s, ", options [" );
    bool first = true;
    for ( size_t i = 0; i < n; ) {
        const uint8_t kind = o[i];
        if ( !first ) {
            put( s, "," );
        }
        first = false;
        if ( kind == 0 ) {
            put( s, "eol" );
            break;
        }
        if ( kind == 1 ) {
            put( s, "nop" );
            ++i;
            continue;
        }
        if ( i + 1 >= n || o[i + 1] < 2 || i + o[i + 1] > n ) {
            put( s, "bad opt" );
            break;
        }
        const uint8_t l = o[i + 1];
        const uint8_t* v = o + i + 2;
        if ( kind == 2 && l == 4 ) {
            put( s, "mss %u", be16( v ) );
        } else if ( kind == 3 && l == 3 ) {
            put( s, "wscale %u", v[0] );
        } else if ( kind == 4 && l == 2 ) {
            put( s, "sackOK" );
        } else if ( kind == 8 && l == 10 ) {
            put( s, "TS val %u ecr %u", be32( v ), be32( v + 4 ) );
        } else if ( kind == 5 ) {
            put( s, "sack %u", ( l - 2 ) / 8 );
        } else {
            put( s, "unknown-%u", kind );
        }
        i += l;
    }
    put( s, "]" );
}

static void print_tcp( print_state* st, sbuf* s, const packet_info* p )
{
    const uint8_t* t = p->l4;
    if ( p->l4_len < 20 ) {
        put( s, " [|tcp]" );
        return;
    }
    uint32_t seq = be32( t + 4 ), ack = be32( t + 8 );
    const size_t hl = (size_t)( t[12] >> 4 ) * 4;
    const uint8_t fl = t[13];
    const uint16_t win = be16( t + 14 );
    const size_t payload = p->ip.len > 4 * (size_t)p->ip.hlen + hl ? p->ip.len - 4 * (size_t)p->ip.hlen - hl : 0;
    const bool syn = fl & 0x02, fin = fl & 0x01, rst = fl & 0x04, psh = fl & 0x08, ackf = fl & 0x10,
               urg = fl & 0x20;

    char flags[10];
    size_t k = 0;
    if ( syn )
        flags[k++] = 'S';
    if ( fin )
        flags[k++] = 'F';
    if ( psh )
        flags[k++] = 'P';
    if ( rst )
        flags[k++] = 'R';
    if ( urg )
        flags[k++] = 'U';
    if ( fl & 0x40 )
        flags[k++] = 'E';
    if ( fl & 0x80 )
        flags[k++] = 'W';
    if ( ackf )
        flags[k++] = '.';
    if ( k == 0 )
        flags[k++] = 'n'; /* "none" */
    flags[k] = '\0';
    put( s, "Flags [%s]", flags );

    /* Relative numbers, exactly as tcpdump does it: only segments with ACK take part. The
     * first one seen for a conversation (or any SYN) sets the two base numbers and is printed
     * as is; later segments are printed minus those bases. */
    if ( !st->absolute_seq && ackf ) {
        bool rev, found;
        tcp_conn* c = tcp_lookup( st, p, &rev, &found );
        if ( !found || syn ) {
            if ( rev ) {
                c->ack_base = seq;
                c->seq_base = ack - 1;
            } else {
                c->seq_base = seq;
                c->ack_base = ack - 1;
            }
        } else if ( rev ) {
            seq -= c->ack_base;
            ack -= c->seq_base;
        } else {
            seq -= c->seq_base;
            ack -= c->ack_base;
        }
    }

    if ( payload > 0 || syn || fin || rst ) {
        put( s, ", seq %u", seq );
        if ( payload > 0 ) {
            put( s, ":%u", seq + (uint32_t)payload );
        }
    }
    if ( ackf ) {
        put( s, ", ack %u", ack );
    }
    put( s, ", win %u", win );
    if ( hl > 20 && hl <= p->l4_len ) {
        print_tcp_options( s, t + 20, hl - 20 );
    }
    put( s, ", length %zu", payload );

    /* like tcpdump: name HTTP and show its first line */
    if ( payload > 0 && hl <= p->l4_len
         && ( p->sport == 80 || p->dport == 80 || p->sport == 8080 || p->dport == 8080 ) ) {
        const char* d = (const char*)t + hl;
        const size_t avail = p->l4_len - hl;
        static const char* starts[] = { "GET ", "POST ", "HEAD ", "PUT ", "DELETE ", "OPTIONS ", "HTTP/" };
        for ( size_t i = 0; i < sizeof starts / sizeof *starts; ++i ) {
            const size_t sl = strlen( starts[i] );
            if ( avail >= sl && memcmp( d, starts[i], sl ) == 0 ) {
                size_t e = 0;
                while ( e < avail && d[e] != '\r' && d[e] != '\n' ) {
                    ++e;
                }
                put( s, ": HTTP: %.*s", (int)e, d );
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ UDP, ICMP, IGMP */

static void print_udp( sbuf* s, const packet_info* p )
{
    if ( p->l4_len < 8 ) {
        put( s, " [|udp]" );
        return;
    }
    const size_t ulen = be16( p->l4 + 4 );
    const size_t payload = ulen >= 8 ? ulen - 8 : 0;
    if ( ( p->sport == 53 || p->dport == 53 ) && p->l4_len >= 8 ) {
        const size_t n = MIN( payload, p->l4_len - 8 );
        const size_t before = s->len;
        if ( print_dns( s, p->l4 + 8, n ) ) {
            return;
        }
        s->len = before; /* not decodable as DNS: fall back */
        s->buf[before] = '\0';
    }
    put( s, "UDP, length %zu", payload );
}

static void print_icmp( sbuf* s, const packet_info* p )
{
    const uint8_t* m = p->l4;
    if ( p->l4_len < 8 ) {
        put( s, "ICMP [|icmp]" );
        return;
    }
    const size_t len = p->ip.len - 4 * (size_t)p->ip.hlen;
    if ( m[0] == 8 || m[0] == 0 ) {
        put( s,
             "ICMP echo %s, id %u, seq %u, length %zu",
             m[0] == 8 ? "request" : "reply",
             be16( m + 4 ),
             be16( m + 6 ),
             len );
    } else {
        put( s, "ICMP type %u code %u, length %zu", m[0], m[1], len );
    }
}

static void print_igmp( sbuf* s, const packet_info* p )
{
    const uint8_t* m = p->l4;
    if ( p->l4_len < 8 ) {
        put( s, "igmp [|igmp]" );
        return;
    }
    char g[16];
    const uint32_t group = be32( m + 4 );
    switch ( m[0] ) {
        case IGMP_QUERY:
            put( s, "igmp query %s", m[1] == 0 ? "v1" : p->l4_len > 8 ? "v3" : "v2" );
            if ( group ) {
                put( s, " [gaddr %s]", ip_str( group, g ) );
            }
            if ( m[1] && m[1] != 100 ) {
                put( s, " [max resp time %u]", m[1] );
            }
            break;
        case 0x12:
            put( s, "igmp v1 report %s", ip_str( group, g ) );
            break;
        case IGMP_V2_REPORT:
            put( s, "igmp v2 report %s", ip_str( group, g ) );
            break;
        case IGMP_LEAVE:
            put( s, "igmp leave %s", ip_str( group, g ) );
            break;
        case 0x22:
            put( s, "igmp v3 report, %u group record(s)", be16( m + 6 ) );
            break;
        default:
            put( s, "igmp type %#x", m[0] );
    }
}

/* ------------------------------------------------------------------ top level */

static const char* ethertype_name( uint16_t t )
{
    switch ( t ) {
        case ETHERTYPE_IPV4:
            return "IPv4";
        case ETHERTYPE_ARP:
            return "ARP";
        case ETHERTYPE_RARP:
            return "Reverse ARP";
        case 0x86dd:
            return "IPv6";
        case 0x8100:
            return "802.1Q";
        default:
            return "Unknown";
    }
}

void dissect_print( print_state* st, const packet_info* p, char* out, size_t cap )
{
    sbuf s = { out, cap, 0 };
    out[0] = '\0';
    if ( !p->has_eth ) {
        put( &s, "[|ether], length %zu", p->origlen );
        return;
    }
    char m1[18], m2[18], a[16], b[16];
    if ( st->show_eth ) {
        put( &s,
             "%s > %s, ethertype %s (%#06x), length %zu: ",
             mac_str( &p->eth.src, m1 ),
             mac_str( &p->eth.dst, m2 ),
             ethertype_name( p->eth.type ),
             p->eth.type,
             p->origlen );
    }

    if ( p->is_arp || p->is_rarp ) {
        if ( !st->show_eth ) {
            put( &s, "ARP, " );
        }
        print_arp( &s, p );
    } else if ( p->is_ipv4 ) {
        if ( !st->show_eth ) {
            put( &s, "IP " );
        }
        if ( p->has_ports ) {
            put( &s, "%s.%u > %s.%u: ", ip_str( p->ip.src, a ), p->sport, ip_str( p->ip.dst, b ), p->dport );
        } else {
            put( &s, "%s > %s: ", ip_str( p->ip.src, a ), ip_str( p->ip.dst, b ) );
        }
        if ( p->ip.offset != 0 ) {
            put( &s, "ip-proto-%u", p->ip.proto ); /* a later fragment: no transport header */
        } else if ( p->ip.proto == IPV4_PROTO_TCP ) {
            print_tcp( st, &s, p );
        } else if ( p->ip.proto == IPV4_PROTO_UDP ) {
            print_udp( &s, p );
        } else if ( p->ip.proto == 1 ) {
            print_icmp( &s, p );
        } else if ( p->ip.proto == IPV4_PROTO_IGMP ) {
            print_igmp( &s, p );
        } else {
            put( &s, " ip-proto-%u %zu", p->ip.proto, p->l4_len );
        }
    } else if ( p->is_ipv6 ) {
        char s6[INET6_ADDRSTRLEN], d6[INET6_ADDRSTRLEN];
        inet_ntop( AF_INET6, p->ip6_src, s6, sizeof s6 );
        inet_ntop( AF_INET6, p->ip6_dst, d6, sizeof d6 );
        if ( !st->show_eth ) {
            put( &s, "IP6 " );
        }
        put( &s,
             "%s > %s: next-header %u, length %zu",
             s6,
             d6,
             p->ip6_next,
             p->origlen - ETHERNET_HEADER_LENGTH - 40 );
    } else {
        if ( !st->show_eth ) {
            put( &s,
                 "%s > %s, ethertype %s (%#06x), length %zu: ",
                 mac_str( &p->eth.src, m1 ),
                 mac_str( &p->eth.dst, m2 ),
                 ethertype_name( p->eth.type ),
                 p->eth.type,
                 p->origlen );
        }
        /* like tcpdump: an undecoded payload is shown as hex + ASCII on the following lines */
        const uint8_t* d = p->frame + ETHERNET_HEADER_LENGTH;
        const size_t n = st->hex_requested ? 0 : p->caplen - ETHERNET_HEADER_LENGTH;
        for ( size_t i = 0; i < n; i += 16 ) {
            char hex[48] = "", ascii[17] = "";
            size_t h = 0;
            for ( size_t j = i; j < MIN( i + 16, n ); ++j ) {
                h += (size_t)snprintf(
                  hex + h, sizeof hex - h, ( j - i ) % 2 == 0 && j > i ? " %02x" : "%02x", d[j] );
                ascii[j - i] = ( d[j] > 0x20 && d[j] < 0x7f ) ? (char)d[j] : '.'; /* tcpdump shows space as '.' */
            }
            put( &s, "\n\t0x%04zx:  %-39s  %s", i, hex, ascii );
        }
    }
}

void hex_dump( const packet_info* p, bool whole_frame, char* out, size_t cap )
{
    sbuf s = { out, cap, 0 };
    out[0] = '\0';
    size_t start = 0;
    if ( !whole_frame && p->has_eth ) {
        start = ETHERNET_HEADER_LENGTH; /* -x: from the network-layer header, for every type */
    }
    const size_t end = p->is_ipv4 && !whole_frame ? MIN( p->caplen, start + p->ip.len ) : p->caplen;
    for ( size_t i = start; i < end; i += 16 ) {
        put( &s, "\t0x%04zx: ", i - start );
        for ( size_t j = i; j < MIN( i + 16, end ); j += 2 ) {
            if ( j + 1 < end ) {
                put( &s, " %02x%02x", p->frame[j], p->frame[j + 1] );
            } else {
                put( &s, " %02x", p->frame[j] );
            }
        }
        put( &s, "\n" );
    }
}
