---
name: kk-driver
description: Use this skill when you build or install the KosmicKrisp Vulkan driver (kosmickrisp) in this Mesa fork on macOS, when you run a game or a Vulkan app against the fork instead of the system driver, when you take a Metal GPU capture, when you dump the MSL or NIR of a shader, or when you judge a device loss, a "GPU stopped responding" message or a hang of the GPU. Do not use it for other Mesa drivers.
---

# KosmicKrisp driver on macOS

KosmicKrisp is the Vulkan driver of this fork that runs on Metal. Its source is in `src/kosmickrisp/`. The compiler
path is SPIR-V to NIR to MSL. The bridge to Metal is in `src/kosmickrisp/bridge/`.

## Build and install

The build tree is `build-kk`, beside the source. A bare `ninja` fails in the Python step, and the failure reads like a
Mesa bug. Set the tool path and the Python path first:

```sh
cd build-kk
PATH=/opt/homebrew/bin:/opt/homebrew/opt/llvm/bin:$PATH PYTHONPATH=/tmp/pylib ninja
PATH=/opt/homebrew/bin:/opt/homebrew/opt/llvm/bin:$PATH PYTHONPATH=/tmp/pylib ninja install
```

The install prefix is `/private/var/folders/fv/njvgq5ts7d16t15nqr5nx8w80000gn/T/opencode/kk-prefix`. The ICD manifest
is `<prefix>/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json`.

## Run against the fork

The system driver loads unless you point the loader at the fork. Set `VK_DRIVER_FILES` to the manifest above for
that one process:

```sh
VK_DRIVER_FILES=/private/var/folders/fv/njvgq5ts7d16t15nqr5nx8w80000gn/T/opencode/kk-prefix/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json <app> <args>
```

Check which driver ran before you trust a result. Run `vulkaninfo` with the same variable set, and read the driver name.

## Diagnostics

Each switch below is read from the environment with `getenv`. None is ready for upstream. Read the source line
before you rely on a switch, because this list was not checked against each code path.

| Variable | What it does | Where it is read |
| --- | --- | --- |
| `MESA_KK_DUMP_MSL=dir` | Writes the MSL of each compiled shader to `dir`, named by its hash | `kk_shader.c` |
| `MESA_KK_PAIR=dir` | Writes the MSL and its IR of one shader under the same number | `nir_to_msl.c` |
| `MESA_KK_DUMP_NIR=dir` | Writes the NIR of each shader, with the same number as its MSL | `kk_shader.c` |
| `MESA_KK_NO_FOLD` | Set to any value to change a fold in the MSL emitter (read line 2725 first) | `nir_to_msl.c` |
| `MESA_KK_FORCE_WORKAROUNDS=list` | Clears the listed bits of the disabled workarounds | `kk_physical_device.c` |
| `MESA_KK_DISABLE_WORKAROUNDS=list` | Disables the listed workarounds | `kk_physical_device.c` |
| `MESA_KK_FORCE_STORE` | Stores every attachment, whatever the store op says | `kk_cmd_buffer.c` |
| `MESA_KK_GPU_CAPTURE_AFTER=s[,n]` | Starts a Metal capture after `s` seconds. The optional `,n` is a frame count, as the comment at `kk_queue.c:197` gives the format `seconds[,frames]` | `kk_queue.c` |
| `MESA_KK_GPU_CAPTURE_DIRECTORY=dir` | Output folder of the capture | `kk_queue.c` |

Create the dump folder first. The variables above do not create it.

Bisect compute at `vkr_dispatch` and not at the dispatch site. The setting `compute` returns before `vk_dispatch` is
called, so the arena, the mirror and the descriptor set never run. A gate inside the dispatch runs after all of them, and a
bisect that removes every dispatch still reproduces the fault. Move the gate inward one step at a time.

## GPU capture

A Metal 4 capture works on this toolchain, with two switches and one trap.

- `MESA_KK_GPU_CAPTURE=1` is the one that matters. Without it the driver builds a timestamp counter heap, and Metal then
  refuses the capture with "Capturing Metal 4 Counter Heap is not supported". With it, timestamps use a stub query pool
  (`kk_query_pool.c:200` and `:217`) and the capture starts.
- `MTL_CAPTURE_ENABLED=1`, `MESA_KK_GPU_CAPTURE_DIRECTORY=<dir>` and `MESA_KK_GPU_CAPTURE_AFTER=<seconds>[,<submissions>]`
  then arm and bound it.
- Always bound it. An open window wrote 11 GB in under two minutes and would have filled the disk. `AFTER=58,30` produced a
  finalised document of 7.9 GB.

A capture is a document only when `capture`, `index` and `metadata` all exist at the top of the `.gputrace` bundle. Reading
one needs Xcode's GPU frame debugger or Apple's private GPUTools framework, so a session without a display can produce the
trace but not analyse it.

## Shader math

The compiler emits MSL with `MTL_MATH_MODE_FAST` at its three call sites in `kk_shader.c`, near the `mtl_new_library`
calls. The device advertises `shaderSignedZeroInfNanPreserveFloat32 = true` in `kk_physical_device.c`. Fast math does
not honour that flag. This is a known defect. Do not fix it inside a task that does not name it.

Metal keeps denormal numbers in every math mode. This was measured on an M5 with `MTLMathModeFast`, `Relaxed` and
`Safe`. For this reason the device must not advertise `shaderDenormFlushToZeroFloat32`. The file keeps it `false`.

## Device loss and a stopped GPU

A lost device reaches the log in one of three forms:

- `VK_ERROR_DEVICE_LOST`
- `the GPU device was lost`
- `the GPU stopped responding`

Grep all three. A check that greps one string reads a lost run as a clean run. The code returns `VK_ERROR_DEVICE_LOST`
in `kk_queue.c` and `kk_query_pool.c`. I could not find the two prose forms in `src/kosmickrisp/`. Their source is not
known here, so search the system log for them when the app log is quiet.

```sh
grep -nE "VK_ERROR_DEVICE_LOST|the GPU device was lost|the GPU stopped responding" <log>
```

A run that loses the device writes no capture. Confirm the loss in the log before you blame a shader.

## Tensor work

Metal 4 has a tensor API: `MTLTensor`, `MTLTensorDescriptor`, `MTLTensorExtents`, and `MTLTensorUsage` with
compute, render and machine learning options. It carries 4-bit and 8-bit data types from macOS 26.4. KosmicKrisp has no
tensor path, so a program that does matrix-shaped work runs it as ordinary shader arithmetic. That is correct and much
slower than the hardware path.

A caller of this driver speaks Vulkan and cannot reach `MTLTensor` itself. The mapping belongs here, in the driver,
where a shader that has the shape of a tensor operation can be carried to the Metal path instead of being executed as
scalar shader math. Nothing in the fork does this yet. Treat it as the destination for a title whose learned upscaler
or denoiser is measured to be slow, and not as a change to make without that measurement.

## Ray tracing

Metal has acceleration structures too: `MTLAccelerationStructure`, `MTLAccelerationStructureCommandEncoder` and
`MTLAccelerationStructureTypes`, with Metal 4 spellings beside them in `MTL4AccelerationStructure.h`. KosmicKrisp names
none of them in code. Its seven mentions of an acceleration structure are type names and extension lists, not an
implementation.

No caller in hand asks for it, so this costs nothing today. The Vulkan side is `VK_KHR_acceleration_structure` with
`VK_KHR_ray_tracing_pipeline` and `VK_KHR_ray_query`, and the runtime that drove this work requests none of them. A title
with hardware ray tracing would need those extensions carried onto the Metal acceleration structures here, and a
software fallback only where the hardware path is absent.

## Metal references

This fork exists for KosmicKrisp. Every Metal question is a question about this driver, so the Metal documentation is
first-line reference here and not background reading.

- The Metal documentation root: https://developer.apple.com/documentation/metal
- `MTL4CommandQueue`: https://developer.apple.com/documentation/metal/mtl4commandqueue . This is the surface KosmicKrisp
  submits through, and its commit feedback is what reports a device loss and why.
- `MTLTensor`: https://developer.apple.com/documentation/metal/mtltensor
- Ray tracing with acceleration structures:
  https://developer.apple.com/documentation/metal/ray-tracing-with-acceleration-structures

For an enum value or a protocol member, the SDK headers are the ground truth and the web page is the summary. A lost
device is reported only as a number, and `MTL4CommandQueue.h` is what turned `error 1` into
`MTL4CommandQueueErrorTimeout` on this machine. Read the header before you guess what a code means.

## Upstream policy

This fork is not for upstream. The `AGENTS.md` of the fork applies:

- Do not create merge requests or post comments on Mesa's upstream GitLab.
- Label each commit that you write with an AI trailer. Use `Generated-by: LLM` when you wrote the code, and
  `Assisted-by: LLM` when you assisted. Do not add the second trailer when the first is already there.
- Do not edit the directories that the `AGENTS.md` lists as out of bounds. `src/kosmickrisp/` is not on that list.
  Check the list before each change, because it can grow.
