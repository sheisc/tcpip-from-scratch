/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

/*
 * A minimal test harness.
 *
 *   TEST( name ) { CHECK( cond ); CHECK_EQ( a, b ); }
 *   int main( void ) { RUN( name ); return test_summary( "suite" ); }
 *
 * Failed checks are reported with file:line but don't stop the test.
 */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static int test_checks;
static int test_failures;
static const char* test_current;

#define TEST( name ) static void name( void )

#define RUN( name )                                                                                                \
    do {                                                                                                           \
        test_current = #name;                                                                                      \
        const int before_ = test_failures;                                                                         \
        name();                                                                                                    \
        printf( "%-50s %s\n", #name, test_failures == before_ ? "ok" : "FAILED" );                                 \
        fflush( stdout ); /* so a hanging test still shows how far it got */                                       \
    } while ( 0 )

#define CHECK( cond )                                                                                              \
    do {                                                                                                           \
        ++test_checks;                                                                                             \
        if ( !( cond ) ) {                                                                                         \
            ++test_failures;                                                                                       \
            printf( "  %s:%d: [%s] CHECK(%s) failed\n", __FILE__, __LINE__, test_current, #cond );                 \
        }                                                                                                          \
    } while ( 0 )

#define CHECK_EQ( a, b )                                                                                           \
    do {                                                                                                           \
        ++test_checks;                                                                                             \
        const uint64_t a_ = (uint64_t)( a ), b_ = (uint64_t)( b );                                                 \
        if ( a_ != b_ ) {                                                                                          \
            ++test_failures;                                                                                       \
            printf( "  %s:%d: [%s] %s == %s failed: %" PRIu64 " != %" PRIu64 "\n",                                 \
                    __FILE__,                                                                                      \
                    __LINE__,                                                                                      \
                    test_current,                                                                                  \
                    #a,                                                                                            \
                    #b,                                                                                            \
                    a_,                                                                                            \
                    b_ );                                                                                          \
        }                                                                                                          \
    } while ( 0 )

/* Compare a buffer with a C string. */
#define CHECK_BYTES( data, len, str )                                                                              \
    do {                                                                                                           \
        ++test_checks;                                                                                             \
        const size_t l_ = strlen( str );                                                                           \
        if ( (size_t)( len ) != l_ || memcmp( ( data ), ( str ), l_ ) != 0 ) {                                     \
            ++test_failures;                                                                                       \
            printf( "  %s:%d: [%s] expected \"%s\", got \"%.*s\"\n",                                               \
                    __FILE__,                                                                                      \
                    __LINE__,                                                                                      \
                    test_current,                                                                                  \
                    ( str ),                                                                                       \
                    (int)( len ),                                                                                  \
                    (const char*)( data ) );                                                                       \
        }                                                                                                          \
    } while ( 0 )

static inline int test_summary( const char* suite )
{
    if ( test_failures ) {
        printf( "%s: %d of %d checks FAILED\n", suite, test_failures, test_checks );
        return 1;
    }
    printf( "%s: all %d checks passed\n", suite, test_checks );
    return 0;
}
