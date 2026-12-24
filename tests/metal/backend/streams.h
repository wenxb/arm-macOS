// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reads the command streams of a job as the command processor would, far enough to see what the hardware is told.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <vector>
#include "common/fd6_hw.h"
#include "fake_kernel.h"

struct Packet {
    uint32_t opcode;                                   // of CP_*
    std::vector<uint32_t> payload;
    const std::map<uint32_t, uint32_t> &registers;     // as written so far
};

class Streams {
public:
    explicit Streams(std::function<void(const Packet &)> visit) : visit(std::move(visit)) {}

    void run(const fake::Job &job) {
        for (const GpuIb &ib : job.ibs)
            run(ib.iova, ib.dwords);
    }

    std::map<uint32_t, uint32_t> registers;

private:
    static const uint32_t *words(uint64_t iova, uint32_t dwords) {
        const fake::Bo *bo = fake::find(iova);
        if (!bo || iova + 4ull * dwords > bo->iova + bo->bytes) {
            printf("a stream of %u words at %#lx is not in live memory\n", dwords, iova);
            abort();
        }
        return reinterpret_cast<const uint32_t *>(bo->memory + (iova - bo->iova));
    }

    void run(uint64_t iova, uint32_t dwords) {
        const uint32_t *at = words(iova, dwords), *end = at + dwords;
        while (at < end) {
            const uint32_t header = *at++;
            if (header >> 28 == 4) {
                const uint32_t count = header & 0x7f, base = (header >> 8) & 0x3ffff;
                for (uint32_t i = 0; i < count; i++)
                    registers[base + i] = *at++;
            } else if (header >> 28 == 7) {
                Packet packet = {(header >> 16) & 0x7f, {at, at + (header & 0x3fff)}, registers};
                at += header & 0x3fff;
                execute(packet);
            } else {
                printf("%#x at %#lx is no packet\n", header, iova + 4 * (dwords - (end - at) - 1));
                abort();
            }
        }
    }

    void execute(const Packet &packet) {
        const auto &p = packet.payload;
        auto address = [&](size_t i) { return p[i] | uint64_t(p[i + 1]) << 32; };
        visit(packet);
        switch (packet.opcode) {
        case CP_INDIRECT_BUFFER:
            run(address(0), p[2] & 0xfffff);
            break;
        case CP_SET_DRAW_STATE:
            for (size_t i = 0; i + 2 < p.size(); i += 3)
                if (const uint32_t count = p[i] & 0xffff)
                    run(address(i + 1), count);
            break;
        case CP_CONTEXT_REG_BUNCH:
            for (size_t i = 0; i + 1 < p.size(); i += 2)
                registers[p[i]] = p[i + 1];
            break;
        }
    }

    std::function<void(const Packet &)> visit;
};
