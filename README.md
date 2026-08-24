# Bifröst

Bifröst is a Wayland application launcher. It opens as a layer-shell overlay, searches installed desktop applications, and renders its interface with Vulkan. Pinned applications appear first. Launch history ranks the remaining applications with a score that decays over time.

## Measured performance

Release build `93bcbd0` was measured on Linux 7.2 with FWM, RADV, a Radeon RX 9070-family GPU, and a Ryzen 9 9950X3D. These host-specific results are not cross-system guarantees.

| Workload | Result |
| --- | --- |
| Startup to first Vulkan present | `23.31 ms` median warm-cache time (`25.38 ms` p95, 20 runs); `33.46 ms` with an empty Bifröst icon cache (`34.34 ms` p95, 10 runs) |
| Resident memory after traversing the full application list | `52.8 MiB` RSS, `26.9 MiB` PSS, `23.4 MiB` USS |
| 80 alternating wheel notches at 62.5 notches/s | `62.92 million` median user-space reference cycles and `54.45 million` retired instructions across all Bifröst threads, or about `786,000` reference cycles and `681,000` instructions per notch (20 runs) |

Five separate three-second idle samples recorded zero user-space reference cycles: after animations finish, Bifröst blocks for Wayland events rather than polling. Startup reports process launch to the first `vkQueuePresentKHR` call, including dynamic loading and initialization. The interaction counter includes the complete input sequence and a 300 ms animation-settling interval. Reference cycles reduce clock-frequency sensitivity, but CPU architecture, drivers, compositor behavior, application count, and configuration still affect every result.

## Requirements

Bifröst requires a Linux Wayland desktop with a compositor that supports `zwlr_layer_shell_v1`, a Vulkan implementation that can present to Wayland, and an installed TrueType or OpenType font.

The executable dynamically uses only the platform graphics, display, input, and language runtimes: Vulkan, Wayland client, xkbcommon, libc, libstdc++, libm, and libgcc. The Vulkan loader loads the system GPU driver. Bifröst compiles its font engine and image decoders into the executable and implements clipboard access through the core Wayland protocol.

The build requires:

- CMake 3.28 or newer
- C and C++23 compilers
- Vulkan headers and loader
- `glslangValidator`
- `pkg-config`
- `wayland-client`
- `xkbcommon`

The first configure downloads a pinned, checksum-verified FreeType 2.14.3 source archive and builds it statically. The PNG and SVG decoder sources are stored in the repository. No downloaded component is a runtime dependency.

## Build and install

Configure and build a release executable:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Run it from the build directory:

```sh
./build/bifrost
```

Install it under `$HOME/.local`:

```sh
cmake --install build --prefix "$HOME/.local"
```

The executable is installed as `$HOME/.local/bin/bifrost`. Bind your compositor shortcut to that path. A second invocation exits successfully while another `bifrost` process holds the single-instance lock.

## Configure

Copy the example configuration:

```sh
mkdir -p "${XDG_CONFIG_HOME:-$HOME/.config}/bifrost"
cp config.example.toml "${XDG_CONFIG_HOME:-$HOME/.config}/bifrost/config.toml"
```

Bifröst uses built-in defaults when the selected configuration file does not exist. The [configuration reference](docs/configuration.md) lists the path selection rules and every supported key.

## Use

Type to filter applications by name, generic name, executable text, or acronym. Empty searches order applications by pin position, launch score, and name.

| Shortcut | Action |
| --- | --- |
| `Up`, `Down` | Move the selected application. |
| `Page Up`, `Page Down` | Move by one page. |
| `Enter` | Launch the selected application. |
| `Escape` | Close Bifröst. |
| `Ctrl+P` | Pin or unpin the selected application. |
| `Shift+Up`, `Shift+Down` | Move a pinned application. |
| `Ctrl+O` | Enter or leave multi-launch mode. |
| `Enter` in multi-launch mode | Select or clear one application. |
| `Ctrl+Enter` in multi-launch mode | Launch the selected applications. |
| `Left`, `Right`, `Home`, `End` | Move the query cursor. Hold `Shift` to extend the selection. |
| `Ctrl+Left`, `Ctrl+Right` | Move the query cursor by one word. Hold `Shift` to extend the selection. |
| `Backspace`, `Delete` | Delete query text. |
| `Ctrl+Backspace`, `Ctrl+Delete` | Delete one word. |
| `Ctrl+A` | Select the query. |
| `Ctrl+C`, `Ctrl+X`, `Ctrl+V` | Copy, cut, or paste query text. |

Click an application to select it. Double-click it to launch it, or to change its selection in multi-launch mode. The scroll wheel moves through the results. Drag inside the search field to select query text.

## State and cache

Bifröst stores `pinned-apps` and `app-rankings` in `$XDG_STATE_HOME/bifrost`. If `XDG_STATE_HOME` is unset, it uses `$HOME/.local/state/bifrost`. If neither environment variable is available, it uses `.bifrost-state` in the current directory.

Decoded icons are cached in `$XDG_CACHE_HOME/bifrost/icons` or `$HOME/.cache/bifrost/icons`. Bifröst disables the persistent icon cache if neither cache path can be resolved. You can delete the cache at any time. Bifröst rebuilds entries as needed and replaces them when the source file or configured icon size changes.

## License

Bifröst is licensed under the [Apache License 2.0](LICENSE). [Bundled dependency notices](third_party/README.md) cover the code compiled into the executable. Portions of this software are copyright © 2026 The FreeType Project ([freetype.org](https://freetype.org)). All rights reserved. The built-in pin graphic uses the Lucide pin icon path.
