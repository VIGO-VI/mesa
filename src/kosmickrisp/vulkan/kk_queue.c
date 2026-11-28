/*
 * Copyright © 2022 Collabora Ltd. and Red Hat Inc.
 * Copyright 2025 LunarG, Inc.
 * Copyright 2025 Google LLC
 * SPDX-License-Identifier: MIT
 */

#include "util/os_time.h"
#include "kk_queue.h"
#include "kk_buffer.h"
#include "kk_cmd_buffer.h"
#include "kk_device.h"
#include "kk_entrypoints.h"
#include "kk_physical_device.h"
#include "kk_sync.h"

#include "kosmickrisp/bridge/mtl_bridge.h"
#include "kosmickrisp/bridge/vk_to_mtl_map.h"

#include "vk_cmd_queue.h"
extern uint32_t kk_counts_enc, kk_counts_bar;

struct kk_commit_data {
   struct kk_queue *queue;
   struct kk_cmd_buffer *cmd;
};

static void
kk_queue_wait_for_commits(struct kk_queue *queue)
{
   mtx_lock(&queue->mutex);
   while (queue->commits_in_flight > 0u)
      cnd_wait(&queue->cond, &queue->mutex);
   mtx_unlock(&queue->mutex);
}

static void
kk_queue_release_cmd_buffer_locked(struct kk_queue *queue,
                                   struct kk_cmd_buffer *cmd)
{
   kk_cmd_buffer_ops.reset(&cmd->vk, 0u);
   util_dynarray_append(&queue->free_cmd_buffers, &cmd->vk);
}

/* The GPU's own time for each submission, from the Metal 4 commit feedback. A device lost to
   MTL4CommandQueueErrorTimeout has one submission whose time overran the budget Metal allows, and this ring names it. */
#define KK_GPU_TIME_RING 64
static struct {
   uint64_t n;
   double start, end;
} g_gpu_time[KK_GPU_TIME_RING];
static uint64_t g_gpu_commits;
/* the shape of each commit, kept so a long one can be described without printing every commit */
static struct { uint32_t enc, bar; } g_commit_shape[KK_GPU_TIME_RING];
static uint64_t g_commit_n;

static void
record_gpu_time(const struct mtl_feedback_data *data)
{
   if (data->gpu_end <= data->gpu_start || data->gpu_start <= 0.0)
      return;
   uint64_t n = ++g_gpu_commits;
   g_gpu_time[n % KK_GPU_TIME_RING].n = n;
   g_gpu_time[n % KK_GPU_TIME_RING].start = data->gpu_start;
   g_gpu_time[n % KK_GPU_TIME_RING].end = data->gpu_end;
   double ms = (data->gpu_end - data->gpu_start) * 1000.0;
   if (ms >= 100.0) {   /* the shape, when the commit is slow enough to matter */
      fprintf(stderr, "kk: submission %llu took %.1f ms, %u encoders, %u barriers\n", (unsigned long long)n, ms,
              g_commit_shape[n % KK_GPU_TIME_RING].enc, g_commit_shape[n % KK_GPU_TIME_RING].bar);
   }
   if (0)
      fprintf(stderr, "kk: submission %llu took %.1f ms on the GPU (%.3f to %.3f s)\n", (unsigned long long)n, ms,
              data->gpu_start, data->gpu_end);
}

static void
report_gpu_times(void)
{
   uint64_t back = g_gpu_commits < KK_GPU_TIME_RING ? g_gpu_commits : KK_GPU_TIME_RING;
   uint64_t longest = 0;
   double longest_ms = 0.0;
   for (uint64_t i = back; i > 0; i--) {
      uint64_t n = g_gpu_commits - i + 1;
      double ms = (g_gpu_time[n % KK_GPU_TIME_RING].end - g_gpu_time[n % KK_GPU_TIME_RING].start) * 1000.0;
      if (ms > longest_ms) {
         longest_ms = ms;
         longest = n;
      }
   }
   fprintf(stderr, "kk: %llu submissions timed, the longest is %llu at %.1f ms\n",
           (unsigned long long)g_gpu_commits, (unsigned long long)longest, longest_ms);
   for (uint64_t i = back; i > 0; i--) {
      uint64_t n = g_gpu_commits - i + 1;
      double ms = (g_gpu_time[n % KK_GPU_TIME_RING].end - g_gpu_time[n % KK_GPU_TIME_RING].start) * 1000.0;
      fprintf(stderr, "kk:   submission %llu: %.1f ms\n", (unsigned long long)n, ms);
   }
}

static void
check_device_lost(struct kk_device *dev, struct mtl_feedback_data *data)
{
   record_gpu_time(data);
   if (data->error != MTL_COMMAND_QUEUE_ERROR_NONE) {
      /* MESA_KK_TIMEOUT_NOT_LOST=1: a submission that overran Metal's budget is reported as a timeout and the device stays
         usable, which is what MoltenVK does with MTLCommandBufferErrorTimeout. A lost device is not the same event. */
      static int keep = -1;
      if (keep < 0) keep = getenv("MESA_KK_TIMEOUT_NOT_LOST") ? 1 : 0;
      if (keep && data->error == MTL_COMMAND_QUEUE_ERROR_TIMEOUT) {
         fprintf(stderr, "kk: a submission overran Metal's budget; keeping the device\n");
         return;
      }
      report_gpu_times();
      mtl_stop_gpu_capture(); /* a lost device never reaches a scheduled stop: finalise here or not at all */
      /* Metal's own verdict, which Vulkan validation cannot report: the code and its message name the fault */
      fprintf(stderr, "kk: command queue error %d: %s\n", (int)data->error,
              data->error_message ? data->error_message : "(no message)");
      vk_device_set_lost(
         &dev->vk, "Command queue error: %s, with message \"%s\"",
         mtl_command_queue_error_to_string(data->error), data->error_message);
   }
}

static void
commit_callback(struct mtl_feedback_data *data)
{
   check_device_lost((struct kk_device *)data->user_data, data);
}

static void
rerecord_commit_callback(struct mtl_feedback_data *data)
{
   struct kk_commit_data *commit = (struct kk_commit_data *)data->user_data;
   struct kk_queue *queue = commit->queue;
   struct kk_device *dev = kk_queue_device(queue);

   check_device_lost(dev, data);

   /* Completion callbacks are called from multiple threads, so we need to
    * ensure the access to queue resources is safe. */
   mtx_lock(&queue->mutex);

   kk_queue_release_cmd_buffer_locked(queue, commit->cmd);

   assert(queue->commits_in_flight > 0u);
   if (--queue->commits_in_flight == 0u) {
      kk_ResetCommandPool(kk_device_to_handle(dev),
                          kk_cmd_pool_to_handle(queue->cmd_pool), 0u);
      cnd_broadcast(&queue->cond);
   }

   mtx_unlock(&queue->mutex);

   vk_free(&dev->vk.alloc, commit);
}

static bool
kk_cmd_buffer_has_work(struct kk_cmd_buffer *cmd)
{
   return cmd->metal.cmd_buf;
}

static void
kk_queue_commit(struct kk_queue *queue, struct kk_cmd_buffer *cmd,
                mtl_feedback_handler_callback callback, void *user_data)
{
   assert(kk_cmd_buffer_has_work(cmd));

   mtl_commit_options *options = mtl_new_commit_options();
   mtl_commit_options_add_feedback_handler(options, callback, user_data);

   g_commit_shape[++g_commit_n % KK_GPU_TIME_RING].enc = kk_counts_enc;
   g_commit_shape[g_commit_n % KK_GPU_TIME_RING].bar = kk_counts_bar;
   kk_counts_enc = kk_counts_bar = 0;
   mtl_command_queue_commit(queue->mtl_handle, &cmd->metal.cmd_buf, 1u,
                            options);
   mtl_release(options);
}

static VkResult
rerecord_and_commit_cmd_buffer(struct kk_queue *queue,
                               struct kk_cmd_buffer *cmd)
{
   struct kk_device *dev = kk_queue_device(queue);
   struct vk_command_buffer *vk_cmd = NULL;
   struct kk_cmd_buffer *rerecord;
   VkResult result = VK_SUCCESS;

   /* Completion callbacks are called from multiple threads, so we need to
    * ensure the access to queue resources is safe. */
   mtx_lock(&queue->mutex);

   if (util_dynarray_num_elements(&queue->free_cmd_buffers,
                                  struct vk_command_buffer *) > 0u) {
      vk_cmd = util_dynarray_pop(&queue->free_cmd_buffers,
                                 struct vk_command_buffer *);
   } else {
      result = kk_cmd_buffer_ops.create(
         &queue->cmd_pool->vk, VK_COMMAND_BUFFER_LEVEL_PRIMARY, &vk_cmd);
      if (result != VK_SUCCESS)
         goto unlock;
   }

   rerecord = container_of(vk_cmd, struct kk_cmd_buffer, vk);
   VkCommandBuffer rerecord_handle = kk_cmd_buffer_to_handle(rerecord);
   const VkCommandBufferBeginInfo begin_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
   };
   result = kk_BeginCommandBuffer(rerecord_handle, &begin_info);
   if (result != VK_SUCCESS)
      goto release;

   vk_cmd_queue_execute(&cmd->vk.cmd_queue, rerecord_handle,
                        &dev->vk.dispatch_table);

   result = kk_EndCommandBuffer(rerecord_handle);
   if (result != VK_SUCCESS)
      goto release;

   if (!kk_cmd_buffer_has_work(rerecord))
      goto release;

   struct kk_commit_data *commit = vk_alloc(&dev->vk.alloc, sizeof(*commit), 8,
                                            VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (commit == NULL) {
      result = vk_error(queue, VK_ERROR_OUT_OF_HOST_MEMORY);
      goto release;
   }
   commit->queue = queue;
   commit->cmd = rerecord;

   /* Need to ensure the new buffers allocated at record are resident. */
   kk_device_make_resources_resident(dev);

   queue->commits_in_flight++;
   kk_queue_commit(queue, rerecord, rerecord_commit_callback, commit);

   mtx_unlock(&queue->mutex);
   return VK_SUCCESS;

release:
   kk_queue_release_cmd_buffer_locked(queue, rerecord);
unlock:
   mtx_unlock(&queue->mutex);
   return result;
}

static VkResult
kk_queue_submit(struct vk_queue *vk_queue, struct vk_queue_submit *submit)
{
   struct kk_queue *queue = container_of(vk_queue, struct kk_queue, vk);
   struct kk_device *dev = kk_queue_device(queue);

   {
      /* What the residency set holds as the run goes on: a set that grows with the frames turns each submit's residency
         update into work that scales, which a GPU watchdog can see as a stall */
      static unsigned long submits, told;
      submits++;
      if (submits % 200u == 1u && told++ < 200)
         fprintf(stderr, "kk: submission %lu, %u allocations in the residency set\n", submits,
                 kk_device_residency_entries());
   }

   /* MESA_KK_GPU_CAPTURE_FRAMES=N stops a capture that someone else started (MESA_KK_GPU_CAPTURE with
      IMMEDIATELY) after N submissions. Without a stop Capture never finalises the document, and Xcode cannot open a
      bundle that lacks its capture, index and metadata. */
   {
      static int counted, stopped;
      const char *frames_env = getenv("MESA_KK_GPU_CAPTURE_FRAMES");
      if (frames_env && !stopped) {
         int want = atoi(frames_env);
         if (++counted > want) {
            stopped = 1;
            fprintf(stderr, "kk: capture stopped after %d submissions, finalising the document\n", counted - 1);
            mtl_stop_gpu_capture();
         }
      }
   }
   /* MESA_KK_GPU_CAPTURE_AFTER=seconds[,frames[,seconds_max]] starts the GPU capture once the process has run that long
      and stops it after that many submissions, so a capture holds the game's scene instead of its opening. Needs
      MTL_CAPTURE_ENABLED=1 and MESA_KK_GPU_CAPTURE_DIRECTORY.

      The third field is the stop by time, and it is what makes a capture usable for a hang: a submission that never
      completes raises no submission count, so a frame-count stop never fires and Metal writes no document. A capture over
      a stall with a time stop still finalises, because the CPU keeps running while the GPU is stuck. */
   {
      static double t0;
      static int started, on, subs;
      static double t_start;
      const char *after = getenv("MESA_KK_GPU_CAPTURE_AFTER");
      if (after) {
         double now = (double)os_time_get_nano() / 1e9;
         if (t0 == 0) t0 = now;
         const char *comma = strchr(after, ',');
         int frames = comma ? atoi(comma + 1) : 2;
         double max_s = 0.0;
         const char *comma2 = comma ? strchr(comma + 1, ',') : NULL;
         if (comma2) max_s = atof(comma2 + 1);
         if (!started && now - t0 >= atof(after)) {
            started = on = 1;
            subs = 0;
            t_start = now;
            fprintf(stderr, "kk: capture begins at %.1f s\n", now - t0);
            mtl_start_gpu_capture(dev->mtl_handle, getenv("MESA_KK_GPU_CAPTURE_DIRECTORY"));
         } else if (on && ((frames > 0 && ++subs > frames) || (max_s > 0.0 && now - t_start > max_s))) {
            on = 0;
            fprintf(stderr, "kk: capture ends at %.1f s after %d submissions\n", now - t0, subs);
            mtl_stop_gpu_capture();
         }
      }
   }

   if (vk_queue_is_lost(&queue->vk))
      return VK_ERROR_DEVICE_LOST;

   for (struct vk_sync_wait *wait = submit->waits,
                            *end = submit->waits + submit->wait_count;
        wait != end; ++wait) {
      struct kk_sync_timeline *sync =
         container_of(wait->sync, struct kk_sync_timeline, base);
      if (getenv("MESA_KK_LOG_SYNC"))
         fprintf(stderr, "kk wait: event %p value %llu\n", (void *)sync->mtl_handle,
                 (unsigned long long)wait->wait_value);
      mtl_wait_for_event(queue->mtl_handle, sync->mtl_handle, wait->wait_value);
   }

   /* Ensure any changes to residency are propagated before we submit any
    * work. All resources should have been allocated before submission.
    * Otherwise, users are playing with fire. */
   kk_device_make_resources_resident(dev);

   for (uint32_t i = 0; i < submit->command_buffer_count; ++i) {
      struct kk_cmd_buffer *cmd_buffer =
         container_of(submit->command_buffers[i], struct kk_cmd_buffer, vk);

      if (cmd_buffer->drawable) {
         mtl_command_queue_wait_for_drawable(queue->mtl_handle,
                                             cmd_buffer->drawable);
      }

      /* Metal's command buffers are one time use, re-record multiple
       * submissions. */
      if (cmd_buffer->submitted) {
         VkResult result = rerecord_and_commit_cmd_buffer(queue, cmd_buffer);
         if (result != VK_SUCCESS)
            return result;
      } else if (kk_cmd_buffer_has_work(cmd_buffer)) {
         kk_queue_commit(queue, cmd_buffer, commit_callback, dev);
      }

      cmd_buffer->submitted = true;

      if (cmd_buffer->drawable) {
         mtl_command_queue_signal_drawable(queue->mtl_handle,
                                           cmd_buffer->drawable);
         mtl_release(cmd_buffer->drawable);
         cmd_buffer->drawable = NULL;
      }
   }

   for (uint32_t i = 0u; i < submit->signal_count; ++i) {
      struct vk_sync_signal *signal = &submit->signals[i];
      struct kk_sync_timeline *sync =
         container_of(signal->sync, struct kk_sync_timeline, base);
      mtl_signal_event(queue->mtl_handle, sync->mtl_handle,
                       signal->signal_value);
   }

   return VK_SUCCESS;
}

VkResult
kk_queue_init(struct kk_device *dev, struct kk_queue *queue,
              const VkDeviceQueueCreateInfo *pCreateInfo,
              uint32_t index_in_family)
{
   const VkDeviceQueueGlobalPriorityCreateInfo *priority_info =
      vk_find_struct_const(pCreateInfo->pNext,
                           DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO);
   const VkQueueGlobalPriority global_priority =
      priority_info ? priority_info->globalPriority
                    : VK_QUEUE_GLOBAL_PRIORITY_MEDIUM;

   /* From the Vulkan 1.3.295 spec:
    *
    *    "If the globalPriorityQuery feature is enabled and the requested
    *    global priority is not reported via
    *    VkQueueFamilyGlobalPriorityPropertiesKHR, the driver implementation
    *    must fail the queue creation. In this scenario,
    *    VK_ERROR_INITIALIZATION_FAILED is returned."
    */
   if (dev->vk.enabled_features.globalPriorityQuery &&
       global_priority != VK_QUEUE_GLOBAL_PRIORITY_MEDIUM)
      return VK_ERROR_INITIALIZATION_FAILED;

   if (global_priority > VK_QUEUE_GLOBAL_PRIORITY_MEDIUM)
      return VK_ERROR_NOT_PERMITTED;

   VkResult result;

   result = vk_queue_init(&queue->vk, &dev->vk, pCreateInfo, index_in_family);
   if (result != VK_SUCCESS)
      return result;

   const VkCommandPoolCreateInfo pool_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = pCreateInfo->queueFamilyIndex,
   };
   VkCommandPool pool_handle;
   result = kk_CreateCommandPool(kk_device_to_handle(dev), &pool_info, NULL,
                                 &pool_handle);
   if (result != VK_SUCCESS) {
      vk_queue_finish(&queue->vk);
      return result;
   }
   queue->cmd_pool = kk_cmd_pool_from_handle(pool_handle);

   queue->free_cmd_buffers = UTIL_DYNARRAY_INIT;
   queue->commits_in_flight = 0u;
   mtx_init(&queue->mutex, mtx_plain);
   cnd_init(&queue->cond);

   queue->mtl_handle = mtl_new_command_queue(dev->mtl_handle);
   mtl_command_queue_add_residency_set(queue->mtl_handle,
                                       dev->residency_set.handle);

   queue->vk.driver_submit = kk_queue_submit;

   return VK_SUCCESS;
}

void
kk_queue_finish(struct kk_device *dev, struct kk_queue *queue)
{
   /* There may be in-flight command buffers, wait for them to finish. */
   kk_queue_wait_for_commits(queue);

   mtl_command_queue_remove_residency_set(queue->mtl_handle,
                                          dev->residency_set.handle);
   mtl_release(queue->mtl_handle);

   kk_DestroyCommandPool(kk_device_to_handle(dev),
                         kk_cmd_pool_to_handle(queue->cmd_pool), NULL);
   util_dynarray_fini(&queue->free_cmd_buffers);
   cnd_destroy(&queue->cond);
   mtx_destroy(&queue->mutex);

   vk_queue_finish(&queue->vk);
}
