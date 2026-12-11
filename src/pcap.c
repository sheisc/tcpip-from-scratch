// SPDX-License-Identifier: GPL-2.0-only
#include "pcap.h"

#include <errno.h>
#include <string.h>

#define MAGIC_USEC 0xa1b2c3d4u
#define MAGIC_NSEC 0xa1b23c4du

typedef struct
{
    uint32_t magic;
    uint16_t version_major, version_minor;
    int32_t thiszone;
    uint32_t sigfigs, snaplen, linktype;
} file_header;

typedef struct
{
    uint32_t sec, frac, caplen, origlen;
} record_header;

FILE* pcap_create( const char* path )
{
    FILE* f = strcmp( path, "-" ) ? fopen( path, "wb" ) : stdout;
    if ( !f ) {
        fprintf( stderr, "%s: %s\n", path, strerror( errno ) );
        return NULL;
    }
    const file_header h = { MAGIC_USEC, 2, 4, 0, 0, PCAP_SNAPLEN, PCAP_LINKTYPE_ETHERNET };
    if ( fwrite( &h, sizeof h, 1, f ) != 1 ) {
        fprintf( stderr, "%s: write failed\n", path );
        return NULL;
    }
    return f;
}

bool pcap_write_packet( FILE* f, pcap_time ts, const void* data, size_t caplen, size_t origlen )
{
    const record_header r = { (uint32_t)ts.sec, ts.usec, (uint32_t)caplen, (uint32_t)origlen };
    return fwrite( &r, sizeof r, 1, f ) == 1 && fwrite( data, 1, caplen, f ) == caplen;
}

static uint32_t swap32( uint32_t v )
{
    return ( v >> 24 ) | ( ( v >> 8 ) & 0xff00 ) | ( ( v << 8 ) & 0xff0000 ) | ( v << 24 );
}

bool pcap_open( pcap_reader* r, const char* path )
{
    memset( r, 0, sizeof *r );
    r->f = strcmp( path, "-" ) ? fopen( path, "rb" ) : stdin;
    if ( !r->f ) {
        fprintf( stderr, "%s: %s\n", path, strerror( errno ) );
        return false;
    }
    file_header h;
    if ( fread( &h, sizeof h, 1, r->f ) != 1 ) {
        fprintf( stderr, "%s: too short to be a pcap file\n", path );
        return false;
    }
    if ( h.magic == MAGIC_USEC || h.magic == MAGIC_NSEC ) {
        r->nsec = h.magic == MAGIC_NSEC;
    } else if ( swap32( h.magic ) == MAGIC_USEC || swap32( h.magic ) == MAGIC_NSEC ) {
        r->swapped = true;
        r->nsec = swap32( h.magic ) == MAGIC_NSEC;
    } else {
        fprintf( stderr, "%s: not a pcap file (pcapng is not supported)\n", path );
        return false;
    }
    r->linktype = r->swapped ? swap32( h.linktype ) : h.linktype;
    r->snaplen = r->swapped ? swap32( h.snaplen ) : h.snaplen;
    return true;
}

void pcap_close( pcap_reader* r )
{
    if ( r->f && r->f != stdin ) {
        fclose( r->f );
    }
    r->f = NULL;
}

int pcap_read_packet( pcap_reader* r, pcap_time* ts, uint8_t* buf, size_t cap, size_t* caplen, size_t* origlen )
{
    record_header h;
    const size_t n = fread( &h, 1, sizeof h, r->f );
    if ( n == 0 ) {
        return 0;
    }
    if ( n != sizeof h ) {
        return -1;
    }
    if ( r->swapped ) {
        h.sec = swap32( h.sec );
        h.frac = swap32( h.frac );
        h.caplen = swap32( h.caplen );
        h.origlen = swap32( h.origlen );
    }
    if ( h.caplen > cap || h.caplen > PCAP_SNAPLEN ) {
        return -1;
    }
    if ( fread( buf, 1, h.caplen, r->f ) != h.caplen ) {
        return -1;
    }
    ts->sec = h.sec;
    ts->usec = r->nsec ? h.frac / 1000 : h.frac;
    *caplen = h.caplen;
    *origlen = h.origlen;
    return 1;
}
