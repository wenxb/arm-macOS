// SPDX-License-Identifier: GPL-2.0-only
#include "SmartSens.h"
#include "ErhaiCameraIsp.h"
#include "CameraLease.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
using namespace erhaicamera;
// Board fixtures: the OnePlus 13 live DTS bindings in CameraHw.h's kSensorBoards: rear LYT-808 at 0x1a
// (CCI0 master 1), front IMX615 at 0x10 (software I2C), ultrawide S5KJN5 at 0x2d (CCI0 master 0) and
// tele LYT-600 at 0x1a (CCI1 master 0). Pin/rail fields are CameraHw.h indices; SmartSens only tests
// railVaf presence and the reset/id fields here.
constexpr BoardSensor rear{0x1a,1,19200000,5,731200000,4, 0,1,6,kNoPin,0x88c,1,1,
                           0,1,kNoRail,2,17,18,7,6,0x88e, 0x0016,0x9186,0,0,0,12000,0};
constexpr BoardSensor front{0x10,4,19200000,4,368000000,4, 7,8,9,10,0,0,0,
                            3,4,5,kNoRail,kNoRail,kNoRail,8,6,0, 0x0016,0x0615,0,0,0,12000,0};
constexpr BoardSensor ultrawide{0x2d,0,19200000,1,1996800000,3, 2,3,11,12,0,1,0,
                                9,10,11,12,kNoRail,kNoRail,7,6,0, 0x0000,0x38e5,0,0xfcfc,0x4000,11000,9000};
constexpr BoardSensor tele{0x1a,3,19200000,3,782400000,3, 4,5,13,kNoPin,0x68c,2,0,
                           13,14,15,16,kNoRail,kNoRail,7,6,0, 0x0016,0x8202,0x8206,0,0,160000,0};
struct Model {
    Sensor sensor;
    const BoardSensor &board;
    std::vector<std::string> events;
    std::map<unsigned, unsigned> regs;
    unsigned operations=0, failAt=0, elapsed=0, resetAt=0;
    unsigned pageReg=0, pageValue=0, idOverride=0;
    bool released=false, clock=false, rails[8]={};
    Model(Sensor s, const BoardSensor &b) : sensor(s), board(b) {}
    bool op() { return ++operations != failAt; }
    bool vote(Rail r, bool on) {
        assert(!shared(r) || on);
        assert(unsigned(r) < sizeof rails / sizeof rails[0]);
        events.push_back(std::string(on ? "+" : "-")+std::to_string(unsigned(r)));
        rails[unsigned(r)]=on;
        return op();
    }
    bool reset(const BoardSensor &b, bool high) {
        assert(&b == &board);
        if (sensor==Sensor::rear) assert(b.resetPpid==0x88c && b.resetPin==kNoPin);
        else if (sensor==Sensor::tele) assert(b.resetPpid==0x68c && b.resetPin==kNoPin);
        else assert(b.resetPpid==0 && b.resetPin!=kNoPin);
        // S5KJN5 releases reset before MCLK; the other three release it after MCLK.
        assert(!high || (b.resetToMclkUs ? !clock : clock));
        released=high; resetAt=elapsed; events.push_back(high ? "release" : "assert"); return op();
    }
    bool mclk(unsigned n, unsigned hz, bool on) {
        assert(n==board.mclk && hz==board.mclkHz);
        clock=on; events.push_back(on ? "clock+" : "clock-"); return op();
    }
    void delay(unsigned us) { elapsed+=us; }
    bool page(const BoardSensor &b, unsigned reg, unsigned bytes, unsigned value) {
        assert(&b == &board);
        assert(board.idPageReg && reg==board.idPageReg && bytes==2 && value==board.idPageValue);
        assert(released && clock);
        pageReg=reg; pageValue=value;
        for (unsigned i=0;i<bytes;++i) regs[reg+i]=(value >> ((bytes-1-i)*8))&255;
        events.push_back("page"); return op();
    }
    bool read(unsigned address, unsigned reg, unsigned bytes, uint32_t &value) {
        assert(address==board.address);
        assert(reg==board.idReg && bytes==2 && released && clock);
        assert(elapsed-resetAt==board.idDelayUs + (board.resetToMclkUs ? board.resetToMclkUs : 0));
        if (board.idPageReg) assert(pageReg==board.idPageReg && pageValue==board.idPageValue);
        assert(rails[0] && rails[1] && rails[2]);
        assert(board.railVaf==kNoRail || rails[3]);
        assert(board.railCustom1==kNoRail || rails[4]);
        assert(board.railCustom2==kNoRail || rails[5]);
        value=idOverride ? idOverride : chipId(sensor);
        events.push_back("id"); return op();
    }
    bool write(unsigned address, unsigned reg, unsigned bytes, unsigned value) {
        assert(address==board.address);
        assert(clock && released);
        if (!op()) return false;
        for (unsigned i=0;i<bytes;++i) regs[reg+i]=(value >> ((bytes-1-i)*8))&255;
        return true;
    }
};
template <size_t N> unsigned tableDelay(const Register (&entries)[N]) {
    unsigned us=0;
    for (const auto &r : entries) us += r.delay;
    return us;
}
template <size_t N> unsigned tableDelay16(const Register16 (&entries)[N]) {
    unsigned us=0;
    for (const auto &r : entries) us += r.delay;
    return us;
}
template <size_t N> unsigned tableDelayBurst(const BurstEntry (&entries)[N]) {
    unsigned us=0;
    for (const auto &r : entries) us += r.delay;
    return us;
}
static unsigned configureDelay(Sensor sensor) {
    switch (sensor) {
    case Sensor::rear: return tableDelay(lyt808_init) + tableDelay(lyt808_mode);
    case Sensor::front: return tableDelay(imx615_init) + tableDelay(imx615_mode);
    case Sensor::ultrawide: return tableDelayBurst(s5kjn5_init) + tableDelay16(s5kjn5_mode);
    case Sensor::tele: return tableDelay(lyt600_init) + tableDelay(lyt600_mode);
    }
    return 0;
}
void sensorTests(Sensor sensor, const BoardSensor &board) {
    Model m(sensor, board); SmartSens<Model> s(m, board, sensor);
    assert(s.powerOn());
    assert(!s.start());
    std::vector<std::string> start={"+6","+7","assert","+0","+1","+2"};
    std::vector<unsigned> owned={0,1,2};
    if (board.railVaf != kNoRail) { start.push_back("+3"); owned.push_back(3); }
    if (board.railCustom1 != kNoRail) { start.push_back("+4"); owned.push_back(4); }
    if (board.railCustom2 != kNoRail) { start.push_back("+5"); owned.push_back(5); }
    const unsigned rails = unsigned(owned.size());
    if (sensor == Sensor::ultrawide) {
        start.push_back("release"); start.push_back("clock+"); start.push_back("page"); start.push_back("id");
    } else {
        start.push_back("clock+"); start.push_back("release"); start.push_back("id");
    }
    assert(m.events == start);
    if (sensor == Sensor::ultrawide)
        assert(m.pageReg==0xfcfc && m.pageValue==0x4000 && m.regs[0xfcfc]==0x40 && m.regs[0xfcfd]==0x00);
    for (bool bin : {false,true}) {
        const unsigned before = m.elapsed;
        assert(s.configure(bin)); auto expected=mode(sensor,bin);
        assert(((m.regs[0x0340]<<8)|m.regs[0x0341])==expected.vts);
        assert(m.elapsed-before == configureDelay(sensor));
        if (sensor == Sensor::rear)
            assert(m.regs[0x0136]==0x13 && m.regs[0x0137]==0x33 && m.regs[0xf800]==0x19 && m.regs[0xdda9]==0x4e);
        if (sensor == Sensor::ultrawide || sensor == Sensor::tele)
            assert((((m.regs[0x034c]<<8)|m.regs[0x034d])==0x1000) && (((m.regs[0x034e]<<8)|m.regs[0x034f])==0x0c00));
        if (sensor == Sensor::ultrawide)
            assert(m.regs[0x1e84]==0x28 && m.regs[0x1e85]==0x2b && m.regs[0x1e86]==0x03 && m.regs[0x1e87]==0x20);
    }
    auto checkGain = [&](unsigned gain, unsigned code) {
        assert(s.controls(1000, gain));
        assert(((m.regs[0x0202]<<8)|m.regs[0x0203])==1000);
        assert(((m.regs[0x0204]<<8)|m.regs[0x0205])==code);
        assert(((m.regs[0x020e]<<8)|m.regs[0x020f])==0x0100);
    };
    if (sensor == Sensor::ultrawide) {
        checkGain(1024, 0x20); checkGain(2048, 0x40); checkGain(16384, 0x200);
    } else if (sensor == Sensor::front) {
        checkGain(1024, 0); checkGain(2048, 512); checkGain(16384, 960);
    } else {
        checkGain(1024, 0); checkGain(2048, 8192); checkGain(16384, 15360);
    }
    const unsigned vts = mode(sensor, true).vts;
    assert(s.controls(8, 1024) && s.controls(vts - 48, 16384));
    assert(!s.controls(7, 1024) && !s.controls(vts - 47, 1024) && !s.controls(1000, 1023) && !s.controls(1000, 16385));
    assert(s.start() && m.regs[0x0100]==1 && (sensor != Sensor::ultrawide || m.regs[0x0101]==3));
    for (auto rail : {Rail::phy09,Rail::phy12}) {
        assert(s.vote(rail,true)); auto before=m.operations;
        assert(s.vote(rail,false) && m.operations==before && m.rails[unsigned(rail)]);
    }
    assert(s.powerOff());
    assert(m.regs[0x0100]==0 && !m.clock && !m.released);
    for (unsigned r : owned) assert(!m.rails[r]);
    assert(m.events[m.events.size()-rails-2]=="clock-");
    assert(m.events[m.events.size()-rails-1]=="assert");
    for (unsigned i=0;i<rails;++i)
        assert(m.events[m.events.size()-rails+i]=="-"+std::to_string(owned[rails-1-i]));
    for (unsigned fault=1;fault<=start.size();++fault) {
        Model broken(sensor, board); broken.failAt=fault;
        SmartSens<Model> attempt(broken,board,sensor);
        assert(!attempt.powerOn());
        assert(!broken.clock && !broken.released);
        for (unsigned r : owned) assert(!broken.rails[r]);
    }
    if (sensor == Sensor::tele && board.idAlt) {
        Model alt(sensor, board); alt.idOverride=board.idAlt;
        SmartSens<Model> accepted(alt,board,sensor);
        assert(accepted.powerOn()); assert(accepted.powerOff());
        Model bad(sensor, board); bad.idOverride=0x1234;
        SmartSens<Model> rejected(bad,board,sensor);
        assert(!rejected.powerOn());
        assert(!bad.clock && !bad.released);
    }
}
void ispTests() {
    // Verify canonical Bayer phase/channel/red-offset consistency across all 4 orders.
    static const int expectedOrder[4][4] = {{0, 1, 1, 2}, {1, 0, 2, 1}, {1, 2, 0, 1}, {2, 1, 1, 0}};
    for (uint32_t phase = 0; phase < 4; ++phase) {
        uint32_t rRow = 9, rCol = 9;
        sm8750BayerRedOffset(phase, &rRow, &rCol);
        assert(sm8750BayerPhase(phase, rRow, rCol) == 0u);
        assert(sm8750BayerChannel(phase, rRow, rCol) == 0);
        for (uint32_t y = 0; y < 2; ++y)
            for (uint32_t x = 0; x < 2; ++x)
                assert(sm8750BayerChannel(phase, y, x) == expectedOrder[phase][y * 2 + x]);
    }
    constexpr uint32_t w=32,h=16,stride=w/4*5,ow=w/2,oh=h/2;
    uint8_t raw[h*stride]={},bgra[ow*oh*4]; uint16_t lin[w*h];
    for (unsigned phase=0;phase<4;++phase) {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            unsigned channel=sm8750BayerChannel(phase,y%2,x%2);
            unsigned base=(x<w/2 ? 160u : 320u);
            unsigned value=64u+(channel==1 ? base*3u/2u : base);
            auto *g=raw+y*stride+x/4*5;
            g[x%4]=value>>2; g[4]=uint8_t((g[4]&~(3u<<(2*(x%4))))|((value&3)<<(2*(x%4))));
        }
        ErhaiIspAwbState awb{};
        assert(erhaiIspRenderEx(raw,sizeof raw,w,h,stride,phase,64,1,lin,w*h,&awb,1.0f,nullptr,
                                0,bgra,ow*4,nullptr,0,ow,oh)==0);
        for (size_t i=0;i<size_t(ow)*oh;++i) assert(bgra[4*i+3]==255 && bgra[4*i]>0);
        // Rotated 180 degrees: right bright half lands on output left; left dim half lands on output right.
        const uint8_t *left = bgra + ((size_t)(oh/2)*ow + ow/4)*4;
        const uint8_t *right = bgra + ((size_t)(oh/2)*ow + ow*3/4)*4;
        assert(left[1] > right[1] + 20);
        assert(awb.gainR > 1.3f && awb.gainB > 1.3f);
        assert(std::abs(int(left[0]) - int(left[1])) < 24 && std::abs(int(left[1]) - int(left[2])) < 24);
        // Wrong Bayer phase (1-bit horizontal or vertical shift) misreads G as R/B and inverts AWB gains.
        for (unsigned flip : {1u, 2u}) {
            ErhaiIspAwbState wrongAwb{};
            assert(erhaiIspRenderEx(raw,sizeof raw,w,h,stride,phase^flip,64,1,lin,w*h,&wrongAwb,1.0f,nullptr,
                                    0,bgra,ow*4,nullptr,0,ow,oh)==0);
            assert(wrongAwb.gainR < 0.85f && wrongAwb.gainB < 0.85f);
        }
    }
}
// Verify per-sensor Bayer metadata (RGGB for rear/front, GBRG for ultra/tele) renders true red/blue
// under the matching order and swaps under the wrong order.
static void colourTests() {
    constexpr uint32_t w=32,h=16,stride=w/4*5,ow=w/2,oh=h/2;
    static_assert(sm8750camera::sensorBayer(kSm8750CameraRear)==kSm8750CameraRGGB);
    static_assert(sm8750camera::sensorBayer(kSm8750CameraFront)==kSm8750CameraRGGB);
    static_assert(sm8750camera::sensorBayer(kSm8750CameraUltrawide)==kSm8750CameraGBRG);
    static_assert(sm8750camera::sensorBayer(kSm8750CameraTele)==kSm8750CameraGBRG);
    for (uint32_t native : {kSm8750CameraRGGB, kSm8750CameraGBRG}) {
        const uint32_t wrong = native ^ 3u;
        uint8_t raw[h*stride]={},bgra[ow*oh*4]; uint16_t lin[w*h];
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            const unsigned channel=sm8750BayerChannel(native,y%2,x%2);
            static const unsigned red[3]={600,150,120}, blue[3]={120,170,600};
            const unsigned value=64+(x<w/2 ? red : blue)[channel];
            auto *g=raw+y*stride+x/4*5;
            g[x%4]=value>>2; g[4]=uint8_t((g[4]&~(3u<<(2*(x%4))))|((value&3)<<(2*(x%4))));
        }
        const uint8_t *left = bgra + ((size_t)(oh/2)*ow + ow/4)*4;
        const uint8_t *right = bgra + ((size_t)(oh/2)*ow + ow*3/4)*4;
        ErhaiIspAwbState awb{};
        assert(erhaiIspRenderEx(raw,sizeof raw,w,h,stride,native,64,1,lin,w*h,&awb,1.0f,nullptr,
                                0,bgra,ow*4,nullptr,0,ow,oh)==0);
        // Rotated 180 degrees into BGRA: raw right (blue) is on left (B > R), raw left (red) is on right (R > B).
        assert(left[0] > left[2] + 40 && right[2] > right[0] + 40);
        awb = {};
        assert(erhaiIspRenderEx(raw,sizeof raw,w,h,stride,wrong,64,1,lin,w*h,&awb,1.0f,nullptr,
                                0,bgra,ow*4,nullptr,0,ow,oh)==0);
        // Under inverted phase the red/blue channels swap.
        assert(left[2] > left[0] + 40 && right[0] > right[2] + 40);
    }
}
static void srgbAndDeterminismTests() {
    assert(sm8750SrgbOetf(NAN) == 0.f && sm8750SrgbOetf(-1.f) == 0.f && sm8750SrgbOetf(0.f) == 0.f);
    assert(sm8750SrgbOetf(1.f) == 1.f && sm8750SrgbOetf(2.f) == 1.f && sm8750SrgbOetf(INFINITY) == 1.f);
    assert(sm8750SrgbOetf(0.5f) > 0.72f && sm8750SrgbOetf(0.5f) < 0.75f);
    // Ramp frame through erhaiIspRenderEx must be deterministic across repeated runs.
    const uint32_t w = 2104, h = 1560, stride = ((w / 4 * 5) + 15) & ~15u, ow = w / 2, oh = h / 2;
    std::vector<uint8_t> raw(size_t(stride) * h);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t g = 0; g < w / 4; ++g) {
            uint8_t *q = raw.data() + size_t(y) * stride + g * 5;
            q[4] = 0;
            for (uint32_t k = 0; k < 4; ++k) {
                const uint32_t v = ((g * 4 + k) * 1024u / w + y) & 1023u;
                q[k] = uint8_t(v >> 2);
                q[4] |= uint8_t((v & 3u) << (2 * k));
            }
        }
    std::vector<uint16_t> lin(size_t(w) * h);
    std::vector<uint8_t> bgra1(size_t(ow) * oh * 4u), bgra2(size_t(ow) * oh * 4u);
    ErhaiIspAwbState st{}, again{};
    assert(erhaiIspRenderEx(raw.data(), raw.size(), w, h, stride, sm8750camera::kSensorBayer, 64, 1,
                            lin.data(), lin.size(), &st, 1.0f, nullptr, 0, bgra1.data(), size_t(ow) * 4u,
                            nullptr, 0, ow, oh) == 0);
    assert(erhaiIspRenderEx(raw.data(), raw.size(), w, h, stride, sm8750camera::kSensorBayer, 64, 1,
                            lin.data(), lin.size(), &again, 1.0f, nullptr, 0, bgra2.data(), size_t(ow) * 4u,
                            nullptr, 0, ow, oh) == 0);
    assert(!std::memcmp(&st, &again, sizeof st) && bgra1 == bgra2);
}
int main() {
    assert(phyTimerRcg(4)==0x10084 && phyTimerBranch(4)==0x1009c && phyBranch(4)==0x100a0);
    assert(phyTimerRcg(5)==0x100a4 && phyTimerBranch(5)==0x100bc && phyBranch(5)==0x100c0);
    sensorTests(Sensor::rear,rear); sensorTests(Sensor::front,front); sensorTests(Sensor::ultrawide,ultrawide); sensorTests(Sensor::tele,tele); ispTests(); colourTests(); srgbAndDeterminismTests();
    puts("camera_sensor_host: sensor sequencing, failure cleanup, shared rails, tables, controls, ISP and colour order passed");
}
