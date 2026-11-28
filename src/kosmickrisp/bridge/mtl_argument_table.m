/*
 * Copyright 2026 LunarG, Inc.
 * Copyright 2026 Google LLC
 * SPDX-License-Identifier: MIT
 */

#include "mtl_argument_table.h"

#include <Metal/MTL4ArgumentTable.h>
#include <Metal/MTLDevice.h>

mtl_argument_table_descriptor *
mtl_new_argument_table_descriptor()
{
   @autoreleasepool {
      return [MTL4ArgumentTableDescriptor new];
   }
}

void
mtl_set_max_buffer_binding_count(mtl_argument_table_descriptor *descriptor,
                                 uint32_t count)
{
   @autoreleasepool {
      MTL4ArgumentTableDescriptor *desc = (MTL4ArgumentTableDescriptor *)descriptor;
      desc.maxBufferBindCount = count;
   }
}

/* MTLArgumentTable */
mtl_argument_table *
mtl_new_argument_table(mtl_device *device,
                       mtl_argument_table_descriptor *descriptor)
{
   @autoreleasepool {
      id<MTLDevice> dev = (id<MTLDevice>)device;
      MTL4ArgumentTableDescriptor *desc = (MTL4ArgumentTableDescriptor *)descriptor;
      return [dev newArgumentTableWithDescriptor:desc error:NULL];
   }
}

void
mtl_set_address(mtl_argument_table *table, uint64_t address, uint32_t binding)
{
   @autoreleasepool {
      id<MTL4ArgumentTable> t = (id<MTL4ArgumentTable>)table;
      struct timespec t0, t1;
      clock_gettime(CLOCK_MONOTONIC, &t0);
      [t setAddress:address atIndex:binding];
      clock_gettime(CLOCK_MONOTONIC, &t1);
      double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
      if (ms >= 5.0) fprintf(stderr, "kk set_address: %.1f ms at index %u\n", ms, binding);
   }
}
