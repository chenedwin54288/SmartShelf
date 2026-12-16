#include "../SmartShelfRow/RowSelection.h"
#include "../SmartShelfRow/RowController.h"
#include <cassert>
#include <initializer_list>

int main() {
  RowSelection current;
  for (const char *arg : {"a", "b", "c", "d", "C", "c wake", "C off", "c connected"}) {
    assert(RowSelection::parse(arg, current));
    const auto stored = RowSelection::restore(current.savedCode());
    assert(current.mode == stored.mode && current.wifi == stored.wifi);
    assert(current.offline() == !strcmp(arg, "C off"));
    const bool isC = current.mode == RowMode::LowPower;
    assert(current.deepSleep() == (isC && strcmp(arg, "c connected") != 0));
    if (strlen(arg) == 1) assert(current.savedCode() == static_cast<uint8_t>(current.mode));
    if (isC) {
      RowController row;
      row.selectMode(current.mode);
      assert(!row.running() && row.idle() && row.strategy().usesScale && row.strategy().usesCamera);
      assert(!row.strategy().checkDue(0, UINT32_MAX));
      assert(row.strategy().checkDue(6, 0));
    }
  }
  for (const char *invalid : {"", "x", "c o", "d off", "b connected", "c off wake", "coff"}) {
    assert(!RowSelection::parse(invalid, current));
    assert(current.wifi == CWifi::Connected);
  }
  assert(RowSelection::parse("c", current) && current.wifi == CWifi::Wake);
  assert(RowSelection::restore('C').wifi == CWifi::Wake);
  assert(RowSelection::restore(0xff).mode == RowMode::Fusion);
  assert(RowSelection::parse("c off", current) && current.offline());
  assert(RowSelection::parse("a", current) && !current.offline() && !current.deepSleep());
}
