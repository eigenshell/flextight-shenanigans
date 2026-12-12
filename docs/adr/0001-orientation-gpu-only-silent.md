# Preview frame orientation runs on a GPU only, and fails silently

After a preview, a small network turns each new preview frame right side up
(#271). It runs only on a hardware GPU: WebGPU in Quixote, wgpu-native in the
Quixote CLI. Without one (no adapter, a software adapter such as SwiftShader
or llvmpipe, or a refused network file) the step does nothing and reports no
error, warning or badge.

There is no CPU fallback because the feature only saves a step: without it,
the user turns frames by hand as before, so a slow CPU path or an error would
cost more than the missing rotation. There is no strip-level vote and no
sprocket or edge-print rule either: strips mix portrait, landscape and
upside-down frames, and sprocket holes sit on both edges of 35mm film.

## Consequences

Do not add a CPU path or a "no GPU" message for this step. A rotation the
network sets is an ordinary frame print rotation; the turn buttons are the
only undo.
