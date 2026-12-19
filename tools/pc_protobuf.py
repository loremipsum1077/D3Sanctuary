"""Generate private C++ bindings from the Windows game's embedded D3 descriptors."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

from client_build import inspect_install
from data_inventory import TARGET

OUTPUT = Path(__file__).resolve().parents[1] / "build" / "pc-protobuf" / TARGET
NAME = re.compile(r"[A-Za-z][A-Za-z0-9_]{0,79}\.proto")
PREFIX = re.compile(rb"\x0a(.)([A-Za-z][A-Za-z0-9_]{0,79}\.proto)\x12.D3\.", re.S)
ROOT = "GameMessage.proto"


def descriptor_end(data, offset):
    # The files in this build have length-delimited top-level fields and
    # a trailing NUL. Skip whole fields, including embedded zero bytes.
    limit = min(len(data), offset + 2**20)
    while offset < limit:
        tag = data[offset]
        if tag == 0:
            return offset
        if tag not in (10, 18, 26, 34, 42, 50, 58, 66, 74, 82, 90, 98):
            break
        offset += 1
        size = 0
        for shift in (0, 7, 14):
            if offset >= limit:
                raise ValueError("truncated descriptor")
            byte = data[offset]
            offset += 1
            size |= (byte & 127) << shift
            if byte < 128:
                break
        else:
            raise ValueError("oversized descriptor")
        offset += size
    raise ValueError("invalid descriptor boundary")


def ordered(files):
    result = []
    active = set()
    done = set()

    def visit(name):
        if name in done:
            return
        if not NAME.fullmatch(name) or name not in files or name in active:
            raise ValueError("missing, cyclic or invalid PC import")
        active.add(name)
        for dep in files[name].dependency:
            visit(dep)
        active.remove(name)
        done.add(name)
        result.append(files[name])

    visit(ROOT)
    if not {"Hero.proto", "Account.proto"} <= done:
        raise ValueError("unexpected PC message imports")
    return result


def collect(data):
    from google.protobuf.descriptor_pb2 import FileDescriptorProto

    files = {}
    for match in PREFIX.finditer(data):
        name = match[2].decode("ascii")
        if match[1][0] != len(name):
            continue
        end = descriptor_end(data, match.start())
        desc = FileDescriptorProto.FromString(data[match.start():end])
        if desc.name != name or not desc.package.startswith("D3.") or name in files:
            raise ValueError("ambiguous PC descriptor")
        files[name] = desc
    return ordered(files)


def validate(descriptors):
    from google.protobuf import descriptor_pool, message_factory

    pool = descriptor_pool.DescriptorPool()
    for desc in descriptors:
        pool.Add(desc)
    for group in ("Hero", "Account"):
        schema = pool.FindMessageTypeByName(f"D3.{group}.SavedDefinition")
        cls = message_factory.GetMessageClass(schema)
        sample = cls(version=1)
        sample.saved_attributes.SetInParent()
        if cls.FromString(sample.SerializeToString()) != sample:
            raise ValueError("PC message round trip failed")


def generate(root):
    from google.protobuf.descriptor_pb2 import FileDescriptorSet
    from protoc import PROTOC_EXE

    if inspect_install(root) != {"status": "candidate", "platforms": ["Windows"], "version": TARGET}:
        raise ValueError("unsupported installation")
    exe = root / "x64" / "Diablo III64.exe"
    descriptors = collect(exe.read_bytes())
    validate(descriptors)
    OUTPUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=OUTPUT) as temp:
        folder = Path(temp)
        bundle = FileDescriptorSet(file=descriptors)
        (folder / "local.pb").write_bytes(bundle.SerializeToString())
        subprocess.run([PROTOC_EXE, "--descriptor_set_in=local.pb", "--cpp_out=.",
                        *(d.name for d in descriptors)], cwd=folder, check=True,
                       capture_output=True, timeout=90)
        outputs = [folder / (Path(d.name).stem + suffix)
                   for d in descriptors for suffix in (".pb.cc", ".pb.h")]
        if not all(p.is_file() and p.stat().st_size for p in outputs):
            raise ValueError("incomplete C++ bindings")
        for path in outputs:
            path.replace(OUTPUT / path.name)
    print(f"Windows {TARGET} descriptors={len(descriptors)} C++ files={len(outputs)} round_trips=2")


if __name__ == "__main__":
    if not os.getenv("D3_INSTALL"):
        raise SystemExit("Set D3_INSTALL to the Windows installation directory.")
    try:
        generate(Path(os.environ["D3_INSTALL"]))
    except ImportError:
        raise SystemExit("Install tools/pc-requirements.txt in the selected Python environment.") from None
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError):
        raise SystemExit("PC generation failed. Check build, descriptors and local protoc.") from None
