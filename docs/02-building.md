# Building

YurbaHTML-DevTools is one static library, built with CMake and Ninja, and a Node client that needs no build:

| Target | Header | What it has |
| --- | --- | --- |
| `yurba-html-devtools` | `yurba/html/devtools/devtools.h`, `yurba/html/devtools/remote.h` | The backend, sessions, the network log, the tools page, the remote server |
| `client/yurba.mjs` | | The Node client (Node 22+) |

## Requirements

| Name | Version | Where |
| --- | --- | --- |
| Visual Studio | 2026 18.11 LTSC or 18.12+ with "Desktop development with C++" (MSVC Build Tools 14.52 or newer, v145; CMake and Ninja come with it) | https://visualstudio.microsoft.com/ |
| CMake | 3.28+ | with Visual Studio |
| YurbaHTML, YurbaHTML-JS, YurbaHTML-Net | the checkouts next to this folder, or `YURBA_GIT_TAG` (`main` by default) when downloaded | folders next to this one, or downloaded with `-DYURBA_GIT_BASE` |
| V8 | the build YurbaHTML-JS expects | `deps` next to the projects ([V8 and ANGLE](https://github.com/Yurba-Studio/yurba-html-js/blob/main/docs/06-v8-and-angle.md)) |
| Node.js | 22+, for the client and its test | https://nodejs.org/en/download |

## Building from source

From a "Developer PowerShell for VS 2026" (x64) in this folder:

```
cmake --preset x64-release
cmake --build --preset x64-release
```

The presets are those of every Yurba project: `x64-release`, `x64-lite`, `x86-lite`, `x64-debug`, `x64-memcheck`,
`x64-fuzzer`, `x64-ltcg` ([Presets](https://github.com/Yurba-Studio/yurba-html/blob/main/docs/06-build-system.md#presets)). The code is C++23.

The library names only YurbaHTML-Net (`yurba_require(YurbaHTML-Net)`); YurbaHTML and YurbaHTML-JS
come through it. Each is taken from the folder next to this one, or downloaded from GitHub when it is missing
([How projects find each other](https://github.com/Yurba-Studio/yurba-html/blob/main/docs/06-build-system.md#how-projects-find-each-other)).

| Path | What |
| --- | --- |
| `build\<preset>\yurba-html-devtools.lib` | The library |
| `build\<preset>\devtools_frontend.cpp` | The tools page as a byte array, generated from `frontend/devtools.html` and `frontend/strings.js` |
| `build\<preset>\YurbaHTML-DevToolsConfig.cmake`, `YurbaHTML-DevToolsTargets.cmake` | The imported target, for `yurba_require` and `find_package` |

## Using it from another CMake project

Inside the Yurba workspace, name the project and link the target:

```cmake
yurba_require(YurbaHTML-DevTools)
target_link_libraries(my_app PRIVATE yurba-html-devtools)
```

Outside it, load the generated config:

```cmake
find_package(YurbaHTML-DevTools CONFIG REQUIRED PATHS path/to/YurbaHTML-DevTools/build/x64-release NO_DEFAULT_PATH)
target_link_libraries(my_app PRIVATE yurba-html-devtools)
```

`yurba-html`, `yurba-html-js` and `yurba-html-net` come with it as `PUBLIC` dependencies, since `devtools.h` includes
their headers.

Next: [API](03-api.md).
