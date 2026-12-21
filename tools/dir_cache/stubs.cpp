#include "sys/platform.h"
#include "idlib/Lib.h"
#include <stdio.h>
#include <stdlib.h>
// Enough of the engine's globals to let idStr/idHashIndex/idHeap link in a
// test harness.  Nothing here is exercised by the test itself.
idCommon *     common        = NULL;
idCVarSystem * cvarSystem    = NULL;
idSys *        sys           = NULL;
class idSIMDProcessor; idSIMDProcessor *SIMDProcessor = NULL;
idSys *        idLib::sys    = NULL;
idCommon *     idLib::common = NULL;
idCVarSystem * idLib::cvarSystem = NULL;
extern "C" unsigned int encoding_crc32( unsigned int crc, const unsigned char *buf, unsigned int len ) {
	(void)buf; (void)len; return crc;
}
