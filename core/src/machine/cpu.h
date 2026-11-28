// A 68000 core (Moira, MIT) wired to a bus. Each Sega CD CPU is one instance.
#pragma once

#include "Moira.h"

#include <cstdint>

namespace snr {

class Bus {
public:
    virtual ~Bus() = default;
    virtual uint8_t read8(uint32_t addr) = 0;
    virtual uint16_t read16(uint32_t addr) = 0;
    virtual void write8(uint32_t addr, uint8_t v) = 0;
    virtual void write16(uint32_t addr, uint16_t v) = 0;
};

class Cpu final : public moira::Moira {
public:
    explicit Cpu(Bus& bus) : bus_(bus) { setModel(moira::Model::M68000); }

    // Starts in supervisor mode with interrupts masked, at the given PC and stack.
    void boot(uint32_t pc, uint32_t ssp) {
        reset();
        setSR(0x2700);
        setSP(ssp);
        setPC(pc);
        setPC0(pc);
        // Refill the prefetch queue, as the 68000 does after a reset or a jump.
        setIRD(bus_.read16(pc & 0xFFFFFF));
        setIRC(bus_.read16((pc + 2) & 0xFFFFFF));
    }

private:
    moira::u8 read8(moira::u32 a) const override { return bus_.read8(a & 0xFFFFFF); }
    moira::u16 read16(moira::u32 a) const override { return bus_.read16(a & 0xFFFFFF); }
    void write8(moira::u32 a, moira::u8 v) const override { bus_.write8(a & 0xFFFFFF, v); }
    void write16(moira::u32 a, moira::u16 v) const override { bus_.write16(a & 0xFFFFFF, v); }

    Bus& bus_;
};

}  // namespace snr
