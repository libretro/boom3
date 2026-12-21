/*
   idDEntry is the cached listing for one directory, and FindName is how a
   searchpath probe is answered from it: the name the engine asked for,
   matched case-insensitively against what is really on disc.

   The walk this replaced compared every name in the listing in order and
   took the first that matched, so this checks the hash agrees with that
   walk - the same answer and, where a case-sensitive filesystem holds two
   names that differ only in case, the same one of them - over randomised
   listings and probes.
*/
#include "sys/platform.h"
#include "idlib/containers/StrList.h"
#include "idlib/containers/HashIndex.h"
#include <stdio.h>
#include <stdlib.h>

#include "dentry_class.inc"
#include "dentry_impl.inc"

static unsigned long rs = 12345;
static unsigned rnd( unsigned n ) { rs = rs * 6364136223846793005ULL + 1442695040888963407ULL; return (unsigned)((rs >> 33) % n); }

static void randName( idStr &s ) {
	static const char *stems[] = { "texture", "TEXTURE", "Model", "sound", "SoUnD", "gui", "a", "ab", "abc", "light", "LIGHT", "_bump", "x" };
	int parts = 1 + rnd(3);
	s = "";
	for ( int i = 0; i < parts; i++ ) {
		s += stems[ rnd( sizeof(stems)/sizeof(stems[0]) ) ];
	}
	switch ( rnd(5) ) {
		case 0: s += ".tga"; break;
		case 1: s += ".TGA"; break;
		case 2: s += ".jpg"; break;
		case 3: s += ".dds"; break;
		default: break;
	}
}

int main( void ) {

	long trials = 0, mismatches = 0, hits = 0, misses = 0, dupes = 0;

	for ( int iter = 0; iter < 4000; iter++ ) {
		idStrList list;
		int n = rnd( 60 );
		for ( int i = 0; i < n; i++ ) {
			idStr nm; randName( nm );
			list.Append( nm );
		}

		idDEntry e;
		e.Init( "some/dir", "", list );

		// Probe with names drawn from the list (exact and case-mangled) and
		// with names that may not be there at all.
		for ( int p = 0; p < 40; p++ ) {
			idStr probe;
			if ( n > 0 && rnd(2) ) {
				probe = list[ rnd(n) ];
				if ( rnd(2) ) {
					// mangle the case
					for ( int c = 0; c < probe.Length(); c++ ) {
						if ( rnd(2) ) probe[c] = idStr::ToUpper( probe[c] );
						else          probe[c] = idStr::ToLower( probe[c] );
					}
				}
			} else {
				randName( probe );
			}

			// reference answer: first index whose name matches case-insensitively,
			// exactly as the code this replaces decided it
			int want = -1;
			for ( int i = 0; i < list.Num(); i++ ) {
				if ( !list[i].Icmp( probe ) ) { want = i; break; }
			}

			int got = e.FindName( probe );

			trials++;
			if ( want == -1 ) {
				misses++;
				if ( got != -1 ) { mismatches++; printf( "MISS-MISMATCH probe=%s got=%d (%s)\n", probe.c_str(), got, list[got].c_str() ); }
			} else {
				hits++;
				// the hash walks its chain in insertion order, so a name that
				// appears twice may resolve to either copy: the name has to
				// match, the index need not be the first one
				if ( got == -1 ) {
					mismatches++; printf( "HIT-MISSED probe=%s want=%d (%s)\n", probe.c_str(), want, list[want].c_str() );
				} else if ( list[got].Icmp( probe ) ) {
					mismatches++; printf( "WRONG-NAME probe=%s got=%s\n", probe.c_str(), list[got].c_str() );
				} else if ( got != want ) {
					mismatches++; printf( "INDEX-MISMATCH probe=%s want=%d got=%d\n", probe.c_str(), want, got );
				}
			}
		}
	}
	printf( "trials=%ld hits=%ld misses=%ld duplicate-name-resolutions=%ld mismatches=%ld\n", trials, hits, misses, dupes, mismatches );
	return mismatches ? 1 : 0;
}
