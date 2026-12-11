// SPDX-License-Identifier: GPL-2.0-only
/*
 * httpproxy: an HTTP proxy whose TCP connections all run on OUR stack, over tap144.
 *
 *   httpproxy [-p port] [-v]          (default port 3128, address 169.254.244.9)
 *
 *   client (e.g. apt, curl, using the kernel's TCP)
 *     --tap144--> our TCP :3128 --> httpproxy --> our TCP --tap144--> kernel NAT --> server
 *
 * Supported requests:
 *   GET http://host[:port]/path HTTP/1.1   (any method with an absolute http:// URI)
 *       forwarded as "GET /path", with "Connection: close"; one request per connection
 *   CONNECT host:port HTTP/1.1             (how HTTPS goes through a proxy)
 *       answered "200 Connection established", then bytes are relayed both ways
 *
 * Host names are resolved with getaddrinfo(), i.e. by the kernel's resolver: our stack
 * owns the TAP device, so it can't also run our own DNS client here.
 */

#include "address.h"
#include "tcp_mux.h"
#include "util.h"

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_HEADER 16384
#define IDLE_TIMEOUT_MS 120000

typedef enum
{
    READING_REQUEST,
    CONNECTING,
    RELAYING,
} session_state;

typedef struct
{
    mux_conn* client;
    mux_conn* upstream;
    session_state state;
    char request[MAX_HEADER + 1];
    size_t request_len;
    bytes to_upstream; /* rewritten request (+ any early bytes), sent once connected */
    bool is_connect;
    char method[16], target[512];
    char status[64]; /* first line of the response, for the log */
    size_t status_len;
    uint64_t bytes_down, bytes_up;
    uint64_t started_ms, last_progress_ms;
} session;

static volatile sig_atomic_t stop = 0;
static bool verbose = false;

static void on_signal( int sig )
{
    (void)sig;
    stop = 1;
}

static void send_error( mux_conn* c, const char* status )
{
    char resp[256];
    const int n
      = snprintf( resp,
                  sizeof resp,
                  "HTTP/1.1 %s\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s\n",
                  status,
                  strlen( status ) + 1,
                  status );
    mux_write( c, resp, (size_t)n );
    mux_shutdown_write( c );
}

/* Remove headers that describe the client<->proxy connection, and ask for close. */
static void rewrite_headers( const char* headers, bytes* out )
{
    const char* p = headers;
    while ( *p ) {
        const char* eol = strstr( p, "\r\n" );
        if ( !eol || eol == p ) {
            break;
        }
        const size_t len = (size_t)( eol - p );
        if ( strncasecmp( p, "Proxy-Connection:", 17 ) && strncasecmp( p, "Connection:", 11 )
             && strncasecmp( p, "Keep-Alive:", 11 ) && strncasecmp( p, "Proxy-Authorization:", 20 ) ) {
            bytes_append( out, p, len + 2 );
        }
        p = eol + 2;
    }
    const char* close_hdr = "Connection: close\r\n\r\n";
    bytes_append( out, close_hdr, strlen( close_hdr ) );
}

/* Parse the request head; on success start connecting upstream. Returns false to give up. */
static bool start_request( tcp_mux* m, session* s )
{
    char* end = strstr( s->request, "\r\n\r\n" );
    char* line_end = strstr( s->request, "\r\n" );
    char version[16];
    *line_end = '\0';
    if ( sscanf( s->request, "%15s %511s %15s", s->method, s->target, version ) != 3 ) {
        send_error( s->client, "400 Bad Request" );
        return false;
    }
    char host[256];
    char port[8];
    const char* path = "/";
    s->is_connect = !strcmp( s->method, "CONNECT" );
    if ( s->is_connect ) {
        const char* colon = strrchr( s->target, ':' );
        if ( !colon || (size_t)( colon - s->target ) >= sizeof host ) {
            send_error( s->client, "400 Bad Request" );
            return false;
        }
        snprintf( host, sizeof host, "%.*s", (int)( colon - s->target ), s->target );
        snprintf( port, sizeof port, "%s", colon + 1 );
    } else {
        if ( strncasecmp( s->target, "http://", 7 ) ) { /* a proxy needs the absolute URI */
            send_error( s->client, "400 Bad Request" );
            return false;
        }
        const char* h = s->target + 7;
        const char* slash = strchr( h, '/' );
        const size_t hostport_len = slash ? (size_t)( slash - h ) : strlen( h );
        path = slash ? slash : "/";
        char hostport[256];
        snprintf( hostport, sizeof hostport, "%.*s", (int)hostport_len, h );
        char* colon = strchr( hostport, ':' );
        snprintf( port, sizeof port, "%s", colon ? colon + 1 : "80" );
        if ( colon ) {
            *colon = '\0';
        }
        snprintf( host, sizeof host, "%s", hostport );
    }

    uint32_t ip;
    uint16_t portnum;
    if ( !resolve_address( host, port, &ip, &portnum ) ) {
        send_error( s->client, "502 Bad Gateway" );
        return false;
    }

    bytes_init( &s->to_upstream );
    if ( !s->is_connect ) {
        char first[1024];
        const int n = snprintf( first, sizeof first, "%s %s %s\r\n", s->method, path, version );
        bytes_append( &s->to_upstream, first, (size_t)n );
        rewrite_headers( line_end + 2, &s->to_upstream );
        /* a request body (POST ...) follows the head; GET/HEAD have none (anything after
         * them would be a pipelined request, which one-request-per-connection can't serve) */
        if ( strcmp( s->method, "GET" ) && strcmp( s->method, "HEAD" ) ) {
            bytes_append( &s->to_upstream, end + 4, s->request_len - (size_t)( end + 4 - s->request ) );
        }
    } else {
        bytes_append( &s->to_upstream, end + 4, s->request_len - (size_t)( end + 4 - s->request ) );
    }
    s->upstream = mux_connect( m, ip, portnum );
    s->state = CONNECTING;
    return true;
}

/* Everything we sent on c has been acknowledged, and we sent our FIN. */
static bool done_sending( const mux_conn* c )
{
    return mux_failed( c )
           || ( bs_is_closed( &c->peer.sender.input )
                && tcp_sender_sequence_numbers_in_flight( &c->peer.sender ) == 0 );
}

/* One pass over a session. Returns false when it is completely finished. */
static bool session_step( tcp_mux* m, session* s )
{
    const uint64_t now = timestamp_ms();
    if ( mux_failed( s->client ) ) {
        return false;
    }

    if ( s->state == READING_REQUEST ) {
        if ( mux_readable( s->client ) ) {
            s->request_len += mux_read( s->client, s->request + s->request_len, MAX_HEADER - s->request_len );
            s->request[s->request_len] = '\0';
            s->last_progress_ms = now;
        }
        if ( strstr( s->request, "\r\n\r\n" ) ) {
            if ( !start_request( m, s ) ) {
                snprintf( s->status, sizeof s->status, "(rejected)" );
                return !done_sending( s->client ) && now - s->last_progress_ms < 5000; /* error delivered: done */
            }
        } else if ( s->request_len == MAX_HEADER || mux_eof( s->client ) ) {
            if ( s->request_len == MAX_HEADER ) {
                send_error( s->client, "431 Request Header Fields Too Large" );
            }
            return !done_sending( s->client ) && !mux_finished( s->client );
        }
    }

    if ( s->state == CONNECTING ) {
        if ( mux_failed( s->upstream ) ) {
            send_error( s->client, "502 Bad Gateway" );
            snprintf( s->status, sizeof s->status, "(upstream connect failed)" );
            s->state = RELAYING; /* nothing to relay; wait for the client side to finish */
            return true;
        }
        if ( mux_connected( s->upstream ) ) {
            if ( s->is_connect ) {
                const char* ok = "HTTP/1.1 200 Connection established\r\n\r\n";
                mux_write( s->client, ok, strlen( ok ) );
                snprintf( s->status, sizeof s->status, "200 tunnel" );
            }
            mux_write( s->upstream, s->to_upstream.data, s->to_upstream.len ); /* small: fits */
            s->bytes_up += s->to_upstream.len;
            s->state = RELAYING;
            s->last_progress_ms = now;
        }
    }

    if ( s->state == RELAYING && s->upstream ) {
        /* remember the response's status line for the log, before the bytes are pumped */
        if ( !s->is_connect && s->status_len < sizeof s->status - 1 && mux_readable( s->upstream ) ) {
            uint64_t len;
            const uint8_t* p = bs_peek( &s->upstream->peer.receiver.reasm.output, &len );
            for ( uint64_t i = 0; i < len && s->status_len < sizeof s->status - 1 && p[i] != '\r'; ++i ) {
                s->status[s->status_len++] = (char)p[i];
            }
            s->status[s->status_len] = '\0';
            if ( len && p[0] != '\r' ) {
                s->status_len = sizeof s->status; /* captured enough */
            }
        }
        const size_t up = mux_pump( s->client, s->upstream );
        const size_t down = mux_pump( s->upstream, s->client );
        s->bytes_up += up;
        s->bytes_down += down;
        if ( up || down ) {
            s->last_progress_ms = now;
        }
        if ( mux_failed( s->upstream ) && !mux_failed( s->client ) ) {
            mux_shutdown_write( s->client );
        }
        if ( !s->is_connect && mux_eof( s->upstream ) && mux_readable( s->upstream ) == 0 ) {
            /* the response is complete: we don't wait for more from the client */
            while ( mux_readable( s->client ) ) {
                char discard[4096];
                mux_read( s->client, discard, sizeof discard );
            }
        }
        /* finished when all data has been delivered both ways; the connections may still be
         * lingering, but that's the multiplexer's business after we release them */
        if ( mux_eof( s->upstream ) && mux_eof( s->client ) && done_sending( s->client )
             && done_sending( s->upstream ) ) {
            return false;
        }
    }

    if ( now - s->last_progress_ms > IDLE_TIMEOUT_MS ) {
        snprintf( s->status, sizeof s->status, "(idle timeout)" );
        return false;
    }
    return true;
}

static void session_end( session* s )
{
    const double secs = (double)( s->last_progress_ms - s->started_ms ) / 1000.0;
    if ( s->method[0] ) {
        printf( "%s %s %s -> %s, %llu bytes in %.1f s\n",
                mux_peer_name( s->client ),
                s->method,
                s->target,
                s->status[0] ? s->status : "(no response)",
                (unsigned long long)s->bytes_down,
                secs );
        fflush( stdout );
    }
    if ( s->upstream ) {
        if ( !mux_finished( s->upstream ) && !mux_eof( s->upstream ) ) {
            mux_abort( s->upstream );
        }
        mux_release( s->upstream );
    }
    if ( !mux_finished( s->client ) && !mux_eof( s->client ) ) {
        mux_shutdown_write( s->client );
    }
    mux_release( s->client );
    if ( s->state != READING_REQUEST ) {
        bytes_free( &s->to_upstream );
    }
    free( s );
}

int main( int argc, char* argv[] )
{
    uint16_t port = 3128;
    for ( int i = 1; i < argc; ++i ) {
        if ( !strcmp( argv[i], "-p" ) && i + 1 < argc ) {
            port = (uint16_t)strtoul( argv[++i], NULL, 10 );
        } else if ( !strcmp( argv[i], "-v" ) ) {
            verbose = true;
        } else {
            fprintf( stderr, "Usage: %s [-p port] [-v]\n", argv[0] );
            return 2;
        }
    }

    uint32_t local, gateway;
    if ( !resolve_address( TAP_DFLT_ADDRESS, NULL, &local, NULL )
         || !resolve_address( TAP_DFLT_GATEWAY, NULL, &gateway, NULL ) ) {
        return 2;
    }
    static tcp_mux m;
    mux_open( &m, TAP_DFLT_DEVICE, local, TAP_DFLT_PREFIX_LEN, gateway );
    mux_listen( &m, port );
    signal( SIGINT, on_signal );
    signal( SIGTERM, on_signal );
    signal( SIGPIPE, SIG_IGN );
    fprintf( stderr, "httpproxy: listening on %s:%u (our TCP over %s)\n", TAP_DFLT_ADDRESS, port, TAP_DFLT_DEVICE );

    session** sessions = NULL;
    size_t n = 0, cap = 0;
    uint64_t served = 0;
    while ( !stop ) {
        mux_step( &m, 5 );
        mux_conn* c;
        while ( ( c = mux_accept( &m ) ) != NULL ) {
            session* s = xcalloc( 1, sizeof *s );
            s->client = c;
            s->started_ms = s->last_progress_ms = timestamp_ms();
            if ( n == cap ) {
                cap = cap ? 2 * cap : 16;
                sessions = xrealloc( sessions, cap * sizeof *sessions );
            }
            sessions[n++] = s;
            if ( verbose ) {
                fprintf( stderr, "httpproxy: connection from %s (%zu open)\n", mux_peer_name( c ), n );
            }
        }
        for ( size_t i = 0; i < n; ) {
            if ( session_step( &m, sessions[i] ) ) {
                ++i;
            } else {
                session_end( sessions[i] );
                sessions[i] = sessions[--n];
                ++served;
            }
        }
    }

    fprintf( stderr, "\nhttpproxy: %llu requests served, %zu still open\n", (unsigned long long)served, n );
    for ( size_t i = 0; i < n; ++i ) {
        session_end( sessions[i] );
    }
    free( sessions );
    mux_close( &m );
    return 0;
}
