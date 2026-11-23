/* Independent truth table from the V2 schematic pp. 2/6 and LILYGO's
 * SetEthernetPowerEnabled/DisableOtgPowerLocked. */
#include "board_usb_power_policy.h"
#include <cassert>
#include <cstdio>
#include <vector>

struct Hardware {
    bool boost_on = false, type_a_on = false;
    int fail_at = -1, calls = 0;
    std::vector<int> writes;
    bool write(int value)
    {
        writes.push_back(value);
        return calls++ != fail_at;
    }
    bool type_a(bool on)
    {
        if (!write(on ? 3 : 2)) {
            return false;
        }
        type_a_on = on;
        return true;
    }
    bool boost(bool on)
    {
        if (!write(on ? 1 : 0)) {
            return false;
        }
        boost_on = on;
        return true;
    }
};
int main()
{
    const bool boost[] = {false, true, true, true};
    const bool gate[] = {false, false, true, true};
    for (unsigned from = 0; from < 4; ++from) {
        for (unsigned to = 0; to < 4; ++to) {
            Hardware hw;
            BoardUsbPowerPolicy power;
            assert(power.apply(hw, from));
            hw.writes.clear();
            assert(power.apply(hw, to));
            assert(hw.boost_on == boost[to] && hw.type_a_on == gate[to]);
            assert(power.known() && power.applied() == to);
            /* Ethernet must never cycle a Type-A device that remains enabled. */
            if ((from == 2 && to == 3) || (from == 3 && to == 2)) {
                assert(hw.writes.empty());
            }
            if (from == to) {
                assert(hw.writes.empty());
            }
        }
    }
    for (int operation = 0; operation < 3; ++operation) {
        Hardware hw;
        hw.fail_at = operation;
        BoardUsbPowerPolicy power;
        assert(!power.apply(hw, 3));
        assert(power.known() && power.applied() == 0);
        assert(!hw.type_a_on && !hw.boost_on);
        assert(power.apply(hw, 3));
        assert(hw.type_a_on && hw.boost_on);
    }
    Hardware hw;
    BoardUsbPowerPolicy power;
    assert(power.apply(hw, 3));
    power.invalidate();
    hw.boost_on = hw.type_a_on = false;
    assert(!power.known() && power.apply(hw, 3));
    assert(hw.boost_on && hw.type_a_on);
    hw.writes.clear();
    assert(power.apply(hw, 0));
    assert((hw.writes == std::vector<int>{2, 0}));
    puts(
        "USB power: independent rail truth table, no Type-A interruption, ordered stop and failure recovery "
        "pass");
}
