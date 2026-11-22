// The class database's declarations are header-only (exposedDB::GetData() is a
// function-local static in Registry.hpp), and the PrimeExposed macro is
// header-only too. This translation unit exists so core.pbs has something to
// compile, and so any future non-inline registry code has a home.
//
// Nothing in here yet on purpose: adding a definition before the header's
// inline function would risk a duplicate-symbol link error for no benefit.
#include "Registry.hpp"
