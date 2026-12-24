// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the driver uses of Metal.framework beyond its public headers: the _MTL* classes it derives from, macOS 27.3. A base class answers
// most of its protocol, not all of it; tests/metal/driver_contract.py lists what is left to a driver.
#pragma once
#import <IOKit/IOKitLib.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

// In bytes from the start of the surface's memory, also for a surface without a CPU address.
extern "C" size_t IOSurfaceGetOffsetOfPlane(IOSurfaceRef surface, size_t plane);
extern "C" uint32_t IOSurfaceGetCompressionTypeOfPlane(IOSurfaceRef surface, size_t plane);

// Clients look these up by name on the objects they are given.
@protocol MTLDeviceSPI <MTLDevice>
@end
@protocol MTLCommandQueueSPI <MTLCommandQueue>
@end
@protocol MTLCommandBufferSPI <MTLCommandBuffer>
@end
@protocol MTLTextureSPI <MTLTexture>
@end
@protocol MTLBufferSPI <MTLBuffer>
@end
@protocol MTLHeapSPI <MTLHeap>
@end

@interface _MTLObjectWithLabel : NSObject
@property (nullable, copy, atomic) NSString *label;
@end

// ---- device

// The structure the base class answers its max* and min* queries from, and which some clients read directly.
typedef struct {
    uint32_t maxFramebufferStorageBits, linearTextureArrayAlignmentBytes, linearTextureArrayAlignmentSlice;
    uint32_t maxTileBuffers, maxTileTextures, maxTileSamplers, maxTileInlineDataSize, minTilePixels;
    uint32_t maxColorAttachments, maxVertexAttributes;
    uint32_t maxVertexBuffers, maxVertexTextures, maxVertexSamplers, maxVertexInlineDataSize, maxInterpolants;
    uint32_t maxFragmentBuffers, maxFragmentTextures, maxFragmentSamplers, maxFragmentInlineDataSize;
    uint32_t maxComputeBuffers, maxComputeTextures, maxComputeSamplers, maxComputeInlineDataSize, maxComputeLocalMemorySizes;
    uint32_t maxTotalComputeThreadsPerThreadgroup, maxComputeThreadgroupMemory;
    float maxLineWidth, maxPointSize;
    uint32_t maxVisibilityQueryOffset, padmaxBufferLength;
    uint32_t minConstantBufferAlignmentBytes, minBufferNoCopyAlignmentBytes;
    uint32_t maxTextureWidth1D, maxTextureWidth2D, maxTextureHeight2D, maxTextureWidth3D, maxTextureHeight3D, maxTextureDepth3D;
    uint32_t maxTextureDimensionCube, maxTextureLayers;
    uint32_t linearTextureAlignmentBytes, iosurfaceTextureAlignmentBytes, iosurfaceReadOnlyTextureAlignmentBytes;
    uint32_t deviceLinearTextureAlignmentBytes, deviceLinearReadOnlyTextureAlignmentBytes;
    uint32_t maxFunctionConstantIndices, maxComputeThreadgroupMemoryAlignmentBytes, maxInterpolatedComponents, maxTessellationFactor;
    uint32_t maxIndirectBuffers, maxIndirectTextures, maxIndirectSamplers, maxIndirectSamplersPerDevice;
    uint32_t maxFenceInstances, maxViewportCount, maxCustomSamplePositions;
    uint32_t maxVertexAmplificationFactor, maxVertexAmplificationCount;
    uint32_t maxTextureBufferWidth, maxComputeAttributes, maxIOCommandsInFlight, maxPredicatedNestingDepth;
    uint32_t maxAccelerationStructureLevels, maxConstantBufferArguments;
    uint64_t maxBufferLength;
} MTLDeviceLimits;

typedef struct {
    unsigned short major;
    unsigned char minor;
    unsigned char update;
} MTLTargetDeviceArchVersion;

typedef struct {
    uint32_t major, minor;
} MTLAccelerationStructureVersion;

@interface MTLTargetDeviceArchitecture : NSObject
@property (nonatomic) unsigned int cpuType;
@property (nonatomic) unsigned int subType;
@property (nonatomic) MTLTargetDeviceArchVersion version;
@property (nonatomic) unsigned long long driverVersion;
@end

@interface _MTLDevice : NSObject <MTLDevice>
- (const MTLDeviceLimits *)limits;
- (void)initLimits;
@end

// The class the system instantiates for a graphics accelerator, in IOGPU.framework.
@interface IOGPUMetalDevice : NSObject
@end

// ---- commands

typedef struct {
    __unsafe_unretained id origin, dimensions;
} MTLTensorSlice;

@interface _MTLCommandQueue : _MTLObjectWithLabel <MTLCommandQueue>
- (nullable instancetype)initWithDevice:(id<MTLDevice>)device descriptor:(MTLCommandQueueDescriptor *)descriptor;
- (void)commitCommandBuffer:(id<MTLCommandBuffer>)commandBuffer wake:(BOOL)wake;
- (BOOL)_submitAvailableCommandBuffers;
- (BOOL)submitCommandBuffer:(id<MTLCommandBuffer>)commandBuffer;
- (void)submitCommandBuffers:(const id<MTLCommandBuffer> _Nonnull __unsafe_unretained *_Nonnull)commandBuffers count:(NSUInteger)count;
- (void)commandBufferDidComplete:(id<MTLCommandBuffer>)commandBuffer
                       startTime:(uint64_t)start
                  completionTime:(uint64_t)end
                           error:(nullable NSError *)error;
@end

@interface _MTLCommandBuffer : _MTLObjectWithLabel <MTLCommandBuffer>
- (nullable instancetype)initWithQueue:(id<MTLCommandQueue>)queue retainedReferences:(BOOL)retained;
- (void)didScheduleWithStartTime:(uint64_t)start endTime:(uint64_t)end error:(nullable NSError *)error;
- (void)presentDrawable:(id<MTLDrawable>)drawable options:(nullable NSDictionary *)options;
@end

@interface _MTLCommandEncoder : _MTLObjectWithLabel <MTLCommandEncoder>
- (nullable instancetype)initWithCommandBuffer:(id<MTLCommandBuffer>)commandBuffer;
- (NSUInteger)getType;
@end

@interface _MTLParallelRenderCommandEncoder : _MTLObjectWithLabel <MTLParallelRenderCommandEncoder>
- (nullable instancetype)initWithCommandBuffer:(id<MTLCommandBuffer>)commandBuffer renderPassDescriptor:(MTLRenderPassDescriptor *)descriptor;
@end

// ---- resources

@interface _MTLResource : _MTLObjectWithLabel <MTLResource>
@end

@interface _MTLHeap : _MTLObjectWithLabel <MTLHeap>
- (nullable instancetype)initWithType:(MTLHeapType)type options:(MTLResourceOptions)options;
@end

@interface _MTLSamplerState : NSObject <MTLSamplerState>
- (nullable instancetype)initWithDevice:(id<MTLDevice>)device samplerDescriptor:(MTLSamplerDescriptor *)descriptor;
@end

@interface _MTLDepthStencilState : NSObject <MTLDepthStencilState>
- (nullable instancetype)initWithDevice:(id<MTLDevice>)device depthStencilDescriptor:(MTLDepthStencilDescriptor *)descriptor;
@end

@interface _MTLFence : _MTLObjectWithLabel <MTLFence>
@end

@interface MTLSharedEventHandle (SPI)
- (nullable instancetype)initWithSharedEvent:(id<MTLSharedEvent>)event;
- (mach_port_t)eventPort;
- (uint64_t)labelTraceID;
@end

@interface MTLSharedTextureHandle (SPI)
- (nullable instancetype)initWithIOSurface:(IOSurfaceRef)surface label:(nullable NSString *)label;
@end

// ---- pipelines

@interface MTLFunctionVariant : NSObject
- (nullable instancetype)initWithCompilerOutput:(dispatch_data_t)output;
@end

@interface _MTLRenderPipelineState : NSObject <MTLRenderPipelineState>
- (nullable instancetype)initWithDevice:(id<MTLDevice>)device pipelineStateDescriptor:(MTLRenderPipelineDescriptor *)descriptor;
@end

@interface _MTLComputePipelineState : NSObject <MTLComputePipelineState>
- (nullable instancetype)initWithDevice:(id<MTLDevice>)device pipelineStateDescriptor:(MTLComputePipelineDescriptor *)descriptor;
@end

@interface MTLCompiler : NSObject
- (nullable instancetype)initWithTargetData:(dispatch_data_t)targetData
                                  cacheUUID:(const uint8_t *)cacheUUID
                                 pluginPath:(NSString *)pluginPath
                                     device:(id<MTLDevice>)device
                              compilerFlags:(NSUInteger)flags;
@end

// ---- argument buffers

@interface _MTLIndirectArgumentBufferLayout : NSObject
@end

@interface _MTLIndirectArgumentEncoder : _MTLObjectWithLabel <MTLArgumentEncoder>
- (nullable instancetype)initWithLayout:(_MTLIndirectArgumentBufferLayout *)layout device:(id<MTLDevice>)device;
@end

// ---- indirect command buffers

@interface _MTLIndirectRenderCommand : NSObject <MTLIndirectRenderCommand>
@end
@interface _MTLIndirectComputeCommand : NSObject <MTLIndirectComputeCommand>
@end

NS_ASSUME_NONNULL_END
