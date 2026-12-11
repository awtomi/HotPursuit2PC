# Third-party notices

HotPursuit2PC itself is MIT-licensed (see `LICENSE`). Its release package also carries LLVM and LLD inside
`hp2recomp.exe`; their licence texts are in the package's `THIRD-PARTY-NOTICES.txt`.

## Optional tools for the HD Textures step: NOT included

The launcher's **HD Textures** page can make a higher-resolution texture pack from the textures your own game collected.
By default it uses the built-in Lanczos filter (nothing to install). If **you** install the tools below yourself
(for example the `realesrgan-ncnn-vulkan` release for Windows from the Real-ESRGAN project page) and put them in
`tools\realesrgan\` next to the launcher or choose their folder in the launcher, it uses them for sharper results.

**None of these programs, and none of their model files, is part of this repository or of the release package.** The
project does not download them and does not distribute them. They are named here because the launcher can call a copy
that you installed, and because their licences ask that their notices travel with anything that redistributes them: if
you redistribute your copy, include its own licence files. The summaries below are the standard texts of these licences
and are given for information; the files that come with your copy are the authoritative ones.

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

None of these components is bundled with this project; they are downloaded by the user. The copyright lines above were
checked against the upstream licence files on 2026-11-28:
https://github.com/xinntao/Real-ESRGAN/blob/master/LICENSE,
https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/blob/master/LICENSE and
https://github.com/Tencent/ncnn/blob/master/LICENSE.txt.

### 4xNomos8kSC (optional upscale model, imported by the user: NOT included)

- 4xNomos8kSC by Helaman (Philip Hofmann), https://openmodeldb.info/models/4x-Nomos8kSC
- Licence: CC BY 4.0 (attribution required; commercial use allowed), as recorded in the model library note kept with the downloaded file.
- Not part of this repository, the zip or the installer. The user imports a converted ncnn pair with "Add upscale model..."; the launcher
  accepts it only if its SHA-256 matches the allowlist (`launcher/src/upscale_models.h`). Credit line: "4xNomos8kSC by Helaman, CC BY 4.0".
