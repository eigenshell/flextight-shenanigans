# Enabling WebGPU

The scanner page needs a browser with WebGPU on a hardware GPU, plus WebAssembly JSPI.

Without these, scanning still works and saves raw DNG files, but "Skip development" stays locked and no JPEGs are made.

## Requirements

- WebGPU backed by a hardware GPU. Integrated GPUs (Intel UHD/Iris Xe, AMD APUs) count. Discrete GPUs work too.
- Software WebGPU is refused: SwiftShader, llvmpipe, lavapipe, softpipe, "Microsoft Basic Render", or any fallback adapter.
- WebAssembly JSPI (`WebAssembly.Suspending`).

## Check

1. Chrome, Edge, Chromium: open `chrome://gpu` and find the WebGPU row.
   - `WebGPU: Hardware accelerated` is correct.
   - `WebGPU: Software only` or any adapter named SwiftShader, llvmpipe, lavapipe or Microsoft Basic Render means the page will refuse it.
2. Firefox: open `about:support` and find the WebGPU section. An adapter named llvmpipe, lavapipe or Microsoft Basic Render means the page will refuse it.
3. Open the browser console on the scanner page and run:
   - `typeof WebAssembly.Suspending` should print `function`.
   - If it prints `undefined`, the browser is too old or JSPI is off.

## Windows, macOS, ChromeOS: Chrome or Edge

Chrome and Edge 113 and later have WebGPU on by default on these systems. JSPI needs 137 or later.

1. Update the browser to the current release.
2. Open `chrome://gpu` and confirm the WebGPU row says hardware accelerated.
3. Run the JSPI check above.
4. If WebGPU is off, open `chrome://flags/#enable-unsafe-webgpu`, set it to Enabled, and restart.
5. On Windows ARM64, the same flag is required.

## Linux: Chrome or Chromium

Linux does not have WebGPU on by default for most GPUs.

These GPUs have it on by default in current Chromium builds:

- Intel Gen12 and newer (Chrome 144+).
- NVIDIA with driver 535.183.01 or newer on Wayland (Chrome 147+).

Other GPUs need the flags below.

### Option A: flags page

1. Open `chrome://flags`.
2. Set "Unsafe WebGPU Support" (`#enable-unsafe-webgpu`) to Enabled.
3. Set `#force-enable-webgpu-interop` to Enabled.
4. Leave "Vulkan" (`#enable-vulkan`) at Default. On Wayland it can leave every frame on the page blank or black.
5. Restart the browser.

### Option B: command line

Quit all browser windows, then start it from a terminal:

```
chromium --enable-unsafe-webgpu --enable-features=ForceEnableWebGpuInterop
```

Use `google-chrome-stable` in place of `chromium` for Google Chrome.

### Vulkan driver

Chrome's WebGPU on Linux needs a working Vulkan driver. Install the one for your GPU:

- Intel, Arch: `vulkan-intel`. Debian/Ubuntu: `mesa-vulkan-drivers`.
- AMD, Arch: `vulkan-radeon`. Debian/Ubuntu: `mesa-vulkan-drivers`.
- NVIDIA: the proprietary driver, which includes Vulkan (`nvidia-utils` on Arch).

Confirm the driver:

```
vulkaninfo --summary
```

The output must list a physical device whose `deviceType` is `PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU` or `PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`.
If it lists only `PHYSICAL_DEVICE_TYPE_CPU` (llvmpipe), the driver is missing or not used.

Then recheck `chrome://gpu`.

## Firefox

- Windows: Firefox 141 and later. On by default.
- macOS: Apple Silicon on Firefox 145 and later on macOS 26. All Macs on Firefox 147 and later.
- Linux: Nightly only. Not available in Stable or Beta.
- Android: behind a flag. Set `gfx.webgpu.ignore-blocklist` to `true` in `about:config` on Beta or Nightly.

JSPI needs Firefox 153 or later. Check it in the console as above.

## Safari

- macOS, iOS, iPadOS, visionOS 26 and later: WebGPU on by default.
- JSPI needs Safari 27 or later.
- Windows, Linux, Android, ChromeOS: not available.

## Frames blank or black?

On Linux with Wayland, set `chrome://flags/#enable-vulkan` to Default, remove `--enable-features=Vulkan` from the command line, and restart the browser.

## Still locked?

- Turn on hardware acceleration in the browser settings, then restart.
- Try `--ignore-gpu-blocklist` on the command line if `chrome://gpu` lists WebGPU as blocklisted.
- Update the GPU driver.
- Remote desktop sessions, VMs, and containers without GPU passthrough use software rendering. Run the browser directly on a computer with a GPU.
- Recheck `chrome://gpu` and the JSPI console check after each change.
