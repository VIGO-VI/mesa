/*
 * Copyright 2025 LunarG, Inc.
 * Copyright 2025 Google LLC
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include "mtl_heap.h"

/* TODO_KOSMICKRISP Remove */
#include "kk_private.h"
#include "kk_image_layout.h"

#include <Metal/MTLHeap.h>

/* Creation */
mtl_heap *
mtl_new_heap(mtl_device *device, uint64_t size,
             enum mtl_resource_options resource_options)
{
   @autoreleasepool {
      id<MTLDevice> dev = (id<MTLDevice>)device;
      MTLHeapDescriptor *descriptor = [[MTLHeapDescriptor new] autorelease];
      descriptor.type = MTLHeapTypePlacement;
      descriptor.resourceOptions = (MTLResourceOptions)resource_options;
      descriptor.size = size;
      descriptor.sparsePageSize = MTLSparsePageSize16;
      return [dev newHeapWithDescriptor:descriptor];
   }
}

/* Utils */
uint64_t
mtl_heap_get_size(mtl_heap *heap)
{
   @autoreleasepool {
      id<MTLHeap> hp = (id<MTLHeap>)heap;
      return hp.size;
   }
}

static MTLTextureDescriptor *
mtl_new_texture_descriptor(const struct kk_image_layout *layout)
{
   @autoreleasepool {
      MTLTextureDescriptor *descriptor = [MTLTextureDescriptor new];
      descriptor.textureType = (MTLTextureType)layout->type;
      descriptor.pixelFormat = layout->format.mtl;
      descriptor.width = layout->width_px;
      descriptor.height = layout->height_px;
      descriptor.depth = layout->depth_px;
      descriptor.mipmapLevelCount = layout->levels;
      descriptor.sampleCount = layout->sample_count_sa;
      descriptor.arrayLength = layout->layers;
      descriptor.allowGPUOptimizedContents = layout->optimized_layout;
      descriptor.usage = (MTLTextureUsage)layout->usage;
      /* We don't set the swizzle because Metal complains when the usage has store or render target with swizzle... */
      
      return descriptor;
   }
}

/* Allocation from heap */
mtl_buffer *
mtl_new_buffer_with_length(mtl_heap *heap, uint64_t size_B, uint64_t offset_B)
{
   @autoreleasepool {
      id<MTLHeap> hp = (id<MTLHeap>)heap;
      /* Diagnostic: Metal's GPU validation cannot handle a buffer that came from an MTL4 heap (it sends
         MTLGPUDebugBuffer a selector it lacks), so with this set each buffer is its own device allocation. */
      if (getenv("MESA_KK_NO_HEAP_BUFFERS"))
         /* the offset must stay addressable: pooled allocations index into one buffer, so give each its own
            allocation large enough to hold offset + size */
         return (mtl_buffer *)[hp.device newBufferWithLength:offset_B + size_B options:KK_MTL_RESOURCE_OPTIONS];
      /* A heap that cannot hold the resource returns nil, and a driver that carries on with a nil handle loses the
         device. Say so, then take the allocation from the device itself: it must cover offset + size, because pooled
         allocations index into one buffer. */
      id<MTLBuffer> made = [hp newBufferWithLength:size_B options:KK_MTL_RESOURCE_OPTIONS offset:offset_B];
      if (made == nil) {
         fprintf(stderr,
                 "kk: a heap of %llu bytes could not hold a %llu-byte buffer at offset %llu: allocating it from the "
                 "device\n",
                 (unsigned long long)hp.size, (unsigned long long)size_B, (unsigned long long)offset_B);
         made = [hp.device newBufferWithLength:offset_B + size_B options:KK_MTL_RESOURCE_OPTIONS];
         if (made == nil) fprintf(stderr, "kk: the device would not allocate the buffer either\n");
      }
      return (mtl_buffer *)made;
   }
}

mtl_texture *
mtl_new_texture_with_descriptor(mtl_heap *heap,
                                const struct kk_image_layout *layout,
                                uint64_t offset)
{
   @autoreleasepool {
      id<MTLHeap> hp = (id<MTLHeap>)heap;
      MTLTextureDescriptor *descriptor = [mtl_new_texture_descriptor(layout) autorelease];
      descriptor.resourceOptions = hp.resourceOptions;
      /* Diagnostic: no resource from a heap at all, so Metal's debug heap accounting has nothing to walk. */
      if (getenv("MESA_KK_NO_HEAP_BUFFERS") && [hp isKindOfClass:NSClassFromString(@"MTLHeap")])
         return (mtl_texture *)[hp.device newTextureWithDescriptor:descriptor];
      id<MTLTexture> made = [hp newTextureWithDescriptor:descriptor offset:offset];
      if (made == nil) {
         fprintf(stderr,
                 "kk: a heap of %llu bytes could not hold a %llux%llu texture at offset %llu: allocating it from the "
                 "device\n",
                 (unsigned long long)hp.size, (unsigned long long)descriptor.width,
                 (unsigned long long)descriptor.height, (unsigned long long)offset);
         made = [hp.device newTextureWithDescriptor:descriptor];
         if (made == nil) fprintf(stderr, "kk: the device would not allocate the texture either\n");
      }
      return (mtl_texture *)made;
   }
}

void
mtl_heap_set_label(mtl_heap *heap, const char *label)
{
   @autoreleasepool {
      id<MTLHeap> h = (id<MTLHeap>)heap;
      h.label = @(label);
   }
}

void
mtl_resource_set_label(mtl_resource *resource, const char *label)
{
   @autoreleasepool {
      id<MTLResource> res = (id<MTLResource>)resource;
      res.label = @(label);
   }
}
