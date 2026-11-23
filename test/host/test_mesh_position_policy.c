/* Independent expected policy: zero denies, first permitted slot broadcasts,
 * public keys cap at 15 bits, and a local master never edits permissions. */
#include "mesh_config.h"
#include "mesh_proto.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    mesh_config_t c;
    int bad;
    assert(mesh_config_parse("pos = on\npos_bits = 13\nch1.name = Private\nch1.psk = AQ==\n", &c, &bad));
    assert(!bad && mesh_config_position_channel(&c) == 0 && c.channels[0].position_precision == 13 &&
           !c.channels[1].position_precision);
    assert(mesh_config_parse("pos = off\npos_bits = 32\n", &c, &bad));
    assert(!c.channels[0].position_precision && mesh_config_position_channel(&c) == -1);
    assert(mesh_config_parse(
        "pos = on\npos_bits = 32\nch0.pos_bits = 0\nch1.name = Private\nch1.psk = "
        "AAECAwQFBgcICQoLDA0ODw==\nch1.pos_bits = 32\nch2.name = Public\nch2.psk = AQ==\nch2.pos_bits = 32\n",
        &c, &bad));
    assert(!bad && mesh_config_position_channel(&c) == 1);
    assert(mesh_config_position_precision(&c, 0) == 0 && mesh_config_position_precision(&c, 1) == 32 &&
           mesh_config_position_precision(&c, 2) == 15);
    assert(!mesh_config_position_precision(&c, -1) && !mesh_config_position_precision(&c, 32));
    c.channels[1].enabled = false;
    assert(mesh_config_position_channel(&c) == 2);
    c.position_enabled = false;
    assert(mesh_config_position_channel(&c) == -1 && c.channels[2].position_precision == 32);
    char saved[6144];
    assert(mesh_config_format(&c, saved, sizeof saved));
    assert(strstr(saved, "ch2.pos_bits = 32\n") && !strstr(saved, "\npos_bits ="));
    assert(mesh_config_parse(saved, &c, &bad) && !bad && !c.position_enabled &&
           c.channels[2].position_precision == 32);
    c.position_enabled = true;
    assert(mesh_config_position_channel(&c) == 2);
    assert(
        mesh_config_parse("pos = on\nch0.pos_bits = 257\nch1.pos_bits = -1\nch2.pos_bits = 12x\n", &c, &bad));
    assert(bad == 3 && mesh_config_position_channel(&c) == -1);
    assert(mesh_config_parse("ch0.pos_bits = 12\npos = off\n", &c, &bad));
    assert(!c.position_enabled && c.channels[0].position_precision == 12);
    const uint8_t future_source[] = {0x28, 4};
    mesh_pos_t position;
    assert(mesh_pos_decode(future_source, sizeof future_source, &position) && position.location_source == 4);
    puts(
        "mesh position policy: migration, independent consent, public ceiling, disabled slots and malformed "
        "values passed");
    return 0;
}
