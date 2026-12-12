# Portable runtime for the .pth import: lockfile and install plan

Code: `launcher/src/pth_runtime.h` (manifest `kManifest`), `pth_runtime.cpp`, tests `launcher/tests/test_pth_runtime.cpp`.
Rule: while any manifest entry has an empty `sha256` (or url) the feature reports "not pinned" and no download is offered. Never invent a hash.

## Pinned (Windows amd64, CPython 3.12) - complete, about 191 MB
All url / size / SHA-256 values come from the PyPI JSON `urls` entry of the exact file (`digests.sha256`); the Python embed hash was computed locally.
- Python 3.12.10 embeddable zip, 11133606 B, SHA-256 `4acbed6d...a3c3` (the MD5 of the download matched python.org's `fe8ef205f2e9c3ba44d0cf9954e1abd3`).
- pip 26.3.1 (py3-none-any), torch 2.15.0 (cp312 win_amd64), torchvision 0.29.2, pnnx 20261020, spandrel 0.4.2, einops 0.8.2.
- Closure from `requires_dist` (no extras; Linux-only CUDA/triton requirements ignored): numpy 2.5.5 (cp312), safetensors 0.8.0 (cp310-abi3),
  Pillow 13.0.0 (cp312), typing_extensions 4.16.0, sympy 1.14.0, mpmath 1.3.0 (sympy 1.14.0 requires `mpmath<1.4,>=1.1.0`, so not 1.4.x),
  networkx 3.7 (needs >=3.12), jinja2 3.1.6, MarkupSafe 3.0.4 (cp312), fsspec 2026.9.0, filelock 4.5.1 (needs >=3.11), setuptools 84.2.1.
  Constraints checked: torch needs `typing-extensions>=4.13.0`, `setuptools>=77.0.3`, `sympy>=1.13.3`, `networkx>=2.5.1`, `fsspec>=0.8.5`;
  torchvision needs `torch>=2.14.0`, `pillow!=8.3.*,>=5.3.0`, unpinned numpy; spandrel needs torch, torchvision, safetensors, numpy, einops, typing_extensions.
Nothing is left unpinned. The wheels were NOT downloaded or test-installed (only metadata was read): step 6 below is still to be verified on a real run.

## Updating the lockfile (only with the owner's OK; the only step that touches the network)
1. Read `https://pypi.org/pypi/<pkg>/<ver>/json` for each package: `urls[]` entry of the wanted wheel gives filename, size, `digests.sha256`, url.
2. Check `info.requires_dist` / `requires_python` of torch, torchvision, spandrel, einops, pnnx and of every closure member.
3. Python embed: download once, compute SHA-256 (`Get-FileHash`), compare MD5 with python.org's published value.
4. Edit `kManifest` (`Kind::PipWheel` for pip, `Kind::Wheel` otherwise, `Kind::PythonEmbed` for the zip). `ManifestSane` requires https and an
   allowed host (python.org, pypi.org / files.pythonhosted.org, bootstrap.pypa.io, github.com). Update `kApproxDownloadMb` / `kApproxDiskMb`
   (the test checks the download figure is within 10 % of the manifest total).
5. Unpinned-logic is covered by synthetic manifests in the tests; the real manifest is asserted fully pinned.
6. Verify the pnnx wheel's layout (where `pnnx.exe` lands; `FindPnnx` looks in `Scripts`, `Lib\site-packages\pnnx`) and that
   `python -m pip` works from the embeddable distribution with the pip wheel listed in `python312._pth`.

## Installation plan (implemented by `hp2pth::Prepare`)
1. Dialog (localized): every component, host, about 195 MB download / 800 MB on disk (estimate), folder `<data>\tmp\pth-runtime`, only needed for the
   conversion and removable afterwards. No download without Yes.
2. `Fetch`: each file into `<runtime>\dl`, size + SHA-256 verified, only a failed file is deleted, verified files are reused.
3. Extract the embed zip (own reader with zip-slip / bomb guards) into `<runtime>\python`.
4. Write `python312._pth` (`python312.zip`, `.`, `Lib\site-packages`, `..\dl\<pip wheel>`, `import site`). The pip wheel on the path is how pip is
   bootstrapped: no `get-pip.py` is needed or downloaded (`python -m pip` imports pip straight from the pinned wheel).
5. `python -m pip install --no-index --no-deps --no-warn-script-location <local wheels>`: no network after the downloads.
6. Write `ready.ini`; `StartPthConvert` then runs `tools\convert-pth-to-ncnn.ps1` with that python / pnnx (the player's `python_path` /
   `pnnx_path` still win).
7. After the conversion (also on failure or cancel) offer to delete `<data>\tmp\pth-runtime` (default Yes); only that exact folder, no links.
