# Requirements

These requirements apply to the native Linux x86_64 packages in release v0.8.0.
If you use a different release, read the copy of this file at that release tag.

## Build tools

| Task | Requirements |
| --- | --- |
| Build a game against installed packages | GCC 16.1.1 or newer with C++26 `-freflection` support (release compiler: GCC 16.2.0), CMake 3.28 or newer, a build tool (Ninja recommended), and packages installed with `zpkg`. |
| Build Zahlen from source | GCC 16.2.0 for the release workflow, CMake 3.28 or newer, a build tool, and the dependencies from the [development containers](../docker/README.md). |
| Run a compiled game | No build tools. See runtime and Vulkan requirements below. |

The installed CMake packages verify compiler family, architecture, `libstdc++`
ABI, and required C++26 reflection support at configure time. Imported targets
set C++26, reflection, `-fno-exceptions`, and `-fno-rtti` automatically. See
[CONSUMING.md](CONSUMING.md) for consumer builds and
[DEVELOPMENT.md](DEVELOPMENT.md) for source builds.

## Runtime platform and libraries

| Component | Requirement |
| --- | --- |
| Platform | Linux x86_64. |
| glibc | Minimum glibc 2.35 for the prebuilt engine. Check your own compiled executable with `readelf --version-info`. |
| GNU runtime | `libstdc++.so.6` providing `GLIBCXX_3.4.36` and `libgcc_s.so.1` providing `GCC_13.0.0` from a compatible GCC 16 runtime. |
| System libraries | Vulkan loader (`libvulkan.so.1`), Vulkan ICD/driver, `libzstd.so.1`, and standard system libraries. |
| Windowed application | Wayland session with Wayland and `xkbcommon` client libraries (release builds enable Wayland and disable X11). |
| Headless application | Vulkan loader, ICD, and a supported device. No display session is needed. |

Optional packages or game code can add runtime dependencies. Before shipping an
executable, inspect its linked libraries with `ldd` and its glibc symbol
versions with `readelf --version-info`.

## Vulkan driver and hardware

The selected Vulkan device must expose `VK_EXT_descriptor_heap`,
`VK_KHR_shader_untyped_pointers`, and `VK_KHR_device_address_commands` along
with their required feature bits. Engine initialization checks these
capabilities and reports missing requirements. No minimum GPU model, VRAM size,
or CPU core count is specified for this release.

| Driver | Version / support |
| --- | --- |
| NVIDIA proprietary Linux | **610 series or newer** for general-release descriptor-heap support ([NVIDIA overview](https://developer.nvidia.com/blog/streamlining-resource-binding-with-end-to-end-support-for-vulkan-descriptor-heaps/)). Earlier developer beta drivers may expose the extension, so check device capabilities directly. |
| Mesa lavapipe | Mesa **26.2+** for software Vulkan with descriptor-heap support. |
| Mesa RADV / ANV | Mesa **26.2+** enables descriptor heaps by default on AMD and Intel drivers ([release notes](https://docs.mesa3d.org/relnotes/26.2.0.html)). Device features vary by GPU. |

To inspect the selected ICD and its reported extensions and features, install
`vulkaninfo` (usually from `vulkan-tools`):

```sh
vulkaninfo | grep -E 'deviceName|VK_EXT_descriptor_heap|VK_KHR_shader_untyped_pointers|VK_KHR_device_address_commands|descriptorHeap[[:space:]]*='
```

For lavapipe, select the ICD JSON before running `vulkaninfo` or a headless game
(the exact path depends on your distribution):

```sh
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json
vulkaninfo | grep -E 'deviceName|VK_EXT_descriptor_heap|VK_KHR_shader_untyped_pointers|VK_KHR_device_address_commands|descriptorHeap[[:space:]]*='
```
