#include <assert.h>
#include <stdio.h>
#include "../components/dji_camera_sdk/ble/nano_scan.h"

int main(void)
{
    // Flags followed by a classic manufacturer field. A MAC byte can have
    // the newer format's flag set without changing this ten-byte layout.
    uint8_t classic[] = {
        2, 1, 6, 13, 0xff, 0xaa, 0x08, 0x19, 0, 0, 1, 2, 4, 4, 5, 6, 2
    };
    assert(nano_scan_matches(classic, sizeof(classic)));
    for (size_t n = 0; n < sizeof(classic); ++n) assert(!nano_scan_matches(classic, n));
    classic[16] = 3;
    assert(!nano_scan_matches(classic, sizeof(classic))); // asleep, even for a remembered MAC
    classic[16] = 2;
    classic[7] = 0x18;
    assert(!nano_scan_matches(classic, sizeof(classic))); // Action 6
    classic[7] = 0x19;
    classic[5] = 0xab;
    assert(!nano_scan_matches(classic, sizeof(classic)));

    uint8_t product[] = {15, 0xff, 0xaa, 8, 0, 0, 0, 0xee, 0, 4, 0, 0, 0, 0, 222, 0};
    assert(nano_scan_matches(product, sizeof(product)));
    for (size_t n = 0; n < sizeof(product); ++n) assert(!nano_scan_matches(product, n));
    product[9] = 0;
    assert(!nano_scan_matches(product, sizeof(product)));
    product[9] = 4;
    product[14] = 223;
    assert(!nano_scan_matches(product, sizeof(product)));

    const uint8_t name_only[] = {5, 9, 'N', 'a', 'n', 'o', 3, 3, 0xf0, 0xff};
    const uint8_t short_id[] = {6, 0xff, 0xaa, 8, 0x19, 0, 0xc0};
    const uint8_t broken[] = {0xff, 0xff, 0xaa, 8, 0x19, 0};
    assert(!nano_scan_matches(name_only, sizeof(name_only)));
    assert(!nano_scan_matches(short_id, sizeof(short_id)));
    assert(!nano_scan_matches(broken, sizeof(broken)));

    const uint8_t mac[] = {1, 2, 3, 4, 5, 6};
    const uint8_t other[] = {1, 2, 3, 4, 5, 7};
    assert(nano_same_peer(mac, 1, mac, 1));
    assert(!nano_same_peer(mac, 1, mac, 0));
    assert(!nano_same_peer(mac, 1, other, 1));
    puts("DJI Nano advertisement tests passed");
    return 0;
}
