"""Link PIC HLSDK archives into RV32 modules and generate their probe imports."""

from argparse import ArgumentParser
from pathlib import Path
import re
import subprocess


FLAGS = ["-march=rv32imafc_zicsr_zifencei", "-mabi=ilp32f"]
SUFFIX = "_esp32_riscv32f"


def write_imports(nm, modules, output):
    names = set()
    for module in modules:
        symbols = subprocess.check_output([nm, "-uD", str(module)], text=True)
        names.update(line.split()[-1] for line in symbols.splitlines() if line.strip())
    names = sorted(names)
    if any(re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", name) is None for name in names):
        raise ValueError("Unexpected linker symbol in server imports")
    imports = [
        f'extern const char import_{i}[] __asm__("{name}");'
        for i, name in enumerate(names)
    ]
    imports += ["static const struct esp_elfsym module_imports[] = {"]
    imports += [
        f'    ESP_ELFSYM_EXPORT_NAMED("{name}", import_{i}),'
        for i, name in enumerate(names)
    ]
    imports += ["    ESP_ELFSYM_END,", "};", ""]
    output.write_text("\n".join(imports), encoding="utf-8")
    return len(names)


def main():
    cli = ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("archives", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--cxx", default="riscv32-esp-elf-g++")
    cli.add_argument("--nm", default="riscv32-esp-elf-nm")
    args = cli.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    archives = args.archives.resolve()
    vcs = archives / "game_shared/libvcs_info.a"
    probe = Path(__file__).resolve().parent.parent / "hlsdk" / "server_entry.cpp"
    source = args.source.resolve()
    server_flags = [
        "-DLAKESHARK_ESP32=1", "-DHAVE_STRLCPY=1", "-DHAVE_STRLCAT=1",
        *("-I" + str(source / path) for path in ("dlls", "common", "engine", "game_shared", "public")),
        "-Wl,-e,lakeshark_server_probe", str(probe),
    ]
    client_flags = [
        "-Wl,-e,lakeshark_client_probe", "-Wl,--wrap=atexit",
        str(probe.with_name("client_entry.cpp")), str(archives / "freevgui/libvgui.a"),
    ]
    modules = []
    for target, folder, extra in (
        ("hl", "dlls", server_flags),
        ("client", "cl_dll", client_flags),
    ):
        module = output / f"{target}.so"
        subprocess.run([
            args.cxx, *FLAGS, "-Os", "-fPIC", "-shared", "-nostdlib",
            "-Wl,--no-relax", "-Wl,-Bsymbolic", "-o", str(module),
            "-Wl,--whole-archive", str(archives / folder / (target + SUFFIX + ".a")),
            "-Wl,--no-whole-archive", *extra, str(vcs),
        ], check=True)
        print(f"{module}: {module.stat().st_size} bytes")
        modules.append(module)
    imports = write_imports(args.nm, modules, output / "module_imports.inc")
    print(f"{imports} distinct host imports")


if __name__ == "__main__":
    main()
