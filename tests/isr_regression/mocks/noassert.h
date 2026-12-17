/* Release-style: asserts compiled out (include AFTER the repo assert.h mock). */
#pragma once
#undef assert
#define assert(x) ((void)0)
