# Portable runtime for the .pth import: lockfile and install plan

Code: `launcher/src/pth_runtime.h` (manifest `kManifest`), `pth_runtime.cpp`, tests `launcher/tests/test_pth_runtime.cpp`.
Rule: while any manifest entry has an empty `sha256` (or url) the feature reports "not pinned" and no download is offered. Never invent a hash.

## Pinned now (Windows amd64, CPython 3.12)
torch 2.15.0 (cp312 win_amd64), torchvision 0.29.2, pnnx 20261020, spandrel 0.4.2, einops 0.8.2: url + size + SHA-256 in `kManifest`.
Python 3.12.10 embeddable zip: url + size known; python.org publishes MD5 `fe8ef205f2e9c3ba44d0cf9954e1abd3` only, so its SHA-256 is empty.

## Still unpinned
Python embed SHA-256, pip wheel, numpy, safetensors, Pillow, typing_extensions, sympy, mpmath, networkx, jinja2, MarkupSafe, fsspec, filelock, setuptools.

## Completing the lockfile (one time, only with the owner's OK; this is the only step that touches the network)
1. In a scratch folder (never inside the repo), write `reqs.txt` with the pinned wheels plus `pip`, `numpy`, `safetensors`, `Pillow`,
   `typing_extensions`, `sympy`, `mpmath`, `networkx`, `jinja2`, `MarkupSafe`, `fsspec`, `filelock`, `setuptools`.
2. `pip download --only-binary=:all: --platform win_amd64 --python-version 3.12 --implementation cp --abi cp312 -r reqs.txt -d wheels`
   (add `--abi abi3` / `--abi none` as pip asks for platform-independent wheels). Let pip choose versions compatible with torch 2.15.0, then
   keep the exact versions.
3. For each file: name, size (bytes), SHA-256 (`Get-FileHash -Algorithm SHA256`) and the final `files.pythonhosted.org/packages/..` url
   (from `pip download -v` or the PyPI JSON API `urls[].url`, where `digests.sha256` must equal the local hash).
4. Download the Python embed zip once, compute its SHA-256 and compare the MD5 with the python.org value above; pin the SHA-256.
5. Add the entries to `kManifest` (keep `Kind::PipWheel` for pip, `Kind::Wheel` for the rest). `ManifestSane` requires https and an allowed
   host (python.org, pypi.org / files.pythonhosted.org, bootstrap.pypa.io, github.com). Update the "about 170 / 450 MB" constants if the
   totals change noticeably. The tests flip from "not pinned" to Ready automatically only when every entry is pinned: adjust
   `real_manifest_is_not_fully_pinned_and_says_which_parts`.
6. Verify the pnnx wheel's layout (where `pnnx.exe` lands; `FindPnnx` looks in `Scripts`, `Lib\site-packages\pnnx`) and that
   `python -m pip` works from the embeddable distribution with the pip wheel listed in `python312._pth`.

## Installation plan (implemented by `hp2pth::Prepare`)
1. Dialog (localized): every component, host, about 170 MB download / 450 MB on disk, folder `<data>\tmp\pth-runtime`, only needed for the
   conversion and removable afterwards. No download without Yes.
2. `Fetch`: each file into `<runtime>\dl`, size + SHA-256 verified, only a failed file is deleted, verified files are reused.
3. Extract the embed zip (own reader with zip-slip / bomb guards) into `<runtime>\python`.
4. Write `python312._pth` (`python312.zip`, `.`, `Lib\site-packages`, `..\dl\<pip wheel>`, `import site`).
5. `python -m pip install --no-index --no-deps --no-warn-script-location <local wheels>`: no network after the downloads.
6. Write `ready.ini`; `StartPthConvert` then runs `tools\convert-pth-to-ncnn.ps1` with that python / pnnx (the player's `python_path` /
   `pnnx_path` still win).
7. After the conversion (also on failure or cancel) offer to delete `<data>\tmp\pth-runtime` (default Yes); only that exact folder, no links.
