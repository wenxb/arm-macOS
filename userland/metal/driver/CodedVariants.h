// SPDX-License-Identifier: BSD-2-Clause-Patent
// The variants of a pipeline for the sets of coded textures it has met. PIPELINE is a pointer; tests/metal/coded_variants.cpp has its own.
#pragma once
#include <algorithm>
#include <mutex>
#include <optional>
#include <stdint.h>
#include <vector>

template <typename Pipeline> class CodedVariants {
public:
    // MAKE returns a pipeline for TEXTURES, null when the compiler refuses them, or nothing when there is no memory for one now. A refusal
    // is final, and compiling again for each draw is slow; memory comes back, and the code is still in Metal's cache then.
    template <typename Make> std::optional<Pipeline> find(uint64_t textures, Make make) {
        {
            std::lock_guard lock(_lock);
            const auto known = std::ranges::find(_variants, textures, &Variant::textures);
            if (known != _variants.end()) return known->pipeline;
        }
        const std::optional<Pipeline> made = make();
        if (made) {
            std::lock_guard lock(_lock);
            _variants.push_back({textures, *made});
        }
        return made;
    }

private:
    struct Variant {
        uint64_t textures;
        Pipeline pipeline;
    };
    std::mutex _lock;
    std::vector<Variant> _variants;
};
