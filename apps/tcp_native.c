// SPDX-License-Identifier: GPL-2.0-only
/*
 * tcp_native: a netcat that uses the KERNEL's TCP (ordinary sockets), not ours.
 *
 *   tcp_native HOST PORT          connect, then copy stdin -> socket and socket -> stdout
 *   tcp_native -l HOST PORT       listen on HOST:PORT ("0" = any address), accept one connection
 *
 * It has the same interface as tcp_ipv4, which runs OUR TCP over tap144, so the two can talk to
 * each other: our TCP against Linux's, in either direction.
 */

#include "address.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void usage( const char* argv0 )
{
    fprintf( stderr,
             "Usage: %s [-l] HOST PORT\n\n"
             "   -l   listen on HOST:PORT (HOST \"0\" = any address) and accept one connection\n",
             argv0 );
    exit( 2 );
}

static struct sockaddr_in make_addr( const char* host, const char* port )
{
    uint32_t ip;
    uint16_t p;
    if ( !resolve_address( host, port, &ip, &p ) ) {
        exit( 1 );
    }
    return (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons( p ), .sin_addr.s_addr = htonl( ip ) };
}

static const char* name_of( const struct sockaddr_in* a )
{
    static char buf[32];
    snprintf( buf, sizeof buf, "%s:%u", inet_ntoa( a->sin_addr ), ntohs( a->sin_port ) );
    return buf;
}

/* write all of buf, or die */
static void write_all( int fd, const char* buf, size_t len )
{
    while ( len > 0 ) {
        const ssize_t n = write( fd, buf, len );
        if ( n < 0 ) {
            if ( errno == EINTR ) {
                continue;
            }
            die( "write" );
        }
        buf += n;
        len -= (size_t)n;
    }
}

/* Copy stdin -> sock and sock -> stdout until both directions have ended. */
static void copy_stdio( int sock, const char* peer )
{
    bool in_open = true, sock_open = true;
    char buf[65536];
    while ( in_open || sock_open ) {
        struct pollfd fds[2] = { { .fd = in_open ? STDIN_FILENO : -1, .events = POLLIN },
                                 { .fd = sock_open ? sock : -1, .events = POLLIN } };
        if ( poll( fds, 2, -1 ) < 0 ) {
            if ( errno == EINTR ) {
                continue;
            }
            die( "poll" );
        }
        if ( fds[0].revents & ( POLLIN | POLLHUP | POLLERR ) ) {
            const ssize_t n = read( STDIN_FILENO, buf, sizeof buf );
            if ( n <= 0 ) {
                in_open = false;
                shutdown( sock, SHUT_WR ); /* sends FIN: we are done sending */
                fprintf( stderr, "DEBUG: Outbound stream to %s finished.\n", peer );
            } else {
                write_all( sock, buf, (size_t)n );
            }
        }
        if ( fds[1].revents & ( POLLIN | POLLHUP | POLLERR ) ) {
            const ssize_t n = read( sock, buf, sizeof buf );
            if ( n <= 0 ) {
                sock_open = false; /* the peer's FIN (or an error, e.g. a RST) */
                fprintf(
                  stderr, "DEBUG: Inbound stream from %s finished%s.\n", peer, n < 0 ? " with an error" : "" );
            } else {
                write_all( STDOUT_FILENO, buf, (size_t)n );
            }
        }
    }
}

int main( int argc, char* argv[] )
{
    const bool listen_mode = argc == 4 && !strcmp( argv[1], "-l" );
    if ( !( argc == 3 || listen_mode ) ) {
        usage( argv[0] );
    }
    signal( SIGPIPE, SIG_IGN );
    const char* host = argv[listen_mode ? 2 : 1];
    const char* port = argv[listen_mode ? 3 : 2];
    struct sockaddr_in addr = make_addr( host, port );
    int sock;

    if ( listen_mode ) {
        const int ls = socket( AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0 );
        const int one = 1;
        setsockopt( ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one ); /* reuse the port right away */
        if ( ls < 0 || bind( ls, (struct sockaddr*)&addr, sizeof addr ) < 0 || listen( ls, 1 ) < 0 ) {
            die( "listen on %s", name_of( &addr ) );
        }
        fprintf( stderr, "DEBUG: Listening for incoming connection on %s...\n", name_of( &addr ) );
        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        sock = accept( ls, (struct sockaddr*)&peer, &len );
        if ( sock < 0 ) {
            die( "accept" );
        }
        close( ls );
        addr = peer;
        fprintf( stderr, "DEBUG: New connection from %s.\n", name_of( &addr ) );
    } else {
        sock = socket( AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0 );
        fprintf( stderr, "DEBUG: Connecting to %s...\n", name_of( &addr ) );
        if ( sock < 0 || connect( sock, (struct sockaddr*)&addr, sizeof addr ) < 0 ) {
            die( "connect to %s", name_of( &addr ) );
        }
        fprintf( stderr, "DEBUG: Successfully connected to %s.\n", name_of( &addr ) );
    }

    copy_stdio( sock, name_of( &addr ) );
    close( sock );
    return 0;
}
