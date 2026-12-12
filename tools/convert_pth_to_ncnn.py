"""Load a PyTorch .pth super-resolution model with spandrel and save a TorchScript trace (fixed 1x3x64x64 input).

Used by tools/convert-pth-to-ncnn.ps1, which then runs pnnx on the result. The .pth is only read.
Needs: python with torch and spandrel already installed (nothing is installed or downloaded here).

Exit codes: 0 ok, 1 usage, 2 .pth missing, 4 torch/spandrel not importable, 6 load/trace failed.
"""
import argparse
import os
import sys


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="only check that torch and spandrel import")
    ap.add_argument("--pth")
    ap.add_argument("--out", help="TorchScript file to write")
    a = ap.parse_args(argv)
    try:
        import torch
        import spandrel
    except Exception as e:  # ImportError or a broken install
        print("missing torch/spandrel: %s" % e, file=sys.stderr)
        return 4
    if a.check:
        return 0
    if not a.pth or not a.out:
        print("--pth and --out are required", file=sys.stderr)
        return 1
    if not os.path.isfile(a.pth):
        print("pth not found: %s" % a.pth, file=sys.stderr)
        return 2
    try:
        torch.manual_seed(0)
        torch.set_num_threads(1)  # deterministic reduction order
        model = spandrel.ModelLoader().load_from_file(a.pth).model.eval()
        x = torch.rand(1, 3, 64, 64)
        with torch.no_grad():
            traced = torch.jit.trace(model.float().cpu(), x)
        traced.save(a.out)
    except Exception as e:
        print("load/trace failed: %s" % e, file=sys.stderr)
        return 6
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
