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
    // Side-effect-free read for the disassembler.
    virtual uint16_t peek16(uint32_t addr) = 0;
    // The CPU is taking an interrupt of this level (the acknowledge cycle).
    virtual void interruptAcknowledged(int level) = 0;
};

class Cpu final : public moira::Moira {
public:
    explicit Cpu(Bus& bus) : bus_(bus) { setModel(moira::Model::M68000); }

    // Starts in supervisor mode with interrupts masked, at the given PC and stack.
    void boot(uint32_t pc, uint32_t ssp) {
        reset();
        setSR(0x2700);
        setSP(ssp);
        jumpTo(pc);
    }

    // Sets the PC and refills the prefetch queue, as the 68000 does after a jump.
    void jumpTo(uint32_t pc) {
        pc &= 0xFFFFFF;
        setPC(pc);
        setPC0(pc);
        setIRD(bus_.read16(pc));
        setIRC(bus_.read16((pc + 2) & 0xFFFFFF));
    }

    // Returns from a subroutine: pops the return address and jumps to it.
    void rts() {
        uint32_t sp = getSP();
        uint32_t ret = uint32_t(bus_.read16(sp & 0xFFFFFF)) << 16 | bus_.read16((sp + 2) & 0xFFFFFF);
        setSP(sp + 4);
        jumpTo(ret);
    }

    // Save state: everything the core keeps between instructions.
    template <class S>
    void state(S& s) {
        s.pod(clock);
        s.pod(reg);
        s.pod(queue);
        s.pod(irqMode);
        s.pod(ipl);
        s.pod(fcl);
        s.pod(fcSource);
        s.pod(exception);
        s.pod(cp);
        s.pod(loopModeDelay);
        s.pod(readBuffer);
        s.pod(writeBuffer);
        s.pod(flags);
    }

    void setCarry(bool c) { setCCR(uint8_t((getCCR() & ~1) | (c ? 1 : 0))); }

private:
    moira::u8 read8(moira::u32 a) const override { return bus_.read8(a & 0xFFFFFF); }
    moira::u16 read16(moira::u32 a) const override { return bus_.read16(a & 0xFFFFFF); }
    moira::u16 read16Dasm(moira::u32 a) const override { return bus_.peek16(a & 0xFFFFFF); }
    void write8(moira::u32 a, moira::u8 v) const override { bus_.write8(a & 0xFFFFFF, v); }
    void write16(moira::u32 a, moira::u16 v) const override { bus_.write16(a & 0xFFFFFF, v); }
    void willInterrupt(moira::u8 level) override { bus_.interruptAcknowledged(level); }

    Bus& bus_;
};

}  // namespace snr
