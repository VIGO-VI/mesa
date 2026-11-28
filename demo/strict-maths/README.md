# strict-maths

A demonstration for issue #20: whether a Vulkan driver honours a shader's request not to contract a
multiply and an add.

`chain.comp` computes `a * b + c` with `precise` on each step, which glslang turns into `NoContraction`
on the operations. `main.c` runs it as a compute shader and prints three results per case: what the
device returned, the same expression rounded twice on the CPU, and the same expression fused on the CPU
with `fmaf`. The two CPU columns are the reference. Whichever the device matches says what the driver did.

This is a demonstration, not a test for merge, and it is not wired into the build.

## Build and run

```sh
glslangValidator -V chain.comp -o chain.spv
clang -O1 -o strict-maths main.c $(pkg-config --cflags --libs vulkan)
VK_DRIVER_FILES=<devenv icd json> ./strict-maths chain.spv
```

## What it showed on an Apple M5

The two drivers differ on the two cases where fusion gives a different answer. Both were built from this
fork, one at `main` and one with the change of #26 applied.

`main`, which emits a `#pragma METAL fp math_mode` scope for the operation:

```
case device             cpu 2 rounds       cpu fused          verdict
0    0x00000000         0x00000000         0x33800000         2 rounds
1    0x30800000         0x30800000         0x300f5c29         2 rounds

the shader asks for no contraction, through `precise` in the GLSL.
device agrees with two rounds on 2 cases and with fusion on 0.
verdict: the driver honoured the request.
```

with #26 applied, which emits no scope:

```
case device             cpu 2 rounds       cpu fused          verdict
0    0x33800000         0x00000000         0x33800000         fused
1    0x300f5c29         0x30800000         0x300f5c29         fused

the shader asks for no contraction, through `precise` in the GLSL.
device agrees with two rounds on 0 cases and with fusion on 2.
verdict: the driver ignored the request.
```

Case 0 is `a = b = 1 + 2^-12` and `c = -(1 + 2^-11)`. The product is inexact, so the fused form keeps
`2^-24` that the two separate rounds lose. Case 1 is `0.1 * 0.1 - 0.01`, an ordinary decimal expression
that anyone can reproduce.

The other cases are controls that round the same either way.
