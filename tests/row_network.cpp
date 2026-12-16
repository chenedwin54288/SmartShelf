#include "../SmartShelfRow/RowNetworkConfig.h"
#include <cassert>

int main() {
  using namespace RowNetwork;
  static_assert(hotspotHost("row-1") == 11);
  static_assert(hotspotHost("row-2") == 12);
  static_assert(hotspotHost("row-3") == 0);
  static_assert(retryMs(true, false) == 2000 && retryMs(true, true) == 2000);
  static_assert(retryMs(false, false) == 15000 && retryMs(false, true) == 30000);

  const uint32_t start = UINT32_MAX - 999;
  assert(!retryDue(start + 1999, start, true, false, 0));
  assert(retryDue(start + 2000, start, true, false, 0));
  // An association just before the deadline must get its own 2 s IP window.
  assert(!retryDue(start + 2000, start, true, true, start + 1900));
  assert(retryDue(start + 3900, start, true, true, start + 1900));
  assert(!retryDue(start + 3901, start + 3900, true, true, start + 1900));
  assert(!retryDue(29999, 0, false, true, 100));
  assert(retryDue(30000, 0, false, true, 100));

  JoinRetry join;
  join.started(0);
  assert(join.joining && !join.overdue(2000));
  join.disconnected(2400);  // First failure triggers the core's own retry.
  assert(join.joining && !join.overdue(4400));
  join.disconnected(4800);
  assert(!join.joining && !retryDue(6799, join.since, true, false, 0));
  assert(retryDue(6800, join.since, true, false, 0));
  join.started(6800);
  assert(!join.overdue(9200));
  join.disconnected(9300);
  assert(!join.joining && retryDue(11300, join.since, true, false, 0));
  join.started(start);
  assert(!join.overdue(start + 9999));
  assert(join.overdue(start + 10000));
  join.finished(start + 10100);
  assert(!join.overdue(start + 20200));
}
