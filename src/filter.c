// SPDX-License-Identifier: GPL-2.0-only
#include "filter.h"
#include "address.h"
#include "igmp.h"
#include "rarp.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum
{
    F_AND,
    F_OR,
    F_NOT,
    F_PROTO, /* arg = one of the P_ values */
    F_HOST,  /* dir, ip */
    F_PORT,  /* dir, port */
    F_ETHER_HOST,
    F_BROADCAST,
    F_MULTICAST,
} node_kind;

enum
{
    P_ARP,
    P_RARP,
    P_IP,
    P_IP6,
    P_ICMP,
    P_IGMP,
    P_TCP,
    P_UDP
};

enum
{
    DIR_ANY,
    DIR_SRC,
    DIR_DST
};

struct filter_node
{
    node_kind kind;
    int arg; /* protocol, or direction */
    uint32_t ip;
    uint16_t port;
    ethernet_address mac;
    filter_node *left, *right;
};

/* ------------------------------------------------------------------ tokenizer */

typedef struct
{
    char toks[64][64];
    int n, pos;
    bool error;
} lexer;

static void lex( lexer* L, const char* src )
{
    L->n = L->pos = 0;
    L->error = false;
    for ( const char* p = src; *p; ) {
        if ( isspace( (unsigned char)*p ) ) {
            ++p;
            continue;
        }
        if ( L->n == 64 ) {
            L->error = true;
            return;
        }
        char* t = L->toks[L->n++];
        if ( *p == '(' || *p == ')' || ( *p == '!' && p[1] != '=' ) ) {
            t[0] = *p++;
            t[1] = '\0';
        } else if ( ( *p == '&' && p[1] == '&' ) || ( *p == '|' && p[1] == '|' ) ) {
            t[0] = p[0];
            t[1] = p[1];
            t[2] = '\0';
            p += 2;
        } else {
            size_t k = 0;
            while ( *p && !isspace( (unsigned char)*p ) && *p != '(' && *p != ')' && k < 63 ) {
                t[k++] = *p++;
            }
            t[k] = '\0';
        }
    }
}

static const char* peek( lexer* L )
{
    return L->pos < L->n ? L->toks[L->pos] : "";
}

static bool accept( lexer* L, const char* t )
{
    if ( L->pos < L->n && !strcmp( L->toks[L->pos], t ) ) {
        ++L->pos;
        return true;
    }
    return false;
}

static filter_node* node( node_kind k, filter_node* l, filter_node* r )
{
    filter_node* n = xcalloc( 1, sizeof *n );
    n->kind = k;
    n->left = l;
    n->right = r;
    return n;
}

static filter_node* fail( lexer* L, const char* msg, const char* tok )
{
    if ( !L->error ) {
        fprintf( stderr,
                 "tcpdump: syntax error in filter expression: %s%s%s%s\n",
                 msg,
                 *tok ? " near '" : "",
                 tok,
                 *tok ? "'" : "" );
    }
    L->error = true;
    return NULL;
}

/* ------------------------------------------------------------------ parser */

static filter_node* parse_or( lexer* L );

static filter_node* parse_primitive( lexer* L )
{
    static const char* protos[] = { "arp", "rarp", "ip", "ip6", "icmp", "igmp", "tcp", "udp" };
    for ( int i = 0; i < 8; ++i ) {
        if ( accept( L, protos[i] ) ) {
            filter_node* n = node( F_PROTO, NULL, NULL );
            n->arg = i;
            return n;
        }
    }
    if ( accept( L, "broadcast" ) ) {
        return node( F_BROADCAST, NULL, NULL );
    }
    if ( accept( L, "multicast" ) ) {
        return node( F_MULTICAST, NULL, NULL );
    }

    const bool ether = accept( L, "ether" );
    int dir = DIR_ANY;
    if ( accept( L, "src" ) ) {
        dir = DIR_SRC;
    } else if ( accept( L, "dst" ) ) {
        dir = DIR_DST;
    }

    if ( accept( L, "host" ) ) {
        const char* v = peek( L );
        if ( !*v ) {
            return fail( L, "'host' needs an address", "" );
        }
        filter_node* n = node( ether ? F_ETHER_HOST : F_HOST, NULL, NULL );
        n->arg = dir;
        if ( ether ? !ethernet_address_parse( v, &n->mac ) : !resolve_address( v, NULL, &n->ip, NULL ) ) {
            free( n );
            return fail( L, ether ? "bad MAC address" : "unknown host", v );
        }
        ++L->pos;
        return n;
    }
    if ( !ether && accept( L, "port" ) ) {
        const char* v = peek( L );
        char* end;
        const unsigned long port = strtoul( v, &end, 10 );
        if ( !*v || *end || port > 65535 ) {
            return fail( L, "bad port", v );
        }
        ++L->pos;
        filter_node* n = node( F_PORT, NULL, NULL );
        n->arg = dir;
        n->port = (uint16_t)port;
        return n;
    }
    return fail( L, "unexpected token", peek( L ) );
}

static filter_node* parse_unary( lexer* L )
{
    if ( accept( L, "not" ) || accept( L, "!" ) ) {
        filter_node* inner = parse_unary( L );
        return inner ? node( F_NOT, inner, NULL ) : NULL;
    }
    if ( accept( L, "(" ) ) {
        filter_node* inner = parse_or( L );
        if ( !inner || !accept( L, ")" ) ) {
            filter_free( inner );
            return fail( L, "missing ')'", peek( L ) );
        }
        return inner;
    }
    return parse_primitive( L );
}

static filter_node* parse_and( lexer* L )
{
    filter_node* left = parse_unary( L );
    while ( left && ( accept( L, "and" ) || accept( L, "&&" ) ) ) {
        filter_node* right = parse_unary( L );
        if ( !right ) {
            filter_free( left );
            return NULL;
        }
        left = node( F_AND, left, right );
    }
    return left;
}

static filter_node* parse_or( lexer* L )
{
    filter_node* left = parse_and( L );
    while ( left && ( accept( L, "or" ) || accept( L, "||" ) ) ) {
        filter_node* right = parse_and( L );
        if ( !right ) {
            filter_free( left );
            return NULL;
        }
        left = node( F_OR, left, right );
    }
    return left;
}

filter_node* filter_compile( int argc, char* const argv[], bool* ok )
{
    char src[1024] = "";
    for ( int i = 0; i < argc; ++i ) {
        strncat( src, argv[i], sizeof src - strlen( src ) - 2 );
        strcat( src, " " );
    }
    lexer L;
    lex( &L, src );
    *ok = true;
    if ( L.error ) {
        fail( &L, "expression too long", "" );
        *ok = false;
        return NULL;
    }
    if ( L.n == 0 ) {
        return NULL; /* match everything */
    }
    filter_node* f = parse_or( &L );
    if ( f && L.pos != L.n ) {
        filter_free( f );
        f = fail( &L, "unexpected token", peek( &L ) );
    }
    *ok = f != NULL;
    return f;
}

void filter_free( filter_node* f )
{
    if ( f ) {
        filter_free( f->left );
        filter_free( f->right );
        free( f );
    }
}

/* ------------------------------------------------------------------ evaluation */

static bool proto_match( int proto, const packet_info* p )
{
    switch ( proto ) {
        case P_ARP:
            return p->is_arp;
        case P_RARP:
            return p->is_rarp;
        case P_IP:
            return p->is_ipv4;
        case P_IP6:
            return p->is_ipv6;
        case P_ICMP:
            return p->is_ipv4 && p->ip.proto == 1;
        case P_IGMP:
            return p->is_ipv4 && p->ip.proto == IPV4_PROTO_IGMP;
        case P_TCP:
            return p->is_ipv4 && p->ip.proto == IPV4_PROTO_TCP;
        case P_UDP:
            return p->is_ipv4 && p->ip.proto == IPV4_PROTO_UDP;
        default:
            return false;
    }
}

static bool dir_match( int dir, bool src_matches, bool dst_matches )
{
    return dir == DIR_SRC ? src_matches : dir == DIR_DST ? dst_matches : src_matches || dst_matches;
}

bool filter_match( const filter_node* f, const packet_info* p )
{
    if ( !f ) {
        return true;
    }
    switch ( f->kind ) {
        case F_AND:
            return filter_match( f->left, p ) && filter_match( f->right, p );
        case F_OR:
            return filter_match( f->left, p ) || filter_match( f->right, p );
        case F_NOT:
            return !filter_match( f->left, p );
        case F_PROTO:
            return proto_match( f->arg, p );
        case F_HOST:
            /* like tcpdump, "host" also matches the IPs inside ARP/RARP messages */
            if ( p->is_ipv4 ) {
                return dir_match( f->arg, p->ip.src == f->ip, p->ip.dst == f->ip );
            }
            if ( p->is_arp || p->is_rarp ) {
                return dir_match( f->arg, p->arp.sender_ip_address == f->ip, p->arp.target_ip_address == f->ip );
            }
            return false;
        case F_PORT:
            return p->has_ports && dir_match( f->arg, p->sport == f->port, p->dport == f->port );
        case F_ETHER_HOST:
            return p->has_eth
                   && dir_match( f->arg,
                                 ethernet_address_equal( &p->eth.src, &f->mac ),
                                 ethernet_address_equal( &p->eth.dst, &f->mac ) );
        case F_BROADCAST:
            return p->has_eth && ethernet_address_equal( &p->eth.dst, &ETHERNET_BROADCAST );
        case F_MULTICAST:
            return p->has_eth && ( p->eth.dst.b[0] & 1 );
    }
    return false;
}
