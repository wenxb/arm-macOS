// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "../Gpu.h"

namespace {

NSString *const tiles = @R"metal(
struct Out {
    float4 position [[position]];
    float4 color [[flat]];
};
vertex Out v(uint id [[vertex_id]], uint instance [[instance_id]], constant uint &tile [[buffer(0)]], constant float *values [[buffer(1)]]) {
    float2 corner = float2(tile % 8, tile / 8) + float2(id == 1 || id == 3, id >= 2);
    return {place(corner, 8), float4(values[0], instance, tile, 1)};
}
fragment float4 f(Out in [[stage_in]]) { return in.color; }
)metal";

id<MTLRenderPipelineState> tilePipeline() {
    return pipeline(tiles, ^(MTLRenderPipelineDescriptor *descriptor) { descriptor.supportIndirectCommandBuffers = YES; });
}

id<MTLIndirectCommandBuffer> commandBuffer(MTLIndirectCommandType types, NSUInteger count, bool inherits, MTLStorageMode storage) {
    MTLIndirectCommandBufferDescriptor *descriptor = [MTLIndirectCommandBufferDescriptor new];
    descriptor.commandTypes = types;
    descriptor.inheritPipelineState = inherits;
    descriptor.inheritBuffers = NO;
    descriptor.maxVertexBufferBindCount = 2;
    descriptor.maxKernelBufferBindCount = 3;
    id<MTLIndirectCommandBuffer> made = [device newIndirectCommandBufferWithDescriptor:descriptor maxCommandCount:count
                                                                               options:MTLResourceOptions(storage << MTLResourceStorageModeShift)];
    require(made, @"no indirect command buffer");
    expect(made.size == count, @"it holds %lu commands, not %lu", made.size, count);
    return made;
}

// Tile numbers and one value for each, as the commands' buffers.
id<MTLBuffer> tileNumbers() {
    std::vector<uint32_t> numbers(64);
    for (uint32_t i = 0; i < 64; i++) numbers[i] = i;
    return buffer(numbers);
}
id<MTLBuffer> tileValues() {
    std::vector<float> values(64);
    for (size_t i = 0; i < 64; i++) values[i] = float(i * 3);
    return buffer(values);
}

}  // namespace

CASE("indirect-commands.draws-from-the-cpu") {
    id<MTLRenderPipelineState> state = tilePipeline();
    id<MTLIndirectCommandBuffer> commands = commandBuffer(MTLIndirectCommandTypeDraw | MTLIndirectCommandTypeDrawIndexed, 64, false,
                                                          MTLStorageModeShared);
    id<MTLBuffer> numbers = tileNumbers(), values = tileValues(), indices = buffer(std::vector<uint16_t>{9, 9, 0, 1, 2, 3});
    for (NSUInteger i = 0; i < 64; i++) {
        id<MTLIndirectRenderCommand> command = [commands indirectRenderCommandAtIndex:i];
        [command setRenderPipelineState:state];
        [command setVertexBuffer:numbers offset:i * 4 atIndex:0];
        [command setVertexBuffer:values offset:i * 4 atIndex:1];
        if (i % 2) [command drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:1 baseInstance:i];
        else
            [command drawIndexedPrimitives:MTLPrimitiveTypeTriangleStrip indexCount:4 indexType:MTLIndexTypeUInt16 indexBuffer:indices
                         indexBufferOffset:4 instanceCount:1 baseVertex:0 baseInstance:i];
    }
    [[commands indirectRenderCommandAtIndex:20] reset];
    [commands resetWithRange:NSMakeRange(40, 3)];
    id<MTLTexture> image = target(64, 64);
    render(passTo(image, MTLClearColorMake(-1, -1, -1, -1)), ^(id<MTLRenderCommandEncoder> encoder) {
        id<MTLResource> used[] = {numbers, values, indices};
        [encoder useResources:used count:3 usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [encoder executeCommandsInBuffer:commands withRange:NSMakeRange(0, 10)];
        [encoder executeCommandsInBuffer:commands withRange:NSMakeRange(12, 50)];
    });
    expectPixels(image, @"tiles", ^Color(int x, int y) {
        int tile = y / 8 * 8 + x / 8;
        bool missing = tile == 20 || (tile >= 40 && tile < 43) || tile == 10 || tile == 11 || tile >= 62;
        if (missing) return {-1, -1, -1, -1};
        return {float(tile * 3), float(tile), float(tile), 1};
    });
}

CASE("indirect-commands.draws-from-the-gpu") {
    // A kernel writes the commands, optimizing them comes after, and the range to run is in a buffer too.
    id<MTLLibrary> functions = library(@R"metal(
struct Commands { command_buffer list; };
kernel void run(device Commands &commands [[buffer(0)]], device uint *numbers [[buffer(1)]], device float *values [[buffer(2)]],
                device uint *range [[buffer(3)]], uint at [[thread_position_in_grid]]) {
    render_command command(commands.list, at);
    command.reset();
    if (at % 5 == 0) return;
    command.set_vertex_buffer(numbers + at, 0);
    command.set_vertex_buffer(values + at, 1);
    command.draw_primitives(primitive_type::triangle_strip, 0, 4, 1, at * 2);
    if (at == 1) { range[2] = 3; range[3] = 50; }
}
)metal");
    NSError *error;
    id<MTLComputePipelineState> encoding = [device newComputePipelineStateWithFunction:function(functions, @"run") error:&error];
    if (!encoding) {
        // No property of a device says whether functions may write commands, only the name of the one that is missing.
        require([error.localizedDescription containsString:@"render_command"], @"no compute pipeline: %@", error.localizedDescription);
        refused(@"%@", error.localizedDescription);
    }
    id<MTLRenderPipelineState> state = tilePipeline();
    id<MTLIndirectCommandBuffer> commands = commandBuffer(MTLIndirectCommandTypeDraw, 64, true, MTLStorageModePrivate);
    id<MTLArgumentEncoder> arguments = [function(functions, @"run") newArgumentEncoderWithBufferIndex:0];
    id<MTLBuffer> table = buffer(arguments.encodedLength), numbers = tileNumbers(), values = tileValues();
    id<MTLBuffer> range = buffer(16, MTLResourceStorageModePrivate);
    [arguments setArgumentBuffer:table offset:0];
    [arguments setIndirectCommandBuffer:commands atIndex:0];
    id<MTLTexture> image = target(64, 64);
    submit(^(id<MTLCommandBuffer> work) {
        id<MTLComputeCommandEncoder> encoder = [work computeCommandEncoder];
        [encoder setComputePipelineState:encoding];
        [encoder setBuffer:table offset:0 atIndex:0];
        [encoder setBuffer:numbers offset:0 atIndex:1];
        [encoder setBuffer:values offset:0 atIndex:2];
        [encoder setBuffer:range offset:0 atIndex:3];
        [encoder useResource:commands usage:MTLResourceUsageWrite];
        [encoder dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [encoder endEncoding];
        id<MTLBlitCommandEncoder> optimizing = [work blitCommandEncoder];
        [optimizing optimizeIndirectCommandBuffer:commands withRange:NSMakeRange(0, 64)];
        [optimizing endEncoding];
        id<MTLRenderCommandEncoder> drawing = [work renderCommandEncoderWithDescriptor:passTo(image, MTLClearColorMake(-1, -1, -1, -1))];
        [drawing setRenderPipelineState:state];
        [drawing useResource:numbers usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [drawing useResource:values usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [drawing executeCommandsInBuffer:commands indirectBuffer:range indirectBufferOffset:8];
        [drawing endEncoding];
    });
    expectPixels(image, @"tiles", ^Color(int x, int y) {
        int tile = y / 8 * 8 + x / 8;
        if (tile % 5 == 0 || tile < 3 || tile >= 53) return {-1, -1, -1, -1};
        return {float(tile * 3), float(tile * 2), float(tile), 1};
    });
}

CASE("indirect-commands.dispatches") {
    // A chain of dispatches in which each needs the one before it, kept in order by barriers in the commands.
    MTLComputePipelineDescriptor *descriptor = [MTLComputePipelineDescriptor new];
    descriptor.computeFunction = function(library(@R"metal(
kernel void run(device uint *words [[buffer(0)]], constant uint &factor [[buffer(1)]], uint at [[thread_position_in_grid]]) {
    words[at] = words[at] * factor + 1;
}
)metal"), @"run");
    descriptor.supportIndirectCommandBuffers = YES;
    NSError *error;
    id<MTLComputePipelineState> state = [device newComputePipelineStateWithDescriptor:descriptor options:MTLPipelineOptionNone reflection:nil
                                                                                error:&error];
    require(state, @"no pipeline: %@", error.localizedDescription);
    id<MTLIndirectCommandBuffer> commands = commandBuffer(MTLIndirectCommandTypeConcurrentDispatch | MTLIndirectCommandTypeConcurrentDispatchThreads,
                                                          6, false, MTLStorageModeShared);
    id<MTLBuffer> words = buffer(1000 * 4), factors = buffer(std::vector<uint32_t>{2, 3, 4, 5, 6, 7});
    for (NSUInteger i = 0; i < 6; i++) {
        id<MTLIndirectComputeCommand> command = [commands indirectComputeCommandAtIndex:i];
        [command setComputePipelineState:state];
        [command setKernelBuffer:words offset:0 atIndex:0];
        [command setKernelBuffer:factors offset:i * 4 atIndex:1];
        [command setBarrier];
        if (i % 2) [command concurrentDispatchThreads:MTLSizeMake(1000, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        else [command concurrentDispatchThreadgroups:MTLSizeMake(20, 1, 1) threadsPerThreadgroup:MTLSizeMake(50, 1, 1)];
    }
    compute(^(id<MTLComputeCommandEncoder> encoder) {
        [encoder useResource:words usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        [encoder useResource:factors usage:MTLResourceUsageRead];
        [encoder executeCommandsInBuffer:commands withRange:NSMakeRange(0, 6)];
    });
    uint32_t want = 0;
    for (uint32_t factor = 2; factor < 8; factor++) want = want * factor + 1;
    for (int i = 0; i < 1000; i++) require(contents<uint32_t>(words)[i] == want, @"word %d is %u, not %u", i, contents<uint32_t>(words)[i], want);
}
