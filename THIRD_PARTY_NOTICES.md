# Path-traced renderer acknowledgements

This file supplements the engine's [license](LICENSE.md), [exceptions](LICENSE_EXCEPTIONS.md)
and the notices in the source files and dependencies. Include the applicable notices
with distributions, including packages that ship only compiled shaders.

## NVIDIA RTX Remix NEE cache

The renderer adapts the cache grid, candidate selection and update logic in
`slang_upt04/upt_nee_cache_core.slang` and `slang_upt_cached_gi/upt_nee_cache_update.slang`
under `neo/renderer/clean/shaders/retained/neo/shaders/`. The corresponding RTX Remix
source files at revision `0c9668865ef42efa3dfcfc4f0507ed3c0c19dd40` carry the following MIT notice.

- [algorithm/nee_cache.h](https://github.com/NVIDIAGameWorks/dxvk-remix/blob/0c9668865ef42efa3dfcfc4f0507ed3c0c19dd40/src/dxvk/shaders/rtx/algorithm/nee_cache.h)
- [algorithm/nee_cache_data.h](https://github.com/NVIDIAGameWorks/dxvk-remix/blob/0c9668865ef42efa3dfcfc4f0507ed3c0c19dd40/src/dxvk/shaders/rtx/algorithm/nee_cache_data.h)
- [pass/nee_cache/update_nee_cache.comp.slang](https://github.com/NVIDIAGameWorks/dxvk-remix/blob/0c9668865ef42efa3dfcfc4f0507ed3c0c19dd40/src/dxvk/shaders/rtx/pass/nee_cache/update_nee_cache.comp.slang)

```text
Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
Copyright (c) 2023, NVIDIA CORPORATION. All rights reserved.
Copyright (c) 2023-2024, NVIDIA CORPORATION. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

## Renderer references

Thanks to [Q2RTX-MOD](https://github.com/mstewart248/Q2RTX-MOD) for a useful
reference when comparing Doom 3 effect materials, particle lighting and animated
eyes. This acknowledgement describes design research. Individual files in
that project carry their own notices.

## Engine and build dependencies

This source snapshot builds on [RBDOOM-3-BFG at babd04b3](https://github.com/RobertBeckebans/RBDOOM-3-BFG/tree/babd04b3e4469c7b59f8a2e590d1f2775b0f116f).
The modifications include the path tracer, Vulkan integration, material and animation
handling, presentation, tools and the Windows build profile. Existing engine and
third-party file notices are retained.

- [NVRHI](https://github.com/RobertBeckebans/nvrhi/tree/dafbd407f6fb8b91078da72ca1712dbbd6ac2496) is included as source.
  The local variant adds changes to command-list validation, command-pool and queue
  lifetimes, upload and buffer management, and Vulkan ray tracing. Its internal
  source snapshot identifier is `a2c453476d60020131772c9a2377b3f4bf885cee`.
  No private checkout is needed. See [license](neo/extern/nvrhi/LICENSE.txt) and
  [other notices](neo/extern/nvrhi/ThirdPartyLicenses.txt).
- [ShaderMake](https://github.com/RobertBeckebans/ShaderMake/tree/13867771f6142f35690a5e2103c1e1efdd90cb0e)
  supplies the shader build tool and blob support. See [license](neo/extern/ShaderMake/LICENSE.txt)
  and [other notices](neo/extern/ShaderMake/ThirdPartyLicenses.txt).
- The build uses Vulkan headers from the external Vulkan SDK. Streamline and DLSS
  are optional external dependencies. No SDK binaries are included in this source tree.
- Four renderer tables and the application icon come from a separate upstream
  source directory. [UpstreamInputs.cmake](neo/cmake/UpstreamInputs.cmake) lists
  the expected files and hashes. The compiled executable embeds those inputs.
  Review their distribution terms along with the other dependencies before
  distributing binaries.
