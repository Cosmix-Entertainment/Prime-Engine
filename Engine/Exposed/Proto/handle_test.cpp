// Standalone proof for Handle/HandleTable, compiled against Proto.cpp.
//
// WHY STANDALONE: this exercises the table directly, so a failure names the
// table rather than appearing as a mysterious engine behaviour. Proto.cpp
// compiles on its own (no platform deps), so this links with it.
//
// WHAT IT PROVES, in order:
//   1. A live handle resolves to its object.
//   2. After release, that SAME handle resolves to nullptr (stale = safe).
//   3. A new object reusing the index gets a DIFFERENT generation, so the old
//      handle still resolves to nullptr - it does not silently address the new
//      object. That is the whole reason generation exists.
//   4. An out-of-range handle resolves to nullptr instead of reading OOB.

#include "Engine/Exposed/Proto/Proto.h"
#include <cstdio>

static int failures = 0;
static void check(bool cond, const char* what) {
    printf("  %s  %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) failures++;
}

int main() {
    HandleTable table;

    Exposed a;
    Exposed b;

    Handle ha = table.add(&a);
    Handle hb = table.add(&b);
    printf("added: a=%u.%u b=%u.%u\n", ha.index, ha.generation, hb.index, hb.generation);

    // 1. Live handles resolve.
    check(table.resolve(ha) == &a, "live handle a resolves to a");
    check(table.resolve(hb) == &b, "live handle b resolves to b");
    check(ha.index != hb.index, "distinct indices for distinct objects");

    // 2. Release makes the handle stale.
    table.release(ha);
    check(table.resolve(ha) == nullptr, "released handle a resolves to nullptr");
    check(table.resolve(hb) == &b, "b is unaffected by a's release");

    // 3. Index reuse must NOT revive the old handle.
    Exposed c;
    Handle hc = table.add(&c);
    printf("reused slot: c=%u.%u (a was %u.%u)\n", hc.index, hc.generation, ha.index, ha.generation);
    check(hc.index == ha.index, "c reused a's index (the free slot)");
    check(hc.generation != ha.generation, "c's generation differs from a's");
    check(table.resolve(ha) == nullptr, "STALE a still resolves to nullptr, not to c");
    check(table.resolve(hc) == &c, "new handle c resolves to c");

    // 4. Out of range is safe.
    Handle wild{ 9999, 1 };
    check(table.resolve(wild) == nullptr, "out-of-range handle resolves to nullptr");

    // 5. size() tracks live objects only.
    check(table.size() == 2, "size counts live objects (b and c), not freed slots");

    printf("%s (%d failures)\n", failures == 0 ? "HANDLES: ALL PASS" : "HANDLES: FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
