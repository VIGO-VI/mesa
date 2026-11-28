# KosmicKrisp and an MCP server for agents

Status: design note, not built. Question: what does a KosmicKrisp aware MCP server buy us, given what exists?

## What exists

- The only MCP server configured for these sessions is context7, for documentation.
- `lldb-mcp` exposes 2 tools and knows nothing of Metal.
- Xcode's MCP server exposes 54 tools. None reads a GPU trace. There is no Metal MCP server.
- The Metal debug surface is the API validation layer and the `.gputrace` capture, which a person reads in Xcode.
## What the driver already has (the server exposes this, it invents nothing)

- Capture control. `MESA_KK_GPU_CAPTURE` with `MESA_KK_GPU_CAPTURE_IMMEDIATELY` starts a capture. `MESA_KK_GPU_CAPTURE_AFTER=seconds[,frames]`
  starts one after a delay and stops it after a count of submissions. The directory is `MESA_KK_GPU_CAPTURE_DIRECTORY`,
  and Metal needs `MTL_CAPTURE_ENABLED=1`, which the tree does not set (`kk_queue.c:197-220`,
  `kk_physical_device.c:1102-1109`). `MESA_KK_GPU_CAPTURE_FRAMES=N` stops a capture that another setting started
  (`kk_queue.c:182-196`).
- Shader dumps. `MESA_KK_DUMP_MSL=dir` writes each MSL by hash (`kk_shader.c:1047-1050`). `MESA_KK_DUMP_NIR=dir` writes
  the NIR under the same number (`kk_shader.c:1034-1037`). `MESA_KK_PAIR=dir` pairs MSL and IR (`nir_to_msl.c:2842-2845`).
- Device and queue state. A submit returns `VK_ERROR_DEVICE_LOST` once the queue is lost (`kk_queue.c:222-223`).
  `MESA_KK_PASS_LOG` logs render passes (`kk_cmd_buffer.c:957`). `MESA_KK_DEBUG` takes `nir`, `msl` and
  `force_robustness` (`kk_debug.c:10-17`).
- Workarounds. `MESA_KK_DISABLE_WORKAROUNDS` and `MESA_KK_FORCE_WORKAROUNDS` (`kk_physical_device.c:1112-1162`).

## What a server should expose

1. Capture control: start, stop and status. The failure to report is a document that never finalised, because a lost
   device or a hang ended the run before the stop. The server can check that the bundle holds its capture, index and
   metadata. It cannot read the capture.
2. Shader listing: the dumps, matched to a pipeline and shown beside their SPIR-V. The match needs a pipeline key that
   the tree does not write.
3. Checkpoint query: for the last unfinished submission, the marker of the dispatch, copy or pass. The brief says the
   runtime keeps a checkpoint ring, but a case-blind search of `src/kosmickrisp/` finds none, so this waits on it.
4. Device and queue state: the loss flag, the last error and the workaround list, from what the driver logs.

Cannot be done, in any arrangement we can see:

- Reading a `.gputrace` or its GPU timeline. Xcode owns that format and no public API reads it.
- Stepping GPU shader execution. Metal offers no such debugger.
- Naming the cause of a hang from the driver alone. The cause lies in the workload.

## The composition limit

The Model Context Protocol has no server to server composition. A KosmicKrisp server cannot attach to Xcode's server or
to `lldb-mcp`, and an agent cannot make one server call another. The server exposes its own objects in a shape an agent
can ask about. The agent then uses `lldb-mcp` beside it, to step the bridge (`src/kosmickrisp/bridge/`) or the MSL.

## The arrangement to build

One small local server that reads the driver's files and environment, with four tools: capture status, shader list,
checkpoint of the last unfinished submission and device state. It runs in the same session as `lldb-mcp`. The agent asks
the server which pipeline and dump to look at, then asks `lldb-mcp` to step the bridge at that point.

## Worth the maintenance

Build it when the checkpoint ring exists and names the pass after a lost device, and when the shader dumps carry a
pipeline key. Both are needed.

## Not worth it

A wrapper around the environment variables, since the skill already says how to set them. A copy of Xcode's capture
reader or a `.gputrace` parser, which breaks with each Xcode release. A server that waits on a hang, which would hold
the GPU that the hang needs.

## Gaps

- `MESA_KK_DUMP_NIR_FINAL` is not in `src/`. Only `MESA_KK_DUMP_NIR` and `MESA_KK_DUMP_MSL` exist.
- The checkpoint ring is not in the tree. Locate it or write it.
- Device and queue logging: I checked the variable names and the error paths, not every log line.
