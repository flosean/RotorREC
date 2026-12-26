#include <assert.h>
#include "../components/dji_camera_sdk/ble/camera_picker.c"

static char report[1036];
static void check(uint32_t now, const char *state)
{
    int n = picker_report(report, sizeof(report), now);
    assert(n > 0 && (size_t)n == strlen(report) && strstr(report, state));
}

int main(void)
{
    uint8_t a[6] = {1}, peer[7];
    const uint8_t adv[] = {2,1,6, 5,9,'A',34,92,1};
    const uint8_t bad[] = {6,9,'B'};
    assert(!picker_used() && picker_link_begin(false, NULL) == PICK_NORMAL && picker_begin(0));
    check(1, "waiting");
    picker_link_end();
    check(2, "scanning");
    picker_cancel();
    assert(picker_used());
    assert(picker_begin(3));
    observe(a, 1, -12, adv, 3, 6);
    check(4, "waiting");
    scan_end(true);
    check(5, "scanning");
    assert(!pick.count && !picker_choose(pick.id, 0, 5));
    observe(a, 2, -5, adv, 3, 6);
    observe(a, 1, -120, adv, 3, 6);
    observe(a, 1, -44, bad, 3, 0);
    observe(a, 0, -22, bad, 3, 0);
    scan_end(true);
    observe(a, 1, -5, adv, 3, 6);
    assert(pick.count == 2 && pick.list[0].key[6] == 0 && pick.list[1].rssi == -44);
    check(8, "ready");
    assert(strstr(report, "A???") && strstr(report, "01:00:00:00:00:00"));
    assert(!picker_choose(pick.id-1, 1, 8) && !picker_choose(pick.id, 2, 8));
    assert(picker_choose(pick.id, 1, 8) && !picker_begin(8));
    picker_cancel();
    assert(picker_pairing() && picker_link_begin(false, NULL) == PICK_BLOCKED);
    assert(picker_link_begin(true, peer) == PICK_SELECTED && peer[0] == 1 && peer[6] == 1);
    assert(!picker_matches(a, 0) && picker_matches(a, 1));
    a[0] = 2;
    assert(!picker_matches(a, 1));
    picker_finish(false, false);
    picker_link_end();
    check(10, "failed");
    uint8_t full[26] = {25,9};
    memset(full+2, 'Z', 24);
    assert(picker_begin(UINT32_MAX-10));
    check(UINT32_MAX-5, "scanning");
    for (int i = 1; i <= 20; ++i) {
        a[0] = (uint8_t)i;
        observe(a, 1, -125+i, full, sizeof(full), 0);
    }
    scan_end(true);
    check(100, "ready");
    assert(pick.count == 8 && pick.list[0].key[0] == 20 && pick.list[7].key[0] == 13);
    assert(picker_report(report, 25, 101) < 0);
    assert(!picker_choose(pick.id, 0, 60000));
    check(60000, "idle");
    assert(picker_begin(0));
    check(0, "scanning");
    check(12001, "scan_error");
    assert(!picker_busy() && picker_begin(0));
    check(0, "scanning");
    scan_end(false);
    check(1, "scan_error");
    assert(picker_link_begin(false, NULL) == PICK_NORMAL && picker_begin(0));
    check(30001, "scan_error");
    picker_link_end();
    assert(picker_begin(0));
    picker_unavailable();
    check(1, "scan_error");
    assert(!picker_begin(2) && !picker_busy());
    puts("Camera picker scan isolation, identity, bounds, timeout and rollover passed.");
    return 0;
}
