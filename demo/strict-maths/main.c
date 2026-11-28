/*
 * strict-maths: show whether a Vulkan driver honours NoContraction.
 *
 * The shader computes a * b + c and asks, through `precise`, that the multiply
 * and the add are not fused. This program runs it and prints three results per
 * case: what the device returned, the same expression rounded twice on the CPU,
 * and the same expression fused on the CPU.
 *
 * If the device matches the fused column while the shader asked for no fusion,
 * the driver ignored the request.
 *
 * This is a demonstration for issue #20, not a test for merge.
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x)                                                              \
   do {                                                                       \
      VkResult r_ = (x);                                                      \
      if (r_ != VK_SUCCESS) {                                                 \
         fprintf(stderr, "%s:%d: %s returned %d\n", __FILE__, __LINE__, #x,   \
                 (int)r_);                                                    \
         exit(1);                                                             \
      }                                                                       \
   } while (0)

struct tri {
   float a, b, c;
   const char *why;
};

/* The first two cases differ between a fused and a separately rounded result by
 * a wide margin, so no bit-level noise can explain a mismatch. */
static const struct tri cases[] = {
   {1.000244140625f, 1.000244140625f, -1.00048828125f,
    "the product is inexact, so fusion keeps 2^-24 that the two rounds lose"},
   {0.1f, 0.1f, -0.01f, "an ordinary decimal case"},
   {1.0f, 2.0f, 3.0f, "a control with no rounding at all"},
   {3.0f, 0.5f, -1.5f, "a control with no rounding at all"},
   {-0.0f, 1.0f, 0.0f, "signed zero"},
   {1.5f, -2.5f, 7.25f, "a control with no rounding at all"},
};

#define N (sizeof cases / sizeof cases[0])

static float separate_rounds(float a, float b, float c)
{
   /* volatile keeps the compiler from fusing these two steps */
   volatile float product = a * b;
   volatile float sum = product + c;
   return sum;
}

static float fused(float a, float b, float c)
{
   volatile float sum = __builtin_fmaf(a, b, c);
   return sum;
}

static uint32_t bits(float f)
{
   uint32_t u;
   memcpy(&u, &f, sizeof u);
   return u;
}

int main(int argc, char **argv)
{
   const char *spv_path = argc > 1 ? argv[1] : "chain.spv";

   FILE *f = fopen(spv_path, "rb");
   if (!f) {
      fprintf(stderr, "cannot open %s\n", spv_path);
      return 1;
   }
   fseek(f, 0, SEEK_END);
   long spv_len = ftell(f);
   fseek(f, 0, SEEK_SET);
   uint32_t *spv = malloc((size_t)spv_len);
   if (fread(spv, 1, (size_t)spv_len, f) != (size_t)spv_len) {
      fprintf(stderr, "short read of %s\n", spv_path);
      return 1;
   }
   fclose(f);

   VkApplicationInfo app = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "strict-maths",
      .apiVersion = VK_API_VERSION_1_3,
   };
   VkInstanceCreateInfo ici = {
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pApplicationInfo = &app,
   };
   VkInstance instance;
   CHECK(vkCreateInstance(&ici, NULL, &instance));

   uint32_t count = 1;
   VkPhysicalDevice phys;
   CHECK(vkEnumeratePhysicalDevices(instance, &count, &phys));

   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(phys, &props);
   printf("device: %s, driver 0x%08x\n\n", props.deviceName, props.driverVersion);

   uint32_t qcount = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(phys, &qcount, NULL);
   VkQueueFamilyProperties *qf = calloc(qcount, sizeof *qf);
   vkGetPhysicalDeviceQueueFamilyProperties(phys, &qcount, qf);
   uint32_t qfam = UINT32_MAX;
   for (uint32_t i = 0; i < qcount; i++)
      if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
         qfam = i;
         break;
      }
   if (qfam == UINT32_MAX) {
      fprintf(stderr, "no compute queue\n");
      return 1;
   }

   float prio = 1.0f;
   VkDeviceQueueCreateInfo qci = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = qfam,
      .queueCount = 1,
      .pQueuePriorities = &prio,
   };
   VkDeviceCreateInfo dci = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &qci,
   };
   VkDevice device;
   CHECK(vkCreateDevice(phys, &dci, NULL, &device));
   VkQueue queue;
   vkGetDeviceQueue(device, qfam, 0, &queue);

   const VkDeviceSize buf_size = (8 + 8) * sizeof(float) * 4;
   VkBufferCreateInfo bci = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = buf_size,
      .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
   };
   VkBuffer buffer;
   CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
   VkMemoryRequirements mr;
   vkGetBufferMemoryRequirements(device, buffer, &mr);

   VkPhysicalDeviceMemoryProperties mp;
   vkGetPhysicalDeviceMemoryProperties(phys, &mp);
   uint32_t mtype = UINT32_MAX;
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      if ((mr.memoryTypeBits & (1u << i)) &&
          (mp.memoryTypes[i].propertyFlags &
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
             (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
         mtype = i;
         break;
      }
   if (mtype == UINT32_MAX) {
      fprintf(stderr, "no host visible coherent memory\n");
      return 1;
   }

   VkMemoryAllocateInfo mai = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = mr.size,
      .memoryTypeIndex = mtype,
   };
   VkDeviceMemory memory;
   CHECK(vkAllocateMemory(device, &mai, NULL, &memory));
   CHECK(vkBindBufferMemory(device, buffer, memory, 0));

   float *map;
   CHECK(vkMapMemory(device, memory, 0, buf_size, 0, (void **)&map));
   for (unsigned i = 0; i < N; i++) {
      map[i * 4 + 0] = cases[i].a;
      map[i * 4 + 1] = cases[i].b;
      map[i * 4 + 2] = cases[i].c;
   }

   VkDescriptorSetLayoutBinding bind = {
      .binding = 0,
      .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .descriptorCount = 1,
      .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
   };
   VkDescriptorSetLayoutCreateInfo dslci = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 1,
      .pBindings = &bind,
   };
   VkDescriptorSetLayout dsl;
   CHECK(vkCreateDescriptorSetLayout(device, &dslci, NULL, &dsl));

   VkPipelineLayoutCreateInfo plci = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = 1,
      .pSetLayouts = &dsl,
   };
   VkPipelineLayout pl;
   CHECK(vkCreatePipelineLayout(device, &plci, NULL, &pl));

   VkShaderModuleCreateInfo smci = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = (size_t)spv_len,
      .pCode = spv,
   };
   VkShaderModule sm;
   CHECK(vkCreateShaderModule(device, &smci, NULL, &sm));

   VkComputePipelineCreateInfo cpci = {
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .stage = {
         .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_COMPUTE_BIT,
         .module = sm,
         .pName = "main",
      },
      .layout = pl,
   };
   VkPipeline pipe;
   CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

   VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
   VkDescriptorPoolCreateInfo dpci = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = 1,
      .poolSizeCount = 1,
      .pPoolSizes = &ps,
   };
   VkDescriptorPool dp;
   CHECK(vkCreateDescriptorPool(device, &dpci, NULL, &dp));
   VkDescriptorSetAllocateInfo dsai = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = dp,
      .descriptorSetCount = 1,
      .pSetLayouts = &dsl,
   };
   VkDescriptorSet ds;
   CHECK(vkAllocateDescriptorSets(device, &dsai, &ds));
   VkDescriptorBufferInfo dbi = {.buffer = buffer, .offset = 0, .range = buf_size};
   VkWriteDescriptorSet wds = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = ds,
      .dstBinding = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .pBufferInfo = &dbi,
   };
   vkUpdateDescriptorSets(device, 1, &wds, 0, NULL);

   VkCommandPoolCreateInfo cpi = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .queueFamilyIndex = qfam,
   };
   VkCommandPool cp;
   CHECK(vkCreateCommandPool(device, &cpi, NULL, &cp));
   VkCommandBufferAllocateInfo cbai = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = cp,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
   };
   VkCommandBuffer cb;
   CHECK(vkAllocateCommandBuffers(device, &cbai, &cb));
   VkCommandBufferBeginInfo cbbi = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
   };
   CHECK(vkBeginCommandBuffer(cb, &cbbi));
   vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
   vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0,
                           NULL);
   vkCmdDispatch(cb, 1, 1, 1);
   CHECK(vkEndCommandBuffer(cb));

   VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   VkFence fence;
   CHECK(vkCreateFence(device, &fci, NULL, &fence));
   VkSubmitInfo si = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .commandBufferCount = 1,
      .pCommandBuffers = &cb,
   };
   CHECK(vkQueueSubmit(queue, 1, &si, fence));
   CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));

   printf("%-4s %-18s %-18s %-18s %-18s %s\n", "case", "device", "cpu 2 rounds",
          "cpu fused", "verdict", "why");
   unsigned fused_matches = 0, separate_matches = 0;
   for (unsigned i = 0; i < N; i++) {
      float gpu = map[(8 + i) * 4];
      float sep = separate_rounds(cases[i].a, cases[i].b, cases[i].c);
      float fus = fused(cases[i].a, cases[i].b, cases[i].c);
      const char *verdict;
      if (bits(gpu) == bits(sep) && bits(sep) == bits(fus)) {
         verdict = "both";
      } else if (bits(gpu) == bits(sep)) {
         verdict = "2 rounds";
         separate_matches++;
      } else if (bits(gpu) == bits(fus)) {
         verdict = "fused";
         fused_matches++;
      } else {
         verdict = "NEITHER";
      }
      printf("%-4u 0x%08x         0x%08x         0x%08x         %-8s %s\n", i,
             bits(gpu), bits(sep), bits(fus), verdict, cases[i].why);
   }

   printf("\nthe shader asks for no contraction, through `precise` in the GLSL.\n");
   printf("device agrees with two rounds on %u cases and with fusion on %u.\n",
          separate_matches, fused_matches);
   if (fused_matches && !separate_matches)
      printf("verdict: the driver ignored the request.\n");
   else if (separate_matches && !fused_matches)
      printf("verdict: the driver honoured the request.\n");
   else
      printf("verdict: mixed, read the table.\n");

   return 0;
}
