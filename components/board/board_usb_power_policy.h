#pragma once
#include <cstdint>

/* LILYGO V2 schematic pp. 2/6: boost supplies both branches; IO10 gates
 * Type-A alone. Always disconnect a load before removing its source. */
class BoardUsbPowerPolicy
{
public:
    template <class Hardware>
    bool apply(Hardware &hw, uint8_t wanted)
    {
        if (known_ && applied_ == wanted) {
            return true;
        }
        if ((!known_ || ((applied_ & 2) && !(wanted & 2))) && !hw.type_a(false)) {
            return fail(hw);
        }
        if ((!known_ || (applied_ != 0) != (wanted != 0)) && !hw.boost(wanted != 0)) {
            return fail(hw);
        }
        if ((wanted & 2) && (!known_ || !(applied_ & 2)) && !hw.type_a(true)) {
            return fail(hw);
        }
        applied_ = wanted;
        known_ = true;
        return true;
    }
    uint8_t applied() const
    {
        return applied_;
    }
    bool known() const
    {
        return known_;
    }
    void invalidate()
    {
        known_ = false;
        applied_ = 0;
    }

private:
    template <class Hardware>
    bool fail(Hardware &hw)
    {
        const bool disconnected = hw.type_a(false);
        const bool stopped = hw.boost(false);
        applied_ = 0;
        known_ = disconnected && stopped;
        return false;
    }
    uint8_t applied_ = 0;
    bool known_ = false;
};
