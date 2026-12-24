// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "../Gpu.h"
#include "../expect/OutputMerger.h"

namespace {

NSString *const sheet = @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float &depth [[buffer(0)]]) { return cover(id, depth); }
fragment float4 f() { return 1; }
)metal";

id<MTLRenderPipelineState> sheetPipeline(MTLPixelFormat depth, MTLPixelFormat stencil, NSString *source = sheet) {
    return pipeline(source, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.depthAttachmentPixelFormat = depth;
        descriptor.stencilAttachmentPixelFormat = stencil;
    });
}

// Every texel of a depth or stencil texture, as a shader reads it.
std::vector<uint32_t> sampled(id<MTLTexture> texture, bool stencil) {
    static id<MTLLibrary> readers = library(@R"metal(
kernel void readDepth(depth2d<float> image [[texture(0)]], device uint *out [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {
    out[at.y * image.get_width() + at.x] = as_type<uint>(image.read(at));
}
kernel void readStencil(texture2d<uint> image [[texture(0)]], device uint *out [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {
    out[at.y * image.get_width() + at.x] = image.read(at).x;
}
)metal");
    id<MTLBuffer> out = buffer(texture.width * texture.height * 4);
    dispatch(kernel(readers, stencil ? @"readStencil" : @"readDepth"), MTLSizeMake(texture.width, texture.height, 1),
             ^(id<MTLComputeCommandEncoder> encoder) {
        [encoder setTexture:texture atIndex:0];
        [encoder setBuffer:out offset:0 atIndex:0];
    });
    return {contents<uint32_t>(out), contents<uint32_t>(out) + texture.width * texture.height};
}

const expect::StencilState stencilStates[] = {
    {7, 0, 0, 2, 0xff, 0xff}, {3, 1, 3, 4, 0xff, 0xff}, {2, 5, 6, 7, 0x0f, 0xff}, {5, 6, 5, 3, 0xff, 0x3c},
    {0, 7, 0, 0, 0xff, 0xff}, {6, 4, 2, 1, 0xf0, 0xf0}, {1, 2, 7, 5, 0x3f, 0xff}, {4, 3, 4, 6, 0xff, 0x0f},
};

MTLStencilDescriptor *stencilDescriptor(const expect::StencilState &state) {
    MTLStencilDescriptor *descriptor = [MTLStencilDescriptor new];
    descriptor.stencilCompareFunction = MTLCompareFunction(state.function);
    descriptor.stencilFailureOperation = MTLStencilOperation(state.stencilFailure);
    descriptor.depthFailureOperation = MTLStencilOperation(state.depthFailure);
    descriptor.depthStencilPassOperation = MTLStencilOperation(state.pass);
    descriptor.readMask = state.readMask;
    descriptor.writeMask = state.writeMask;
    return descriptor;
}

}  // namespace

CASE("depth.compare-functions") {
    id<MTLRenderPipelineState> state = sheetPipeline(MTLPixelFormatDepth32Float, MTLPixelFormatInvalid);
    const float stored = 0.5, incoming[] = {0.25, 0.5, 0.75};
    for (unsigned function = 0; function < 8; function++)
        for (bool writes : {false, true}) {
            id<MTLDepthStencilState> test = depthTest(MTLCompareFunction(function), writes);
            for (float z : incoming) {
                id<MTLTexture> color = target(4, 4), depth = target(4, 4, MTLPixelFormatDepth32Float);
                render(withDepth(passTo(color), depth, stored), ^(id<MTLRenderCommandEncoder> encoder) {
                    [encoder setRenderPipelineState:state];
                    [encoder setDepthStencilState:test];
                    [encoder setVertexBytes:&z length:4 atIndex:0];
                    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                });
                bool passed = expect::passes(function, z, stored);
                float got = colors(color)[5][0], left = depths(depth)[5], want = passed && writes ? z : stored;
                expect(got == float(passed), @"function %u, %g against %g: the pixel is %s", function, z, stored, got ? "drawn" : "missing");
                expect(left == want, @"function %u, %g against %g, writes %d: the depth is %g, not %g", function, z, stored, writes, left, want);
            }
        }
}

CASE("depth.formats") {
    struct {
        MTLPixelFormat format;
        const char *name;
        double step;
    } formats[] = {{MTLPixelFormatDepth16Unorm, "Depth16Unorm", 1 / 65535.}, {MTLPixelFormatDepth32Float, "Depth32Float", 1e-6},
                   {MTLPixelFormatDepth32Float_Stencil8, "Depth32Float_Stencil8", 1e-6}};
    id<MTLDepthStencilState> greater = depthTest(MTLCompareFunctionGreater, true);
    for (auto &tested : formats) {
        bool stencil = tested.format == MTLPixelFormatDepth32Float_Stencil8;
        id<MTLRenderPipelineState> state = sheetPipeline(tested.format, stencil ? tested.format : MTLPixelFormatInvalid);
        id<MTLTexture> depth = target(64, 32, tested.format);
        MTLRenderPassDescriptor *pass = withDepth(passTo(target(64, 32)), depth, 0.3);
        if (stencil) pass.stencilAttachment.texture = depth;
        render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
            const float z = 0.7f;
            [encoder setRenderPipelineState:state];
            [encoder setDepthStencilState:greater];
            [encoder setScissorRect:{0, 0, 40, 32}];
            [encoder setVertexBytes:&z length:4 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        std::vector<uint32_t> seen = sampled(depth, false);
        std::vector<double> copied(64 * 32);
        if (tested.format == MTLPixelFormatDepth16Unorm) {
            std::vector<uint16_t> texels = read<uint16_t>(depth);
            for (size_t i = 0; i < copied.size(); i++) copied[i] = texels[i] / 65535.;
        } else {
            std::vector<float> texels = read<float>(depth, 0, 0, stencil ? MTLBlitOptionDepthFromDepthStencil : MTLBlitOptionNone);
            copied.assign(texels.begin(), texels.end());
        }
        for (size_t i = 0; i < copied.size(); i++) {
            double want = i % 64 < 40 ? 0.7 : 0.3;
            float shader;
            memcpy(&shader, &seen[i], 4);
            if (fabs(shader - want) <= tested.step && fabs(copied[i] - want) <= tested.step) continue;
            mismatch(@"%s at (%zu, %zu): a shader reads %g and a copy has %g, not %g", tested.name, i % 64, i / 64, shader, copied[i], want);
            break;
        }
    }
}

CASE("depth.fragment-depth") {
    // A depth the fragment function computes replaces the interpolated one, for the test and for the write.
    id<MTLRenderPipelineState> state = sheetPipeline(MTLPixelFormatDepth32Float, MTLPixelFormatInvalid, @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float &depth [[buffer(0)]]) { return cover(id, depth); }
struct Out {
    float4 color [[color(0)]];
    float depth [[depth(any)]];
};
fragment Out f(float4 position [[position]]) { return {float4(1), position.x / 64}; }
)metal");
    id<MTLDepthStencilState> less = depthTest(MTLCompareFunctionLess, true);
    id<MTLTexture> color = target(64, 4), depth = target(64, 4, MTLPixelFormatDepth32Float);
    render(withDepth(passTo(color), depth, 0.5), ^(id<MTLRenderCommandEncoder> encoder) {
        const float z = 0.9f;                              // which alone would hide everything
        [encoder setRenderPipelineState:state];
        [encoder setDepthStencilState:less];
        [encoder setVertexBytes:&z length:4 atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    expectPixels(color, @"colour", ^Color(int x, int) {
        float drawn = (x + 0.5f) / 64 < 0.5f;
        return {drawn, drawn, drawn, drawn};
    });
    std::vector<float> left = depths(depth);
    for (size_t x = 0; x < 64; x++) {
        float want = fminf((float(x) + 0.5f) / 64, 0.5f);
        expect(fabsf(left[x] - want) < 1e-6f, @"the depth at x %zu is %g, not %g", x, left[x], want);
    }
}

CASE("depth.early-tests") {
    // With [[early_fragment_tests]] a hidden fragment does not run, whatever it writes.
    id<MTLRenderPipelineState> state = sheetPipeline(MTLPixelFormatDepth32Float, MTLPixelFormatInvalid, @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float &depth [[buffer(0)]]) { return cover(id, depth); }
[[early_fragment_tests]] fragment float4 f(device atomic_uint &count [[buffer(0)]]) {
    atomic_fetch_add_explicit(&count, 1, memory_order_relaxed);
    return 1;
}
)metal");
    id<MTLDepthStencilState> less = depthTest(MTLCompareFunctionLess, false);
    id<MTLBuffer> count = buffer(4);
    render(withDepth(passTo(target(16, 16)), target(16, 16, MTLPixelFormatDepth32Float), 0.5), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setDepthStencilState:less];
        [encoder setFragmentBuffer:count offset:0 atIndex:0];
        for (float z : {0.75f, 0.25f}) {
            [encoder setVertexBytes:&z length:4 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    });
    expect(contents<uint32_t>(count)[0] == 256, @"%u fragments ran, not the 256 visible ones", contents<uint32_t>(count)[0]);
}

CASE("stencil.operations", 60) {
    constexpr MTLPixelFormat format = MTLPixelFormatDepth32Float_Stencil8;
    id<MTLRenderPipelineState> state = sheetPipeline(format, format);
    const uint8_t references[] = {0, 1, 0x7f, 0x80, 0xc3, 0xff}, before[] = {0, 1, 0x80, 0xc3, 0xfe, 0xff};
    for (const expect::StencilState &tested : stencilStates)
        for (bool depthPasses : {true, false}) {
            MTLDepthStencilDescriptor *descriptor = [MTLDepthStencilDescriptor new];
            descriptor.depthCompareFunction = depthPasses ? MTLCompareFunctionAlways : MTLCompareFunctionNever;
            descriptor.frontFaceStencil = descriptor.backFaceStencil = stencilDescriptor(tested);
            id<MTLDepthStencilState> test = [device newDepthStencilStateWithDescriptor:descriptor];
            for (uint8_t stored : before) {
                id<MTLTexture> color = target(6, 1), stencil = target(6, 1, format);
                MTLRenderPassDescriptor *pass = withDepth(passTo(color), stencil, 0.5);
                pass.stencilAttachment.texture = stencil;
                pass.stencilAttachment.loadAction = MTLLoadActionClear;
                pass.stencilAttachment.storeAction = MTLStoreActionStore;
                pass.stencilAttachment.clearStencil = stored;
                const uint8_t *reference = references;
                render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
                    const float z = 0.5;
                    [encoder setRenderPipelineState:state];
                    [encoder setDepthStencilState:test];
                    [encoder setVertexBytes:&z length:4 atIndex:0];
                    for (NSUInteger x = 0; x < 6; x++) {
                        [encoder setStencilReferenceValue:reference[x]];
                        [encoder setScissorRect:{x, 0, 1, 1}];
                        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                    }
                });
                std::vector<Color> drawn = colors(color);
                std::vector<uint8_t> left = read<uint8_t>(stencil, 0, 0, MTLBlitOptionStencilFromDepthStencil);
                for (size_t x = 0; x < 6; x++) {
                    bool written;
                    uint8_t want = expect::stencil(tested, stored, references[x], depthPasses, written);
                    expect(left[x] == want && drawn[x][0] == float(written),
                           @"function %u, operations %u %u %u, masks %#x %#x, stored %#x, reference %#x, depth %s: left %#x and %s, not %#x",
                           tested.function, tested.stencilFailure, tested.depthFailure, tested.pass, tested.readMask, tested.writeMask, stored,
                           references[x], depthPasses ? "passes" : "fails", left[x], drawn[x][0] ? "drawn" : "not drawn", want);
                }
            }
        }
}

CASE("stencil.two-sides-and-sampling") {
    constexpr MTLPixelFormat format = MTLPixelFormatDepth32Float_Stencil8;
    id<MTLRenderPipelineState> state = sheetPipeline(format, format, @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float2 *points [[buffer(0)]]) { return place(points[id], 64); }
fragment float4 f() { return 1; }
)metal");
    MTLDepthStencilDescriptor *descriptor = [MTLDepthStencilDescriptor new];
    descriptor.frontFaceStencil = stencilDescriptor({7, 0, 0, 2, 0xff, 0xff});
    descriptor.backFaceStencil = stencilDescriptor({7, 0, 0, 2, 0xff, 0xff});
    id<MTLDepthStencilState> replace = [device newDepthStencilStateWithDescriptor:descriptor];
    // Clockwise, which is the front, on the left; the other way on the right.
    std::vector<Float2> points = {{0, 0}, {30, 0}, {0, 60}, {34, 0}, {34, 60}, {64, 0}};
    id<MTLBuffer> vertices = buffer(points);
    MTLTextureDescriptor *image = textureDescriptor(format, 64, 64, anyUse & ~MTLTextureUsageShaderWrite);
    image.usage |= MTLTextureUsagePixelFormatView;
    id<MTLTexture> stencil = texture(image);
    MTLRenderPassDescriptor *pass = withDepth(passTo(target(64, 64)), stencil, 1);
    pass.stencilAttachment.texture = stencil;
    pass.stencilAttachment.loadAction = MTLLoadActionClear;
    pass.stencilAttachment.storeAction = MTLStoreActionStore;
    pass.stencilAttachment.clearStencil = 3;
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setDepthStencilState:replace];
        [encoder setStencilFrontReferenceValue:0x51 backReferenceValue:0xa7];
        [encoder setVertexBuffer:vertices offset:0 atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
    });
    std::vector<uint8_t> copied = read<uint8_t>(stencil, 0, 0, MTLBlitOptionStencilFromDepthStencil);
    std::vector<uint32_t> seen = sampled([stencil newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8], true);
    struct {
        size_t x, y;
        uint32_t want;
        const char *where;
    } spots[] = {{2, 2, 0x51, "the front"}, {37, 2, 0xa7, "the back"}, {32, 30, 3, "between"}};
    for (auto &spot : spots) {
        size_t i = spot.y * 64 + spot.x;
        expect(copied[i] == spot.want && seen[i] == spot.want, @"%s: a copy has %#x and a shader reads %#x, not %#x", spot.where, copied[i],
               seen[i], spot.want);
    }
}
