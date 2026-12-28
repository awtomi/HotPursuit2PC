# Third-party notices

HotPursuit2PC itself is MIT-licensed (see `LICENSE`). This file lists the third-party software and data that the release
is built from, contains adapted code of or can use, in four groups. No game files are part of any of them.

## Inside the programs of the release package

- **LLVM and LLD 23.1.5** (inside `hp2recomp.exe`), https://llvm.org: Apache License 2.0 with LLVM Exceptions. LLVM's
  support library also carries code under other terms, among it Henry Spencer's regular expression library, xxHash
  (Copyright (C) 2012-2023 Yann Collet, BSD 2-Clause), Unicode's ConvertUTF, BLAKE3, Todd C. Miller's `strlcpy` (used by
  the regular expression library) and Microsoft's `MSVCSetupApi.h` (MIT licence; used by the LLD linker to find Visual
  Studio). The licence texts are in the release package's `THIRD-PARTY-NOTICES.txt`.
- **Microsoft C/C++ runtime**, linked statically into the programs.
- **Zip reading in the launcher** (`HotPursuit2Launcher.exe`, `launcher/src/esrgan_import.cpp`): its decompression routine is
  an altered C++ version of zlib's `puff.c` (https://zlib.net), not the original. puff's notice:

```
  Copyright (C) 2002-2013 Mark Adler, all rights reserved
  version 2.3, 21 Jan 2013

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the author be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Mark Adler    madler@alumni.caltech.edu
```
- **Anti-aliasing filter** (`nfshp2.exe`, `PSFxaa` in `native/src/d3d11_present.cpp`): an HLSL adaptation of **NVIDIA FXAA
  3.11** by Timothy Lottes, rewritten and modified for this project. Original work: Copyright (C) 2010, 2011 NVIDIA
  Corporation. Used under the BSD 3-Clause terms of NVIDIA's later release of FXAA 3.11 (Copyright (c) 2014-2015, NVIDIA
  CORPORATION. All rights reserved.):

```
  Copyright (c) 2014-2015, NVIDIA CORPORATION. All rights reserved.

  Redistribution and use in source and binary forms, with or without
  modification, are permitted provided that the following conditions
  are met:
   * Redistributions of source code must retain the above copyright
     notice, this list of conditions and the following disclaimer.
   * Redistributions in binary form must reproduce the above copyright
     notice, this list of conditions and the following disclaimer in the
     documentation and/or other materials provided with the distribution.
   * Neither the name of NVIDIA CORPORATION nor the names of its
     contributors may be used to endorse or promote products derived
     from this software without specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY
  EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
  PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
  CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
  EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
  PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
  PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
  OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
  (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
- **Widescreen and 60 fps values** from the PCSX2 community patches by nemesis2000, Aero_ and asasega. Thank you!
  Source: https://github.com/PCSX2/pcsx2_patches, which declares no licence (`docs/prior-art.md`); only addresses and
  values are used, no code or text.

## The setup program

`HotPursuit2PC-v<version>-setup.exe` is made with **Inno Setup** (https://jrsoftware.org), Copyright (C) 1997-2026 Jordan
Russell, portions Copyright (C) 2000-2026 Martijn Laan. Its licence (https://jrsoftware.org/files/is/license.txt, read
2026-12-24) allows any use, including commercial use, and asks that the existing copyright notices and web addresses in
the binaries stay in place. A credit in the documentation is appreciated but not required.

The setup program's own texts in six languages come from the translation files of Inno Setup 6. Their headers, read
2026-12-28 from a local installation, name these people and state no licence of their own:

- English (`Default.isl`): no author named.
- Spanish: maintained by Jorge Andres Brugger; thanks to Germán Giraldo, Jordi Latorre, Ximo Tamarit, Emiliano Llano,
  Ramón Verduzco, Graciela García, Carles Millan and Rafael Barranco-Droege.
- Brazilian Portuguese: by Cesar82.
- French: maintained by Pierre Yager; contributors Frédéric Bonduelle, Francis Pallini, Lumina and Pascal Peyrot.
- German: Jens Brand; original authors Peter Stadler and Michael Reitz; contributors Roland Ruder, Hans Sperber and
  LaughingMan.
- Italian: by bovirus, based on earlier translations by Rinaldo M. (Whiteshark) and ale5000.

## Downloaded to your PC only when you ask (NOT included)

- **Updates** of HotPursuit2PC, from this project's GitHub releases.
- **Converting a `.pth` upscale model**: the launcher can download a private Python runtime and the packages the
  conversion needs, from python.org and files.pythonhosted.org: Python (embeddable), pip, torch, torchvision, pnnx,
  spandrel, einops, numpy, safetensors, Pillow, typing_extensions, sympy, mpmath, networkx, jinja2, MarkupSafe, fsspec,
  filelock and setuptools. The exact files, sizes and SHA-256 values are in `launcher/src/pth_runtime.h`. They are not
  redistributed by this project; each is under its own licence.

## Optional tools for the HD Textures step: NOT included

The launcher's **HD Textures** page can make a higher-resolution texture pack from the textures your own game collected.
By default it uses the built-in Lanczos filter (nothing to install). With the tools below it gives sharper results. The
launcher can get them for you: **only when you press Improve textures (or Download) and then confirm**, it downloads the
official `realesrgan-ncnn-vulkan-20220424-windows.zip` from release v0.2.5.0 of
https://github.com/xinntao/Real-ESRGAN, checks its SHA-256 and unpacks it into the player's data folder
(`tools\realesrgan-x4plus`). You can instead download it yourself and import it, or choose its folder.

**None of these programs, and none of their model files, is part of this repository, the release zip or the installer.**
The project does not redistribute them. That official zip holds the program, its models (x4plus among them), a short
README, sample pictures and Microsoft's OpenMP runtime DLLs (`vcomp140.dll`, `vcomp140d.dll`); it contains **no licence
file**, so the texts below are given here. They are the standard texts of these licences. If you redistribute your copy,
include them.
### Real-ESRGAN (models and PyTorch code)

- Project: https://github.com/xinntao/Real-ESRGAN, by Xintao Wang and contributors
- Licence: BSD 3-Clause

```
BSD 3-Clause License

Copyright (c) 2021, Xintao Wang
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### realesrgan-ncnn-vulkan (the command-line program the launcher calls)

- Project: https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan, by Xintao Wang, based on realsr-ncnn-vulkan by nihui
- Licence: MIT

```
MIT License

Copyright (c) 2021 Xintao Wang

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

realesrgan-ncnn-vulkan also carries the licence of realsr-ncnn-vulkan (MIT, same text as above):

```
Copyright (c) 2019 nihui
```

### ncnn (the neural-network runtime inside realesrgan-ncnn-vulkan)

- Project: https://github.com/Tencent/ncnn, by Tencent
- Licence: BSD 3-Clause

```
Tencent is pleased to support the open source community by making ncnn available.

Copyright (C) 2017 Tencent. All rights reserved.

Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
in compliance with the License. You may obtain a copy of the License at

https://opensource.org/licenses/BSD-3-Clause

Unless required by applicable law or agreed to in writing, software distributed
under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
CONDITIONS OF ANY KIND, either express or implied. See the License for the
specific language governing permissions and limitations under the License.

BSD 3-Clause License text (standard):

Redistribution and use in source and binary forms, with or without modification, are
permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of
   conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice, this list
   of conditions and the following disclaimer in the documentation and/or other
   materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors may be
   used to endorse or promote products derived from this software without specific
   prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR
TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

ncnn also includes third-party code under zlib and BSD licences; see the upstream licence files:
https://github.com/Tencent/ncnn/blob/master/LICENSE.txt and https://github.com/Tencent/ncnn/tree/master/src (per-file headers).

None of these components is bundled with this project; they are downloaded on the user's PC, at the user's request. The copyright lines above were
checked against the upstream licence files on 2026-11-28:
https://github.com/xinntao/Real-ESRGAN/blob/master/LICENSE,
https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/blob/master/LICENSE and
https://github.com/Tencent/ncnn/blob/master/LICENSE.txt.

### 4xNomos8kSC (optional upscale model, imported by the user: NOT included)

- 4xNomos8kSC by Philip Hofmann (Helaman), released 10.05.2023: https://github.com/Phhofm/models/releases/tag/4xNomos8kSC
- OpenModelDB page: https://openmodeldb.info/models/4x-Nomos8kSC
- Licence: CC BY 4.0 (attribution required), as stated by the author's own release page above; OpenModelDB agrees.
- Not part of this repository, the zip or the installer. The user imports the `.pth` file with "Import .pth model..." (converted on the
  user's PC) or an already converted ncnn pair with "Import ncnn model folder..." (HD Textures page, Advanced); the launcher
  accepts only files whose SHA-256 matches the allowlist (`launcher/src/upscale_models.h`). Credit line: "4xNomos8kSC by Helaman, CC BY 4.0".
