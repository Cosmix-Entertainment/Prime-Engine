#include "Reflection.hpp"

// Reflection helpers live here. Today the only reflection the engine needs is
// in the PrimeExposed macro (Registry.hpp), which is header-only because it
// must expand inside each class body.
//
// This file is the home for anything that needs a non-template reflection
// helper at runtime - e.g. walking a class's members for serialisation. The
// header includes <meta>; keep heavy metaprogramming out of it.
