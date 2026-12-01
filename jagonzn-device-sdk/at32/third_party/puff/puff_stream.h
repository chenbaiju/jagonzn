/* puff.h
  Copyright (C) 2002-2013 Mark Adler, all rights reserved
  version 2.3, 21 Jan 2013

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the author be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Mark Adler    madler@alumni.caltech.edu
 */
/* ALTERED VERSION: Jagonzn bounded streaming interface. */
#ifndef TL_PUFF_STREAM_H
#define TL_PUFF_STREAM_H
#include <stddef.h>
#ifndef NIL
#define NIL ((unsigned char *)0)
#endif
#if defined(INFLATE_ALLOW_INVALID_DISTANCE_TOOFAR_ARRR)
#error "Invalid distances are forbidden"
#endif
typedef int (*tl_inflate_emit)(void *, unsigned char);
int tl_inflate(unsigned char [8192], tl_inflate_emit, void *, const unsigned char *, size_t, size_t);
#endif
