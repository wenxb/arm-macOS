// SPDX-License-Identifier: GPL-2.0-only
// AW88461 (PID 0x2308) register sequence for the OnePlus 13, adapted from
// nixos-android-devices' aw882308 driver and the OnePlus OEM aw882xx
// aw882xx_pid_2308_reg.h definitions. No speaker protection/calibration yet;
// the fixed hardware attenuation floor follows the reference driver.
#include "Hardware.h"
#include "ErhaiAudioBoard.h"
#include "AwProfile.h"
#include "AwSysst.h"
#include "Sm8750BitI2c.h"
namespace erhai {
namespace {
constexpr unsigned kIdReg = 0x00, kSysstReg = 0x01, kSysintReg = 0x02, kSysintmReg = 0x03;
constexpr unsigned kSysctrlReg = 0x04, kSysctrl2Reg = 0x05, kI2sctrl1Reg = 0x06, kI2sctrl2Reg = 0x07;
constexpr unsigned kDbgctrlReg = 0x1f;
constexpr unsigned kChipId = 0x2308, kSoftReset = 0x55aa;
constexpr unsigned kSysstPlls = 1u << 0, kSysstClks = 1u << 4, kSysstBsts = 1u << 9;
constexpr unsigned kSysstFaults = (1u << 1) | (1u << 3);
constexpr unsigned kSysctrlPwdn = 1u << 0, kSysctrlAmppd = 1u << 1, kSysctrlBckinv = 1u << 4;
constexpr unsigned kSysctrlHmute = 1u << 8, kSysctrlI2sTxen = 1u << 13, kSysctrlUlsHmute = 1u << 15;
constexpr unsigned kVolMask = 0x3ffu, kMuteVol = 1023u, kAttenuation = 320u;   // >= 30.1 dB floor
constexpr unsigned kI2sMdMask = 0x0300u, kI2sMdMsb = 0x0100u;
constexpr unsigned kI2sFsMask = 0x00c0u, kI2sFs32 = 0x00c0u;
constexpr unsigned kI2sBckMask = 0x0030u, kI2sBck64 = 0x0020u;
constexpr unsigned kI2sSrMask = 0x000fu, kI2sSr48 = 0x0008u;
constexpr unsigned kSlotNumMask = 0x7000u, kSlotNumTdm8 = 5u << 12;
constexpr unsigned kTxSlotMask = 0x0f00u, kRxrSlotMask = 0x00f0u, kRxlSlotMask = 0x000fu;
constexpr unsigned kCcoMuxMask = 1u << 13, kCcoMuxBypass = 1u << 13;
struct Pin { Mmio reg; uint32_t ctl, io; };
struct Bus { Pin sda,scl; sm8750i2c::BitI2c io; };
Bus buses[ERHAI_AUDIO_I2C_BUSES];
Pin tdm[4];
#if ERHAI_AUDIO_AMP_RESETS > 0
Pin ampResets[ERHAI_AUDIO_AMP_RESETS];
#endif
bool busMuxed;
unsigned identified;
bool foreign(uint32_t ctl) {
    return (ctl & (1u << 11)) && !(ctl & (1u << 12));
}
uint32_t i2cCtl(uint32_t found, bool low) {
    return (found & ~0x23fu) | 3u | (low ? 0x200u : 0u);
}
void delayUs(void *, unsigned us) {
    uint64_t interval = 0;
    nanoseconds_to_absolutetime(uint64_t(us) * 1000, &interval);
    const uint64_t start = mach_absolute_time();
    while (mach_absolute_time() - start < interval) asm volatile("yield");
}
bool mapPin(Pin &pin, unsigned number, bool allowEgpio = false) {
    if (pin.reg.map) return true;
    if (!pin.reg.open(ERHAI_AUDIO_TLMM+number*0x1000,4096)) return false;
    pin.ctl=pin.reg.read(0); pin.io=pin.reg.read(4);
    if (!allowEgpio && foreign(pin.ctl)) {
        IOLog("ErhaiAudio: gpio%u is routed to island TLMM (ctl %#x), refusing\n", number, pin.ctl);
        pin.reg.close();
        return false;
    }
    return true;
}
void restore(Pin &pin) {
    if (!pin.reg.map) return;
    pin.reg.write(4,pin.io&2); pin.reg.write(0,pin.ctl); pin.reg.close();
}
void line(Pin &pin,bool high) {
    pin.reg.write(0, i2cCtl(pin.ctl, !high));
}
// Shared i2c_master_hub_0 (0x9c0000) also carries charger_pd's sc8547a and backlight buses;
// mux GPIO 72/73 and 80/81 only during an I2C burst and restore i2chub0_se4/se9 immediately after.
void ensureMuxed() {
    if (busMuxed) return;
    for (auto &b : buses) {
        b.sda.reg.write(4, 0);
        b.scl.reg.write(4, 0);
        line(b.sda, true);
        line(b.scl, true);
    }
    busMuxed = true;
    delayUs(nullptr, 12);
}
void finishBurst() {
    if (!busMuxed) return;
    for (auto &b : buses) {
        b.sda.reg.write(4, b.sda.io & 2u);
        b.sda.reg.write(0, b.sda.ctl);
        b.scl.reg.write(4, b.scl.io & 2u);
        b.scl.reg.write(0, b.scl.ctl);
    }
    busMuxed = false;
}
bool read(unsigned n, unsigned reg, unsigned &value) {
    ensureMuxed();
    uint8_t cmd=reg, bytes[2]={};
    if(buses[n/ERHAI_AUDIO_AMPS_PER_BUS].io.writeRead(0x34+n%ERHAI_AUDIO_AMPS_PER_BUS,&cmd,1,bytes,2)!=sm8750i2c::I2c::ok) return false;
    value=(unsigned(bytes[0])<<8)|bytes[1]; return true;
}
bool write(unsigned n,unsigned reg,unsigned value) {
    ensureMuxed();
    uint8_t bytes[3]={uint8_t(reg),uint8_t(value>>8),uint8_t(value)};
    return buses[n/ERHAI_AUDIO_AMPS_PER_BUS].io.write(0x34+n%ERHAI_AUDIO_AMPS_PER_BUS,bytes,3)==sm8750i2c::I2c::ok;
}
bool update(unsigned n,unsigned reg,unsigned keep,unsigned value) {
    unsigned cur=0;
    return read(n,reg,cur) && write(n,reg,(cur&keep)|value);
}
bool applyProfile(unsigned n) {
    const unsigned channel=erhai_amp_channels[n];
    for(auto entry:profile[channel]) {
        unsigned value=entry.value;
        if (entry.reg==kSysintmReg) value=0xffff;
        else if (entry.reg==kSysctrlReg) {
            value |= kSysctrlPwdn | kSysctrlAmppd | kSysctrlHmute | kSysctrlUlsHmute;
            value &= ~kSysctrlI2sTxen;
        } else if (entry.reg==kSysctrl2Reg) {
            value = (value & ~kVolMask) | kMuteVol;
        }
        if (!write(n,entry.reg,value)) return false;
    }
    return true;
}
bool configureTdm(unsigned n) {
    const unsigned ch=erhai_amp_channels[n];
    return update(n,kI2sctrl2Reg,~(kSlotNumMask|kTxSlotMask|kRxrSlotMask|kRxlSlotMask),
                  kSlotNumTdm8 | ch<<8 | ch<<4 | ch) &&
           update(n,kDbgctrlReg,~kCcoMuxMask,kCcoMuxBypass) &&
           update(n,kI2sctrl1Reg,~(kI2sMdMask|kI2sFsMask|kI2sBckMask|kI2sSrMask),
                  kI2sMdMsb | kI2sFs32 | kI2sBck64 | kI2sSr48) &&
           update(n,kSysctrlReg,~kSysctrlBckinv,kSysctrlBckinv);
}
bool waitStatus(unsigned n, unsigned want) {
    unsigned value=0;
    for(unsigned i=0; i<50; ++i) {
        if(!read(n,kSysstReg,value)) return false;
        if(value & kSysstFaults) {
            IOLog("ErhaiAudio: amp %u SYSST fault %#x\n",n,value);
            return false;
        }
        if (aw88261_sysst_ready(value) && (value & want) == want) return true;
        IOSleep(2);
    }
    IOLog("ErhaiAudio: amp %u SYSST %#x, wanted %#x\n",n,value,want);
    return false;
}
}
bool tdmPins(bool enable) {
    if(!enable) { for(auto &pin:tdm) restore(pin); return true; }
    for(unsigned i=0; i<4; ++i) {
        Pin &pin=tdm[i];
        if(!mapPin(pin,erhai_tdm_pins[i])) { tdmPins(false); return false; }
        unsigned cfg=(pin.ctl&~0x3ffu)|(2u<<6)|(1u<<2)|(i==3?1u:0u);
        pin.reg.write(0,cfg);
        if(pin.reg.read(0)!=cfg) { tdmPins(false); return false; }
    }
    return true;
}
#if ERHAI_AUDIO_AMP_RESETS > 0
bool resetAmps() {
    for (unsigned i = 0; i < ERHAI_AUDIO_AMP_RESETS; ++i) {
        Pin &pin = ampResets[i];
        if (!mapPin(pin, erhai_amp_reset_pins[i], true)) {
            for (unsigned j = 0; j < i; ++j) restore(ampResets[j]);
            return false;
        }
        // Explicit board reset pins (e.g. OnePlus 13 GPIO2) may boot with EGPIO_PRESENT=1, EGPIO_ENABLE=0;
        // set bit 12 (EGPIO_ENABLE) to hand the pad to Apps TLMM before driving output low/high.
        const uint32_t cfg = (pin.ctl & ~0x3ffu) | (1u << 9) | ((pin.ctl & (1u << 11)) ? (1u << 12) : 0u);
        pin.reg.write(0, cfg);
        pin.reg.write(4, 0);
    }
    IOSleep(1);
    for (unsigned i = 0; i < ERHAI_AUDIO_AMP_RESETS; ++i) ampResets[i].reg.write(4, 2);
    IOSleep(2);
    IOLog("ErhaiAudio: %u amplifier reset pins driven low then high\n", unsigned(ERHAI_AUDIO_AMP_RESETS));
    return true;
}
#endif
bool ampsProbe() {
#if ERHAI_AUDIO_AMP_RESETS > 0
    if (!resetAmps()) return false;
#endif
    bool programmed=false;
    for(unsigned i=0;i<ERHAI_AUDIO_I2C_BUSES;++i) {
        auto &b=buses[i];
        if(!mapPin(b.sda,erhai_i2c_pins[2*i])||!mapPin(b.scl,erhai_i2c_pins[2*i+1])) goto failed;
        b.io.configure({&b,[](void *p,bool h){line(static_cast<Bus*>(p)->sda,h);},
            [](void *p,bool h){line(static_cast<Bus*>(p)->scl,h);},
            [](void *p){return bool(static_cast<Bus*>(p)->sda.reg.read(4)&1);},
            [](void *p){return bool(static_cast<Bus*>(p)->scl.reg.read(4)&1);},
            delayUs},3,2000);
    }
    for(unsigned n=0;n<ERHAI_AUDIO_AMPS;++n) {
        unsigned id=0;
        if(!read(n,kIdReg,id)||id!=kChipId) {
            IOLog("ErhaiAudio: amp probe bus %u address %#x id %#x\n",
                  n/ERHAI_AUDIO_AMPS_PER_BUS,0x34+n%ERHAI_AUDIO_AMPS_PER_BUS,id); goto failed;
        }
        ++identified;
    }
    programmed=true;
    for(unsigned n=0;n<ERHAI_AUDIO_AMPS;++n) {
        if(!write(n,kIdReg,kSoftReset)) goto failed;
        IOSleep(2);
        if(!applyProfile(n)) goto failed;
    }
    if(ampsOff(nullptr)!=0) goto failed;
    finishBurst();
    IOLog("ErhaiAudio: all %u AW88461 identified, OEM Music table loaded, I2C hub pins restored\n",
          unsigned(ERHAI_AUDIO_AMPS));
    return true;
failed:
    if(programmed) ampsOff(nullptr);
    finishBurst();
    for(auto &b:buses) { restore(b.sda); restore(b.scl); }
#if ERHAI_AUDIO_AMP_RESETS > 0
    for(auto &pin:ampResets) restore(pin);
#endif
    identified=0;
    return false;
}
int ampsOff(void *) {
    bool ok=true;
    for(unsigned n=0;n<identified;++n) {
        bool muted=update(n,kSysctrl2Reg,~kVolMask,kMuteVol);
        bool hmute=update(n,kSysctrlReg,~(kSysctrlHmute|kSysctrlUlsHmute),kSysctrlHmute|kSysctrlUlsHmute);
        IOSleep(5);
        bool off=update(n,kSysctrlReg,~(kSysctrlI2sTxen|kSysctrlAmppd|kSysctrlPwdn),kSysctrlAmppd|kSysctrlPwdn);
        ok=ok && muted && hmute && off;
    }
    finishBurst();
    return ok?0:-1;
}
int ampsOn(void *) {
    if(identified!=ERHAI_AUDIO_AMPS) return -1;
    for(unsigned n=0;n<identified;++n) {
        if(!configureTdm(n)) goto failure;
        if(!update(n,kSysctrlReg,~kSysctrlPwdn,0)) goto failure;
        IOSleep(2);
        if(!waitStatus(n,kSysstPlls|kSysstClks)) goto failure;
        if(!update(n,kSysctrlReg,~kSysctrlAmppd,0)) goto failure;
        IOSleep(1);
        if(!waitStatus(n,kSysstBsts|kSysstClks|kSysstPlls)) goto failure;
        unsigned ignored=0;
        if(!read(n,kSysintReg,ignored)) goto failure;
        if(!update(n,kSysctrl2Reg,~kVolMask,kMuteVol)) goto failure;
        if(!update(n,kSysctrlReg,~(kSysctrlHmute|kSysctrlUlsHmute),0)) goto failure;
        if(!update(n,kSysctrl2Reg,~kVolMask,kAttenuation)) goto failure;
    }
    finishBurst();
    IOLog("ErhaiAudio: %u AW88461 running, hardware attenuation %u\n",identified,kAttenuation);
    return 0;
failure:
    ampsOff(nullptr); return -1;
}
}
