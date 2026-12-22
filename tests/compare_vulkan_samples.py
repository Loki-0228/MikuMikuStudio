"""Compare the isolated CPU and Vulkan CLIs using the same PMX, VMD and solver."""
import argparse
from itertools import zip_longest
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory


def compare(cpu, gpu, tolerance):
    worst = [0.0, 0.0]
    counts = [0, 0]
    with cpu.open("rb") as a, gpu.open("rb") as b:
        for i, (left, right) in enumerate(zip_longest(a, b), start=1):
            if left is None or right is None:
                raise ValueError(f"different lengths at line {i}")
            if left.startswith((b"v ", b"vn ")):
                x, y = left.split(), right.split()
                if len(x) != 4 or len(y) != 4 or x[0] != y[0]:
                    raise ValueError(f"unexpected vector at line {i}")
                kind = int(x[0] == b"vn")
                counts[kind] += 1
                for ref, value in zip(map(float, x[1:]), map(float, y[1:])):
                    error = abs(ref - value)
                    if not error <= tolerance * max(1., abs(ref)):
                        raise ValueError(f"line {i} CPU {ref}, Vulkan {value}, absolute error {error}")
                    worst[kind] = max(worst[kind], error)
            elif left != right:
                raise ValueError(f"different non-vertex content at line {i}")
    if not counts[0] or counts[0] != counts[1]:
        raise ValueError(f"incomplete mesh {counts}")
    print(f"{cpu.name} vertices={counts[0]} max_position_error={worst[0]} max_normal_error={worst[1]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cpu", type=Path)
    parser.add_argument("compute", type=Path)
    parser.add_argument("model", type=Path)
    parser.add_argument("--motion", type=Path)
    parser.add_argument("--frame", default="1.25")
    parser.add_argument("--physics", type=int, default=60)
    parser.add_argument("--solver", type=Path)
    parser.add_argument("--solver-id")
    parser.add_argument("--allow-software", action="store_true")
    args = parser.parse_args()
    if bool(args.solver) != bool(args.solver_id):
        parser.error("specify both solver and solver ID")
    inputs = [args.model, "--frame", "0", "--frame", args.frame, "--frame", "0", "--frame", args.frame]
    if args.motion:
        inputs.extend(["--motion", args.motion])
    if args.physics:
        inputs.extend(["--physics", str(args.physics)])
    if args.solver:
        inputs.extend(["--solver", args.solver.resolve(), "--solver-id", args.solver_id])
    with TemporaryDirectory(prefix="mms-compare-") as folder:
        root = Path(folder)
        for backend, executable in [("cpu", args.cpu), ("vulkan", args.compute)]:
            options = ["--allow-software"] if args.allow_software and backend == "vulkan" else []
            result = run([executable.resolve(), *inputs, *options, "--obj", root / (backend + "-{index}.obj")],
                         capture_output=True, text=True, timeout=180)
            print(result.stdout, end="")
            if result.returncode:
                raise RuntimeError(result.stderr)
            if backend == "vulkan" and "skinning=vulkan" not in result.stdout:
                raise ValueError("missing Vulkan submission report")
            for i in range(2):
                if (root / f"{backend}-{i}.obj").read_bytes() != (root / f"{backend}-{i+2}.obj").read_bytes():
                    raise ValueError(f"{backend} rewind changed sample {i}")
        for i in range(2):
            compare(root / f"cpu-{i}.obj", root / f"vulkan-{i}.obj", 2.e-5)


if __name__ == "__main__":
    main()
