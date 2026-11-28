#include "test.h"

#include "../core/src/machine/justifier.h"
#include "../core/src/machine/vdp.h"

using snr::Justifier;
using snr::Vdp;

TEST(justifier_port_protocol) {
    Justifier g;
    g.connected = true;
    CHECK_EQ(g.read(0x40), uint8_t(0x30));  // TH high: detection
    CHECK_EQ(g.read(0x60), uint8_t(0x30));
    CHECK_EQ(g.read(0x00), uint8_t(0x73));  // blue gun, nothing pressed
    g.trigger = true;
    CHECK_EQ(g.read(0x00), uint8_t(0x72));
    g.start = true;
    CHECK_EQ(g.read(0x00), uint8_t(0x70));
    CHECK_EQ(g.read(0x20), uint8_t(0x73));  // pink gun: not there
    CHECK(Justifier::blueSelected(0x00));
    CHECK(!Justifier::blueSelected(0x20));
    g.x = 319;
    g.y = 223;
    CHECK_EQ(g.hvAt(), uint16_t(0xDF9F));
}

TEST(vdp_external_interrupt_and_hv_latch) {
    Vdp v;
    v.reset();
    v.writeControl(0x8104);  // mode 5
    v.raiseExternal();
    CHECK_EQ(v.irqLevel(), 0);  // register 11 bit 3 off
    v.writeControl(0x8B08);
    CHECK_EQ(v.irqLevel(), 2);
    v.acknowledge(2);
    CHECK_EQ(v.irqLevel(), 0);

    v.startLine(10);
    uint16_t live = v.hvCounter(0, 100);
    CHECK_EQ(live >> 8, 10);
    v.setHvLatch(0x10000 | 0x3232);
    CHECK_EQ(v.hvCounter(50, 100), uint16_t(0x3232));
    // Turning the latch on asks the machine to freeze the counter; turning it off frees it.
    CHECK(!v.takeLatchRequest());
    v.writeControl(0x8002);
    CHECK(v.takeLatchRequest());
    CHECK(!v.takeLatchRequest());
    v.writeControl(0x8002);  // already on: no new request
    CHECK(!v.takeLatchRequest());
    v.writeControl(0x8000);
    CHECK_EQ(v.hvLatch(), 0u);
    CHECK_EQ(v.hvCounter(0, 100) >> 8, 10);
}
