// freecam_glue.cpp - the camera core, compiled as C++ for tests that link it with C++.
//
// freecam.c is C99 and the game build compiles it with zig cc. This is the same source
// built as C++ for the host tests, where everything else is C++: one file to pull in
// instead of a compiler flag that would have to be explained at three call sites.

#include "freecam.c"
