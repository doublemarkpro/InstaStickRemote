// c++ -std=c++11 -Iinclude tests/connection_retry_test.cpp -o connection_retry_test
#include "connection_retry.h"
#include <cassert>
#include <cstdio>

using Action = ConnectionRetry::Action;

static void check(uint32_t start) {
    ConnectionRetry retry;
    assert(!retry.pending() && !retry.count());
    assert(!retry.schedule(start, false));
    assert(retry.schedule(start, true));
    assert(!retry.schedule(start + 1, true));
    assert(retry.pending() && retry.count() == 1);
    assert(retry.poll(start + 1499, true) == Action::Wait);
    assert(retry.poll(start + 1500, false) == Action::Wait);
    assert(retry.poll(start + 1700, true) == Action::Scan);
    assert(retry.poll(start + 1701, true) == Action::Wait);
    assert(retry.schedule(start + 2000, true));
    assert(retry.count() == 2);
    assert(retry.poll(start + 4999, true) == Action::Wait);
    assert(retry.poll(start + 5000, true) == Action::Scan);
    assert(!retry.schedule(start + 6000, true));
    assert(!retry.pending());
    retry.reset();
    assert(retry.schedule(start, true));
    assert(retry.poll(start + 4500, false) == Action::Stop);
    assert(!retry.pending());
    retry.reset();
    assert(retry.schedule(start, true));
    retry.reset();
    assert(!retry.count() && retry.poll(start + 5000, true) == Action::Wait);
}

int main() {
    check(0);
    check(UINT32_MAX - 500);
    std::puts("PASS saved camera only, release gate, 1.5/3s, 2 retry limit, cancellation, rollover");
}
