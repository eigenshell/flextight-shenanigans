# Develop needs a real GPU

On the browser page, develop (making a frame's full-resolution JPEG) runs on a real GPU or not at all, with no CPU fallback. Software WebGPU adapters such as SwiftShader, llvmpipe, lavapipe, and fallback adapters do not count as a GPU, but an integrated GPU does. Small on-screen previews stay on the CPU for everyone. The page is served from an RP2350 (a Raspberry Pi Pico microcontroller), so it cannot ship both a CPU and a GPU version of the develop code, and some features are too slow on the CPU, so developing goes to the GPU and scanning stays on the CPU.
